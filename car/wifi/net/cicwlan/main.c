/* main.c -- cicwlan DIR: the CIC's access point on the stick.
 *
 *   DIR/wifi.conf          name=, password= (12 to 63 characters), channel= (36 40 44 48 149 153 157 161),
 *                          width=20
 *   /dev/shmem/wifi        the entrance for programs: one opens the socket and writes "open PORT"; devices may reach this port of the CIC while
 *                          the socket is open ("ok", or "failed" and why).  Or it writes "frames ipv6" and has IPv6: see "IPv6" below
 *   DIR/../APP/network.conf   the same without a line of code, if an app wants it: port=N lines, open while the app is not switched Off
 *                          (looked at again every 5 s).  ssh, 22, is always open; telnet and FTP never
 *   DIR/seed               32 random bytes, replaced at every start; without it we do not start
 *   DIR/rtw8821c_fw.bin    Realtek's firmware for the stick
 *   DIR/trying             made by wifi.sh before the module is loaded; removed here once the network has worked for a minute
 *   /dev/cicnet            the CIC's interface (devn-cicnet.so must be loaded)
 *   /dev/shmem/cicwlan.status   one line about the state, for whoever wants to show it
 *
 * One thread, one loop, four kinds of pulse: a frame from the CIC, something from the radio, the clock, "end".
 * Nothing here waits without a limit except the loop's own MsgReceivePulse.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <devctl.h>
#include <sched.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include <sys/iomsg.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <net/if.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>
#include "../cicnet.h"
#include "wl.h"
#include "appfiles.h"
#define DOOR "/dev/shmem/wifi"
#include "radio.h"
#include "cicapps.h"

static struct wl W;
static struct {
    char dir[200], name[33], password[64];
    unsigned channel;
    uint16_t ports[WL_NPORT]; unsigned nports; int ports_said;
    int door; struct { int fd; unsigned n, port; char line[40]; } in[WL_NPORT];     /* the entrance; port: 0 = it has not said yet */
    struct {                                            /* the program that has IPv6 */
        int fd, waits; unsigned n, outn, full;          /* fd: -1 = none; waits: for room in the radio; n: read, not yet used; outn: written, not yet sent; full: frames it was too slow for */
        uint16_t ports[WL_NPORT6]; unsigned nports;     /* kept here for the time when the radio is off */
        struct { uint8_t here, mac[6]; unsigned nth; } told[WL_NSTA];
        uint8_t in[16384], out[65536];
    } six;
    uint8_t pmk[32], mac[6], seed[32];
    uint8_t *fw; unsigned fwlen;
    int node, coid, up, quit;
    unsigned seed_calls;
    mbedtls_ctr_drbg_context drbg;
    struct timespec t0;
    unsigned up_fail, down_frames;
    volatile unsigned *beat;                            /* the supervisor's sign of life, if it started us */
} A;

static uint32_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((t.tv_sec - A.t0.tv_sec) * 1000 + (t.tv_nsec - A.t0.tv_nsec) / 1000000) + 1000;
}

void app_log(const char *fmt, ...)
{
    char b[360];
    va_list ap;
    int n = snprintf(b, sizeof b, "cicwlan %7.1f ", now_ms() / 1000.0 - 1.0);
    va_start(ap, fmt); n += vsnprintf(b + n, sizeof b - n - 1, fmt, ap); va_end(ap);
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    write(2, b, n);                                     /* one write per line */
}

unsigned app_channel(void) { return A.channel; }
const uint8_t *app_mac(void) { return A.mac; }
const uint8_t *app_firmware(unsigned *len) { *len = A.fwlen; return A.fw; }

/* ---- what wl.c sends out ---- */
static void op_air(struct wl *w, const uint8_t *f, unsigned len, int seal) { w->st.air_tx++; radio_tx(f, len, seal); }
static int  op_key(struct wl *w, unsigned nr, const uint8_t *mac, const uint8_t *tk) { return radio_key(nr, mac, tk); }
static void op_up(struct wl *w, const uint8_t *e, unsigned len) { if (write(A.node, e, len) < 0) A.up_fail++; }
static void op_beacon(struct wl *w, const uint8_t *f, unsigned len) { radio_beacon(f, len); }
static void op_rng(struct wl *w, uint8_t *o, unsigned len)
{
    if (mbedtls_ctr_drbg_random(&A.drbg, o, len)) { app_log("no random numbers: stopping"); _exit(3); }    /* never a key from zeros */
}
static void op_up6(struct wl *w, const uint8_t *e, unsigned len);
static const struct wl_ops OPS = { op_air, op_up, op_up6, op_beacon, op_rng, op_key };

