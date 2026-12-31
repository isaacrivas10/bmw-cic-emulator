/* fake-ch4.c -- QNX 6.3.2 resource manager that stands in for the CIC's
 * dev-ipc channel node /dev/ipc/ioc/ch4 (and /dev/ipc/onoff) under QEMU.
 *
 * It REPLAYS a recording made by `p_ch4 --hexall` ("PCH4 hexread n=N" headers
 * followed by "PCH4 hex aa bb .." lines).  One recorded read() == one delivery
 * group; a client read() returns exactly one group (the way the car's driver
 * hands out one message per read in every capture we have).
 *
 * usage: fake-ch4 [-f replay] [-i ms] [-L loops] [-a] [-v]
 *   -f file   replay file (default /etc/ch4.replay)
 *   -i ms     fixed interval between groups (default 50). If the file carries
 *             "t=<ms>" on its hexread lines and -i is not given, those
 *             timestamps are used instead (as-recorded mode).
 *   -L n      loop the recording n times (default 1; 0 = forever)
 *   -a        start the clock now instead of at the first read()/select()
 *   -v        verbose on stderr
 *
 * Inject mode (-I file, added for the Doom run, archive/notes/doom-notes/doom-emu.md): no replay; a
 * thread polls FILE for appended lines and turns each into CH4 messages in the wire format
 * of docs/research/CH4-WIRE-FORMAT.md (src E5:01, one message per read()).  Commands, one per line:
 *   rot N            knob rotation by N detents (+cw/-ccw), one 0xC10 message per detent
 *   press | release  knob push 0xC20 pay[5]=1E       click [ms]  press, wait ms (default 80), release
 *   pad up|right|down|left   pad press (0xC20 1D)    padr DIR   pad release   pad0  all released
 *   keydown NAME | keyup NAME   hard key 0xC20 pay[6] (MENU BACK OPTION RADIO CD NAV TEL, or 0xNN)
 *   key NAME [ms]    keydown, wait ms (default 80), keyup;  hold NAME ms = same with a long wait
 *   wait MS          sleep      # comment
 *   raw HEX          one ch4 read() delivered unchanged (mirror/shadow mode, car/tools/mirror/notes/mirror.md); rawstat: count on stderr
 * Serial key mode (-S DEV, archive/notes/doom-notes/doom-emu.md "Interactive play"): reads 2-byte frames from a raw serial
 * device (the guest's /dev/ser2 = SCIF0, wired to a host unix socket) and emits the same CH4 messages as the inject
 * commands.  Frame: b0 = 0x80 | down<<6 | ev (ev 0..0x3F), b1 = (~b0) & 0x7F.  ev: 1..4 pad up/right/down/left,
 * 5 knob push, 6 knob rotation (down=1: +1 detent, down=0: -1), 7..13 hard key MENU BACK OPTION RADIO CD NAV TEL,
 * 14 pad0 (all released), 15 volume knob (as 6), 16 volume knob pushed (mute), 0x3E print "CH4SER rx= bad=" on stderr, 0x3F ping (ignored).  Works together with -I.
 * -M FILE (with -S): every key event is ALSO appended as a fake-mtp inject command to FILE (rot +-1, press, release,
 * pad DIR, key N on the down edge), so one host key reaches both the raw IOC path (ch4) and HmiMain over MOST, as on the car.
 * Behaviour is documented, with evidence labels, in docs/research/emulator/m2-notes/ch4-fake.md.
 * This program never writes anything but its own stderr.
 */
struct ch4_attr;
struct ch4_ocb;
#define IOFUNC_ATTR_T struct ch4_attr
#define IOFUNC_OCB_T  struct ch4_ocb
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <devctl.h>
#include <pthread.h>
#include <stdarg.h>
#include <termios.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>

struct ch4_attr { iofunc_attr_t base; iofunc_notify_t notify[3]; };
struct ch4_ocb  { iofunc_ocb_t base; unsigned idx; unsigned off; int mode;
                  int pend; int rcvid; unsigned pnb; struct ch4_ocb *next; };

#define DCMD_SET_BLOCK 0x80010507u
#define DCMD_GET_PRIO  0x40010501u
#define DCMD_SET_PRIO  0x80010502u
#define DCMD_GET_CLI   0x40040505u
#define DCMD_GET_MAXP  0x40040506u
#define DCMD_ON        0x503u
#define DCMD_OFF       0x504u

