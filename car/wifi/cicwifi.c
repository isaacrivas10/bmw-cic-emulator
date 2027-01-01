/* cicwifi.c -- the CIC's own Wi-Fi network on an RTL8821CU stick, as the network interface ppp0 (BMW's pppd on a pty).
 * cicwifi DIR   DIR: wifi.conf, seed (32 random bytes, replaced at every start), fw/rtw8821c_fw.bin.  Log: stdout.  Ends on SIGTERM.
 * Runs at priority 10 at most.  Writes only DIR/seed, DIR/efuse.bin and /dev/shmem/cicwifi.pppd.  The password is never logged.
 * SPDX-License-Identifier: GPL-3.0-only */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/procfs.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/wait.h>
#include <devctl.h>
#include <time.h>
#include <unistd.h>
#include "cp_log.h"
#include "link.h"
#include "mbedtls/sha256.h"
#include "radio.h"
#define TAG "cicwifi"
#define PIDFILE "/dev/shmem/cicwifi.pppd"
extern char **environ;
static volatile int stop_all, ppp_stop;
static struct link L;
static pthread_mutex_t link_lock = PTHREAD_MUTEX_INITIALIZER;
static int pty = -1; static unsigned pty_lost;
static char ssid[33] = "BMW CIC", password[64], pppd_path[128] = "/usr/sbin/pppd", dir[200];
static int channel = 36, width = 40;
static struct link_port ports[LINK_PORTS]; static int nports;

static uint32_t now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec; }
static void nap(int ms) { struct timespec t = {ms / 1000, ms % 1000 * 1000000L}; nanosleep(&t, 0); }

