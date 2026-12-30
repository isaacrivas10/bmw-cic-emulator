/* fake-mlb.c -- the Combox's MOST driver (dev-mlb): /dev/mlb/{common,mod0..mod7}, and the network chip (INIC) behind it, for its own
 * BMW_MAIN (EMULATOR ONLY).  Protocol and evidence: docs/research/COMBOX-EMULATION.md.
 *
 * BMW_MAIN writes to mod1 and reads from mod0, one port message each: length16, header length n, queue << 3 | type << 1, n - 1 more header
 * bytes, then the message.  Queues: 0 MOST messages, 2 chip functions, 3 all.  Types: 0 command, 1 status, 2 data.
 * The chip here: acknowledges every message; a function set is remembered and reported back, one asked for is answered with its value,
 * and all of them are reported when BMW_MAIN begins to attach to the chip (function 300 set to 1; 2 = attached): BMW_MAIN waits until it has seen each once.
 * The MOST standard's functions of every device, its NetBlock (group 01), go through queue 0; the chip has some of them itself.
 * The other devices, by the network master (in the car the CIC): 1 s after BMW_MAIN has attached it says that the network is complete, and it
 * answers who has a group (the MOST standard's registry).  A function of the CIC with a value (TELL) is reported to who subscribes to it or asks for it.
 * With an emulated CIC beside it (most-link.h) that one speaks for itself: what the Combox's own groups send to the CIC goes there, and its
 * messages come to BMW_MAIN.
 * Start values: the VALUES file, per line "FKT HEX", "01.FKT HEX" for the NetBlock, "HAS HEX" for a device's address, group and instance,
 * "TELL GROUP INSTANCE FKT HEX" for a value of the CIC's.  Everything that passes is printed on stdout.
 * To try a message: echo "HEX" > /dev/mlb/say gives BMW_MAIN these bytes.
 * usage: fake-mlb VALUES */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <devctl.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include "../most-link.h"
#define N 10
#define QN 64
#define MAX 2048
typedef struct { iofunc_attr_t at; iofunc_notify_t nt[3]; const char *name; unsigned qr, qw; struct { int n; unsigned char b[MAX]; } q[QN]; } dev;     /* at first: ocb->attr is the device */
static dev D[N];
static resmgr_connect_funcs_t cf; static resmgr_io_funcs_t io;

