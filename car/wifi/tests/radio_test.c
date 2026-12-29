/* radio_test.c -- a radio for the emulator: the "client" is a program on the Mac (tests/client.py) over TCP, each Ethernet frame after its
 * length (2 bytes).  Only in cicwifi-test, never installed: it lets anyone in who reaches the port.   SPDX-License-Identifier: GPL-3.0-only */
#include "../radio.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include "cp_log.h"
static struct radio_cfg C; static int ls = -1, fd = -1; static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
int radio_open(const struct radio_cfg *c, uint8_t mac[6]) {
    struct sockaddr_in a; int on = 1; C = *c; memcpy(mac, "\2\1\2\3\4\5", 6); memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(7444);
    if ((ls = socket(AF_INET, SOCK_STREAM, 0)) < 0) return -1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 1)) { close(ls); return -1; }
    LOGI("radio", "test radio waits"); return 0;
}
static int all(uint8_t *b, size_t n) { while (n) { int r = recv(fd, b, n, 0); if (r <= 0) return -1; b += r; n -= r; } return 0; }
void radio_run(void) {
    static const uint8_t cl[6] = {2, 0x10, 0x20, 0x30, 0x40, 0x50}; uint8_t b[2000];
    while (!*C.stop) {
        fd_set s; struct timeval t = {0, 250000}; FD_ZERO(&s); FD_SET(ls, &s);
        if (select(ls + 1, &s, 0, 0, &t) <= 0) continue;
        int one = 1, n = accept(ls, 0, 0); if (n < 0) continue;
        setsockopt(n, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        pthread_mutex_lock(&m); fd = n; pthread_mutex_unlock(&m); C.client(cl);
        while (!*C.stop && !all(b, 2)) { size_t k = b[0] << 8 | b[1]; if (k > sizeof b || all(b, k)) break; C.eth(b, k); }
        C.client(0); pthread_mutex_lock(&m); close(fd); fd = -1; pthread_mutex_unlock(&m);
    }
}
void radio_send(const uint8_t *e, size_t n) { uint8_t h[2002]; if (n > 2000) return; h[0] = n >> 8; h[1] = n; memcpy(h + 2, e, n); pthread_mutex_lock(&m); if (fd >= 0) send(fd, h, n + 2, 0); pthread_mutex_unlock(&m); }
void radio_close(void) { if (ls >= 0) close(ls); ls = -1; }
