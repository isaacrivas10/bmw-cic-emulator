/* fake-dspipc.c -- EMULATOR stand-in for the car's DM642 video DSP and its driver (/bin/dev-dspipc -d dm642 -> /dev/dspipc/dm642.0).
 *
 * Purpose: the program that feeds the DSP on the car runs UNCHANGED in the emulator, through the car's own /lib/libdspipc.so.
 *
 * Driver interface, proven from the car's libdspipc.so (2008/09/17 build; addresses = file offsets), names as opened there:
 *   ctrl                     0x40100501 get version, 16 B, word 0 must be 2 (0x21e8)
 *                            0xc0500503 alloc, 80 B: in {size, prot 0x300|0xb00}; out name at +8 (shm_open), id at +72 (0x2fa2)
 *                            0x80080504 free, 8 B {id} (0x3132)          0x8004050c reboot the DSP, 4 B (dspipc_reboot)
 *   command_%08Xo  host->DSP 0x81280505, 0x128 B {1, .., size at +16, .., block at +40} (0x248e)
 *   stream_%08Xo   host->DSP 0x82100507, 0x210 B {n, seq, flags, .., n x 32 B {id at +16, off at +32, size at +36}} (0x28e2)
 *   *_%08Xi        DSP->host 0xc2200506, 0x220 B: {count, .., type at +8, ..} then for type 1 a 0x118 B message (size at +16, block at
 *                  +40), for type 4 the returned buffer (the 0x210 B of its senddata at +16).  EAGAIN / EBUSY = ask again (0x330e)
 *                            0x8008050a drain, 8 B; the library also uses it to wake its reader before a close (0x3ab2)
 * What the DSP does with it (packet layout, commands, events): docs/research/DSP-WRITER-PLAN.md sections 3-4.
 *
 * Decoder: the H.264 elementary stream goes to the host (video cic-hostpipe, emulator/aahost/vidsink.py), whose pictures QEMU shows
 * as the SM501 host overlay; bit 0 of QO_CTRL = "the DSP drives its video port".
 * The picture size limit is the loaded DSP image's: the image file is read at start and at every reboot, through the path manager, so a
 * path link to a patched copy counts exactly as it does for the car's driver.  Stock image: 720 pixels wide.
 *
 * Test aid: creating TEST_ERROR makes the DSP report one decode error, as its patched image does (cicaalive must then ask for a new
 * key frame); the file is removed.
 *
 * An image that holds the c64avc decoder (cpldspload) decodes 1280x720 the car's way (host side: src/cicaalive/cpr.inc of the AA sources):
 * the stream names a mailbox page; every picture is written into one of the host's three buffers in graphics memory (QEMU 0038 does the
 * decoder's PCI writes) and announced there.  No video port, no overlay.
 *
 * NOT modelled: DSP load and timing, audio output (audio is accepted and dropped).  ASSUMED, no evidence: AUDIO_FULL, the amount of
 * audio that starts the clock; which command channel an event arrives on (0x15).
 * EMULATOR ONLY.  usage: dev-dspipc [-v | -p]   (installed under the car's name)   -p: only /dev/pci, for the Combox, which has no DSP */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <pthread.h>
#include <devctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/iomgr.h>
#include <hw/pci.h>
#include <sys/pci_serv.h>

#define IMAGE_FILE "/mnt/EFS_RO/DSP/DM642/dvd_dm642.bin"
#define TEST_ERROR "/dev/shmem/dsp-decode-error"
#define AUDIO_FULL 0x8000
#define MAX_MBS    1620
#define RX         0x220
#define ES_MAX     (1 << 20)

static int verbose;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static void say(const char *f, ...) { va_list a; printf("DSP "); va_start(a, f); vprintf(f, a); va_end(a); printf("\n"); fflush(stdout); }
static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000u; }

/* ---------------- endpoints ---------------- */
enum { K_DIR, K_CTRL, K_CMD, K_STREAM };
#define QN 64
typedef struct ep {
    iofunc_attr_t attr;                         /* first: ocb->attr is the endpoint */
    int kind, chan, in, opens;
    int wait_id;                                /* rcvid of a blocked 0xc2200506, 0 = none */
    unsigned qr, qw; unsigned char (*q)[RX];
    struct ep *next;
} ep;
static ep *eps;
static resmgr_connect_funcs_t cf; static resmgr_io_funcs_t iof;