static unsigned ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static dev *of(RESMGR_OCB_T *o) { return (dev *)o->attr; }
static void show(const char *what, dev *d, const unsigned char *b, int n) { int i; printf("%u %s %s %d:", ms(), what, d->name, n); for (i = 0; i < n && i < 64; i++) printf(" %02x", b[i]); printf("\n"); fflush(stdout); }
static int unhex(const char *s, unsigned char *b) { int n = 0; unsigned v; while (*s == ' ') s++; while (n < 64 && isxdigit(s[0]) && isxdigit(s[1]) && sscanf(s, "%2x", &v) == 1) { b[n++] = v; s += 2; while (*s == ' ') s++; } return n; }
static void deliver(dev *d, const unsigned char *b, int n)
{
    if (d->qw - d->qr == QN) { printf("%u %s: queue full, message lost\n", ms(), d->name); return; }
    memcpy(d->q[d->qw % QN].b, b, n); d->q[d->qw++ % QN].n = n; show("ANSWER", d, b, n);
    if (IOFUNC_NOTIFY_INPUT_CHECK(d->nt, 1, 0)) iofunc_notify_trigger(d->nt, 1, IOFUNC_NOTIFY_INPUT);
}
/* ---------------- the chip ---------------- */
#define RX (&D[1])                              /* mod0 */
#define TX (&D[2])                              /* mod1 */
#define SAY (&D[9])                             /* say: hex text, given to BMW_MAIN as it is */
enum { CMD, STATUS, DATA };
static struct { int fkt, n; unsigned char v[64]; } F[128]; static int nf;
static void status(int queue, int code) { unsigned char b[5] = { 0, 3, 2, 0, 0 }; b[3] = queue << 3 | STATUS << 1; b[4] = code; deliver(RX, b, 5); }
#define NETBLOCK 0x10000                        /* added to a function's number: of the NetBlock */
static void chip(int fkt, int op, const unsigned char *v, int n)        /* a function's message to BMW_MAIN */
{
    static const unsigned char own[4] = { 0x01, 0x10, 0x01, 0x00 };     /* header flags; group and instance.  No address: from the chip itself */
    unsigned char b[80]; int h = fkt & NETBLOCK ? 5 : 1;
    b[0] = 0; b[1] = 1 + h + 4 + n; b[2] = h; b[3] = (h == 5 ? 0 : 2) << 3 | DATA << 1 | (h == 5); if (h == 5) memcpy(b + 4, own, 4);
    b[3 + h] = fkt >> 4; b[4 + h] = fkt << 4 | op; b[5 + h] = 0; b[6 + h] = n; memcpy(b + 7 + h, v, n); deliver(RX, b, n + 7 + h);
}
/* ---------------- the network master, in the car the CIC (address 0100, group 02) ---------------- */
static struct { unsigned char v[4]; } G[64]; static int ng;                      /* the devices' groups: address, group, instance */
static int coid, clockid;
static void most(int from, int group, int inst, int fkt, int op, const unsigned char *v, int n)        /* another device's message to BMW_MAIN */
{
    static unsigned char b[MAX] = { 0, 0, 7, 5, 2, 0x10 };
    if (n > MAX - 14) return;
    b[0] = (12 + n) >> 8; b[1] = 12 + n; b[6] = from >> 8; b[7] = from; b[8] = group; b[9] = inst; b[10] = fkt >> 4; b[11] = fkt << 4 | op; b[12] = n >> 8; b[13] = n;
    memcpy(b + 14, v, n); deliver(RX, b, 14 + n);
}
static void registry(int group, int inst)                                        /* which devices have this group; inst: only that one (-1: all) */
{
    unsigned char v[64]; int i, n = 0;
    for (i = 0; i < ng; i++) if (G[i].v[2] == group && (inst < 0 || G[i].v[3] == inst) && n < 60) { memcpy(v + n, G[i].v, 4); n += 4; }
    if (!n) { v[0] = 7; v[1] = group; most(0x100, 2, 1, 0xa01, 15, v, 2); return; }        /* not available */
    most(0x100, 2, 1, 0xa01, 12, v, n);
}
static struct { int group, inst, fkt, n; unsigned char v[64]; } T[32]; static int nt;                    /* what the CIC reports: TELL */
static void tell(int group, int inst, int fkt) { int i; for (i = 0; i < nt; i++) if (T[i].group == group && T[i].inst == inst && T[i].fkt == fkt) most(0x100, group, inst, fkt, 12, T[i].v, T[i].n); }
static int is_own(int group, int inst) { int i; for (i = 0; i < ng; i++) if (G[i].v[0] == 1 && G[i].v[1] == 1 && G[i].v[2] == group && G[i].v[3] == inst) return 1; return 0; }
static void groups(void)                                                         /* tell the CIC which groups the Combox has */
{
    char l[2 + 5 * 64 + 1]; int i, k = sprintf(l, "G");
    for (i = 0; i < ng; i++) if (G[i].v[0] == 1 && G[i].v[1] == 1) k += sprintf(l + k, " %02X%02X", G[i].v[2], G[i].v[3]);
    l[k++] = '\n'; link_send(l, k);
}
static void loud(unsigned out, unsigned volume)                  /* the amplifier's end of an output, QEMU's sound device */
{
    static volatile unsigned *amp;
    if (!amp) { void *m = mmap_device_memory(0, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, 0x06BFF000); if (m == MAP_FAILED) return; amp = m; }
    if (out < 8) amp[out] = volume;
}
static void from_cic(char *l)
{
    static unsigned char d[2048]; static char hex[4100]; unsigned fb, inst, fkt, op;
    if (*l == 'H') groups();
    else if (sscanf(l, "V %x %x", &fb, &op) == 2) loud(fb, op);
    else if (sscanf(l, "M %x %x %x %x %4099s", &fb, &inst, &fkt, &op, hex) == 5) {
        int n = link_hex(hex, d, sizeof d);
        /* Bluetooth music, 436 with 1: "send me titles over the packet channel" (MOST High).  That channel, /dev/io-net/mhp0, is not there: BMW_MAIN
         * takes the first title it cannot send for broken hardware and goes off the network.  So it does not get this; the titles come as messages */
        if (fb == 0x24 && inst == 0x0E && fkt == 0x436) { link_message(fb, inst, fkt, 12, d, n); return; }
        most(0x100, fb, inst, fkt, op, d, n);
    }
}
static int poll_link(message_context_t *c, int code, unsigned flags, void *h) { link_poll(from_cic, groups); return 0; }
static void own(const unsigned char *v, int n)                                   /* the groups the Combox says it has: group, instance; at address 0101 (inic.txt) */
{
    int i, j, old = ng;
    for (i = 0; i + 1 < n; i += 2) {
        for (j = 0; j < ng && !(G[j].v[0] == 1 && G[j].v[1] == 1 && G[j].v[2] == v[i] && G[j].v[3] == v[i + 1]); j++) ;
        if (j == ng && ng < 64) { G[ng].v[0] = G[ng].v[1] = 1; G[ng].v[2] = v[i]; G[ng++].v[3] = v[i + 1]; }
    }
    if (ng != old) groups();
}
static int ready(message_context_t *c, int code, unsigned flags, void *h) { static const unsigned char ok = 1; most(0x100, 2, 1, 0xa00, 12, &ok, 1); return 0; }   /* the network's configuration is complete */
static void ready_in(int msec) { struct itimerspec t; memset(&t, 0, sizeof t); t.it_value.tv_sec = msec / 1000; t.it_value.tv_nsec = msec % 1000 * 1000000; timer_settime(clockid, 0, &t, 0); }
static int function(int fkt, int make) { int i; for (i = 0; i < nf; i++) if (F[i].fkt == fkt) return i; if (!make || nf == 128) return -1; F[nf].fkt = fkt; return nf++; }
static void values(const char *file)
{
    char l[256], hex[200]; int k, nb; unsigned f; FILE *p = file ? fopen(file, "r") : 0;
    while (p && fgets(l, sizeof l, p)) {
        if (!strncmp(l, "HAS ", 4)) { if (ng < 64 && unhex(l + 4, G[ng].v) == 4) ng++; continue; }
        if (!strncmp(l, "TELL ", 5)) { if (nt < 32 && sscanf(l + 5, "%x %x %x %199s", &T[nt].group, &T[nt].inst, &T[nt].fkt, hex) == 4) { T[nt].n = unhex(hex, T[nt].v); nt++; } continue; }
        nb = strncmp(l, "01.", 3) ? 0 : 3;
        if (*l != '#' && sscanf(l + nb, "%x %199s", &f, hex) == 2 && (k = function(f + (nb ? NETBLOCK : 0), 1)) >= 0) F[k].n = unhex(hex, F[k].v);
    }
    if (p) fclose(p);
}
/* one message from the Combox to the CIC.  A long one comes in parts of 45 bytes, as on the wire (part: 0 the whole, 1 the first, 2 a middle one, 3 the last;
 * the first byte of each counts them), and the CIC's network driver hands it on in one piece */