typedef struct { unsigned char *d; unsigned n; unsigned delay_ms; } Grp;

static Grp *g_grp; static unsigned g_ng;
static unsigned g_loops = 1, g_interval = 50; static int g_asrec = 0, g_verbose = 0;
static int g_started = 0, g_done = 0, g_inject = 0;
static const char *g_injfile, *g_serdev, *g_mtpfile; static unsigned g_padheld = 0, g_serrx = 0, g_serbad = 0;
static unsigned g_seq = 0x40, g_kcnt = 0, g_kpos = 0x8000;
static unsigned long g_released = 0;       /* groups delivered to the stream so far */
static unsigned g_clients = 0;
static unsigned char g_prio = 100;
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static struct ch4_ocb *g_ocbs;
static struct ch4_attr g_attr, g_attr_onoff;
static iofunc_mount_t g_mount, g_mount_onoff;
static iofunc_funcs_t g_ocb_funcs;

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int load(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[512];
    unsigned cap = 0, recorded_n = 0, have_t = 0; long tprev = 0;
    if (!f) { fprintf(stderr, "fake-ch4: open %s: %s\n", path, strerror(errno)); return -1; }
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        if (!strncmp(p, "PCH4 hexread", 12)) {
            char *q;
            if (g_ng && recorded_n != g_grp[g_ng - 1].n)
                fprintf(stderr, "fake-ch4: warn group %u has %u bytes, header said %u\n",
                        g_ng - 1, g_grp[g_ng - 1].n, recorded_n);
            if (g_ng == cap) {
                cap = cap ? cap * 2 : 256;
                g_grp = (Grp *)realloc(g_grp, cap * sizeof(Grp));
                if (!g_grp) return -1;
            }
            g_grp[g_ng].d = NULL; g_grp[g_ng].n = 0; g_grp[g_ng].delay_ms = g_interval;
            recorded_n = 0;
            q = strstr(p, " n="); if (q) recorded_n = (unsigned)atoi(q + 3);
            q = strstr(p, " t=");
            if (q) {
                long t = atol(q + 3);
                g_grp[g_ng].delay_ms = (unsigned)(t > tprev ? t - tprev : 0); tprev = t; have_t = 1;
            }
            g_ng++;
            continue;
        }
        if (!strncmp(p, "PCH4 hex ", 9) && g_ng) {
            Grp *g = &g_grp[g_ng - 1];
            p += 9;
            for (;;) {
                int hi, lo;
                while (*p == ' ') p++;
                if (!*p || *p == '\n' || *p == '\r') break;
                hi = hexv(p[0]); lo = hexv(p[1]);
                if (hi < 0 || lo < 0) break;
                g->d = (unsigned char *)realloc(g->d, g->n + 1);
                g->d[g->n++] = (unsigned char)((hi << 4) | lo);
                p += 2;
            }
        }
    }
    fclose(f);
    g_asrec = have_t;
    return g_ng ? 0 : -1;
}

/* Deliver data to blocked readers; caller holds g_mx. */
static void wake_readers(void)
{
    struct ch4_ocb *o;
    for (o = g_ocbs; o; o = o->next) {
        if (o->pend && o->idx < g_released) {
            Grp *g = &g_grp[o->idx % g_ng];
            unsigned n = g->n - o->off;
            if (n > o->pnb) n = o->pnb;
            o->pend = 0;
            MsgReply(o->rcvid, (int)n, g->d + o->off, n);
            o->off += n;
            if (o->off >= g->n) { o->idx++; o->off = 0; }
        }
    }
    iofunc_notify_trigger(g_attr.notify, 1, IOFUNC_NOTIFY_INPUT);
}

static void *ticker(void *arg)
{
    unsigned long i, total = g_loops ? (unsigned long)g_loops * g_ng : 0xFFFFFFFFul;
    (void)arg;
    for (i = 0; i < total; i++) {
        unsigned d = g_asrec ? g_grp[i % g_ng].delay_ms : g_interval;
        if (i % g_ng == 0 && i) d = g_interval;      /* loop seam */
        usleep(d * 1000u);
        pthread_mutex_lock(&g_mx);
        g_released = i + 1;
        wake_readers();
        pthread_mutex_unlock(&g_mx);
    }
    pthread_mutex_lock(&g_mx); g_done = 1; pthread_mutex_unlock(&g_mx);
    if (g_verbose) fprintf(stderr, "fake-ch4: replay finished (%lu groups)\n", total);
    return NULL;
}

