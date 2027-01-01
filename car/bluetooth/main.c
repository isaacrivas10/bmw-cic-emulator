/* main.c -- cicbt DIR: the CIC's Bluetooth on the stick (Realtek RTL8821CU, USB 0bda:c820, its interface 0).
 *
 *   DIR/bt.conf             name= (what phones show)
 *   DIR/phones              the remembered phones and their keys (mode 600); written here only
 *   DIR/last                which device used which service last
 *   /cicbt (RAM)            btshm.h: what the page shows and asks for
 *   DIR/rtl8821c_bt.bin, rtl8821c_bt.cfg   Realtek's firmware and settings file
 *   /dev/shmem/cicbt.status one line about the state
 *   /dev/shmem/bluetooth              the entrance for programs (clients.c, README.md "For apps"); /mnt/hbuser/cicapps/apps/NAME/bluetooth.conf: their services
 *   kill -USR1              visible for 3 minutes (for tests)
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
#include <sys/ioctl.h>
#include <sys/iomsg.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/usbdi.h>
#include "bt.h"
#include "btshm.h"
#include "appfiles.h"
#include "sound.h"

#define P_USB   (_PULSE_CODE_MINAVAIL + 1)
#define P_TICK  (_PULSE_CODE_MINAVAIL + 2)
#define P_SIG   (_PULSE_CODE_MINAVAIL + 3)
#define P_SOCK  (_PULSE_CODE_MINAVAIL + 4)
#define P_APPS  (_PULSE_CODE_MINAVAIL + 5)
#define P_SOUND (_PULSE_CODE_MINAVAIL + 6)
#define EVT_SIZE 64                     /* one event arrives in pieces of 16 bytes; a short one ends it */
#define ACL_SIZE 2048
#define ACL_N    4
#define OUT_N    16                     /* packets on their way to the stick; the controller never lets us have more than 12 */
#define APPS        "/mnt/hbuser/cicapps/apps"
#define HOLD_MS     90000                                  /* at boot: this long at most until the apps with services are there too */
#define DOOR        "/dev/shmem/bluetooth"
#define CTL_MS   1000

enum { EV_IN = 1, EV_OUT, EV_EVT, EV_ACL, EV_SENT };
struct ev { uint8_t what, n; uint16_t gen; uint32_t len; };

