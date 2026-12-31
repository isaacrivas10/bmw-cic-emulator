/* radio_tcp.c -- TEST ONLY: in place of the stick, one TCP connection (port 7446) that carries the 802.11 frames.
 * tests/stations.py on the Mac plays the phones.  The program built with it (cicwlan-test) has no radio: never install it.
 *   to us:    2 bytes of length (high byte first), the frame
 *   from us:  2 bytes of length, 1 byte kind (0 frame, 1 beacon), the frame
 * A reader thread takes the bytes; like libusbdi's thread it only fills a queue and sends a pulse. */
#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#include <sys/neutrino.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include "../radio.h"

#define QN 64
static struct {
    int coid, ls, s;
    pthread_mutex_t mu;
    pthread_cond_t room;
    uint8_t q[QN][2400]; uint16_t qlen[QN]; unsigned head, n;
    int connected, gone;        /* set by the reader, read under mu */
    int up;                     /* main thread */
} T = { .mu = PTHREAD_MUTEX_INITIALIZER, .room = PTHREAD_COND_INITIALIZER, .s = -1 };

static int all(int fd, uint8_t *p, int n) { while (n > 0) { int k = read(fd, p, n); if (k <= 0) return -1; p += k; n -= k; } return 0; }

static void *reader(void *x)
{
    uint8_t h[2];
    static uint8_t f[65536];
    int one = 1, s;

    for (;;) {
        if ((s = accept(T.ls, NULL, NULL)) < 0) continue;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        pthread_mutex_lock(&T.mu); T.s = s; T.connected = 1; pthread_mutex_unlock(&T.mu);
        MsgSendPulse(T.coid, -1, PULSE_RADIO, 0);
        while (!all(s, h, 2)) {
            unsigned len = h[0] << 8 | h[1];
            if (all(s, f, len)) break;
            pthread_mutex_lock(&T.mu);
            while (T.n == QN) pthread_cond_wait(&T.room, &T.mu);       /* the test's sender waits; the main thread never does */
            if (len <= sizeof T.q[0]) { memcpy(T.q[(T.head + T.n) % QN], f, len); T.qlen[(T.head + T.n) % QN] = len; T.n++; }
            pthread_mutex_unlock(&T.mu);
            MsgSendPulse(T.coid, -1, PULSE_RADIO, 0);
        }
        pthread_mutex_lock(&T.mu); T.gone = 1; T.s = -1; pthread_mutex_unlock(&T.mu);
        MsgSendPulse(T.coid, -1, PULSE_RADIO, 0);
        close(s);
    }
    return NULL;
}

void radio_pulse(int value)
{
    static uint8_t f[2400];
    unsigned len;
    int c, g;

    for (;;) {
        pthread_mutex_lock(&T.mu);
        c = T.connected; g = T.gone; T.connected = T.gone = 0;
        len = 0;
        if (!c && !g && T.n) { len = T.qlen[T.head]; memcpy(f, T.q[T.head], len); T.head = (T.head + 1) % QN; T.n--; pthread_cond_signal(&T.room); }
        pthread_mutex_unlock(&T.mu);
        if (g && T.up) { T.up = 0; app_radio_down(); }
        if (c && !T.up) { T.up = 1; app_radio_up(); }
        if (!c && !g && !len) return;
        if (len && T.up) app_rx(f, len, 0);
    }
}

static int out(int kind, const uint8_t *frame, unsigned len)
{
    uint8_t b[3 + 2400];
    int s;
    if (len > 2400) return -1;
    pthread_mutex_lock(&T.mu); s = T.s; pthread_mutex_unlock(&T.mu);
    if (s < 0) return -1;
    b[0] = (len + 1) >> 8; b[1] = len + 1; b[2] = kind; memcpy(b + 3, frame, len);
    return write(s, b, 3 + len) == (int)(3 + len) ? 0 : -1;
}
int  radio_key(unsigned nr, const uint8_t mac[6], const uint8_t tk[16]) { return -1; }
int  radio_tx(const uint8_t *frame, unsigned len, int seal) { return T.up ? out(0, frame, len) : -1; }
void radio_flush(void) { }
void radio_report(char *out, unsigned size) { if (size) *out = 0; }
int  radio_room(void) { return 1; }
int  radio_beacon(const uint8_t *frame, unsigned len) { return T.up ? out(1, frame, len) : -1; }
void radio_tick(void) { }
void radio_debug(void) { }
void radio_shutdown(void) { }

int radio_setup(int coid)
{
    struct sockaddr_in a;
    pthread_t t;
    int one = 1;

    T.coid = coid;
    T.ls = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(T.ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(7446);
    if (bind(T.ls, (struct sockaddr *)&a, sizeof a) || listen(T.ls, 1)) { app_log("test radio: port 7446: %s", strerror(errno)); return -1; }
    (void)app_channel; (void)app_mac; (void)app_firmware;
    return pthread_create(&t, NULL, reader, NULL) ? -1 : 0;
}