static ep *ep_get(int kind, int chan, int in)
{
    ep *e;
    for (e = eps; e; e = e->next) if (e->kind == kind && e->chan == chan && e->in == in) return e;
    if (!(e = calloc(1, sizeof *e))) return 0;
    iofunc_attr_init(&e->attr, (kind == K_DIR ? S_IFDIR | 0755 : S_IFCHR | 0666), 0, 0);
    e->kind = kind; e->chan = chan; e->in = in;
    if (in && !(e->q = calloc(QN, RX))) { free(e); return 0; }
    e->next = eps; eps = e;
    return e;
}
static void rx_reply(int rcvid, const unsigned char *d)
{
    static struct { io_devctl_t h; unsigned char d[RX]; } r;
    memset(&r.h, 0, sizeof r.h);
    r.h.o.nbytes = RX; memcpy(_DEVCTL_DATA(r.h.o), d, RX);
    MsgReply(rcvid, EOK, &r, sizeof r.h.o + RX);
}
static void push(ep *e, const unsigned char *d)                 /* mu held */
{
    if (!e || !e->opens) return;
    if (e->wait_id) { int id = e->wait_id; e->wait_id = 0; rx_reply(id, d); return; }
    if (e->qw - e->qr >= QN) { say("message lost: nobody reads channel 0x%x", e->chan); return; }
    memcpy(e->q[e->qw++ % QN], d, RX);
}
static void message(unsigned id, uint32_t type, const void *body, unsigned n)   /* DSP -> host, mu held */
{
    unsigned char d[RX]; uint32_t v;
    if (n > 0xe0) n = 0xe0;
    memset(d, 0, sizeof d);
    v = 1; memcpy(d, &v, 4); memcpy(d + 8, &v, 4);
    v = (0x10 + n + 3) & ~3u; memcpy(d + 16, &v, 4);
    d[42] = d[43] = 0xff; d[44] = 0xad; d[46] = (unsigned char)id; d[48] = 2; d[50] = (unsigned char)(n + 4);
    memcpy(d + 40 + 0x0c, &type, 4); memcpy(d + 40 + 0x10, body, n);
    push(ep_get(K_CMD, 0x15, 1), d);
}
static void event(uint32_t type, uint32_t code) { message(0xe7, type, &code, 4); }
static void text(const char *s) { message(0x81, 0, s, strlen(s) + 1); }