static struct bt B;
static struct {
    char dir[200], name[BT_NAME_MAX + 1];
    uint8_t *fw, *cfg; unsigned fwlen, cfglen;
    int coid, quit;
    struct timespec t0;
    BtShm *h; unsigned cmd_seq, page_beat, page_t; int page_seen;
    int door, door_armed;                                               /* the entrance */
    int apps_there;                                                     /* the apps' files were read */
    struct usbd_connection *conn; int no_usb; unsigned look;
    pthread_mutex_t mu;                 /* guards q, qn, inst_new only */
    struct ev q[48]; unsigned qn;
    usbd_device_instance_t inst_new;
    usbd_device_instance_t inst_sound; int sound_there;                 /* the stick's interface 1: the sound of calls */
    /* main thread only */
    usbd_device_instance_t inst;
    int present, attached; unsigned gen, retry_in, retry_wait, errors;
    struct usbd_device *dev;
    struct usbd_pipe *ctl, *evt, *in, *out;
    struct usbd_urb *u_ctl, *u_evt, *u_in[ACL_N], *u_out[OUT_N];
    uint8_t *b_ctl, *b_evt, *b_in[ACL_N], *b_out[OUT_N]; int busy[OUT_N];
    uint8_t event[2 + 255]; unsigned have;                              /* the event being put together */
    int flying;                                                         /* transfers that have not come back; guarded by mu */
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
    if (A.qn < 48) { A.q[A.qn].what = what; A.q[A.qn].n = n; A.q[A.qn].gen = gen; A.q[A.qn].len = len; A.qn++; }
    pthread_mutex_unlock(&A.mu);
    MsgSendPulse(A.coid, -1, P_USB, 0);
}
static int ours(usbd_device_instance_t *i) { return i->ident.vendor == 0x0bda && i->ident.device == 0xc820 && i->iface == 0; }
static void on_insert(struct usbd_connection *c, usbd_device_instance_t *i)
{
    if (i->ident.vendor == 0x0bda && i->ident.device == 0xc820 && i->iface == 1 && i->ident.dclass == 0xe0) {
        pthread_mutex_lock(&A.mu); A.inst_sound = *i; A.sound_there = 1; pthread_mutex_unlock(&A.mu);
    }
    if (!ours(i)) return;
    pthread_mutex_lock(&A.mu); A.inst_new = *i; pthread_mutex_unlock(&A.mu);
    post(EV_IN, 0, 0, 0);
}
static void on_remove(struct usbd_connection *c, usbd_device_instance_t *i) { if (i->ident.vendor == 0x0bda && i->ident.device == 0xc820) post(EV_OUT, i->devno, 0, 0); }
static void on_done(struct usbd_urb *u, struct usbd_pipe *p, void *h)      /* h: what | n << 4 | gen << 8 */
{
    uint32_t st = 0, len = 0; uintptr_t v = (uintptr_t)h;
    usbd_urb_status(u, &st, &len);
    pthread_mutex_lock(&A.mu); A.flying--; pthread_mutex_unlock(&A.mu);
    post(v & 15, v >> 4 & 15, v >> 8 & 0xffff, (st & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP ? len : 0xffffffffu);
}

/* ---- main thread ---- */
static int flying(int add) { int n; pthread_mutex_lock(&A.mu); n = A.flying += add; pthread_mutex_unlock(&A.mu); return n; }
static int fly(struct usbd_urb *u, struct usbd_pipe *p, unsigned h, uint32_t ms)
{
    int e;
    flying(1);
    if ((e = usbd_io(u, p, on_done, (void *)(uintptr_t)h, ms)) != EOK) flying(-1);
    return e;
}
static void no_sound(void) { if (sound_stop()) { say("stick: the sound of a call cannot be let go: this program starts again"); A.quit = 1; } }
static void detach(void)
{
    int i, e;
    if (!A.attached) return;
    A.attached = 0; A.gen++; A.have = 0;
    no_sound();
    bt_stop(&B);
    if (A.evt) usbd_abort_pipe(A.evt);
    if (A.in) usbd_abort_pipe(A.in);
    if (A.out) usbd_abort_pipe(A.out);
    for (i = 0; i < 60 && flying(0) > 0; i++) usleep(50000);            /* a pipe with a transfer on its way cannot be closed, and the stick then not be taken again */
    if (A.evt) usbd_close_pipe(A.evt);
    if (A.in) usbd_close_pipe(A.in);
    if (A.out) usbd_close_pipe(A.out);
    if (A.ctl) usbd_close_pipe(A.ctl);
    A.evt = A.in = A.out = A.ctl = NULL; memset(A.busy, 0, sizeof A.busy);
    if (A.dev && A.present && (e = usbd_detach(A.dev)) != EOK) { say("stick: cannot let go of it (%d): this program starts again", e); A.quit = 1; }
    else if (A.dev && !A.present) usbd_detach(A.dev);
    A.dev = NULL;
}
static void later(void) { detach(); A.retry_wait = A.retry_wait ? (A.retry_wait < 800 ? A.retry_wait * 2 : 800) : 50; A.retry_in = A.retry_wait; }

static int listen_evt(void)
{
    usbd_setup_interrupt(A.u_evt, URB_DIR_IN | URB_SHORT_XFER_OK, A.b_evt, EVT_SIZE);
    return fly(A.u_evt, A.evt, EV_EVT | (A.gen & 0xffff) << 8, USBD_TIME_INFINITY);
}
static int listen_acl(unsigned n)
{
    usbd_setup_bulk(A.u_in[n], URB_DIR_IN | URB_SHORT_XFER_OK, A.b_in[n], ACL_SIZE);
    return fly(A.u_in[n], A.in, EV_ACL | n << 4 | (A.gen & 0xffff) << 8, USBD_TIME_INFINITY);
}

static void op_cmd(struct bt *b, const uint8_t *p, unsigned len)
{
    if (!A.attached) return;
    memcpy(A.b_ctl, p, len);
    usbd_setup_vendor(A.u_ctl, URB_DIR_OUT, 0, 0x20, 0, 0, A.b_ctl, len);         /* a class request to the device: how HCI commands travel */
    if (usbd_io(A.u_ctl, A.ctl, NULL, NULL, CTL_MS) != EOK) say("stick: a command did not go out");      /* bt_tick() then finds it unanswered */
}
static void op_acl(struct bt *b, const uint8_t *p, unsigned len)
{
    unsigned n;
    for (n = 0; n < OUT_N && A.busy[n]; n++) ;
    if (!A.attached || n == OUT_N || len > ACL_SIZE) { say("stick: a packet did not go out"); return; }
    memcpy(A.b_out[n], p, len); A.busy[n] = 1;
    usbd_setup_bulk(A.u_out[n], URB_DIR_OUT, A.b_out[n], len);
    /* always with a function to call: without one it comes back before the stick has the data (car/wifi/net/cicwlan/README.md) */
    if (fly(A.u_out[n], A.out, EV_SENT | n << 4 | (A.gen & 0xffff) << 8, 5000) != EOK) { A.busy[n] = 0; say("stick: a packet did not go out"); }
}
static void op_log(struct bt *b, const char *t) { say("%s", t); }
static void op_state(struct bt *b)
{
    static const char *const W[] = { "off", "starting", "ready", "failed" };
    char t[200]; int fd, n;
    n = snprintf(t, sizeof t, "state=%s visible=%d name=%s\n", W[b->state], b->visible, b->name);
    if ((fd = open("/dev/shmem/cicbt.status", O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) { write(fd, t, n); close(fd); }
    if (A.h) {
        unsigned i, k;
        A.h->state = b->state; A.h->code = b->pair.code; A.h->ask = b->pair.ask;
        for (i = 0; i < BT_PHONES; i++) {
            for (k = 0; k < BT_LINKS && !(b->link[k].state == LK_UP && b->phone[i].used && !memcmp(b->link[k].addr, b->phone[i].addr, 6)); k++) ;
            memcpy(A.h->phone[i].name, b->phone[i].name, sizeof A.h->phone[i].name); A.h->phone[i].connected = k < BT_LINKS; A.h->phone[i].used = b->phone[i].used;
        }
        A.h->gen++;
    }
}

/* DIR/phones: one line per phone: address, key, kind of key, when seen, name.  A new file in place of the old one: a power cut leaves one of the two. */
static void op_save(struct bt *b)
{
    char p[260], t[270]; FILE *f; unsigned i, k; int fd, bad;
    snprintf(p, sizeof p, "%s/phones", A.dir); snprintf(t, sizeof t, "%s.new", p);
    if ((fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0 || !(f = fdopen(fd, "w"))) { say("cannot write %s", t); if (fd >= 0) close(fd); return; }
    for (i = 0; i < BT_PHONES; i++) if (b->phone[i].used) {
        for (k = 0; k < 6; k++) fprintf(f, "%02x", b->phone[i].addr[k]);
        fputc(' ', f);
        for (k = 0; k < 16; k++) fprintf(f, "%02x", b->phone[i].key[k]);
        fprintf(f, " %u %u %s\n", b->phone[i].keytype, (unsigned)b->phone[i].seen, b->phone[i].name);
    }
    bad = fflush(f) || ferror(f) || fsync(fd); if (fclose(f)) bad = 1;
    if (bad || rename(t, p)) { say("the phones were not saved (%s)", strerror(errno)); unlink(t); }
    snprintf(p, sizeof p, "%s/last", A.dir); snprintf(t, sizeof t, "%s.new", p);          /* one line per service: the device that used it last, its name */
    if ((fd = open(t, O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0 || !(f = fdopen(fd, "w"))) { if (fd >= 0) close(fd); return; }
    for (i = 0; i < BT_SERVICES; i++) if (b->last[i].dev) fprintf(f, "%u %s\n", b->last[i].dev, b->last[i].name);
    bad = fflush(f) || ferror(f) || fsync(fd); if (fclose(f)) bad = 1;
    if (bad || rename(t, p)) unlink(t);
}
static int hex(const char *s, uint8_t *o, unsigned n) { unsigned i, v; for (i = 0; i < n; i++) { if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1; o[i] = v; } return 0; }
static void load(struct bt *b)
{
    char p[260], l[160], a[24], k[40]; FILE *f; unsigned n = 0, type, seen; int at;
    snprintf(p, sizeof p, "%s/phones", A.dir);
    if (!(f = fopen(p, "r"))) return;
    while (n < BT_PHONES && fgets(l, sizeof l, f)) {
        struct bt_phone *ph = &b->phone[n];
        l[strcspn(l, "\r\n")] = 0;
        if (sscanf(l, "%12s %32s %u %u%n", a, k, &type, &seen, &at) != 4 || strlen(a) != 12 || strlen(k) != 32 || hex(a, ph->addr, 6) || hex(k, ph->key, 16)) { memset(ph, 0, sizeof *ph); continue; }
        ph->keytype = type; ph->seen = seen; ph->used = 1; if (l[at] == ' ') snprintf(ph->name, sizeof ph->name, "%s", l + at + 1);
        if (seen > b->seen) b->seen = seen;
        n++;
    }
    fclose(f);
    say("%u phones remembered", n);
    snprintf(p, sizeof p, "%s/last", A.dir);
    if (!(f = fopen(p, "r"))) return;
    while (fgets(l, sizeof l, f)) if (sscanf(l, "%u %23s", &n, a) == 2 && n >= 1 && n <= BT_PHONES && b->phone[n - 1].used) {
        for (type = 0; type < BT_SERVICES && b->last[type].dev; type++) ;
        if (type < BT_SERVICES) { b->last[type].dev = n; strcpy(b->last[type].name, a); }
    }
    fclose(f);
}

/* ---- the services of the installed apps: APPS/NAME/bluetooth.conf (car/platform/appfiles.h) ---- */
static void services_changed(void) { MsgSendPulse(A.coid, -1, P_APPS, 0); }              /* the reader's thread */
static void services(void)
{
    unsigned n, i, k; const struct appfile *f = appfiles_lock(&n);
    bt_services_begin(&B);
    for (i = 0; i < n; i++) bt_services_add(&B, f[i].app, f[i].text, f[i].boot && !f[i].off);
    for (i = 0; i < BT_CLIENTS; i++) for (k = 0; k < B.svc_n; k++) if (B.client[i].state && !strcmp(B.client[i].name, B.svc[k].name)) B.svc[k].served = 1;
    appfiles_unlock();
    A.apps_there = 1;
    say("%u services of the installed apps", B.svc_n);
}
/* At boot a device that is called asks at once for what it knows: called when the apps that start at boot are there, or after a while without them */
static void hold(void)
{
    unsigned i; int wait = !A.apps_there;
    for (i = 0; i < B.svc_n; i++) if (B.svc[i].boot && !B.svc[i].served) wait = 1;
    B.hold = wait && now_ms() < HOLD_MS;
}

/* ---- the entrance for programs: a socket each (clients.c) ---- */
static struct { int fd, input, output; } S[BT_CLIENTS + 1];                     /* by number; input, output: we are told when there is something to read, room to write */
static int notify(int fd, int out, int nr)      /* tells us once; 1: it is so already */
{
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, A.coid, SIGEV_PULSE_PRIO_INHERIT, P_SOCK, nr);
    return ionotify(fd, _NOTIFY_ACTION_POLLARM, out ? _NOTIFY_COND_OUTPUT : _NOTIFY_COND_INPUT, &ev) > 0;
}
static int op_app_send(struct bt *b, unsigned nr, const uint8_t *p, unsigned len) { int n = S[nr].fd >= 0 ? send(S[nr].fd, p, len, 0) : -1; return n < 0 ? 0 : n; }
static void op_app_end(struct bt *b, unsigned nr) { if (S[nr].fd >= 0) close(S[nr].fd); S[nr].fd = -1; S[nr].input = S[nr].output = 0; }
static void serve(unsigned nr)                  /* everything that can go now, both ways */
{
    static uint8_t buf[2048]; unsigned want, turns = 0; int n;
    if (S[nr].fd < 0) return;
    if (client_waiting(&B, nr)) { client_room(&B, nr); if (S[nr].fd >= 0 && client_waiting(&B, nr) && !S[nr].output) S[nr].output = !notify(S[nr].fd, 1, nr); }
    while (S[nr].fd >= 0 && (want = client_wants(&B, nr)) && turns++ < 8) {
        n = recv(S[nr].fd, buf, want < sizeof buf ? want : sizeof buf, 0);
        if (n > 0) { if (client_from(&B, nr, buf, n) < 0 && S[nr].fd >= 0) { client_left(&B, nr); op_app_end(&B, nr); } continue; }
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) { client_left(&B, nr); op_app_end(&B, nr); return; }
        if (!S[nr].input) { if (notify(S[nr].fd, 0, nr)) continue; S[nr].input = 1; }
        return;
    }
}
static void entrance(void)                      /* somebody new? */
{
    int fd, on = 1; unsigned nr;
    if (A.door < 0) return;
    while ((fd = accept(A.door, NULL, NULL)) >= 0) {
        if (!(nr = client_new(&B))) { static const char no[] = "failed too many programs\n"; send(fd, no, sizeof no - 1, 0); close(fd); continue; }
        ioctl(fd, FIONBIO, &on); fcntl(fd, F_SETFD, FD_CLOEXEC); S[nr].fd = fd; S[nr].input = S[nr].output = 0;
        serve(nr);
    }
    if (!A.door_armed) A.door_armed = !notify(A.door, 0, 0);
}
static void door(void)                          /* the network process may come after us at boot: tried until it works */
{
    struct sockaddr_un a; int on = 1;
    if (A.door >= 0) return;
    memset(&a, 0, sizeof a); a.sun_family = AF_LOCAL; strcpy(a.sun_path, DOOR); a.sun_len = SUN_LEN(&a);
    if ((A.door = socket(AF_LOCAL, SOCK_STREAM, 0)) < 0) return;
    unlink(DOOR);
    if (bind(A.door, (struct sockaddr *)&a, sizeof a) || listen(A.door, 8) || ioctl(A.door, FIONBIO, &on)) { close(A.door); A.door = -1; return; }
    chmod(DOOR, 0600); fcntl(A.door, F_SETFD, FD_CLOEXEC);
    say("programs can come in at " DOOR);
}
static void sock_pulse(int nr) { if (!nr) { A.door_armed = 0; entrance(); } else if (nr <= BT_CLIENTS) { S[nr].input = S[nr].output = 0; serve(nr); } }
static void clients_all(void) { unsigned nr; entrance(); for (nr = 1; nr <= BT_CLIENTS; nr++) serve(nr); }

/* the page: what it asks for, and whether it is still there */
static void page_tick(void)
{
    unsigned left = B.visible ? (B.visible_end - now_ms() + 999) / 1000 : 0;
    if (!A.h) return;
    A.h->beat++;
    if (A.h->visible_s != left) { A.h->visible_s = left; A.h->gen++; }
    if (A.h->cmd_seq != A.cmd_seq) {
        A.cmd_seq = A.h->cmd_seq;
        switch (A.h->cmd) {
        case BTC_VISIBLE: bt_make_visible(&B, BT_VISIBLE_S); break;
        case BTC_HIDE: bt_make_visible(&B, 0); break;
        case BTC_YES: case BTC_NO: if (B.pair.ask && B.pair.code == A.h->arg) bt_answer(&B, A.h->cmd == BTC_YES); break;     /* only for the code the user saw */
        case BTC_FORGET: bt_forget(&B, A.h->arg); break;
        }
        A.h->cmd_ack = A.cmd_seq;
    }
    if (A.h->page_beat != A.page_beat) { A.page_beat = A.h->page_beat; A.page_t = now_ms(); A.page_seen = 1; }
    else if (A.page_seen && now_ms() - A.page_t > 60000) { say("the page's program is gone: ending"); A.quit = 1; }
}
/* the sound of a call (sound.c) */
static void heard(void) { MsgSendPulse(A.coid, -1, P_SOUND, 0); }       /* the USB library's thread */
static int op_sound(struct bt *b, int handle)
{
    usbd_device_instance_t i; int there;
    if (handle < 0) { no_sound(); return 0; }
    pthread_mutex_lock(&A.mu); i = A.inst_sound; there = A.sound_there; pthread_mutex_unlock(&A.mu);
    if (!there) { say("call sound: the stick has no part for it"); return -1; }
    return sound_start(A.conn, &i, handle, heard, say);
}
static void op_sound_out(struct bt *b, const uint8_t *p, unsigned n) { sound_put(p, n); }
static void sound_pulse(void) { uint8_t p[640]; int n; while ((n = sound_take(p, sizeof p)) > 0) bt_sound_in(&B, p, n); if (n < 0) bt_sound_lost(&B); }
static const struct bt_ops OPS = { op_cmd, op_acl, op_log, op_state, op_save, op_app_send, op_app_end, op_sound, op_sound_out };

static void start(void)
{
    struct usbd_desc_node *inode, *enode;
    usbd_endpoint_descriptor_t *ed;
    unsigned i; int e;

    A.retry_in = 0;
    if (!A.present || A.attached) return;
    if ((e = usbd_attach(A.conn, &A.inst, 0, &A.dev)) != EOK) { say("stick: attach failed (%d)%s", e, e == EBUSY ? ": this program starts again" : ""); A.dev = NULL; if (e == EBUSY) A.quit = 1; else later(); return; }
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
    A.u_ctl = usbd_alloc_urb(NULL); A.u_evt = usbd_alloc_urb(NULL);
    A.b_ctl = usbd_alloc(512); A.b_evt = usbd_alloc(EVT_SIZE);
    e = !A.u_ctl || !A.u_evt || !A.b_ctl || !A.b_evt;
    for (i = 0; i < OUT_N; i++) { A.u_out[i] = usbd_alloc_urb(NULL); A.b_out[i] = usbd_alloc(ACL_SIZE); e |= !A.u_out[i] || !A.b_out[i]; }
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
        case EV_SENT:
            if (!A.attached || e.gen != (A.gen & 0xffff)) break;
            A.busy[e.n] = 0;
            if (e.len == 0xffffffffu && ++A.errors >= 8) { say("stick: its Bluetooth takes nothing"); later(); }
            break;
        case EV_EVT: case EV_ACL:
            if (!A.attached || e.gen != (A.gen & 0xffff)) break;
            if (e.len == 0xffffffffu) { if (++A.errors >= 8) { say("stick: its Bluetooth stopped answering"); later(); break; } }
            else { A.errors = 0; if (e.what == EV_EVT && e.len <= EVT_SIZE) got_event(A.b_evt, e.len); if (e.what == EV_ACL && e.len <= ACL_SIZE) bt_acl(&B, A.b_in[e.n], e.len, now_ms()); }
            if (A.attached && (e.what == EV_EVT ? listen_evt() : listen_acl(e.n)) != EOK) { say("stick: cannot listen"); later(); }
            break;
        }
    }
}

static void tick(void)
{
    static unsigned t;
    page_tick();
    if (t++ % 50 == 0) door();
    hold();
    clients_all();
    if (!A.conn) { if (!A.no_usb && ++A.look % 20 == 0) connect_usb(); return; }
    usb_pulse();                                /* what has arrived first: after a long wait for the processor an answer may lie here */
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
    char line[200]; FILE *f; int ch, pol, fd;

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
    if ((fd = shm_open(BTSHM, O_RDWR, 0)) >= 0) {       /* the page made it before it started us */
        A.h = mmap(NULL, sizeof *A.h, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
        if (A.h == MAP_FAILED || !BTSHM_VALID(A.h)) A.h = NULL; else { A.h->pid = getpid(); A.cmd_seq = A.h->cmd_seq; }
    }
    bt_init(&B, &OPS, A.fw, A.fwlen, A.cfg, A.cfglen, A.name);
    load(&B); op_state(&B);
    A.door = -1; for (ch = 0; ch <= BT_CLIENTS; ch++) S[ch].fd = -1;
    if ((ch = ChannelCreate(0)) < 0 || (A.coid = ConnectAttach(0, 0, ch, _NTO_SIDE_CHANNEL, 0)) < 0) return 1;
    signal(SIGTERM, on_signal); signal(SIGINT, on_signal); signal(SIGUSR1, on_signal); signal(SIGHUP, SIG_IGN); signal(SIGPIPE, SIG_IGN);
    SIGEV_PULSE_INIT(&ev, A.coid, SIGEV_PULSE_PRIO_INHERIT, P_TICK, 0);
    if (timer_create(CLOCK_REALTIME, &ev, &tm)) return 1;
    memset(&it, 0, sizeof it); it.it_value.tv_nsec = it.it_interval.tv_nsec = 100000000; timer_settime(tm, 0, &it, NULL);
    if (appfiles_start(APPS, "bluetooth.conf", services_changed)) say("the apps' files cannot be read");
    connect_usb();
    while (!A.quit) {
        if (MsgReceivePulse(ch, &p, sizeof p, NULL) < 0) { if (errno == EINTR) continue; break; }
        if (p.code == P_USB) { usb_pulse(); clients_all(); }
        else if (p.code == P_SOCK) sock_pulse(p.value.sival_int);
        else if (p.code == P_APPS) services();
        else if (p.code == P_SOUND) sound_pulse();
        else if (p.code == P_TICK) tick();
        else if (p.code == P_SIG) { if (p.value.sival_int == SIGUSR1) bt_make_visible(&B, BT_VISIBLE_S); else A.quit = 1; }
    }
    say("ending");
    unlink(DOOR);
    detach();
    if (A.conn) usbd_disconnect(A.conn);
    if (A.h) { A.h->pid = 0; A.h->state = 0; A.h->gen++; }
    return 0;
}