static void six_again(void);
static void link_set(int up) { devctl(A.node, CICNET_SET_LINK, &up, sizeof up, NULL); }

void app_radio_up(void)
{
    if (wl_init(&W, &OPS, A.name, A.pmk, A.mac, A.channel, A.ports, A.nports)) { app_log("settings refused"); return; }
    A.up = 1;
    six_again();
    link_set(1);
    app_log("network \"%s\" on channel %u; devices may join", A.name, A.channel);
}

void app_radio_down(void)
{
    if (!A.up) return;
    A.up = 0;
    link_set(0);
    mbedtls_platform_zeroize(W.sta, sizeof W.sta);      /* every device's keys */
    mbedtls_platform_zeroize(W.gtk, sizeof W.gtk);
    app_log("radio off: the devices have to join again when it is back");
}

void app_rx(const uint8_t *frame, unsigned len, int opened) { if (A.up) (opened ? wl_rx_opened : wl_rx)(&W, frame, len, now_ms()); }

/* ---- start ---- */
static int die(const char *fmt, ...)
{
    char b[200];
    va_list ap;
    va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    app_log("%s", b);
    return 1;
}

static int read_conf(void)
{
    char path[260], line[200], *v;
    FILE *f;
    unsigned n, width = 20;

    snprintf(path, sizeof path, "%s/wifi.conf", A.dir);
    if (!(f = fopen(path, "r"))) return die("no %s", path);
    A.channel = 36; A.ports[0] = 22; A.nports = 1;
    while (fgets(line, sizeof line, f)) {
        n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (!n || line[0] == '#') continue;
        if (!(v = strchr(line, '='))) { fclose(f); return die("wifi.conf: line without '='"); }
        *v++ = 0;
        if (!strcmp(line, "name") && strlen(v) >= 1 && strlen(v) <= 32) strcpy(A.name, v);
        else if (!strcmp(line, "password") && strlen(v) <= 63) strcpy(A.password, v);
        else if (!strcmp(line, "channel")) A.channel = atoi(v);
        else if (!strcmp(line, "width")) width = atoi(v);
        else { fclose(f); return die("wifi.conf: \"%s\" is not a setting, or its value is too long", line); }
    }
    fclose(f);
    if (!A.name[0]) return die("wifi.conf: no name=");
    if (strlen(A.password) < 12) return die("wifi.conf: the password needs at least 12 characters");
    if (!wl_channel_ok(A.channel)) return die("wifi.conf: channel %u: only 36, 40, 44, 48, 149, 153, 157, 161", A.channel);
    if (width != 20) return die("wifi.conf: width=%u: only 20 MHz is built", width);
    return 0;
}

/* the apps' ports have changed */
static void ports_changed(void) { MsgSendPulse(A.coid, -1, PULSE_PORTS, 0); }           /* the reader's thread */
static void ports(void)
{
    static uint16_t p[WL_NPORT]; unsigned n = 1, i, k, m, wrong; const struct appfile *f; char t[200], w[80] = "";

    p[0] = 22; snprintf(t, sizeof t, "22 (ssh)");
    f = appfiles_lock(&m);
    for (i = 0; i < m; i++) {
        if (f[i].off) continue;
        k = n;
        if ((wrong = wl_ports_read(f[i].text, p, &n))) snprintf(w, sizeof w, "%s: network.conf line %u: no port that can be opened", f[i].app, wrong);
        for (; k < n; k++) snprintf(t + strlen(t), sizeof t - strlen(t), ", %u (%s)", p[k], f[i].app);
    }
    appfiles_unlock();
    for (i = 0; i < WL_NPORT; i++) {
        if (A.in[i].fd < 0 || !A.in[i].port) continue;
        for (k = 0; k < n && p[k] != A.in[i].port; k++) ;
        if (k < n || n == WL_NPORT) continue;
        p[n++] = A.in[i].port; snprintf(t + strlen(t), sizeof t - strlen(t), ", %u (a program)", A.in[i].port);
    }
    if (*w) app_log("%s", w);
    if (n == A.nports && !memcmp(p, A.ports, n * sizeof *p) && A.ports_said) return;
    memcpy(A.ports, p, sizeof p); A.nports = n; A.ports_said = 1;
    if (A.up) wl_ports(&W, A.ports, A.nports);
    app_log("open to devices on Wi-Fi: port %s", t);
}