static void start_clock(void)             /* caller holds g_mx or is single-threaded */
{
    pthread_t t;
    if (g_started || g_inject) return;
    g_started = 1;
    pthread_create(&t, NULL, ticker, NULL);
    if (g_verbose) fprintf(stderr, "fake-ch4: replay clock started\n");
}


/* ---- inject mode ------------------------------------------------------- */

static void inj_from(unsigned src, unsigned fkt, unsigned fblk, const unsigned char *pay, unsigned plen)   /* src: FBlock and instance */
{
    unsigned char *m = (unsigned char *)malloc(16 + plen);
    unsigned i = 0;
    m[i++] = (unsigned char)g_seq++; m[i++] = 1; m[i++] = plen + 11;
    m[i++] = 0x01; m[i++] = 0x02; m[i++] = (unsigned char)(src >> 8); m[i++] = (unsigned char)src;
    m[i++] = (unsigned char)(fkt >> 8); m[i++] = (unsigned char)fkt; m[i++] = (unsigned char)fblk;
    m[i++] = 0x00; m[i++] = (unsigned char)plen; m[i++] = 0x06; m[i++] = 0x00;
    memcpy(m + i, pay, plen); i += plen; m[i++] = 0xFA; m[i++] = 0xDE;
    pthread_mutex_lock(&g_mx);
    g_grp = (Grp *)realloc(g_grp, (g_ng + 1) * sizeof(Grp));
    g_grp[g_ng].d = m; g_grp[g_ng].n = i; g_grp[g_ng].delay_ms = 0; g_ng++;
    g_released = g_ng;
    wake_readers();
    pthread_mutex_unlock(&g_mx);
    if (g_verbose) fprintf(stderr, "fake-ch4: inject fkt=0x%x pay=%02x %02x %02x %02x %02x %02x %02x\n", fkt,
                           pay[0], pay[1], pay[2], pay[3], pay[4], pay[5], pay[6]);
}

static unsigned char kcnt_next(void) { g_kcnt = g_kcnt >= 0xFE ? 1 : g_kcnt + 1; return (unsigned char)g_kcnt; }   /* the car's count: 01..FE, never 00 or FF */
static void inj_knob(int pos)
{
    unsigned char p[7] = { 0x01, 0x1D, 0, 0, 0, 0x1E, 0x00 };
    p[2] = kcnt_next(); p[3] = (unsigned char)(pos >> 8); p[4] = (unsigned char)pos;
    inj_msg(0xC10, 0x0C, p);
}
static void inj_push(int down)                     /* knob push */
{
    unsigned char p[7] = { 0x01, 0x1D, 0, 0, 0, 0x1E, 0x01 };
    p[2] = kcnt_next(); p[3] = (unsigned char)(down ? 1 : 0);
    inj_msg(0xC20, 0x0C, p);
}
static void inj_pad(int down, unsigned mask)
{
    unsigned char p[7] = { 0x01, 0x1D, 0, 0, 0, 0x1D, 0x01 };
    p[2] = kcnt_next(); p[3] = (unsigned char)(down ? 1 : 0); p[4] = (unsigned char)mask;
    inj_msg(0xC20, 0x0C, p);
}
static void inj_hard(int down, unsigned code)
{
    unsigned char p[7] = { 0x01, 0x1D, 0, 0, 0, 0, 0 };
    p[2] = kcnt_next(); p[3] = (unsigned char)(down ? 1 : 0); p[6] = (unsigned char)code;
    inj_msg(0xC20, 0x0C, p);
}
static int hk_code(const char *n)
{
    static const struct { const char *n; int c; } t[] = { {"MENU",1},{"BACK",2},{"OPTION",4},{"RADIO",8},{"CD",0x10},{"NAV",0x20},{"TEL",0x40},{0,0} };
    int i;
    for (i = 0; t[i].n; i++) if (!strcasecmp(n, t[i].n)) return t[i].c;
    return (int)strtol(n, NULL, 0);
}
static int pad_mask(const char *n)
{
    if (!strcasecmp(n, "up")) return 1; if (!strcasecmp(n, "right")) return 2;
    if (!strcasecmp(n, "down")) return 4; if (!strcasecmp(n, "left")) return 8;
    return 0;
}

