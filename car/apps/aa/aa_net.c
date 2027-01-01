/* aa_net.c -- Android Auto over the CIC's own Wi-Fi (car/apps/wifi): one TCP connection in place of the USB cable.  Compiled into
 * libcicaa beside aa_usb_qnx.c (wireless.patch), which asks here while it waits for a phone on the cable.  The cable goes first, always: with a
 * phone on it nobody is let in here (aa_net_hold), and one that is plugged in during a session on Wi-Fi takes it over (naad).  A phone that
 * knocks during a session is turned away at once.
 *
 * Listens on 192.168.50.1 only (the Wi-Fi app's address: not on the cable network) and only with wireless = on in naa.conf.
 * While it listens and no session runs, /dev/shmem/aa-wireless says "PORT PID": cicbt (car/bluetooth) then tells phones about it. */
#include "aap_paths.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include "aa_net.h"

#ifndef AA_NET_ADDR             /* the tests on this computer use another */
#define AA_NET_ADDR "192.168.50.1"
#endif
#define PORT     5288
#ifndef NOTE
#define NOTE     "/dev/shmem/aa-wireless"
#endif
#define QUIET_S  15             /* the phone answers our pings: nothing at all for this long = it is out of reach */
#define SEND_S   10

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;      /* guards ls, waiting, session */
static int ls = -1, waiting, session, noted, held;
static int fd = -1;                                         /* the session's connection: worker thread only */
static aa_log_fn LG;
static long heard;

static long now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long)t.tv_sec; }

static void note(int on)
{
    char b[40]; int f, n;
    if (on == noted) return;
    noted = on;
    if (!on) { unlink(NOTE); return; }
    n = sprintf(b, "%d %d\n", PORT, (int)getpid());
    if ((f = open(NOTE, O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) { write(f, b, (size_t)n); close(f); }
}

static void stop_listening(void) { if (ls >= 0) close(ls); ls = -1; note(0); }

static int listening(void)      /* mx held */
{
    static long next;
    struct sockaddr_in a; int one = 1, s;
    if (access(AAP_DIR "/wireless.on", F_OK)) { stop_listening(); return 0; }
    if (ls >= 0) return 1;
    if (now_s() < next) return 0;
    next = now_s() + 3;         /* the Wi-Fi app may not have its address yet */
    if ((s = socket(AF_INET, SOCK_STREAM, 0)) < 0) return 0;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(PORT); a.sin_addr.s_addr = inet_addr(AA_NET_ADDR);
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 1)) { close(s); return 0; }
    fcntl(s, F_SETFD, FD_CLOEXEC);
    ls = s;
    return 1;
}
static int pending(int ms)      /* somebody knocks */
{
    fd_set r; struct timeval tv;
    if (ls < 0) return 0;
    FD_ZERO(&r); FD_SET(ls, &r); tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
    return select(ls + 1, &r, 0, 0, &tv) > 0;
}