/* ---- the entrance: looked at in every tick; nothing here waits ---- */
static void six_begin(int i, const uint8_t *more, unsigned n);
static void answer(int i, const char *t) { char b[80]; int n = snprintf(b, sizeof b, "%s\n", t); if (send(A.in[i].fd, b, n, 0) != n) return; }
static void leave(int i) { int had = A.in[i].port; close(A.in[i].fd); A.in[i].fd = -1; A.in[i].port = A.in[i].n = 0; if (had) ports(); }
static void entrance(void)
{
    int fd, on = 1, i, k; char *q;
    if (A.door < 0) return;
    while ((fd = accept(A.door, NULL, NULL)) >= 0) {
        for (i = 0; i < WL_NPORT && A.in[i].fd >= 0; i++) ;
        if (i == WL_NPORT) { send(fd, "failed too many programs\n", 25, 0); close(fd); continue; }
        if (ioctl(fd, FIONBIO, &on)) { close(fd); continue; }                      /* it could hold up the whole loop */
        fcntl(fd, F_SETFD, FD_CLOEXEC); A.in[i].fd = fd; A.in[i].port = A.in[i].n = 0;
    }
    for (i = 0; i < WL_NPORT; i++) {
        if (A.in[i].fd < 0) continue;
        k = recv(A.in[i].fd, A.in[i].line + A.in[i].n, sizeof A.in[i].line - 1 - A.in[i].n, 0);
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
        if (k <= 0) { leave(i); continue; }             /* the program has closed it, or ended: its port with it */
        A.in[i].n += k; A.in[i].line[A.in[i].n] = 0;
        if (A.in[i].port || (!(q = strchr(A.in[i].line, '\n')) && A.in[i].n == sizeof A.in[i].line - 1)) { answer(i, "failed one line, open PORT, then nothing more"); leave(i); continue; }
        if (!q) continue;
        *q = 0; if (q > A.in[i].line && q[-1] == '\r') q[-1] = 0;
        if (!strcmp(A.in[i].line, "frames ipv6")) { six_begin(i, (uint8_t *)q + 1, A.in[i].n - (q + 1 - A.in[i].line)); continue; }
        if (strncmp(A.in[i].line, "open ", 5) || strspn(A.in[i].line + 5, "0123456789") != strlen(A.in[i].line + 5) || strlen(A.in[i].line) > 10) { answer(i, "failed not understood: open PORT, or frames ipv6"); leave(i); continue; }
        k = atoi(A.in[i].line + 5); A.in[i].n = 0;
        if (!wl_port_ok(k)) { answer(i, "failed this port is never open on Wi-Fi"); leave(i); continue; }
        A.in[i].port = k; ports();
        for (k = 0; k < (int)A.nports && A.ports[k] != A.in[i].port; k++) ;
        if (k == (int)A.nports) { A.in[i].port = 0; answer(i, "failed too many ports"); leave(i); } else answer(i, "ok");
    }
}

/* ---- IPv6 ----
 * The CIC's own network has none.  One program at a time brings its own: it writes "frames ipv6", reads "ok MAC ADDRESS" (the CIC's, and the only
 * ones it may use), and from then on both sides write records: 2 bytes length (high byte first) of what follows, 1 byte kind, the rest.
 *   F  both ways       one Ethernet frame, without check sum; what passes: gate6.c
 *   O  from it         2 bytes: devices may reach this port; the same comes back with one more byte, 1 = open, 0 = never open or too many
 *   C  from it         2 bytes: no longer
 *   J, L  to it        6 bytes: this device has joined, has left; one that comes back without our having seen it go: L, then J
 * It starts with no port open; everything ends with the socket.  Nothing here waits for it: a frame it has no room for is dropped. */