/* ---------------- shared memory ---------------- */
#define NMEM 16
static struct { int used; unsigned size; unsigned char *p; char name[32]; } mem[NMEM];
static int mem_new(unsigned size, char *name)
{
    int i, fd;
    for (i = 0; i < NMEM && mem[i].used; i++) ;
    if (i == NMEM || !size || size > (4u << 20)) return 0;
    snprintf(mem[i].name, sizeof mem[i].name, "/dspipc_dm642_%d", i + 1);
    shm_unlink(mem[i].name);
    if ((fd = shm_open(mem[i].name, O_RDWR | O_CREAT, 0666)) < 0) return 0;
    if (ftruncate(fd, size) || (mem[i].p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) { close(fd); shm_unlink(mem[i].name); return 0; }
    close(fd); mem[i].used = 1; mem[i].size = size; strcpy(name, mem[i].name);
    return i + 1;
}
static void mem_del(int id)
{
    if (id < 1 || id > NMEM || !mem[id - 1].used) return;
    munmap(mem[id - 1].p, mem[id - 1].size); shm_unlink(mem[id - 1].name); mem[id - 1].used = 0;
}

/* ---------------- picture output ---------------- */
#define HP_PHYS 0x04B00000ul
#define HP_SIZE 0x30000
#define HP_WIN  0x10000
#define HR(o)   (*(volatile uint32_t *)(hp + (o)))
enum { HP_MAGIC = 0x00, HP_STATUS = 0x08, HP_TX_LEN = 0x10, HP_GEN = 0x20, HP_TX_TOTAL = 0x24 };
#define QL_PHYS 0x13ef0000ul
#define QO(o)   (*(volatile uint32_t *)(ql + (o)))
enum { QO_CTRL = 0x40, QO_SEQ = 0x5c, QO_KICK = 0x60, QO_COPY = 0x64 };
static volatile unsigned char *hp, *ql;
static void output(int on) { if (ql) { QO(QO_CTRL) = on ? QO(QO_CTRL) | 1 : QO(QO_CTRL) & ~1u; if (on) QO(QO_KICK) = 1; } }
static int host_send(const unsigned char *b, unsigned n)
{
    while (n) {
        uint32_t k = n > HP_WIN ? HP_WIN : n, before;
        if (!hp || !(HR(HP_STATUS) & 1)) return -1;
        before = HR(HP_TX_TOTAL); memcpy((void *)(hp + HP_WIN), b, k); HR(HP_TX_LEN) = k;
        if (HR(HP_TX_TOTAL) - before != k) return -1;
        b += k; n -= k;
    }
    return 0;
}

/* ---------------- the DSP ---------------- */
static struct {
    int max_w, started, sel, vhdr, refused, showing, clock;
    unsigned w, h, afull; uint32_t vpts, gen;
    uint64_t clk_us; unsigned long packets, frames, abytes;
    unsigned es; uint32_t ring;                 /* ES bytes waiting for a complete NAL; position in the 1 MiB video ring */
    struct { uint32_t pts; } show[256]; unsigned sr, sw; uint32_t shown;
    int hd; volatile uint32_t *mbx; uint32_t mbus, seen, done, skip; int buf, pic;     /* hd: the image decodes with c64avc */
} D;
static unsigned char es[ES_MAX];

static void image_load(void)
{
    static const struct { long at; unsigned char stock[4], wide[4]; } P[2] = {
        { 0x094518, { 0x02, 0x01, 0x68, 0x29 }, { 0x02, 0x01, 0x90, 0x29 } },      /* decoder width check 720 -> 800 */
        { 0x1ddcfc, { 0x02, 0x80, 0x17, 0x28 }, { 0x02, 0x80, 0x19, 0xa8 } } };    /* SPS width in macroblocks 46 -> 51 */
    int i, wide = 0, stock = 0; unsigned char b[4]; FILE *f = fopen(IMAGE_FILE, "rb");
    D.max_w = 0;
    if (!f) { say("no DSP image %s: nothing will decode", IMAGE_FILE); return; }
    for (i = 0; i < 2; i++)
        if (!fseek(f, P[i].at, SEEK_SET) && fread(b, 1, 4, f) == 4) { wide += !memcmp(b, P[i].wide, 4); stock += !memcmp(b, P[i].stock, 4); }
    fseek(f, 0, SEEK_END); D.hd = ftell(f) == 2363004 + 1085736;                     /* the stock image + h264blob.bin's decoder */
    fclose(f);
    if (D.hd) { D.max_w = 1280; say("image loaded: c64avc, pictures up to 1280x720"); return; }
    D.max_w = wide == 2 ? 800 : stock ? 720 : 0;
    if (D.max_w) say("image loaded: %s, pictures up to %d wide", wide == 2 ? "patched" : "stock", D.max_w);
    else say("unknown DSP image: nothing will decode");
}
static void dsp_stop(void)
{
    int w = D.max_w, hd = D.hd;
    if (D.packets) say("stopped: %lu packets, %lu pictures, %lu audio bytes", D.packets, D.frames, D.abytes);
    output(0);
    if (D.mbx) munmap((void *)D.mbx, 4096);
    memset(&D, 0, sizeof D); D.max_w = w; D.hd = hd;
}
static void fail(const char *why) { say("error: %s", why); text(why); event(3, 1); D.refused = 1; output(0); }
/* the SEI before every key frame: "bmw-cic-rgb-mbx1" "CPRB:01:<session>:<mailbox>" */
static void mailbox(const unsigned char *n, unsigned l)
{
    char t[26]; unsigned se, bus; void *m;
    if (l < 44 || (n[0] & 31) != 6 || memcmp(n + 3, "bmw-cic-rgb-mbx1", 16)) return;
    memcpy(t, n + 19, 25); t[25] = 0;
    if (sscanf(t, "CPRB:01:%8X:%8X", &se, &bus) != 2 || bus == D.mbus) return;
    if (D.mbx) munmap((void *)D.mbx, 4096);
    D.mbx = 0; D.mbus = bus; D.done = 0; D.buf = 0;
    m = mmap_device_memory(0, 4096, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, bus);
    if (m != MAP_FAILED) D.mbx = m;
    say("mailbox %08x%s", bus, D.mbx ? "" : " cannot be mapped");
}
/* a new decoded picture: into the next buffer, then announced; not while the host has two it did not take yet.  mu held */
static void picture(void)
{
    volatile uint32_t *h = D.mbx, *d = h + 16; uint32_t q; static uint32_t session;
    if (!h || !ql || h[0] != 0x48525043u || !h[3] || (q = QO(QO_SEQ)) == D.seen) return;
    D.seen = q;
    if (d[0] != 0x44525043u || h[11] != session) { session = h[11]; D.done = 0; D.buf = 0; }
    if (D.done - h[10] >= 2) { D.skip++; h[0x74 / 4] = D.skip; return; }
    QO(QO_COPY) = h[D.buf < 2 ? 8 + D.buf : 14];
    h[0x70 / 4] = D.frames; d[2] = D.buf; d[10] = h[11]; d[11] = h[2]; d[14] = 0x80000000u; d[15] = 2; d[0] = 0x44525043u;
    d[1] = ++D.done;
    if (D.done == 1) say("first picture in buffer %d", D.buf);
    D.buf = (D.buf + 1) % 3;
}
static uint32_t shown(uint32_t el)               /* time stamp (45 kHz) of the picture on the screen el us after the clock started */
{
    while (D.sr != D.sw && D.show[D.sr % 256].pts <= el) D.shown = D.show[D.sr++ % 256].pts;
    return (uint32_t)((uint64_t)D.shown * 45u / 1000u);
}
/* c64avc's clock block, mailbox +0xa0, every 20 ms: the host limits its time stamps to this clock and counts the pictures shown */
static void clock_block(void)
{
    volatile uint32_t *k; uint64_t now = now_us(); static uint64_t last; uint32_t el, s;
    if (!D.mbx || D.mbx[0x80 / 4] != 0x48435043u || !D.mbx[0x80 / 4 + 3] || now - last < 20000u) return;
    last = now; k = D.mbx + 0xa0 / 4; el = (uint32_t)(now - D.clk_us); s = k[1] | 1u;
    k[1] = s;                                   /* odd while it is written */
    k[2] = (uint32_t)now; k[5] = D.clock ? (uint32_t)((uint64_t)el * 45u / 1000u) : 0xffffffffu; k[6] = 0; k[13] = 0;
    k[11] = D.clock ? shown(el) : 0xffffffffu; k[14] = D.mbx[11]; k[0] = 0x44435043u;
    k[1] = s + 1;
}
static int params(const unsigned char *c, unsigned n)           /* avcC -> SPS/PPS as Annex-B */
{
    static const unsigned char SC[4] = { 0, 0, 0, 1 }; unsigned p = 6, k, i, l;
    if (n < 7 || c[0] != 1) return -1;
    for (k = 0, i = c[5] & 31; k < 2; k++) {
        for (; i; i--) {
            if (p + 2 > n) return -1;
            l = c[p] << 8 | c[p + 1]; p += 2;
            if (p + l > n || host_send(SC, 4) || host_send(c + p, l)) return -1;
            p += l;
        }
        if (!k) { if (p >= n) return -1; i = c[p++]; }
    }
    return 0;
}
static void nals(void)                          /* send the complete NAL units waiting in es[] */
{
    static const unsigned char AUD[6] = { 0, 0, 0, 1, 9, 0xf0 }, SC[4] = { 0, 0, 0, 1 }; unsigned o = 0;
    while (o + 4 <= D.es) {
        uint32_t l = (uint32_t)es[o] << 24 | es[o + 1] << 16 | es[o + 2] << 8 | es[o + 3];
        if (!l || l > ES_MAX - 4) { fail("bad NAL length in the video stream"); D.es = 0; return; }
        if (o + 4 + l > D.es) break;
        if ((es[o + 4] & 31) != 12) {           /* 12 = filler, ignored by decoders */
            if ((D.ring & 0xfffff) + 4 + l > 0x100000) say("note: a NAL unit crosses the 1 MiB video ring (decoded wrongly on the car)");
            if (D.hd) mailbox(es + o + 4, l);
            if (host_send(SC, 4) || host_send(es + o + 4, l)) { fail("picture output lost"); D.es = 0; return; }
            D.pic = 1;
        }
        D.ring += 4 + l; o += 4 + l;
    }
    memmove(es, es + o, D.es -= o);
    if (D.pic && (!D.es || (D.es > 4 && (es[4] & 31) == 12))) {     /* a whole picture (the filler after it may come in more packets):
                                                   the decoder shows it at its time stamp */
        D.pic = 0;
        host_send(AUD, 6);
        D.show[D.sw++ % 256].pts = D.vpts;
        if (!D.frames++) say("first picture %ux%u", D.w, D.h);
        if (D.hd && !D.clock) { text("StartRefClk: avSync:Clk Start Video only"); D.clock = 1; D.clk_us = now_us(); }
        if (!D.showing && !D.hd) { D.showing = 1; output(1); }
        if (D.hd && D.mbx) D.mbx[0x70 / 4] = D.frames;
    }
}
static void video(const unsigned char *b, unsigned n)
{
    if (D.refused) return;
    if (D.vhdr == 1) {                          /* 92-byte format block: width and height at +0x1c */
        char s[80];
        if (n < 92) { fail("short video format block"); return; }
        D.w = b[0x1c] | b[0x1d] << 8; D.h = b[0x1e] | b[0x1f] << 8; D.vhdr = 2;
        if (!D.w || !D.h || (int)D.w > D.max_w || (!D.hd && ((D.w + 15) / 16) * ((D.h + 15) / 16) > MAX_MBS)) {
            snprintf(s, sizeof s, "Unsupported picture size %ux%u (image allows %d wide)", D.w, D.h, D.max_w); fail(s);
        }
        return;
    }
    if (D.vhdr == 2) { D.vhdr = 3; D.es = 0; D.ring += n; if (params(b, n)) fail("bad avcC or no decoder"); return; }
    if (D.vhdr != 3) return;                    /* pictures before a stream header */
    if (D.es + n > ES_MAX) { fail("picture too large"); D.es = 0; return; }
    memcpy(es + D.es, b, n); D.es += n;
}
static void audio(unsigned n)
{
    D.abytes += n;
    if (D.clock) return;
    D.afull += n;
    if (D.afull < AUDIO_FULL) return;
    text("Audio Pipe ES buffer is Full"); text("AVPipeReady"); text("StartRefClk Audio");
    D.clock = 1; D.clk_us = now_us(); say("clock started");
}
static int packet(const unsigned char *p, unsigned psize, const unsigned char *x, unsigned xsize)   /* data region, entry region */
{
    uint32_t dlen, cap, n, i, v, t;
    if (psize < 8 || xsize < 0x24 || memcmp(p, "MPEG", 4)) return -1;
    memcpy(&dlen, p + 4, 4); memcpy(&cap, x + 0x0c, 4); memcpy(&n, x + 0x10, 4);
    if (dlen > psize - 8 || n > cap || 0x24 + 8 * cap > xsize) return -1;
    for (i = 0; i < n; i++) {
        memcpy(&v, x + 0x24 + 8 * i, 4); memcpy(&t, x + 0x28 + 8 * i, 4);
        if (t & 0x80000000u) {
            unsigned type = t >> 24 & 0x7f, sub = t & 0xffffff;
            if (type == 121 && (sub == 3 || sub == 4)) D.sel = sub;
            else if (type == 121 && sub == 0x20 && D.sel == 3) { D.vhdr = 1; D.refused = 0; }
            else if (type == 121 && sub == 0x21 && D.sel == 3 && v != 0x41564331u) fail("video format is not AVC1");
            else if (type == 14) D.vpts = v;
        } else {
            if (v > dlen || t > dlen - v) return -1;
            if (D.sel == 3) video(p + 8 + v, t); else if (D.sel == 4) audio(t);
        }
    }
    D.packets++;
    if (D.vhdr == 3 && !D.refused && D.es) nals();
    return 0;
}
static void command(const unsigned char *c, unsigned size)
{
    unsigned id, len, i, al; uint32_t sum = 0, w;
    if (size < 0x10 || c[4] != 0xad) { say("command without its marker (%u bytes) ignored", size); return; }
    id = c[6] | c[7] << 8; len = c[10] | c[11] << 8; al = (len + 3) & ~3u;
    if (al + 0x10 > size) { say("command 0x%x: length %u does not fit", id, len); return; }
    for (i = 0; i < al + 12; i += 4) { memcpy(&w, c + i, 4); sum += w; }
    memcpy(&w, c + 12 + al, 4);
    if (w != sum) { say("command 0x%x: bad checksum, ignored", id); return; }
    if (verbose) say("command 0x%x len %u", id, len);
    switch (id) {
    case 0x80: text(D.max_w == 800 ? "emulated DM642, patched image" : "emulated DM642, stock image"); break;       /* GetBinInfo */
    case 0xe1: D.started = 1; D.gen = hp ? HR(HP_GEN) : 0; say("start"); event(4, 0); break;
    case 0xe2: dsp_stop(); event(5, 0); break;
    case 0x82: case 0xa2: case 0xa3: case 0xa4: case 0xe8: case 0xed: break;     /* debug level, mute x3, resume, play speed */
    default: say("command 0x%x is not one we know: ignored", id);
    }
}
static void *ticker(void *u)                    /* the DSP's time reports: time stamp of the picture on screen, 45 kHz (~20/s) */
{
    (void)u;
    for (;;) {
        struct timespec t = { 0, 50000000 }; nanosleep(&t, 0);
        pthread_mutex_lock(&mu);
        if (D.started && hp && HR(HP_GEN) != D.gen) { D.gen = HR(HP_GEN); if (D.frames && !D.refused) fail("host decoder restarted"); }
        if (D.clock) {
            uint32_t el = (uint32_t)(now_us() - D.clk_us), b[2] = { 0, 0 };
            b[1] = shown(el);
            if (b[1]) message(0xe7, 1, b, 8);
        }
        if (D.showing && ql) QO(QO_KICK) = 1;
        if (D.clock && !unlink(TEST_ERROR)) { say("test: decode error reported"); text("Video Decode Error=0x1: emulator test"); }
        pthread_mutex_unlock(&mu);
    }
    return 0;
}

static void *painter(void *u) { (void)u; for (;;) { struct timespec t = { 0, 10000000 }; nanosleep(&t, 0); pthread_mutex_lock(&mu); if (D.hd && D.started) { picture(); clock_block(); } pthread_mutex_unlock(&mu); } return 0; }

/* ---------------- /dev/pci ----------------
 * The car's players ask the PCI server where the graphics memory is, and nothing else: the Carmine (10cf:202b), base address 2.  Answered
 * with the emulated chip's memory, 1:1 on CPU and bus.  Message layout: sys/pci_serv.h; the reply is the whole message. */
#define GFX_MEM 0xd0000000u          /* as on the car (pci -v): BAR 2, 256 MiB, 128 of them memory */
#define SND_FPGA 0x06800000u         /* QEMU 0043: only the FPGA's sound channels are there, for the car's io-audio */
static int pci_msg(resmgr_context_t *ctp, io_msg_t *msg, RESMGR_OCB_T *ocb)
{
    struct _pci_message m; struct pci_dev_info *c = &m.msg.lock.configbuffer;
    (void)ocb;
    if (msg->i.mgrid != _IOMGR_PCI) return ENOSYS;
    memset(&m, 0, sizeof m);
    if (MsgRead(ctp->rcvid, &m, sizeof m, 0) < 16) return EBADMSG;
    if (msg->i.subtype == IOM_PCI_ATTACH_DEVICE) {
        m.msg.lock.handle = (void *)1;
        if (c->VendorId == 0x10ee && (c->DeviceId == 0x7534 || c->DeviceId == 0xb019)) {
            c->PciBaseAddress[0] = c->CpuBaseAddress[0] = SND_FPGA; c->BaseAddressSize[0] = 0x400000;
            say("pci: Harman FPGA asked for: registers at %08x", SND_FPGA);
        } else if (c->VendorId == 0x10cf && c->DeviceId == 0x202b) {
            c->PciBaseAddress[2] = c->CpuBaseAddress[2] = GFX_MEM; c->BaseAddressSize[2] = 0x10000000;
            say("pci: graphics chip asked for: memory at %08x", GFX_MEM);
        } else return ENODEV;
    } else if (msg->i.subtype != IOM_PCI_DETACH_DEVICE) return ENOSYS;
    m.rep_hdr.reply_status = 0;
    return MsgReply(ctp->rcvid, 0, &m, sizeof m) == -1 ? errno : _RESMGR_NOREPLY;
}

/* ---------------- resource manager ---------------- */
static int dsp_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *h, void *extra)
{
    const char *p = msg->connect.path; unsigned ch; char dir, tail; ep *e; int rc;
    (void)h;
    while (*p == '/') p++;
    pthread_mutex_lock(&mu);
    if (!*p) e = ep_get(K_DIR, 0, 0);
    else if (!strcmp(p, "ctrl")) e = ep_get(K_CTRL, 0, 0);
    else if (sscanf(p, "command_%8X%c%c", &ch, &dir, &tail) == 2 && (dir == 'i' || dir == 'o')) e = ep_get(K_CMD, ch, dir == 'i');
    else if (sscanf(p, "stream_%8X%c%c", &ch, &dir, &tail) == 2 && (dir == 'i' || dir == 'o')) e = ep_get(K_STREAM, ch, dir == 'i');
    else { pthread_mutex_unlock(&mu); return ENOENT; }
    if (!e) rc = ENOMEM;
    else if ((e->kind == K_CMD || e->kind == K_STREAM) && e->opens) rc = EBUSY;          /* one client per channel */
    else if ((rc = iofunc_open_default(ctp, msg, &e->attr, extra)) == EOK) { e->opens++; e->qr = e->qw = 0; }
    pthread_mutex_unlock(&mu);
    return rc;
}
static int dsp_close(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb)
{
    ep *e = (ep *)ocb->attr;
    pthread_mutex_lock(&mu);
    if (e->opens) e->opens--;
    if (e->wait_id) { MsgError(e->wait_id, EINTR); e->wait_id = 0; }
    if (e->kind == K_STREAM && !e->in && D.started) { say("client gone without Stop"); dsp_stop(); }
    if (e->kind == K_CTRL && !e->opens) { int i; for (i = 1; i <= NMEM; i++) mem_del(i); }
    pthread_mutex_unlock(&mu);
    return iofunc_close_ocb_default(ctp, reserved, ocb);
}
static int dsp_unblock(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *ocb)
{
    ep *e = (ep *)ocb->attr; int rc = iofunc_unblock_default(ctp, msg, ocb), id;
    if (rc != _RESMGR_DEFAULT) return rc;
    pthread_mutex_lock(&mu);
    id = e->wait_id; e->wait_id = 0;
    pthread_mutex_unlock(&mu);
    if (id) MsgError(id, EINTR);
    return _RESMGR_NOREPLY;
}
static int dsp_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    ep *e = (ep *)ocb->attr; int rc = iofunc_devctl_default(ctp, msg, ocb), n = msg->i.nbytes, out = 0; unsigned char *d = _DEVCTL_DATA(msg->i);
    uint32_t a[2];
    if (rc != (int)_RESMGR_DEFAULT) return rc;
    if (((unsigned)msg->i.dcmd >> 16 & 0x3fff) != (unsigned)n) return EINVAL;
    if (((unsigned)msg->i.dcmd & 0x80000000u) && ctp->info.msglen < (int)(sizeof msg->i + n)) return EBADMSG;
    rc = EOK;
    pthread_mutex_lock(&mu);
    switch ((unsigned)msg->i.dcmd) {
    case 0x40100501: if (e->kind != K_CTRL) { rc = EINVAL; break; } memset(d, 0, 16); d[0] = 2; out = 16; break;
    case 0xc0500503: {
        char name[32]; int id; uint32_t size;
        if (e->kind != K_CTRL) { rc = EINVAL; break; }
        memcpy(&size, d, 4); id = mem_new(size, name);
        if (!id) { rc = ENOMEM; break; }
        strcpy((char *)d + 8, name); memcpy(d + 72, &id, 4); out = 80; break; }
    case 0x80080504: if (e->kind != K_CTRL) { rc = EINVAL; break; } memcpy(a, d, 4); mem_del((int)a[0]); break;
    case 0x8004050c: if (e->kind != K_CTRL) { rc = EINVAL; break; } say("reboot"); dsp_stop(); image_load(); break;
    case 0x81280505:
        if (e->kind != K_CMD || e->in) { rc = EINVAL; break; }
        memcpy(a, d + 16, 4); if (a[0] > 0x100) { rc = EINVAL; break; }
        if (e->chan == 0x14) command(d + 40, a[0]);
        break;
    case 0x82100507: {
        unsigned char r[RX]; uint32_t cnt, id[2], off[2], sz[2]; int i, bad = 0;
        if (e->kind != K_STREAM || e->in) { rc = EINVAL; break; }
        memcpy(&cnt, d, 4); if (cnt != 2) { say("a buffer of %u ranges is not one we know", (unsigned)cnt); rc = EINVAL; break; }
        for (i = 0; i < 2; i++) {
            memcpy(&id[i], d + 32 * i + 16, 4); memcpy(&off[i], d + 32 * i + 32, 4); memcpy(&sz[i], d + 32 * i + 36, 4);
            if (id[i] < 1 || id[i] > NMEM || !mem[id[i] - 1].used || off[i] > mem[id[i] - 1].size || sz[i] > mem[id[i] - 1].size - off[i]) bad = 1;
        }
        if (bad) { rc = EINVAL; break; }
        if (!D.started) say("packet before Start: dropped");
        else if (packet(mem[id[0] - 1].p + off[0], sz[0], mem[id[1] - 1].p + off[1], sz[1])) fail("malformed MPEG packet");
        memset(r, 0, 16); r[0] = 1; r[8] = 4; memcpy(r + 16, d, 0x210);                 /* the buffer is the host's again */
        push(ep_get(K_STREAM, e->chan, 1), r);
        break; }
    case 0xc2200506:
        if (!e->in) { rc = EINVAL; break; }
        if (e->qr != e->qw) { memcpy(d, e->q[e->qr++ % QN], RX); out = RX; break; }
        if (e->wait_id) { rc = EBUSY; break; }
        e->wait_id = ctp->rcvid; pthread_mutex_unlock(&mu);
        return _RESMGR_NOREPLY;
    case 0x8008050a:                              /* packets are consumed when they arrive: nothing left to wait for */
        if (e->wait_id) { MsgError(e->wait_id, EAGAIN); e->wait_id = 0; }
        break;
    default: say("devctl 0x%x is not one we know", (unsigned)msg->i.dcmd); rc = ENOTTY;
    }
    pthread_mutex_unlock(&mu);
    if (rc != EOK) return rc;
    memset(&msg->o, 0, sizeof msg->o); msg->o.nbytes = out;
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + out);
}
int main(int argc, char **argv)
{
    dispatch_t *dpp; resmgr_attr_t ra; dispatch_context_t *ctp; void *m; pthread_t th; int dsp = argc < 2 || strcmp(argv[1], "-p");
    verbose = argc > 1 && !strcmp(argv[1], "-v");
    { static char b[1024]; setvbuf(stdout, b, _IOLBF, sizeof b); }       /* whole lines: size 0 means unbuffered on QNX */
    if (!dsp) goto up;
    m = mmap_device_memory(0, HP_SIZE, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, HP_PHYS);
    if (m != MAP_FAILED && *(volatile uint32_t *)m == 0x50495048) hp = m; else say("no video cic-hostpipe: nothing will decode");
    m = mmap_device_memory(0, 0x1000, PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, QL_PHYS);
    if (m != MAP_FAILED && *(volatile uint32_t *)m == 0x514c4159u) ql = m; else say("no SM501 host overlay window");
    image_load();
up: if (!(dpp = dispatch_create())) { perror("dispatch_create"); return 1; }
    memset(&ra, 0, sizeof ra); ra.nparts_max = 1; ra.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    cf.open = dsp_open; iof.devctl = dsp_devctl; iof.close_ocb = dsp_close; iof.unblock = dsp_unblock;
    if (dsp && resmgr_attach(dpp, &ra, "/dev/dspipc/dm642.0", _FTYPE_ANY, _RESMGR_FLAG_DIR, &cf, &iof, 0) == -1) { perror("resmgr_attach"); return 1; }
    {   static resmgr_connect_funcs_t pc; static resmgr_io_funcs_t pi; static iofunc_attr_t pa;
        iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &pc, _RESMGR_IO_NFUNCS, &pi); pi.msg = pci_msg; iofunc_attr_init(&pa, S_IFNAM | 0666, 0, 0);
        if (resmgr_attach(dpp, &ra, "/dev/pci", _FTYPE_ANY, 0, &pc, &pi, &pa) == -1) { perror("/dev/pci"); return 1; }
    }
    if (dsp && (pthread_create(&th, 0, painter, 0) || pthread_create(&th, 0, ticker, 0))) { perror("pthread_create"); return 1; }
    say("up pid=%d", getpid());
    ctp = dispatch_context_alloc(dpp);
    for (;;) { if (!(ctp = dispatch_block(ctp))) { perror("dispatch_block"); return 1; } dispatch_handler(ctp); }
}
