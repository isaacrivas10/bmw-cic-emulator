/* main.c -- cicbt DIR: the CIC's Bluetooth on the stick (Realtek RTL8821CU, USB 0bda:c820, its interface 0).
 *
 *   DIR/bt.conf             name= (what phones show)
 *   DIR/rtl8821c_bt.bin, rtl8821c_bt.cfg   Realtek's firmware and settings file
 *   /dev/shmem/cicbt.status one line about the state
 *   kill -USR1              visible for 3 minutes (for tests; the page's button comes with pairing)
 *
 * One thread, one loop, as car/wifi/net/cicwlan: libusbdi calls us from its own thread, which only notes what came back
 * and sends a pulse.  The Wi-Fi driver uses the stick's interface 2 at the same time, in its own process. */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/iomsg.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/usbdi.h>
#include "bt.h"
#include "cicapps.h"

#define P_USB   (_PULSE_CODE_MINAVAIL + 1)
#define P_TICK  (_PULSE_CODE_MINAVAIL + 2)
#define P_SIG   (_PULSE_CODE_MINAVAIL + 3)
#define EVT_SIZE 64                     /* one event arrives in pieces of 16 bytes; a short one ends it */
#define ACL_SIZE 2048
#define ACL_N    4
#define CTL_MS   1000

enum { EV_IN = 1, EV_OUT, EV_EVT, EV_ACL };
struct ev { uint8_t what, n; uint16_t gen; uint32_t len; };

static struct bt B;
static struct {
    char dir[200], name[BT_NAME_MAX + 1];
    uint8_t *fw, *cfg; unsigned fwlen, cfglen;
    int coid, quit;
    struct timespec t0;
    volatile unsigned *beat;
    struct usbd_connection *conn; int no_usb; unsigned look;
    pthread_mutex_t mu;                 /* guards q, qn, inst_new only */
    struct ev q[32]; unsigned qn;
    usbd_device_instance_t inst_new;
    /* main thread only */
    usbd_device_instance_t inst;
    int present, attached; unsigned gen, retry_in, retry_wait, errors;
    struct usbd_device *dev;
    struct usbd_pipe *ctl, *evt, *in, *out;
    struct usbd_urb *u_ctl, *u_evt, *u_in[ACL_N], *u_out;
    uint8_t *b_ctl, *b_evt, *b_in[ACL_N], *b_out;
    uint8_t event[2 + 255]; unsigned have;                              /* the event being put together */
} A = { .mu = PTHREAD_MUTEX_INITIALIZER };

static uint32_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((t.tv_sec - A.t0.tv_sec) * 1000 + (t.tv_nsec - A.t0.tv_nsec) / 1000000);
}

static void say(const char *fmt, ...)
{
    char b[300]; va_list a;
    int n = snprintf(b, sizeof b, "cicbt %7.1f ", now_ms() / 1000.0);
    va_start(a, fmt); n += vsnprintf(b + n, sizeof b - n - 1, fmt, a); va_end(a);
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n'; write(2, b, n);
}

