/* sock.c -- TEST ONLY: ordinary sockets on the CIC, to send and count through the new interface.
 *   cnsock udpecho IP PORT COUNT SIZE    send COUNT datagrams, count the ones that come back (peer reflect)
 *   cnsock udpsend IP PORT COUNT SIZE    send only
 *   cnsock udpsink PORT SECONDS          count what arrives
 *   cnsock tcpsend IP PORT BYTES         connect out, send, close
 *   cnsock tcpsink PORT                  take one connection, count until it closes
 *   cnsock wifi "open PORT"               a program at the Wi-Fi driver's entrance: the port is open until it ends
 *   cnsock http PORT [WINDOW]            speed test for a phone: GET = 5 MB down, PUT (curl -T file) = up, answers with the speed
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static void http(int c)
{
    static char h[4096], buf[8192];
    int n, hl = 0;
    char *e = NULL, *p;
    long want, got;
    double t0;

    while (!e && hl < (int)sizeof h - 1 && (n = read(c, h + hl, sizeof h - 1 - hl)) > 0) { hl += n; h[hl] = 0; e = strstr(h, "\r\n\r\n"); }
    if (!e) return;
    t0 = now();
    if (!strncmp(h, "PUT ", 4)) {
        for (p = h; p < e && strncasecmp(p, "\r\ncontent-length:", 17); p++) ;
        want = p < e ? atol(p + 17) : 0;
        n = sprintf(buf, "HTTP/1.1 100 Continue\r\n\r\n"); write(c, buf, n);
        for (got = h + hl - (e + 4); got < want && (n = read(c, buf, sizeof buf)) > 0; got += n) ;
        t0 = now() - t0;
        n = sprintf(h, "up: %ld bytes in %.1f s = %.1f Mbit/s\n", got, t0, got * 8 / 1e6 / t0);
        printf("%s", h); fflush(stdout);
        n = sprintf(buf, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", n, h); write(c, buf, n);
        return;
    }
    want = 5000000;
    n = sprintf(buf, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %ld\r\nConnection: close\r\n\r\n", want); write(c, buf, n);
    memset(buf, 'x', sizeof buf);
    for (got = 0; got < want && (n = write(c, buf, want - got > (long)sizeof buf ? (long)sizeof buf : want - got)) > 0; got += n) ;
    t0 = now() - t0;
    printf("down: %ld bytes in %.1f s = %.1f Mbit/s\n", got, t0, got * 8 / 1e6 / t0); fflush(stdout);
}

int main(int argc, char **argv)
{
    static char buf[8192];
    struct sockaddr_in a;
    int s, i, n, one = 1;
    long total = 0, got = 0;
    double t0;

    if (argc < 3) return 2;
    if (!strcmp(argv[1], "wifi")) {                     /* at the Wi-Fi driver's entrance; stays until it is closed */
        struct sockaddr_un u; memset(&u, 0, sizeof u); u.sun_family = AF_LOCAL; strcpy(u.sun_path, "/dev/shmem/wifi"); u.sun_len = SUN_LEN(&u);
        if ((s = socket(AF_LOCAL, SOCK_STREAM, 0)) < 0 || connect(s, (struct sockaddr *)&u, sizeof u)) { perror("/dev/shmem/wifi"); return 1; }
        n = snprintf(buf, sizeof buf, "%s\n", argv[2]); send(s, buf, n, 0);
        while ((n = recv(s, buf, sizeof buf, 0)) > 0) write(1, buf, n);
        return 0;
    }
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
    if (!strcmp(argv[1], "http")) {
        int c;
        if (argc > 3) {                                 /* before listen(): the window is agreed when the connection opens */
            i = atoi(argv[3]);
            if (setsockopt(s, SOL_SOCKET, SO_SNDBUF, &i, sizeof i) || setsockopt(s, SOL_SOCKET, SO_RCVBUF, &i, sizeof i)) perror("window");
        }
        signal(SIGCHLD, SIG_IGN); signal(SIGPIPE, SIG_IGN);
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        a.sin_port = htons(atoi(argv[2]));
        if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 4)) { perror("listen"); return 1; }
        printf("http ready\n"); fflush(stdout);
        for (;;) {
            if ((c = accept(s, NULL, NULL)) < 0) continue;
            if (fork() == 0) { close(s); http(c); close(c); _exit(0); }
            close(c);
        }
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