/* ---- random numbers: SHA-256 over the seed made on the Mac.  No seed, or it cannot be replaced: no Wi-Fi ---- */
static uint8_t rstate[32]; static uint32_t rcount; static pthread_mutex_t rlock = PTHREAD_MUTEX_INITIALIZER;
static void hash(uint8_t out[32], const void *a, size_t an, const void *b, size_t bn) {
    mbedtls_sha256_context c; mbedtls_sha256_init(&c); mbedtls_sha256_starts(&c, 0); mbedtls_sha256_update(&c, a, an); mbedtls_sha256_update(&c, b, bn); mbedtls_sha256_finish(&c, out); mbedtls_sha256_free(&c);
}
static void random_bytes(uint8_t *out, size_t n) {
    pthread_mutex_lock(&rlock);
    while (n) {
        uint8_t b[32]; size_t k = n < 32 ? n : 32; uint32_t in[2] = {++rcount, 1};
        hash(b, rstate, 32, in, 8); memcpy(out, b, k); out += k; n -= k;
    }
    uint32_t in[2] = {++rcount, 2}; hash(rstate, rstate, 32, in, 8);
    pthread_mutex_unlock(&rlock);
}
static int seed(void) {
    char p[260], q[260]; uint8_t s[32], next[32]; struct { struct timespec t; uint64_t c; pid_t p; } x; int f, r;
    snprintf(p, sizeof p, "%s/seed", dir); snprintf(q, sizeof q, "%s/seed.new", dir);
    if ((f = open(p, O_RDONLY)) < 0) return -1;
    r = read(f, s, 32); close(f);
    if (r != 32) return -1;
    memset(&x, 0, sizeof x); clock_gettime(CLOCK_REALTIME, &x.t); x.c = ClockCycles(); x.p = getpid();
    hash(rstate, s, 32, &x, sizeof x); random_bytes(next, 32);
    if ((f = open(q, O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0) return -1;
    r = write(f, next, 32) == 32 && fsync(f) == 0; close(f);
    memset(s, 0, 32); memset(next, 0, 32);
    return r && rename(q, p) == 0 ? 0 : -1;
}

/* ---- wifi.conf: name=, password=, channel=, width=, pppd=, port=22>169.254.199.99:22022 or port=20080 ---- */
static int conf(void) {
    char p[260], l[256]; FILE *f; snprintf(p, sizeof p, "%s/wifi.conf", dir);
    if (!(f = fopen(p, "r"))) { LOGE(TAG, "%s: %s", p, strerror(errno)); return -1; }
    while (fgets(l, sizeof l, f)) {
        char *v = strchr(l, '='); l[strcspn(l, "\r\n")] = 0;
        if (l[0] == '#' || !v) continue;
        *v++ = 0;
        if (!strcmp(l, "name") && *v) snprintf(ssid, sizeof ssid, "%s", v);
        else if (!strcmp(l, "password")) snprintf(password, sizeof password, "%s", v);
        else if (!strcmp(l, "channel")) channel = atoi(v);
        else if (!strcmp(l, "width")) width = atoi(v);
        else if (!strcmp(l, "pppd")) snprintf(pppd_path, sizeof pppd_path, "%s", v);
        else if (!strcmp(l, "port")) {
            unsigned a, t, i[4]; int n = sscanf(v, "%u>%u.%u.%u.%u:%u", &a, i, i + 1, i + 2, i + 3, &t);
            if (nports >= LINK_PORTS || (n != 1 && n != 6) || !a || a > 65535 || (n == 6 && (!t || t > 65535 || (i[0] | i[1] | i[2] | i[3]) > 255))) { LOGE(TAG, "wifi.conf: port=%s is not understood", v); fclose(f); return -1; }
            struct link_port *q = &ports[nports++]; q->port = a; q->to = n == 6 ? t : a;
            for (int k = 0; k < 4; k++) q->ip[k] = n == 6 ? i[k] : 0;
        }
    }
    fclose(f);
    if (strlen(password) < 12) { LOGE(TAG, "wifi.conf: the password needs 12 to 63 characters"); return -1; }
    if (channel != 36 && channel != 40 && channel != 44 && channel != 48 && channel != 149 && channel != 153 && channel != 157 && channel != 161) { LOGE(TAG, "wifi.conf: channel 36-48 or 149-161"); return -1; }
    if (width != 20 && width != 40 && width != 80) { LOGE(TAG, "wifi.conf: width 20, 40 or 80"); return -1; }
    return 0;
}

/* ---- the link's two sides ---- */
/* The pty is opened non-blocking: a blocking write waits for room that BMW's PPP module makes only once the whole frame is there.
 * 100 ms without room: pppd is stuck or gone, its keep-alive will tell. */
static void to_ppp(void *u, const uint8_t *b, size_t n) {
    int tries = 0; (void)u;
    while (n && pty >= 0) {
        int w = write(pty, b, n);
        if (w > 0) { b += w; n -= w; tries = 0; } else if (++tries > 60) { pty_lost++; return; } else nap(1);
    }
}
/* what pppd sent, waiting up to 0.2 s: by a pulse, not select(), whose signal goes wrong with threads */
static int from_ppp(int chan, int con, uint8_t *b, size_t size) {
    struct sigevent ev; struct _pulse p; uint64_t t = 200000000; int n = read(pty, b, size);
    if (n > 0) return n;
    SIGEV_PULSE_INIT(&ev, con, SIGEV_PULSE_PRIO_INHERIT, _PULSE_CODE_MINAVAIL, 0);
    int r = ionotify(pty, _NOTIFY_ACTION_POLLARM, _NOTIFY_COND_INPUT, &ev);
    if (r < 0) { nap(5); return 0; }
    if (!(r & _NOTIFY_COND_INPUT)) { TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, 0, &t, 0); if (MsgReceivePulse(chan, &p, sizeof p, 0) == -1) return 0; }
    return read(pty, b, size);
}
static void to_wifi(void *u, const uint8_t *e, size_t n) { (void)u; radio_send(e, n); }
static void on_client(const uint8_t *mac) { pthread_mutex_lock(&link_lock); link_client(&L, mac); pthread_mutex_unlock(&link_lock); }
static void on_eth(const uint8_t *f, size_t n) { pthread_mutex_lock(&link_lock); link_from_wifi(&L, f, n, now_s()); pthread_mutex_unlock(&link_lock); }

/* ---- pppd ---- */
static int is_pppd(pid_t p) {                                  /* only ever end a pppd, never whoever has its number now */
    char path[40]; struct { procfs_debuginfo i; char more[256]; } d; int f, r;
    snprintf(path, sizeof path, "/proc/%d/as", (int)p);
    if ((f = open(path, O_RDONLY)) < 0) return 0;
    memset(&d, 0, sizeof d); r = devctl(f, DCMD_PROC_MAPDEBUG_BASE, &d, sizeof d - 1, 0); close(f);
    return r == EOK && strstr(d.i.path, "pppd") != 0;
}
static void end_pppd(pid_t p, int child) {
    for (int i = 0; i < 40 && is_pppd(p); i++) { if (!i) kill(p, SIGTERM); if (i == 25) kill(p, SIGKILL); nap(100); if (child) waitpid(p, 0, WNOHANG); }
}
static void end_old_pppd(void) {                               /* one a killed cicwifi left behind: it would keep the pty */
    FILE *f = fopen(PIDFILE, "r"); int p = 0;
    if (!f) return;
    if (fscanf(f, "%d", &p) == 1 && p > 1 && is_pppd(p)) { LOGI(TAG, "ending the pppd of an earlier run"); end_pppd(p, 0); }
    fclose(f); unlink(PIDFILE);
}
static pid_t start_pppd(const char *tty) {
    char *a[] = {pppd_path, (char *)tty, "115200", "nodetach", "noauth", "local", "nocrtscts", "nodefaultroute", "noproxyarp", "noccp", "novj", "lcp-echo-interval", "15",
                 "lcp-echo-failure", "8", "192.168.50.1:192.168.50.2", getenv("CICWIFI_DEBUG") ? "debug" : 0, 0};
    struct inheritance in; int nul = open("/dev/null", O_RDWR), fds[3] = {nul, 1, 1}; pid_t p; FILE *f;
    if (nul < 0) return -1;
    memset(&in, 0, sizeof in); in.flags = SPAWN_SETSIGDEF | SPAWN_SETGROUP; in.pgroup = SPAWN_NEWPGROUP; sigemptyset(&in.sigdefault); sigaddset(&in.sigdefault, SIGTERM); sigaddset(&in.sigdefault, SIGHUP);
    p = spawn(pppd_path, 3, fds, &in, a, environ); close(nul);
    if (p > 0 && (f = fopen(PIDFILE, "w"))) { fprintf(f, "%d\n", (int)p); fclose(f); }
    return p;
}
static int open_pty(char *tty) {                               /* the CIC has 8; telnet logins take them from the first on */
    char m[16]; int f;
    for (int i = 7; i >= 0; i--) { sprintf(m, "/dev/ptyp%d", i); if ((f = open(m, O_RDWR | O_NONBLOCK)) >= 0) { sprintf(tty, "/dev/ttyp%d", i); return f; } }
    return -1;
}
static void *ppp_main(void *arg) {
    uint8_t b[4096]; char tty[16]; pid_t p = -1; uint32_t tick = 0, alive = 0, started = 0, said = 0; int up = 0, wait_s = 1; int chan = ChannelCreate(0), con = ConnectAttach(0, 0, chan, _NTO_SIDE_CHANNEL, 0); (void)arg;
    while (!ppp_stop) {
        uint32_t t = now_s();
        if (p <= 0) {
            if (started && t < started + wait_s) { nap(200); continue; }
            int f = open_pty(tty); started = t;
            if (f < 0) { LOGE(TAG, "no free pty"); wait_s = 10; continue; }
            pthread_mutex_lock(&link_lock); pty = f; link_ppp_reset(&L); pthread_mutex_unlock(&link_lock);
            if ((p = start_pppd(tty)) <= 0) LOGE(TAG, "%s: %s", pppd_path, strerror(errno));
            up = 0;
        }
        int n = from_ppp(chan, con, b, sizeof b);
        pthread_mutex_lock(&link_lock);
        if (n > 0) link_from_ppp(&L, b, n, t);
        if (t >= tick + 2) { tick = t; link_ppp_tick(&L); }
        if (t >= alive + 4) { alive = t; link_keepalive(&L); }
        int u = L.ipcp_up == 3; struct link_stats st = L.st;
        pthread_mutex_unlock(&link_lock);
        if (u != up) { up = u; LOGI(TAG, "network interface %s", u ? "up: the CIC is 192.168.50.1" : "down"); if (u) wait_s = 1; }
        if (t >= said + 60) { said = t; LOGI(TAG, "passed on: %u to the CIC, %u to the device; blocked %u (last: protocol %u, port %u); lost at the pty %u, bad frames %u", st.to_cic, st.to_client, st.blocked, st.last_proto, st.last_blocked, pty_lost, st.bad_frames); }
        if (p <= 0 || waitpid(p, 0, WNOHANG) == p) {
            if (p > 0) LOGW(TAG, "pppd ended, a new one in %d s", wait_s);
            p = -1; started = t; pthread_mutex_lock(&link_lock); close(pty); pty = -1; link_ppp_reset(&L); pthread_mutex_unlock(&link_lock);
            unlink(PIDFILE); if ((wait_s *= 2) > 60) wait_s = 60;
        }
    }
    if (p > 0) { end_pppd(p, 1); unlink(PIDFILE); }
    ConnectDetach(con); ChannelDestroy(chan);
    pthread_mutex_lock(&link_lock); if (pty >= 0) close(pty); pty = -1; link_ppp_reset(&L); pthread_mutex_unlock(&link_lock);
    return 0;
}

static void on_term(int s) { (void)s; stop_all = 1; }
int main(int n, char **v) {
    struct sched_param sp; int pol; struct link_cfg lc; struct radio_cfg rc; pthread_t th; int said = 0;
    if (n != 2) { fprintf(stderr, "usage: cicwifi DIR\n"); return 2; }
    setvbuf(stdout, 0, _IOLBF, 0); dup2(1, 2); setvbuf(stderr, 0, _IOLBF, 0);
    snprintf(dir, sizeof dir, "%s", v[1]);
    pthread_getschedparam(pthread_self(), &pol, &sp);
    if (sp.sched_priority > 10) { sp.sched_priority = 10; pthread_setschedparam(pthread_self(), pol, &sp); }
    signal(SIGTERM, on_term); signal(SIGINT, on_term); signal(SIGHUP, on_term); signal(SIGPIPE, SIG_IGN);
    if (conf()) return 1;
    if (seed()) { LOGE(TAG, "%s/seed is missing or cannot be replaced: no safe keys, so no Wi-Fi", dir); return 1; }
    end_old_pppd();
    memset(&lc, 0, sizeof lc); memcpy(lc.ports, ports, sizeof ports); lc.nports = nports; lc.to_wifi = to_wifi; lc.to_ppp = to_ppp;
    memset(&rc, 0, sizeof rc); rc.dir = dir; rc.ssid = ssid; rc.password = password; rc.channel = channel; rc.width = width; rc.stop = &stop_all;
    rc.client = on_client; rc.eth = on_eth; rc.random = random_bytes;
    LOGI(TAG, "started: %d open port%s", nports, nports == 1 ? "" : "s");
    while (!stop_all) {
        if (radio_open(&rc, lc.mac)) { if (!said++) LOGI(TAG, "waiting for the Wi-Fi stick"); for (int i = 0; i < 20 && !stop_all; i++) nap(100); continue; }
        said = 0; link_init(&L, &lc); ppp_stop = 0;
        if (pthread_create(&th, 0, ppp_main, 0)) { LOGE(TAG, "no thread"); radio_close(); return 1; }
        radio_run();
        ppp_stop = 1; pthread_join(th, 0); radio_close();
    }
    LOGI(TAG, "ended"); return 0;
}