/* raw HEX (mirror / shadow mode, car/tools/mirror/notes/mirror.md): one recorded or live read() of the car's ch4, delivered unchanged as one
 * group (one client read() returns it).  HEX without spaces (spaces are tolerated). */
static unsigned long g_raw_groups;
static void inj_raw(const char *t)
{
    unsigned char *m = NULL; unsigned n = 0;
    for (;;) {
        int hi, lo;
        while (*t == ' ') t++;
        hi = hexv(t[0]); if (hi < 0) break; lo = hexv(t[1]); if (lo < 0) break;
        if (!(n & 255)) m = (unsigned char *)realloc(m, n + 256);
        m[n++] = (unsigned char)((hi << 4) | lo); t += 2;
    }
    if (!n) { free(m); return; }
    pthread_mutex_lock(&g_mx);
    g_grp = (Grp *)realloc(g_grp, (g_ng + 1) * sizeof(Grp));
    g_grp[g_ng].d = m; g_grp[g_ng].n = n; g_grp[g_ng].delay_ms = 0; g_ng++;
    g_released = g_ng; g_raw_groups++;
    wake_readers();
    pthread_mutex_unlock(&g_mx);
    if (g_verbose) fprintf(stderr, "fake-ch4: raw group %lu (%u bytes)\n", g_raw_groups, n);
}

static void inj_line(char *l)
{
    char a[32] = "", b[32] = ""; long n = -1; int k;
    char *h = strchr(l, '#'); if (h) *h = 0;
    if (!strncmp(l, "raw ", 4)) { inj_raw(l + 4); return; }
    if (!strncmp(l, "rawstat", 7)) { fprintf(stderr, "CH4RAW groups=%lu\n", g_raw_groups); return; }
    k = sscanf(l, "%31s %31s %ld", a, b, &n);
    if (k < 1) return;
    if (!strcmp(a, "wait")) { if (k >= 2) usleep((unsigned)atol(b) * 1000u); return; }
    if (!strcmp(a, "rot")) {
        int v = k >= 2 ? atoi(b) : 1, d = v < 0 ? -1 : 1;
        for (; v; v -= d) { g_kpos += d; inj_knob((int)g_kpos); usleep(30000); }
    } else if (!strcmp(a, "press")) inj_push(1);
    else if (!strcmp(a, "release")) inj_push(0);
    else if (!strcmp(a, "click")) { inj_push(1); usleep((k >= 2 ? (unsigned)atol(b) : 80u) * 1000u); inj_push(0); }
    else if (!strcmp(a, "pad") && k >= 2) { int m = pad_mask(b); if (m) inj_pad(1, m); }
    else if (!strcmp(a, "padr") && k >= 2) { int m = pad_mask(b); if (m) inj_pad(0, m); }
    else if (!strcmp(a, "pad0")) inj_pad(0, 0x0F);
    else if (!strcmp(a, "keydown") && k >= 2) inj_hard(1, (unsigned)hk_code(b));
    else if (!strcmp(a, "keyup") && k >= 2) inj_hard(0, (unsigned)hk_code(b));
    else if ((!strcmp(a, "key") || !strcmp(a, "hold")) && k >= 2) {
        inj_hard(1, (unsigned)hk_code(b)); usleep((n >= 0 ? (unsigned)n : 80u) * 1000u); inj_hard(0, (unsigned)hk_code(b));
    } else fprintf(stderr, "fake-ch4: inject: unknown command '%s'\n", a);
}

static void *injector(void *arg)
{
    static char line[8192]; FILE *f = NULL; (void)arg;       /* 8192: 'raw' lines carry whole ch4 reads (up to ~1.3 KB) */
    for (;;) {
        if (!f) { f = fopen(g_injfile, "r"); if (!f) { usleep(100000); continue; } }
        if (fgets(line, sizeof line, f)) { if (strchr(line, '\n')) inj_line(line); else usleep(20000); }
        else { clearerr(f); usleep(20000); }
    }
    return NULL;
}

static void mtp_line(const char *fmt, ...)
{
    FILE *f; va_list ap;
    if (!g_mtpfile || !(f = fopen(g_mtpfile, "a"))) return;
    va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap); fclose(f);
}