static void six_say(const char *what)
{
    char t[260] = ""; unsigned i;
    for (i = 0; i < A.six.nports; i++) snprintf(t + strlen(t), sizeof t - strlen(t), "%s%u", i ? ", " : "", A.six.ports[i]);
    app_log("IPv6: %s; open to devices: %s", what, *t ? t : "nothing");
}
static void six_end(const char *why)
{
    if (A.six.fd < 0) return;
    close(A.six.fd); A.six.fd = -1;
    app_log("IPv6: %s: off; %u frames were too many for it", why, A.six.full);
    A.six.n = A.six.outn = A.six.nports = A.six.waits = A.six.full = 0;
    if (A.up) wl_six(&W, 0);
}
static int six_arm(int cond)                            /* tells us once; > 0: what is so already; the clock looks too, should this fail */
{
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, A.coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_SIX, 0);
    return ionotify(A.six.fd, _NOTIFY_ACTION_POLLARM, cond, &ev);
}
static void six_flush(void)                             /* after each round of the main loop, all its records at once */
{
    int n;
    if (A.six.fd < 0 || !A.six.outn) return;
    n = send(A.six.fd, A.six.out, A.six.outn, 0);
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { six_end("the program is gone"); return; }
    if (n > 0) { A.six.outn -= n; memmove(A.six.out, A.six.out + n, A.six.outn); }
    if (A.six.outn && six_arm(_NOTIFY_COND_OUTPUT | (A.six.waits ? 0 : _NOTIFY_COND_INPUT)) > 0 && n > 0) MsgSendPulse(A.coid, -1, PULSE_SIX, 0);
}
static int six_put(char kind, const uint8_t *p, unsigned len)
{
    uint8_t *o; unsigned room = sizeof A.six.out - (kind == 'F' ? 1024 : 0);              /* frames leave some for the others */
    if (A.six.fd < 0) return 0;
    if (A.six.outn + 3 + len > room) six_flush();
    if (A.six.fd < 0 || A.six.outn + 3 + len > room) return 0;
    o = A.six.out + A.six.outn; o[0] = (len + 1) >> 8; o[1] = len + 1; o[2] = kind; memcpy(o + 3, p, len); A.six.outn += 3 + len;
    return 1;
}
static void six_devices(void)                           /* who has joined or left since it was told */
{
    unsigned i;
    for (i = 0; i < WL_NSTA && A.six.fd >= 0; i++) {
        int here = A.up && W.sta[i].state == WL_KEYED;
        if (A.six.told[i].here && (!here || A.six.told[i].nth != W.sta[i].nth) && six_put('L', A.six.told[i].mac, 6)) A.six.told[i].here = 0;
        if (!A.six.told[i].here && here && six_put('J', W.sta[i].mac, 6)) { A.six.told[i].here = 1; A.six.told[i].nth = W.sta[i].nth; memcpy(A.six.told[i].mac, W.sta[i].mac, 6); }
    }
}
static void op_up6(struct wl *w, const uint8_t *e, unsigned len) { six_devices(); if (!six_put('F', e, len)) A.six.full++; }
static void six_again(void)                             /* the radio is on again: the access point's memory is new */
{
    unsigned i;
    if (A.six.fd < 0) return;
    wl_six(&W, 1);
    for (i = 0; i < A.six.nports; i++) wl_six_open(&W, A.six.ports[i]);
}
static int six_record(const uint8_t *p, unsigned len)   /* kind and the rest; 0: not understood */
{
    unsigned port = len == 3 ? p[1] << 8 | p[2] : 0, i, n = A.six.nports; uint8_t a[3];
    if (p[0] == 'F' && len >= 15 && len <= 1 + WL_ETH_MAX) { if (A.up) wl_six_down(&W, p + 1, len - 1, now_ms()); return 1; }
    if (len != 3 || (p[0] != 'O' && p[0] != 'C')) return 0;
    for (i = 0; i < n && A.six.ports[i] != port; i++) ;
    if (p[0] == 'C') {
        if (i < n) { A.six.ports[i] = A.six.ports[n - 1]; A.six.nports--; if (A.up) wl_six_close(&W, port); six_say("a port closed"); }
        return 1;
    }
    memcpy(a, p + 1, 2); a[2] = i < n || (n < WL_NPORT6 && wl_six_port_ok(port));
    if (a[2] && i == n) { A.six.ports[A.six.nports++] = port; if (A.up) wl_six_open(&W, port); six_say("a port opened"); }
    return six_put('O', a, 3);                          /* no room: it does not read, and would wait for this for ever */
}
static void six_serve(void)                             /* everything that can go now, both ways; then we are told when there is more */
{
    unsigned at, len, turns; int k;
    for (turns = 0; A.six.fd >= 0; turns++) {
        for (at = 0; A.six.n - at >= 2; at += 2 + len) {
            len = A.six.in[at] << 8 | A.six.in[at + 1];
            if (!len || len > 1 + WL_ETH_MAX) { six_end("a record that is not understood"); return; }
            if (A.six.n - at < 2 + len) break;
            if (!radio_room()) { A.six.waits = 1; break; }
            if (!six_record(A.six.in + at + 2, len)) { six_end("a record that is not understood, or answers it does not read"); return; }
            if (A.six.fd < 0) return;
        }
        A.six.n -= at; memmove(A.six.in, A.six.in + at, A.six.n);
        if (A.six.waits) break;                         /* goes on when the radio has room again */
        if (turns == 4) { MsgSendPulse(A.coid, -1, PULSE_SIX, 0); break; }         /* more may wait: after the other pulses */
        k = recv(A.six.fd, A.six.in + A.six.n, sizeof A.six.in - A.six.n, 0);
        if (k > 0) { A.six.n += k; continue; }
        if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) { six_end("the program is gone"); return; }
        if (six_arm(_NOTIFY_COND_INPUT) <= 0) break;    /* else one came in between: again */
    }
}
static void six_begin(int i, const uint8_t *more, unsigned n)          /* the program at place I of the entrance wants it; MORE: what it wrote behind the line */
{
    uint8_t ip[16]; char t[80]; const uint8_t *m = A.mac; int big = 65536, fd = A.in[i].fd;
    if (A.six.fd >= 0) { answer(i, "failed another program has IPv6"); leave(i); return; }
    A.in[i].fd = -1; A.in[i].n = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &big, sizeof big); setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &big, sizeof big);       /* as far as it is allowed */
    memset(&A.six.told, 0, sizeof A.six.told); A.six.fd = fd; A.six.nports = A.six.waits = A.six.full = 0;
    memcpy(A.six.in, more, n); A.six.n = n;
    wl_six_addr(m, ip);
    A.six.outn = snprintf(t, sizeof t, "ok %02x:%02x:%02x:%02x:%02x:%02x fe80::%x:%x:%x:%x\n", m[0], m[1], m[2], m[3], m[4], m[5], ip[8] << 8 | ip[9], ip[10] << 8 | ip[11], ip[12] << 8 | ip[13], ip[14] << 8 | ip[15]);
    memcpy(A.six.out, t, A.six.outn);
    six_again(); six_say("a program has it"); six_devices(); six_serve();
}
static void door(void)
{
    struct sockaddr_un a; int on = 1, i;
    for (i = 0; i < WL_NPORT; i++) A.in[i].fd = -1;
    A.six.fd = -1;
    memset(&a, 0, sizeof a); a.sun_family = AF_LOCAL; strcpy(a.sun_path, DOOR); a.sun_len = SUN_LEN(&a);
    unlink(DOOR);
    if ((A.door = socket(AF_LOCAL, SOCK_STREAM, 0)) < 0 || bind(A.door, (struct sockaddr *)&a, sizeof a) || listen(A.door, 8) || ioctl(A.door, FIONBIO, &on)) {
        app_log("%s: %s: no programs can come in, only network.conf counts", DOOR, strerror(errno)); if (A.door >= 0) close(A.door); A.door = -1; return;
    }
    chmod(DOOR, 0600); fcntl(A.door, F_SETFD, FD_CLOEXEC);
}

