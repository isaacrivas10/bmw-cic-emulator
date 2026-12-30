/* sock.c -- TEST ONLY: ordinary sockets on the CIC, to send and count through the new interface.
 *   cnsock udpecho IP PORT COUNT SIZE    send COUNT datagrams, count the ones that come back (peer reflect)
 *   cnsock udpsend IP PORT COUNT SIZE    send only
 *   cnsock udpsink PORT SECONDS          count what arrives
 *   cnsock tcpsend IP PORT BYTES         connect out, send, close
 *   cnsock tcpsink PORT                  take one connection, count until it closes
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int argc, char **argv)
{
    static char buf[8192];
    struct sockaddr_in a;
    int s, i, n, one = 1;
    long total = 0, got = 0;
    double t0;

    if (argc < 3) return 2;
    memset(&a, 0, sizeof a); a.sin_family = AF_INET;
    memset(buf, 'x', sizeof buf);
    if (!strncmp(argv[1], "udp", 3)) {
        s = socket(AF_INET, SOCK_DGRAM, 0);
        if (!strcmp(argv[1], "udpsink")) {
            a.sin_port = htons(atoi(argv[2]));
            if (bind(s, (struct sockaddr *)&a, sizeof a)) { perror("bind"); return 1; }
            printf("udpsink ready\n"); fflush(stdout);
            t0 = now();
            for (;;) {
                fd_set r; struct timeval tv = { 1, 0 };
                if (now() - t0 > atoi(argv[3])) break;
                FD_ZERO(&r); FD_SET(s, &r);
                if (select(s + 1, &r, NULL, NULL, &tv) > 0 && (n = recv(s, buf, sizeof buf, 0)) > 0) { got++; total += n; }
            }
            printf("udpsink: %ld datagrams, %ld bytes\n", got, total);
            return 0;
        }
        if (argc < 6) return 2;
        a.sin_addr.s_addr = inet_addr(argv[2]); a.sin_port = htons(atoi(argv[3]));
        n = atoi(argv[5]);
        t0 = now();
        for (i = 0; i < atoi(argv[4]); i++) {
            if (sendto(s, buf, n, 0, (struct sockaddr *)&a, sizeof a) == n) total++;
            if (argv[1][3] == 'e') {                                    /* one out, one back: the round trip */
                fd_set r; struct timeval tv = { 0, 200000 };
                FD_ZERO(&r); FD_SET(s, &r);
                if (select(s + 1, &r, NULL, NULL, &tv) > 0 && recv(s, buf, sizeof buf, 0) == n) got++;
            }
        }
        printf("%s: sent %ld of %d, back %ld, %d bytes each, %.2f s\n", argv[1], total, i, got, n, now() - t0);
        return 0;
    }
    s = socket(AF_INET, SOCK_STREAM, 0);
    if (!strcmp(argv[1], "tcpsend") && argc >= 5) {
        long want = atol(argv[4]);
        a.sin_addr.s_addr = inet_addr(argv[2]); a.sin_port = htons(atoi(argv[3]));
        t0 = now();
        if (connect(s, (struct sockaddr *)&a, sizeof a)) { perror("connect"); return 1; }
        while (total < want) {
            n = write(s, buf, want - total > (long)sizeof buf ? (long)sizeof buf : want - total);
            if (n <= 0) { perror("write"); break; }
            total += n;
        }
        close(s);
        printf("tcpsend: %ld bytes, %.2f s\n", total, now() - t0);
        return 0;
    }
    if (!strcmp(argv[1], "tcpsink")) {
        int c;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        a.sin_port = htons(atoi(argv[2]));
        if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 4)) { perror("listen"); return 1; }
        printf("tcpsink ready\n"); fflush(stdout);
        c = accept(s, NULL, NULL);
        t0 = now();
        while ((n = read(c, buf, sizeof buf)) > 0) total += n;
        printf("tcpsink: %ld bytes, %.2f s\n", total, now() - t0);
        return 0;
    }
    return 2;
}