static int n_send(void *ctx, const unsigned char *b, int n)
{
    int done = 0; long end = now_s() + SEND_S;
    (void)ctx;
    while (done < n) {
        fd_set w; struct timeval tv; int k;
        FD_ZERO(&w); FD_SET(fd, &w); tv.tv_sec = 1; tv.tv_usec = 0;
        k = select(fd + 1, 0, &w, 0, &tv);
        if (k < 0 && errno != EINTR) return -1;
        if (k > 0) {
            k = (int)send(fd, b + done, (size_t)(n - done), 0);
            if (k > 0) { done += k; end = now_s() + SEND_S; continue; }
            if (k < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) { if (LG) LG("WIFI send: %s", strerror(errno)); return -1; }
        }
        if (now_s() >= end) { if (LG) LG("WIFI send: the phone takes nothing for %d s", SEND_S); return -1; }
    }
    return n;
}
static int n_recv(void *ctx, unsigned char *b, int n, int timeout_ms)
{
    fd_set r; struct timeval tv; int k;
    (void)ctx;
    FD_ZERO(&r); FD_SET(fd, &r); tv.tv_sec = timeout_ms / 1000; tv.tv_usec = (timeout_ms % 1000) * 1000;
    k = select(fd + 1, &r, 0, 0, &tv);
    if (k < 0) return errno == EINTR ? 0 : -1;
    if (!k) {
        if (now_s() - heard > QUIET_S) { if (LG) LG("WIFI nothing from the phone for %d s: out of reach", QUIET_S); return -1; }
        return 0;
    }
    k = (int)recv(fd, b, (size_t)n, 0);
    if (k < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    if (k <= 0) { if (LG) LG("WIFI the phone ended the connection%s%s", k ? ": " : "", k ? strerror(errno) : ""); return -1; }
    heard = now_s();
    return k;
}

/* the worker waits for a phone from now on (1), or no longer (0) */
void aa_net_wait(aa_log_fn lg, int on) { LG = lg; pthread_mutex_lock(&mx); waiting = on; if (on) { int l = listening(); session = 0; note(l && !held); } pthread_mutex_unlock(&mx); }

void aa_net_hold(int on) { pthread_mutex_lock(&mx); held = on; if (on) note(0); pthread_mutex_unlock(&mx); }       /* one that knocks meanwhile waits at the door: it is taken, or turned away when the cable has it */

/* worker, while it waits: up to ms for a phone on Wi-Fi.  1: there is one, *t is its connection */
int aa_net_take(aa_log_fn lg, aa_status_fn st, int ms, aa_transport_t *t)
{
    struct sockaddr_in a; socklen_t l = sizeof a; int one = 1, on, s = -1;
    pthread_mutex_lock(&mx); on = listening(); note(on); pthread_mutex_unlock(&mx);
    if (!on) { if (ms) { struct timespec z; z.tv_sec = ms / 1000; z.tv_nsec = (ms % 1000) * 1000000L; nanosleep(&z, 0); } return 0; }
    if (!pending(ms)) return 0;
    pthread_mutex_lock(&mx);
    if (ls >= 0) s = accept(ls, (struct sockaddr *)&a, &l);
    if (s >= 0) { waiting = 0; session = 1; note(0); }
    pthread_mutex_unlock(&mx);
    if (s < 0) return 0;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK); fcntl(s, F_SETFD, FD_CLOEXEC);
    fd = s; heard = now_s();
    lg("WIFI a phone connected (device %d)", (int)(ntohl(a.sin_addr.s_addr) & 0xff) - 1);
    st("AA: phone on Wi-Fi");
    t->ctx = 0; t->send = n_send; t->recv = n_recv;
    return 1;
}

void aa_net_session(void) { pthread_mutex_lock(&mx); waiting = 0; session = 1; held = 0; note(0); pthread_mutex_unlock(&mx); }       /* a phone on the cable has it */
void aa_net_close(void) { pthread_mutex_lock(&mx); if (fd >= 0) close(fd); fd = -1; waiting = 0; session = 0; held = 0; pthread_mutex_unlock(&mx); }
/* sessions on the cable in a row in which the phone did not even begin (stage 0 or 1 of 7) */
static int bad;
void aa_net_result(int stage) { if (stage < 0 || (stage > 1 && fd < 0)) bad = 0; else if (fd < 0) bad++; }      /* worker thread only, before aa_usb_close */
int aa_net_bad_cable(void) { return bad >= 2; }
int cicaa_on_wifi(void) { int r; pthread_mutex_lock(&mx); r = session && fd >= 0; pthread_mutex_unlock(&mx); return r; }
/* naad: another phone takes over (the user's choice, or one on the cable).  1: a session on Wi-Fi ran and ends now; one on the cable goes on */
int cicaa_wireless_drop(void) { int r; pthread_mutex_lock(&mx); if ((r = session && fd >= 0)) shutdown(fd, SHUT_RDWR); pthread_mutex_unlock(&mx); return r; }

/* naad, once a second.  1: a phone waits on Wi-Fi and no session runs: start one now.  want = 0: a session would not be started now */
int cicaa_wireless(int want)
{
    int r = 0, s;
    pthread_mutex_lock(&mx);
    if (!want) { if (!waiting && !session) stop_listening(); pthread_mutex_unlock(&mx); return 0; }
    if (!waiting && listening()) {
        if (session) { if (pending(0) && (s = accept(ls, 0, 0)) >= 0) { close(s); if (LG) LG("WIFI another phone: turned away, a session runs"); } }
        else { note(1); r = pending(0); }
    }
    pthread_mutex_unlock(&mx);
    return r;
}
