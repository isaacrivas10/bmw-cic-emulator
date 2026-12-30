/* main.c -- cicwlan DIR: the CIC's access point on the stick.
 *
 *   DIR/wifi.conf          name=, password= (12 to 63 characters), channel= (36 40 44 48 149 153 157 161),
 *                          width=20, port= (one line per port of the CIC a device may reach; ssh, 22, is always one)
 *   DIR/seed               32 random bytes, replaced at every start; without it we do not start
 *   DIR/fw/rtw8821c_fw.bin Realtek's firmware for the stick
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
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>
#include "../cicnet.h"
#include "wl.h"
#include "radio.h"

static struct wl W;
static struct {
    char dir[200], name[33], password[64];
    unsigned channel;
    uint16_t ports[WL_NPORT]; unsigned nports;
    uint8_t pmk[32], mac[6], seed[32];
    uint8_t *fw; unsigned fwlen;
    int node, coid, up, quit;
    unsigned seed_calls;
    mbedtls_ctr_drbg_context drbg;
    struct timespec t0;
    unsigned up_fail, down_frames;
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
static void op_air(struct wl *w, const uint8_t *f, unsigned len) { w->st.air_tx++; radio_tx(f, len); }
static void op_up(struct wl *w, const uint8_t *e, unsigned len) { if (write(A.node, e, len) < 0) A.up_fail++; }
static void op_beacon(struct wl *w, const uint8_t *f, unsigned len) { radio_beacon(f, len); }
static void op_rng(struct wl *w, uint8_t *o, unsigned len)
{
    if (mbedtls_ctr_drbg_random(&A.drbg, o, len)) { app_log("no random numbers: stopping"); _exit(3); }    /* never a key from zeros */
}
static const struct wl_ops OPS = { op_air, op_up, op_beacon, op_rng };

static void link_set(int up) { devctl(A.node, CICNET_SET_LINK, &up, sizeof up, NULL); }

void app_radio_up(void)
{
    if (wl_init(&W, &OPS, A.name, A.pmk, A.mac, A.channel, A.ports, A.nports)) { app_log("settings refused"); return; }
    A.up = 1;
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

void app_rx(const uint8_t *frame, unsigned len) { if (A.up) wl_rx(&W, frame, len, now_ms()); }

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
    unsigned n, i, width = 20;

    snprintf(path, sizeof path, "%s/wifi.conf", A.dir);
    if (!(f = fopen(path, "r"))) return die("no %s", path);
    A.channel = 36; A.ports[A.nports++] = 22;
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
        else if (!strcmp(line, "port")) {
            unsigned p = atoi(v);
            if (!wl_port_ok(p)) { fclose(f); return die("wifi.conf: port %u is not offered on Wi-Fi (telnet and FTP never are)", p); }
            for (i = 0; i < A.nports && A.ports[i] != p; i++) ;
            if (i == A.nports) { if (A.nports >= WL_NPORT) { fclose(f); return die("wifi.conf: more than %d ports", WL_NPORT); } A.ports[A.nports++] = p; }
        } else { fclose(f); return die("wifi.conf: \"%s\" is not a setting, or its value is too long", line); }
    }
    fclose(f);
    if (!A.name[0]) return die("wifi.conf: no name=");
    if (strlen(A.password) < 12) return die("wifi.conf: the password needs at least 12 characters");
    if (!wl_channel_ok(A.channel)) return die("wifi.conf: channel %u: only 36, 40, 44, 48, 149, 153, 157, 161", A.channel);
    if (width != 20) return die("wifi.conf: width=%u: only 20 MHz is built", width);
    return 0;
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

    snprintf(path, sizeof path, "%s/fw/rtw8821c_fw.bin", A.dir);
    if (!(f = fopen(path, "rb"))) return die("no %s", path);
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 1000 || n > 1000000 || !(A.fw = calloc(1, n + 16))) { fclose(f); return die("%s: not a firmware file", path); }
    A.fwlen = fread(A.fw, 1, n, f);
    fclose(f);
    return A.fwlen == (unsigned)n ? 0 : die("%s: cannot read", path);
}

static void on_signal(int s) { MsgSendPulse(A.coid, -1, s == SIGUSR1 ? PULSE_DEBUG : PULSE_QUIT, s); }

static void status(void)
{
    static char last[600];
    char b[600];
    int fd, n;

    n = snprintf(b, sizeof b, "radio=%d channel=%u devices=%u joined=%u refused_full=%u reused=%u up=%u down=%u dropped_up=%u dropped_down=%u wrong_password=%u"
                 " air_rx=%u air_tx=%u probes_answered=%u not_opened=%u replayed=%u"
                 " join_failed=%u login_frames=%u login_bad=%u login_ignored=%u bundles=%u\n",
                 A.up, A.channel, A.up ? wl_keyed(&W) : 0, W.st.joined, W.st.refused_full, W.st.reused, W.st.up, W.st.down, W.st.gate_up_drop, W.st.gate_down_drop, W.st.mic_wrong,
                 W.st.air_rx, W.st.air_tx, W.st.probes_answered, W.st.rx_mic_bad, W.st.rx_replay,
                 W.st.join_timeout, W.st.eapol_rx, W.st.eapol_bad, W.st.handshake_ignored, W.st.rx_frag);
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
    if (radio_setup(A.coid)) return 1;
    app_log("waiting for the stick");
    MsgSendPulse(A.coid, -1, PULSE_NODE, 0);            /* arms the "frame from the CIC" event */

    while (!A.quit) {
        if (MsgReceivePulse(chid, &p, sizeof p, NULL) < 0) { if (errno == EINTR) continue; break; }
        switch (p.code) {
        case PULSE_RADIO:
            radio_pulse(p.value.sival_int);
            if (node_waits && radio_room()) MsgSendPulse(A.coid, -1, PULSE_NODE, 0);
            break;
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
            if (++ticks % 10 == 0) status();
            break;
        case PULSE_DEBUG:                               /* kill -USR1: the radio's state into the log */
            radio_debug();
            break;
        case PULSE_QUIT:
            A.quit = 1;
            break;
        }
        radio_flush();
    }
    app_log("ending: radio off");
    app_radio_down();
    radio_shutdown();
    status();
    mbedtls_platform_zeroize(&W, sizeof W); mbedtls_platform_zeroize(A.pmk, sizeof A.pmk);
    return 0;
}