static int seed_more(void *x, unsigned char *out, size_t len)      /* the seed file, stretched with SHA-256 and a counter */
{
    unsigned char in[36], h[32];
    size_t n;
    while (len) {
        memcpy(in, A.seed, 32); in[32] = A.seed_calls >> 24; in[33] = A.seed_calls >> 16; in[34] = A.seed_calls >> 8; in[35] = A.seed_calls; A.seed_calls++;
        if (mbedtls_sha256(in, 36, h, 0)) return -1;
        n = len < 32 ? len : 32;
        memcpy(out, h, n); out += n; len -= n;
    }
    return 0;
}

/* The seed is used once: before anything is derived from it, its successor is on the disk.  So two starts never
 * hand out the same numbers, also after a crash. */
static int read_seed(void)
{
    char path[260], tmp[260];
    unsigned char next[32], custom[24];
    struct timespec t;
    uint64_t cyc = ClockCycles();
    int fd, n;

    snprintf(path, sizeof path, "%s/seed", A.dir); snprintf(tmp, sizeof tmp, "%s/seed.new", A.dir);
    if ((fd = open(path, O_RDONLY)) < 0) return die("no %s: not starting (it must hold 32 random bytes)", path);
    n = read(fd, A.seed, 32); close(fd);
    if (n != 32) return die("%s is shorter than 32 bytes: not starting", path);
    clock_gettime(CLOCK_REALTIME, &t);
    memcpy(custom, &t, sizeof t < 16 ? sizeof t : 16); memcpy(custom + 16, &cyc, 8);
    mbedtls_ctr_drbg_init(&A.drbg);
    if (mbedtls_ctr_drbg_seed(&A.drbg, seed_more, NULL, custom, sizeof custom)) return die("random number generator did not start");
    if (mbedtls_ctr_drbg_random(&A.drbg, next, 32)) return die("random number generator failed");
    if ((fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0) return die("cannot write %s: not starting", tmp);
    n = write(fd, next, 32);
    if (n != 32 || fsync(fd) || close(fd) || rename(tmp, path)) return die("cannot replace %s: not starting", path);
    mbedtls_platform_zeroize(next, 32); mbedtls_platform_zeroize(A.seed, 32);
    return 0;
}

static int read_fw(void)
{
    char path[260];
    FILE *f;
    long n;

    snprintf(path, sizeof path, "%s/rtw8821c_fw.bin", A.dir);
    if (!(f = fopen(path, "rb"))) return die("no %s", path);
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 1000 || n > 1000000 || !(A.fw = calloc(1, n + 16))) { fclose(f); return die("%s: not a firmware file", path); }
    A.fwlen = fread(A.fw, 1, n, f);
    fclose(f);
    return A.fwlen == (unsigned)n ? 0 : die("%s: cannot read", path);
}