static void inj_msg(unsigned fkt, unsigned fblk, const unsigned char *pay) { inj_from(0xE501, fkt, fblk, pay, 7); }
/* the volume knob of the centre panel, FBlock 15:0C, as recorded on the car (LEDGER.md 2026-12-22): 0xC01 direction (2 up, 1 down) and steps,
 * then three times 00 00; 0xC04 pressed / released */
static void inj_volume(int up)
{
    unsigned char p[2]; int i;
    p[0] = up ? 2 : 1; p[1] = 1; inj_from(0x150C, 0xC01, 0x0C, p, 2);
    p[0] = p[1] = 0; for (i = 0; i < 3; i++) inj_from(0x150C, 0xC01, 0x0C, p, 2);
}
static void inj_mute(int down) { unsigned char p = down ? 1 : 0; inj_from(0x150C, 0xC04, 0x0C, &p, 1); }

static void ser_event(unsigned ev, int down)
{
    static const char *pn[4] = { "up", "right", "down", "left" };
    static const unsigned hk[] = { 1, 2, 4, 8, 0x10, 0x20, 0x40 };
    if (ev >= 1 && ev <= 4 && down) mtp_line("pad %s\n", pn[ev - 1]);
    else if (ev == 5) mtp_line(down ? "press\n" : "release\n");
    else if (ev == 6) mtp_line(down ? "rot 1\n" : "rot -1\n");
    else if (ev >= 7 && ev <= 13 && down) mtp_line("key %u\n", 1u << (ev - 7));
    else if (ev == 15) { mtp_line(down ? "vol 1\n" : "vol -1\n"); inj_volume(down); }
    else if (ev == 16) { if (down) mtp_line("mute\n"); inj_mute(down); }
    if (ev >= 1 && ev <= 4) {              /* pad: the wire mask is the set of held directions (diagonals) */
        unsigned m = 1u << (ev - 1);
        if (down) g_padheld |= m; else g_padheld &= ~m;
        if (g_padheld) inj_pad(1, g_padheld); else inj_pad(0, 0x0F);
    }
    else if (ev == 5) inj_push(down);
    else if (ev == 6) { g_kpos += down ? 1 : -1; inj_knob((int)g_kpos); }
    else if (ev >= 7 && ev <= 13) inj_hard(down, hk[ev - 7]);
    else if (ev == 14) inj_pad(0, 0x0F);
    else if (ev == 0x3E) fprintf(stderr, "CH4SER rx=%u bad=%u\n", g_serrx, g_serbad);
}

static void *serial_reader(void *arg)
{
    int fd, have = 0; unsigned char b0 = 0, c; (void)arg;
    while ((fd = open(g_serdev, O_RDWR | O_NOCTTY | O_NONBLOCK)) < 0) usleep(200000);
    { struct termios t; if (tcgetattr(fd, &t) == 0) {
        t.c_iflag = 0; t.c_oflag = 0; t.c_lflag = 0; t.c_cflag |= CS8 | CREAD | CLOCAL;
        t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0; tcsetattr(fd, TCSANOW, &t); } }
    fprintf(stderr, "fake-ch4: key serial %s open\n", g_serdev);
    for (;;) {
        if (read(fd, &c, 1) != 1) { usleep(4000); continue; }
        if (c & 0x80) { if (have) g_serbad++; b0 = c; have = 1; continue; }
        if (!have) { g_serbad++; continue; }
        have = 0;
        if (c != (unsigned char)((~b0) & 0x7F)) { g_serbad++; continue; }
        g_serrx++;
        if (g_verbose) fprintf(stderr, "fake-ch4: ser frame %02x %02x\n", b0, c);
        ser_event(b0 & 0x3F, (b0 >> 6) & 1);
    }
    return NULL;
}

static struct ch4_ocb *ocb_calloc(resmgr_context_t *ctp, struct ch4_attr *attr)
{
    struct ch4_ocb *o = (struct ch4_ocb *)calloc(1, sizeof *o);
    (void)ctp;
    if (!o) return NULL;
    pthread_mutex_lock(&g_mx);
    if (attr == &g_attr) {
        o->idx = (unsigned)g_released;   /* a client sees traffic from its open() on */
        o->next = g_ocbs; g_ocbs = o;
        g_clients++;
    }
    pthread_mutex_unlock(&g_mx);
    return o;
}