static void to_cic(const unsigned char *m, int part, int n)      /* m: group, instance, function and operation, length, data */
{
    static struct { unsigned char id[4], v[MAX]; int n, next; } P[8]; static int last; int i;
    if (!part) { link_message(m[0], m[1], m[2] << 4 | m[3] >> 4, m[3] & 15, m + 6, n); return; }
    for (i = 0; i < 8 && !(P[i].next && !memcmp(P[i].id, m, 4)); i++) ;
    if (part == 1) { if (i == 8) i = last++ % 8; memcpy(P[i].id, m, 4); P[i].n = P[i].next = 0; }
    else if (i == 8) return;
    if (n < 1 || m[6] != (P[i].next & 255) || P[i].n + n - 1 > MAX) { P[i].next = 0; return; }       /* one is missing */
    memcpy(P[i].v + P[i].n, m + 7, n - 1); P[i].n += n - 1; P[i].next++;
    if (part == 3) { P[i].next = 0; link_message(m[0], m[1], m[2] << 4 | m[3] >> 4, m[3] & 15, P[i].v, P[i].n); }
}
static void inic(const unsigned char *b, int n)
{
    int queue, type, fkt, op, len, k; const unsigned char *m;
    if (n < 5 || b[2] + 3 > n) return;
    queue = b[3] >> 3 & 7; type = b[3] >> 1 & 3; m = b + 3 + b[2]; n -= 3 + b[2];
    if (type == CMD) { if (b[4] == 0x80) status(queue, 0x80); return; }          /* synchronise */
    if (type != DATA) return;
    status(queue, 4);                                                            /* transmitted */
    if (queue == 0 && b[2] >= 5 && n >= 4 && m[-4] == 1 && m[-3] == 0) {         /* to the network master: the header ends with address, group, instance */
        if (m[-2] == 2 && m[0] == 0xa0 && m[1] == 0x11 && n >= 5) registry(m[4], n >= 6 && (m[3] & 15) > 1 ? m[5] : -1);                        /* its registry, asked for one group */
        if (m[-2] == 1 && m[0] == 0 && m[1] == 0x0c) own(m + 4, n - 4);                                  /* the Combox's groups */
        if (n >= 4 && is_own(m[-2], m[-1])) {
            len = (m[2] & 15) << 8 | m[3]; to_cic(m - 2, m[2] >> 4, len > n - 4 ? n - 4 : len); return;
        }
        if (m[0] == 0 && m[1] == 0x10 && n >= 9 && m[4] == 1) for (k = 7; k + 1 < n; k += 2) tell(m[-2], m[-1], m[k] << 8 | m[k + 1]);          /* subscribes: 1, its address, functions */
        if (n >= 4 && (m[1] & 15) == 1) tell(m[-2], m[-1], m[0] << 4 | m[1] >> 4);                       /* asks */
        return;
    }
    if (n < 4 || (queue != 2 && !(queue == 0 && b[2] == 5 && b[4] == 1 && b[5] == 0x10 && b[6] == 1))) return;
    fkt = m[0] << 4 | m[1] >> 4 | (queue ? 0 : NETBLOCK); op = m[1] & 15; len = (m[2] & 15) << 8 | m[3]; if (len > n - 4) len = n - 4;
    if (fkt >= 0x400 && fkt <= 0x40d && op == 2) {               /* data channels: 400 and 403 make one and answer with its number, the others name one */
        static unsigned char last; unsigned char v = fkt == 0x400 || fkt == 0x403 ? ++last : len ? m[4] : 0;
        chip(fkt, 12, &v, 1); return;
    }
    k = function(fkt, op == 0 || op == 2);
    if (len && (op == 0 || op == 2) && k >= 0) { F[k].n = len > 64 ? 64 : len; memcpy(F[k].v, m + 4, F[k].n); }
    if (k < 0) { printf("%u INIC function %05x op %x: no value for it\n", ms(), fkt, op); fflush(stdout); return; }
    chip(fkt, 12, F[k].v, F[k].n);
    if (fkt == 0x300 && op == 0 && len && m[4] == 2) ready_in(1000);
    if (fkt == 0x300 && op == 0 && len && m[4] == 1) for (k = 0; k < nf; k++) if (F[k].fkt != fkt) chip(F[k].fkt, 12, F[k].v, F[k].n);      /* attaching: the chip reports itself */
}
static int io_open_(resmgr_context_t *c, io_open_t *m, RESMGR_HANDLE_T *h, void *x)
{ int r = iofunc_open_default(c, m, h, x); printf("%u OPEN %s pid %d mode %x -> %d\n", ms(), ((dev *)h)->name, (int)c->info.pid, m->connect.ioflag, r); fflush(stdout); return r; }
static int io_read_(resmgr_context_t *c, io_read_t *m, RESMGR_OCB_T *o)
{
    dev *d = of(o); int nb = 0, n, s = iofunc_read_verify(c, m, o, &nb);
    if (s) return s;
    if (d->qr == d->qw) return EAGAIN;                           /* the client asks with ionotify first */
    n = d->q[d->qr % QN].n; if (n > m->i.nbytes) n = m->i.nbytes;
    MsgReply(c->rcvid, n, d->q[d->qr++ % QN].b, n);
    return _RESMGR_NOREPLY;
}
static int io_write_(resmgr_context_t *c, io_write_t *m, RESMGR_OCB_T *o)
{
    unsigned char b[MAX]; int nb, n, s = iofunc_write_verify(c, m, o, &nb);
    if (s) { printf("%u %s: write of %d refused: %s\n", ms(), of(o)->name, m->i.nbytes, strerror(s)); fflush(stdout); return s; }
    n = m->i.nbytes > MAX ? MAX : m->i.nbytes; resmgr_msgread(c, b, n, sizeof m->i); show("WRITE", of(o), b, n);
    MsgReply(c->rcvid, m->i.nbytes, 0, 0);
    if (of(o) == TX) inic(b, n);
    if (of(o) == SAY) { unsigned char v[64]; b[n < MAX ? n : MAX - 1] = 0; n = unhex((char *)b, v); if (n) deliver(RX, v, n); }
    return _RESMGR_NOREPLY;
}
static int io_devctl_(resmgr_context_t *c, io_devctl_t *m, RESMGR_OCB_T *o)
{
    int s = iofunc_devctl_default(c, m, o), n = m->i.nbytes, code = m->i.dcmd; char what[24];
    if (s != _RESMGR_DEFAULT) return s;
    sprintf(what, "DEVCTL %08x", code); show(what, of(o), _DEVCTL_DATA(m->i), code & 0x80000000 ? n : 0);
    memset(&m->o, 0, sizeof m->o);
    if (code & 0x40000000) { memset(_DEVCTL_DATA(m->o), 0, n); m->o.nbytes = n; } else n = 0;
    MsgReply(c->rcvid, 0, &m->o, sizeof m->o + n);
    return _RESMGR_NOREPLY;
}
static int io_notify_(resmgr_context_t *c, io_notify_t *m, RESMGR_OCB_T *o)
{ dev *d = of(o); return iofunc_notify(c, m, d->nt, _NOTIFY_COND_OUTPUT | (d->qr != d->qw ? _NOTIFY_COND_INPUT : 0), 0, 0); }
static int io_close_(resmgr_context_t *c, void *r, RESMGR_OCB_T *o) { iofunc_notify_remove(c, of(o)->nt); return iofunc_close_ocb_default(c, r, o); }