void app_beat(void) { if (A.beat) ++*A.beat; }

static void beat_find(void)                             /* our slot in the platform's shared memory (car/platform/cicapps.h) */
{
    const char *slot = getenv("CICAPP_SLOT");
    CicAppsShm *m;
    int fd;

    if (!slot || (unsigned)atoi(slot) >= CICAPPS_MAX || (fd = shm_open(CICAPPS_SHM, O_RDWR, 0)) < 0) return;
    m = mmap(NULL, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return;
    if (CICAPPS_VALID(m)) A.beat = &m->app[atoi(slot)].app_beat; else munmap(m, sizeof *m);
}

/* The module has been in io-net for a minute and io-net still answers: this start went well.  Asked here, on the main
 * thread: if io-net does not answer, we hang, the file stays, and the next start knows (wifi.sh). */
static void start_went_well(void)
{
    static char list[4096];
    char path[260];
    struct ifconf c;
    int s = socket(AF_INET, SOCK_DGRAM, 0), ok;

    c.ifc_len = sizeof list; c.ifc_buf = list;
    ok = s >= 0 && ioctl(s, SIOCGIFCONF, &c) == 0 && c.ifc_len > 0;
    if (s >= 0) close(s);
    snprintf(path, sizeof path, "%s/trying", A.dir);
    if (!ok) app_log("the CIC's network does not answer");
    else if (unlink(path) == 0) app_log("a minute without trouble: this start went well");
}

/* The log for the car: once a minute, if there was traffic, and when a device falls silent or is heard again */
static void every_second(void)
{
    static unsigned naps0, psq0, up0, down0, sec, up, down, up_max, down_max, worst = 100;
    static uint64_t idle0, idle1; static uint32_t t0, t1;
    static uint8_t silent[WL_NSTA];
    uint32_t now = now_ms();
    uint64_t idle = 0;
    unsigned u = W.st.up_bytes >= up0 ? W.st.up_bytes - up0 : 0, d = W.st.down_bytes >= down0 ? W.st.down_bytes - down0 : 0, i, pc;
    char r[240];

    up0 = W.st.up_bytes; down0 = W.st.down_bytes;
    if (W.st.naps < naps0 || W.st.psq_drop < psq0) naps0 = psq0 = 0;       /* the radio was off */
    up += u; down += d;
    if (u > up_max) up_max = u;
    if (d > down_max) down_max = d;
    ClockTime(ClockId(1, 1), NULL, &idle);              /* the time the kernel's idle thread had */
    if (t0 && now > t1) { pc = (idle - idle1) / 10000 / (now - t1); if (pc < worst) worst = pc; }
    idle1 = idle; t1 = now;
    if (!t0) { t0 = now; idle0 = idle; }
    for (i = 0; i < WL_NSTA; i++) {
        struct wl_sta *s = &W.sta[i];
        unsigned quiet = s->state == WL_KEYED ? (now - s->t_heard) / 1000 : 0;
        if (quiet >= 30 && !silent[i]) { silent[i] = 1; app_log("device %u: not heard for 30 s; it keeps its place", i + 1); }
        else if (silent[i] && quiet < 30) { silent[i] = 0; app_log(s->state == WL_KEYED ? "device %u: heard again" : "device %u: its place is free", i + 1); }
    }
    if (++sec < 60) return;
    if (up + down >= 20000 && now > t0) {
        radio_report(r, sizeof r);
        app_log("last minute: %u KB to the CIC, best second %u kbit/s; %u KB from it, %u kbit/s; %u devices; processor %u %% idle, least %u %%", up / 1000, up_max / 125,
                down / 1000, down_max / 125, wl_keyed(&W), (unsigned)((idle - idle0) / 10000 / (now - t0)), worst);
        if (*r) app_log("last minute, %s; %u naps, frames waited %u ms for the end of one, %u ms at most, %u were too many", r, W.st.naps - naps0,
                        W.st.wait_n ? W.st.wait_ms / W.st.wait_n : 0, W.st.wait_max, W.st.psq_drop - psq0);
    }
    naps0 = W.st.naps; psq0 = W.st.psq_drop; W.st.wait_n = W.st.wait_ms = W.st.wait_max = 0;
    sec = up = down = up_max = down_max = 0; worst = 100; t0 = now; idle0 = idle;
}

static void on_signal(int s) { MsgSendPulse(A.coid, -1, s == SIGUSR1 ? PULSE_DEBUG : PULSE_QUIT, s); }

static void status(void)
{
    static char last[900];
    char b[900];
    int fd, n;

    n = snprintf(b, sizeof b, "radio=%d channel=%u devices=%u joined=%u refused_full=%u reused=%u up=%u down=%u dropped_up=%u dropped_down=%u wrong_password=%u"
                 " air_rx=%u air_tx=%u probes_answered=%u not_opened=%u replayed=%u"
                 " join_failed=%u login_frames=%u login_bad=%u login_ignored=%u bundles=%u"
                 " ipv6=%d up6=%u down6=%u dropped6_up=%u dropped6_down=%u answered6=%u full6=%u\n",
                 A.up, A.channel, A.up ? wl_keyed(&W) : 0, W.st.joined, W.st.refused_full, W.st.reused, W.st.up, W.st.down, W.st.gate_up_drop, W.st.gate_down_drop, W.st.mic_wrong,
                 W.st.air_rx, W.st.air_tx, W.st.probes_answered, W.st.rx_mic_bad, W.st.rx_replay,
                 W.st.join_timeout, W.st.eapol_rx, W.st.eapol_bad, W.st.handshake_ignored, W.st.rx_frag,
                 A.six.fd >= 0, W.st.up6, W.st.down6, W.st.drop6_up, W.st.drop6_down, W.st.nd_answered, A.six.full);
    if (!strcmp(b, last)) return;
    strcpy(last, b);
    if ((fd = open("/dev/shmem/cicwlan.status", O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) { write(fd, b, n); close(fd); }
}

int main(int argc, char **argv)
{
    static uint8_t frame[CICNET_MAX];
    struct sigevent ev;
    struct itimerspec it;
    struct sched_param sp;
    struct cicnet_mac m;
    struct _pulse p;
    timer_t timer;
    int chid, n, policy, i, node_waits = 0;
    unsigned ticks = 0, joined = 0, failed = 0;

    clock_gettime(CLOCK_MONOTONIC, &A.t0);
    if (argc != 2 || strlen(argv[1]) >= sizeof A.dir) { fprintf(stderr, "cicwlan DIR\n"); return 2; }
    strcpy(A.dir, argv[1]);
    if (!pthread_getschedparam(pthread_self(), &policy, &sp) && sp.sched_priority > 9) {     /* never above the HMI's work */
        sp.sched_priority = 9;
        pthread_setschedparam(pthread_self(), policy, &sp);
    }
    beat_find();
    if (read_conf() || read_seed() || read_fw()) return 1;
    if ((A.node = open(CICNET_NODE, O_RDWR | O_NONBLOCK)) < 0) return die("%s: %s (is devn-cicnet.so loaded, and no other cicwlan running?)", CICNET_NODE, strerror(errno));
    if (devctl(A.node, CICNET_GET_MAC, &m, sizeof m, NULL)) return die("%s does not tell its address", CICNET_NODE);
    memcpy(A.mac, m.mac, 6);
    app_log("preparing the key (slow)");
    if (wl_psk(A.password, A.name, A.pmk)) return die("wifi.conf: name or password not usable");
    mbedtls_platform_zeroize(A.password, sizeof A.password);

    if ((chid = ChannelCreate(0)) < 0 || (A.coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0)) < 0) return die("no channel");
    signal(SIGTERM, on_signal); signal(SIGINT, on_signal); signal(SIGUSR1, on_signal); signal(SIGHUP, SIG_IGN); signal(SIGPIPE, SIG_IGN);
    SIGEV_PULSE_INIT(&ev, A.coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_TICK, 0);
    if (timer_create(CLOCK_REALTIME, &ev, &timer)) return die("no timer");
    memset(&it, 0, sizeof it); it.it_value.tv_nsec = it.it_interval.tv_nsec = 100000000;
    timer_settime(timer, 0, &it, NULL);
    SIGEV_PULSE_INIT(&ev, A.coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_NODE, 0);
    door();
    { char apps[200], *q; strcpy(apps, A.dir); if ((q = strrchr(apps, '/'))) *q = 0; else strcpy(apps, ".."); if (appfiles_start(apps, "network.conf", ports_changed)) app_log("the apps' ports cannot be read: only ssh is open"); }
    if (radio_setup(A.coid)) return 1;
    MsgSendPulse(A.coid, -1, PULSE_NODE, 0);            /* arms the "frame from the CIC" event */

    while (!A.quit) {
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) < 0) { if (errno == EINTR) continue; break; }
        switch (p.code) {
        case PULSE_RADIO:
            radio_pulse(p.value.sival_int);
            if (node_waits && radio_room()) MsgSendPulse(A.coid, -1, PULSE_NODE, 0);
            if (A.six.waits && radio_room()) { A.six.waits = 0; six_serve(); }
            break;
        case PULSE_SIX: six_serve(); break;
        case PULSE_NODE:
            node_waits = 0;
            for (i = 0; i < 64; i++) {
                if (!radio_room()) { node_waits = 1; break; }
                if ((n = read(A.node, frame, sizeof frame)) <= 0) break;
                A.down_frames++;
                if (A.up) wl_down(&W, frame, n, now_ms());
            }
            if (node_waits) break;                      /* goes on when the radio has room again */
            if (i == 64) MsgSendPulse(A.coid, -1, PULSE_NODE, 0);          /* more may wait: after the other pulses */
            else if (ionotify(A.node, _NOTIFY_ACTION_POLLARM, _NOTIFY_COND_INPUT, &ev) & _NOTIFY_COND_INPUT)
                MsgSendPulse(A.coid, -1, PULSE_NODE, 0);                   /* one came in between */
            break;
        case PULSE_TICK:
            radio_tick();
            if (A.up) {
                wl_tick(&W, now_ms());
                if (W.st.joined + W.st.reused != joined) { joined = W.st.joined + W.st.reused; app_log("devices joined so far: %u, now here: %u", W.st.joined, wl_keyed(&W)); }
                if (W.st.join_timeout != failed) {
                    failed = W.st.join_timeout;
                    app_log("a device did not finish joining (%u so far; login messages received %u, wrong password %u, not understood %u)",
                            failed, W.st.eapol_rx, W.st.mic_wrong, W.st.eapol_bad);
                }
            }
            if (node_waits && radio_room()) MsgSendPulse(A.coid, -1, PULSE_NODE, 0);
            app_beat();
            entrance();
            A.six.waits = 0; six_serve();
            if (++ticks % 10 == 0) { status(); if (A.up) every_second(); }
            if (ticks == 600) start_went_well();
            break;
        case PULSE_PORTS: ports(); break;
        case PULSE_DEBUG:                               /* kill -USR1: the radio's state into the log */
            radio_debug();
            break;
        case PULSE_QUIT:
            A.quit = 1;
            break;
        }
        six_devices(); six_flush();
        radio_flush();
    }
    if (A.door >= 0) unlink(DOOR);
    six_end("we end");
    app_log("ending: radio off");
    app_radio_down();
    radio_shutdown();
    status();
    mbedtls_platform_zeroize(&W, sizeof W); mbedtls_platform_zeroize(A.pmk, sizeof A.pmk);
    return 0;
}