static void ocb_free(struct ch4_ocb *o)
{
    struct ch4_ocb **pp;
    pthread_mutex_lock(&g_mx);
    for (pp = &g_ocbs; *pp; pp = &(*pp)->next)
        if (*pp == o) { *pp = o->next; if (g_clients) g_clients--; break; }
    pthread_mutex_unlock(&g_mx);
    free(o);
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, struct ch4_ocb *ocb)
{
    int sts = iofunc_read_verify(ctp, msg, &ocb->base, NULL);
    Grp *g; unsigned n;
    if (sts != EOK) return sts;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
    if ((void *)ocb->base.attr != (void *)&g_attr) return ENOSYS;
    pthread_mutex_lock(&g_mx);
    start_clock();                       /* first read()/select() starts the clock, not open(): waitfor only opens */
    if (ocb->idx >= g_released) {
        if (ocb->base.ioflag & O_NONBLOCK) { pthread_mutex_unlock(&g_mx); return EAGAIN; }
        ocb->pend = 1; ocb->rcvid = ctp->rcvid; ocb->pnb = msg->i.nbytes;
        pthread_mutex_unlock(&g_mx);
        return _RESMGR_NOREPLY;
    }
    g = &g_grp[ocb->idx % g_ng];
    n = g->n - ocb->off;
    if (n > msg->i.nbytes) n = msg->i.nbytes;
    _IO_SET_READ_NBYTES(ctp, n);
    SETIOV(ctp->iov, g->d + ocb->off, n);      /* recording is immutable after load */
    ocb->off += n;
    if (ocb->off >= g->n) { ocb->idx++; ocb->off = 0; }
    pthread_mutex_unlock(&g_mx);
    return _RESMGR_NPARTS(1);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, struct ch4_ocb *ocb)
{
    (void)ctp; (void)msg; (void)ocb;
    return EBADF;                          /* our open() path is O_RDONLY in every reader; TX is not modelled */
}

static int io_notify(resmgr_context_t *ctp, io_notify_t *msg, struct ch4_ocb *ocb)
{
    int trig = _NOTIFY_COND_OUTPUT, r;
    pthread_mutex_lock(&g_mx);
    start_clock();
    if (ocb->idx < g_released) trig |= _NOTIFY_COND_INPUT;
    r = iofunc_notify(ctp, msg, g_attr.notify, trig, NULL, NULL);
    pthread_mutex_unlock(&g_mx);
    return r;
}

static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, struct ch4_ocb *ocb)
{
    int was;
    pthread_mutex_lock(&g_mx);
    was = ocb->pend && ocb->rcvid == ctp->rcvid;
    if (was) ocb->pend = 0;
    pthread_mutex_unlock(&g_mx);
    if (was) { MsgError(ctp->rcvid, EINTR); return _RESMGR_NOREPLY; }
    return iofunc_unblock_default(ctp, msg, &ocb->base);
}

static int io_close(resmgr_context_t *ctp, void *reserved, struct ch4_ocb *ocb)
{
    iofunc_notify_remove(ctp, g_attr.notify);
    return iofunc_close_ocb_default(ctp, reserved, &ocb->base);
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, struct ch4_ocb *ocb)
{
    int sts = iofunc_devctl_default(ctp, msg, &ocb->base);
    unsigned dcmd = (unsigned)msg->i.dcmd;
    unsigned char *d = (unsigned char *)_DEVCTL_DATA(msg->i);
    int nb = 0, onoff = ((void *)ocb->base.attr == (void *)&g_attr_onoff);
    if (sts != _RESMGR_DEFAULT) return sts;
    if (g_verbose) fprintf(stderr, "fake-ch4: devctl 0x%08x\n", dcmd);
    if (onoff) {
        if (dcmd != DCMD_ON && dcmd != DCMD_OFF) return ENOSYS;   /* real driver: 89 */
    } else switch (dcmd) {
    case DCMD_SET_BLOCK:
        if (d[0] != 0 && d[0] != 2) return ENOSYS;                /* real: 0 or 2 only, else 89 */
        ocb->mode = d[0];                                         /* stored, not interpreted */
        break;
    case DCMD_GET_PRIO: d[0] = g_prio; nb = 1; break;
    case DCMD_SET_PRIO: g_prio = d[0]; break;
    case DCMD_GET_CLI:  *(unsigned *)d = 1; nb = 4; break;        /* real: measured constant 1 */
    case DCMD_GET_MAXP: *(unsigned *)d = 0xfe; nb = 4; break;     /* real: inferred 254 */
    default: return ENOSYS;                                       /* real driver returns 89 */
    }
    msg->o.ret_val = 0; msg->o.nbytes = nb;
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + nb);
}