int main(int argc, char **argv)
{
    static const char *name[N] = { "common", "mod0", "mod1", "mod2", "mod3", "mod4", "mod5", "mod6", "mod7", "say" };
    dispatch_t *dp = dispatch_create(); resmgr_attr_t ra; dispatch_context_t *x; int i; char p[32];
    values(argc > 1 ? argv[1] : 0);
    memset(&ra, 0, sizeof ra); ra.nparts_max = 2; ra.msg_max_size = 4096;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &io);
    cf.open = io_open_; io.read = io_read_; io.write = io_write_; io.devctl = io_devctl_; io.notify = io_notify_; io.close_ocb = io_close_;
    for (i = 0; i < N; i++) {
        D[i].name = name[i]; iofunc_attr_init(&D[i].at, S_IFCHR | 0666, 0, 0); IOFUNC_NOTIFY_INIT(D[i].nt); sprintf(p, "/dev/mlb/%s", name[i]);
        if (resmgr_attach(dp, &ra, p, _FTYPE_ANY, 0, &cf, &io, &D[i].at) < 0) { perror(p); return 1; }
    }
    { struct sigevent e; coid = message_connect(dp, MSG_FLAG_SIDE_CHANNEL); SIGEV_PULSE_INIT(&e, coid, 10, pulse_attach(dp, MSG_FLAG_ALLOC_PULSE, 0, ready, 0), 0); timer_create(CLOCK_MONOTONIC, &e, &clockid); }
    if (!link_open()) {                                          /* a CIC beside it: look every 5 ms */
        struct sigevent e; timer_t t; struct itimerspec every = { { 0, 5000000 }, { 0, 5000000 } };
        SIGEV_PULSE_INIT(&e, coid, 10, pulse_attach(dp, MSG_FLAG_ALLOC_PULSE, 0, poll_link, 0), 0); timer_create(CLOCK_MONOTONIC, &e, &t); timer_settime(t, 0, &every, 0);
    } else for (i = 0; i < 8; i++) loud(i, 0x10000);                 /* alone: everything is heard */
    printf("MLB up\n"); fflush(stdout);
    x = dispatch_context_alloc(dp);
    for (;;) if ((x = dispatch_block(x))) dispatch_handler(x);
}