/* ---- libusbdi's thread ---- */
static void post(unsigned what, unsigned n, unsigned gen, uint32_t len)
{
    pthread_mutex_lock(&A.mu);
    if (A.qn < 32) { A.q[A.qn].what = what; A.q[A.qn].n = n; A.q[A.qn].gen = gen; A.q[A.qn].len = len; A.qn++; }
    pthread_mutex_unlock(&A.mu);
    MsgSendPulse(A.coid, -1, P_USB, 0);
}
static int ours(usbd_device_instance_t *i) { return i->ident.vendor == 0x0bda && i->ident.device == 0xc820 && i->iface == 0; }
static void on_insert(struct usbd_connection *c, usbd_device_instance_t *i)
{
    if (!ours(i)) return;
    pthread_mutex_lock(&A.mu); A.inst_new = *i; pthread_mutex_unlock(&A.mu);
    post(EV_IN, 0, 0, 0);
}
static void on_remove(struct usbd_connection *c, usbd_device_instance_t *i) { if (i->ident.vendor == 0x0bda && i->ident.device == 0xc820) post(EV_OUT, i->devno, 0, 0); }
static void on_done(struct usbd_urb *u, struct usbd_pipe *p, void *h)      /* h: what | n << 4 | gen << 8 */
{
    uint32_t st = 0, len = 0; uintptr_t v = (uintptr_t)h;
    usbd_urb_status(u, &st, &len);
    post(v & 15, v >> 4 & 15, v >> 8 & 0xffff, (st & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP ? len : 0xffffffffu);
}

/* ---- main thread ---- */
static void detach(void)
{
    if (!A.attached) return;
    A.attached = 0; A.gen++; A.have = 0;
    bt_stop(&B);
    if (A.evt) { usbd_abort_pipe(A.evt); usbd_close_pipe(A.evt); }
    if (A.in) { usbd_abort_pipe(A.in); usbd_close_pipe(A.in); }
    if (A.out) usbd_close_pipe(A.out);
    if (A.ctl) usbd_close_pipe(A.ctl);
    A.evt = A.in = A.out = A.ctl = NULL;
    if (A.dev) usbd_detach(A.dev);
    A.dev = NULL;
}
static void later(void) { detach(); A.retry_wait = A.retry_wait ? (A.retry_wait < 800 ? A.retry_wait * 2 : 800) : 50; A.retry_in = A.retry_wait; }

static int listen_evt(void)
{
    usbd_setup_interrupt(A.u_evt, URB_DIR_IN | URB_SHORT_XFER_OK, A.b_evt, EVT_SIZE);
    return usbd_io(A.u_evt, A.evt, on_done, (void *)(uintptr_t)(EV_EVT | (A.gen & 0xffff) << 8), USBD_TIME_INFINITY);
}
static int listen_acl(unsigned n)
{
    usbd_setup_bulk(A.u_in[n], URB_DIR_IN | URB_SHORT_XFER_OK, A.b_in[n], ACL_SIZE);
    return usbd_io(A.u_in[n], A.in, on_done, (void *)(uintptr_t)(EV_ACL | n << 4 | (A.gen & 0xffff) << 8), USBD_TIME_INFINITY);
}

static void op_cmd(struct bt *b, const uint8_t *p, unsigned len)
{
    if (!A.attached) return;
    memcpy(A.b_ctl, p, len);
    usbd_setup_vendor(A.u_ctl, URB_DIR_OUT, 0, 0x20, 0, 0, A.b_ctl, len);         /* a class request to the device: how HCI commands travel */
    if (usbd_io(A.u_ctl, A.ctl, NULL, NULL, CTL_MS) != EOK) say("stick: a command did not go out");      /* bt_tick() then finds it unanswered */
}
static void op_acl(struct bt *b, const uint8_t *p, unsigned len) { }          /* comes with the connections (step 2) */
static void op_log(struct bt *b, const char *t) { say("%s", t); }
static void op_state(struct bt *b)
{
    static const char *const W[] = { "off", "starting", "ready", "failed" };
    char t[200]; int fd, n;
    n = snprintf(t, sizeof t, "state=%s visible=%d name=%s\n", W[b->state], b->visible, b->name);
    if ((fd = open("/dev/shmem/cicbt.status", O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) { write(fd, t, n); close(fd); }
}
static const struct bt_ops OPS = { op_cmd, op_acl, op_log, op_state };

static void start(void)
{
    struct usbd_desc_node *inode, *enode;
    usbd_endpoint_descriptor_t *ed;
    unsigned i; int e;

    A.retry_in = 0;
    if (!A.present || A.attached) return;
    if ((e = usbd_attach(A.conn, &A.inst, 0, &A.dev)) != EOK) { say("stick: attach failed (%d)", e); A.dev = NULL; later(); return; }
    A.attached = 1; A.errors = 0;
    if (usbd_open_pipe(A.dev, (usbd_descriptors_t *)usbd_device_descriptor(A.dev, &inode), &A.ctl) != EOK) goto bad;
    if (!usbd_interface_descriptor(A.dev, A.inst.config, 0, 0, &inode)) goto bad;
    for (i = 0; i < 8 && (ed = (usbd_endpoint_descriptor_t *)usbd_parse_descriptors(A.dev, inode, USB_DESC_ENDPOINT, i, &enode)); i++) {
        struct usbd_pipe **p = (ed->bmAttributes & 3) == 3 && ed->bEndpointAddress & 0x80 ? &A.evt : (ed->bmAttributes & 3) != 2 ? NULL : ed->bEndpointAddress & 0x80 ? &A.in : &A.out;
        if (p && !*p && usbd_open_pipe(A.dev, (usbd_descriptors_t *)ed, p) != EOK) goto bad;
    }
    if (!A.evt || !A.in || !A.out) goto bad;
    say("stick: found, starting its Bluetooth");
    if (listen_evt() != EOK) goto bad;
    for (i = 0; i < ACL_N; i++) if (listen_acl(i) != EOK) goto bad;
    bt_start(&B, now_ms());
    return;
bad:
    say("stick: its Bluetooth part cannot be used as found");
    later();
}

static void connect_usb(void)           /* io-usb may start long after us at boot: looked for every 2 s */
{
    static usbd_device_ident_t ident = { 0x0bda, 0xc820, 0xe0, 0x01, 0x01 };    /* class: wireless, radio, Bluetooth */
    static usbd_funcs_t funcs = { _USBDI_NFUNCS, on_insert, on_remove, NULL };
    usbd_connect_parm_t parm;
    unsigned i; int e;

    if (access("/dev/io-usb/io-usb", F_OK)) return;
    memset(&parm, 0, sizeof parm);
    parm.vusb = USB_VERSION; parm.vusbd = USBD_VERSION; parm.ident = &ident; parm.funcs = &funcs; parm.connect_wait = 1; parm.evtprio = 9;
    if ((e = usbd_connect(&parm, &A.conn)) != EOK) { A.conn = NULL; say("no connection to io-usb (%d)", e); return; }
    A.u_ctl = usbd_alloc_urb(NULL); A.u_evt = usbd_alloc_urb(NULL); A.u_out = usbd_alloc_urb(NULL);
    A.b_ctl = usbd_alloc(512); A.b_evt = usbd_alloc(EVT_SIZE); A.b_out = usbd_alloc(ACL_SIZE);
    e = !A.u_ctl || !A.u_evt || !A.u_out || !A.b_ctl || !A.b_evt || !A.b_out;
    for (i = 0; i < ACL_N; i++) { A.u_in[i] = usbd_alloc_urb(NULL); A.b_in[i] = usbd_alloc(ACL_SIZE); e |= !A.u_in[i] || !A.b_in[i]; }
    if (e) { say("no memory from io-usb"); usbd_disconnect(A.conn); A.conn = NULL; A.no_usb = 1; return; }
    say("waiting for the stick");
}

static void got_event(const uint8_t *p, unsigned n)     /* pieces of 16 bytes; the event says itself how long it is */
{
    while (n) {
        unsigned want = A.have < 2 ? 2 : 2u + A.event[1], k = want - A.have;
        if (k > n) k = n;
        memcpy(A.event + A.have, p, k); A.have += k; p += k; n -= k;
        if (A.have >= 2 && A.have == 2u + A.event[1]) { unsigned l = A.have; A.have = 0; bt_event(&B, A.event, l, now_ms()); }
    }
}

static void usb_pulse(void)
{
    struct ev e; usbd_device_instance_t inst;

    for (;;) {
        pthread_mutex_lock(&A.mu);
        if (!A.qn) { pthread_mutex_unlock(&A.mu); return; }
        e = A.q[0]; A.qn--; memmove(A.q, A.q + 1, A.qn * sizeof e); inst = A.inst_new;
        pthread_mutex_unlock(&A.mu);
        switch (e.what) {
        case EV_IN: if (!A.present) { A.inst = inst; A.present = 1; A.retry_wait = 0; start(); } break;
        case EV_OUT: if (A.present && e.n == A.inst.devno) { say("stick: removed"); A.present = 0; A.retry_in = 0; detach(); } break;
        case EV_EVT: case EV_ACL:
            if (!A.attached || e.gen != (A.gen & 0xffff)) break;
            if (e.len == 0xffffffffu) { if (++A.errors >= 8) { say("stick: its Bluetooth stopped answering"); later(); break; } }
            else { A.errors = 0; if (e.what == EV_EVT && e.len <= EVT_SIZE) got_event(A.b_evt, e.len); }
            if (A.attached && (e.what == EV_EVT ? listen_evt() : listen_acl(e.n)) != EOK) { say("stick: cannot listen"); later(); }
            break;
        }
    }
}

static void tick(void)
{
    if (A.beat) ++*A.beat;
    if (!A.conn) { if (!A.no_usb && ++A.look % 20 == 0) connect_usb(); return; }
    if (A.attached) {
        bt_tick(&B, now_ms());
        if (B.state == BT_FAILED) { say("trying again in %u s", (A.retry_wait ? A.retry_wait * 2 : 50) / 10); later(); }
        else if (B.state == BT_READY) A.retry_wait = 0;
    }
    if (A.retry_in && --A.retry_in == 0) start();
}

static uint8_t *file(const char *name, unsigned *len)
{
    char p[260]; FILE *f; uint8_t *b = malloc(100000);
    snprintf(p, sizeof p, "%s/%s", A.dir, name);
    if (!b || !(f = fopen(p, "rb"))) { say("no %s", p); return NULL; }
    *len = fread(b, 1, 100000, f); fclose(f);
    return b;
}

static void on_signal(int s) { MsgSendPulse(A.coid, -1, P_SIG, s); }

int main(int argc, char **argv)
{
    struct sigevent ev; struct itimerspec it; struct _pulse p; struct sched_param sp; timer_t tm;
    char line[200]; FILE *f; int ch, pol, fd; const char *slot = getenv("CICAPP_SLOT");

    clock_gettime(CLOCK_MONOTONIC, &A.t0);
    if (argc != 2 || strlen(argv[1]) >= sizeof A.dir) { fprintf(stderr, "cicbt DIR\n"); return 2; }
    strcpy(A.dir, argv[1]); strcpy(A.name, "BMW CIC");
    if (!pthread_getschedparam(pthread_self(), &pol, &sp) && sp.sched_priority > 9) { sp.sched_priority = 9; pthread_setschedparam(pthread_self(), pol, &sp); }
    snprintf(line, sizeof line, "%s/bt.conf", A.dir);
    if ((f = fopen(line, "r"))) {
        while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (!strncmp(line, "name=", 5) && line[5] && strlen(line + 5) <= BT_NAME_MAX) strcpy(A.name, line + 5); }
        fclose(f);
    }
    if (!(A.fw = file("rtl8821c_bt.bin", &A.fwlen)) || !(A.cfg = file("rtl8821c_bt.cfg", &A.cfglen))) return 1;
    if (slot && (unsigned)atoi(slot) < CICAPPS_MAX && (fd = shm_open(CICAPPS_SHM, O_RDWR, 0)) >= 0) {       /* the supervisor's sign of life */
        CicAppsShm *m = mmap(NULL, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (m != MAP_FAILED) { if (CICAPPS_VALID(m)) A.beat = &m->app[atoi(slot)].app_beat; else munmap(m, sizeof *m); }
    }
    bt_init(&B, &OPS, A.fw, A.fwlen, A.cfg, A.cfglen, A.name);
    if ((ch = ChannelCreate(0)) < 0 || (A.coid = ConnectAttach(0, 0, ch, _NTO_SIDE_CHANNEL, 0)) < 0) return 1;
    signal(SIGTERM, on_signal); signal(SIGINT, on_signal); signal(SIGUSR1, on_signal); signal(SIGHUP, SIG_IGN); signal(SIGPIPE, SIG_IGN);
    SIGEV_PULSE_INIT(&ev, A.coid, SIGEV_PULSE_PRIO_INHERIT, P_TICK, 0);
    if (timer_create(CLOCK_REALTIME, &ev, &tm)) return 1;
    memset(&it, 0, sizeof it); it.it_value.tv_nsec = it.it_interval.tv_nsec = 100000000; timer_settime(tm, 0, &it, NULL);
    connect_usb();
    while (!A.quit) {
        if (MsgReceivePulse(ch, &p, sizeof p, NULL) < 0) { if (errno == EINTR) continue; break; }
        if (p.code == P_USB) usb_pulse();
        else if (p.code == P_TICK) tick();
        else if (p.code == P_SIG) { if (p.value.sival_int == SIGUSR1) bt_make_visible(&B, BT_VISIBLE_S); else A.quit = 1; }
    }
    say("ending");
    detach();
    if (A.conn) usbd_disconnect(A.conn);
    return 0;
}