int main(int argc, char **argv)
{
    const char *file = "/etc/ch4.replay"; int c, now = 0, i_set = 0;
    dispatch_t *dpp; dispatch_context_t *ctp;
    resmgr_attr_t ra; resmgr_connect_funcs_t cf; resmgr_io_funcs_t iof;
    { static char b[1024]; setvbuf(stderr, b, _IOLBF, sizeof b); }       /* whole lines: stderr is unbuffered otherwise */
    while ((c = getopt(argc, argv, "f:i:L:avI:S:M:")) != -1) switch (c) {
        case 'f': file = optarg; break;
        case 'i': g_interval = (unsigned)atoi(optarg); i_set = 1; break;
        case 'L': g_loops = (unsigned)atoi(optarg); break;
        case 'a': now = 1; break;
        case 'v': g_verbose = 1; break;
        case 'M': g_mtpfile = optarg; break;
        case 'S': g_serdev = optarg; g_inject = 1; break;
        case 'I': g_injfile = optarg; g_inject = 1; break;
        default: fprintf(stderr, "usage: fake-ch4 [-f replay] [-i ms] [-L loops] [-a] [-v]\n"); return 2;
    }
    if (!g_inject && load(file) != 0) { fprintf(stderr, "fake-ch4: no usable replay in %s\n", file); return 1; }
    if (i_set) g_asrec = 0;
    if (g_interval == 0) g_interval = 1;
    if (g_inject) fprintf(stderr, "fake-ch4: inject mode, polling %s, serial %s\n", g_injfile ? g_injfile : "(none)", g_serdev ? g_serdev : "(none)");
    else fprintf(stderr, "fake-ch4: %u groups from %s, %s, loops=%u\n", g_ng, file,
            g_asrec ? "as-recorded timing" : "fixed interval", g_loops);

    dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }
    memset(&ra, 0, sizeof ra); ra.nparts_max = 1; ra.msg_max_size = 4096;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.read = io_read; iof.write = io_write; iof.notify = io_notify;
    iof.unblock = io_unblock; iof.close_ocb = io_close; iof.devctl = io_devctl;

    g_ocb_funcs.nfuncs = _IOFUNC_NFUNCS;
    g_ocb_funcs.ocb_calloc = ocb_calloc; g_ocb_funcs.ocb_free = ocb_free;
    memset(&g_mount, 0, sizeof g_mount); g_mount.funcs = &g_ocb_funcs;
    memset(&g_mount_onoff, 0, sizeof g_mount_onoff); g_mount_onoff.funcs = &g_ocb_funcs;

    iofunc_attr_init(&g_attr.base, S_IFCHR | 0666, NULL, NULL);
    g_attr.base.mount = &g_mount;
    IOFUNC_NOTIFY_INIT(g_attr.notify);
    iofunc_attr_init(&g_attr_onoff.base, S_IFCHR | 0666, NULL, NULL);
    g_attr_onoff.base.mount = &g_mount_onoff;
    IOFUNC_NOTIFY_INIT(g_attr_onoff.notify);

    if (resmgr_attach(dpp, &ra, "/dev/ipc/ioc/ch4", _FTYPE_ANY, 0, &cf, &iof, &g_attr) == -1 ||
        resmgr_attach(dpp, &ra, "/dev/ipc/onoff", _FTYPE_ANY, 0, &cf, &iof, &g_attr_onoff) == -1) {
        perror("resmgr_attach"); return 1;
    }
    ctp = dispatch_context_alloc(dpp);
    if (g_injfile) { pthread_t it; pthread_create(&it, NULL, injector, NULL); }
    if (g_serdev) { pthread_t st; pthread_create(&st, NULL, serial_reader, NULL); }
    if (now) { pthread_mutex_lock(&g_mx); start_clock(); pthread_mutex_unlock(&g_mx); }
    fprintf(stderr, "fake-ch4: serving /dev/ipc/ioc/ch4 and /dev/ipc/onoff\n");
    for (;;) {
        ctp = dispatch_block(ctp);
        if (!ctp) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
