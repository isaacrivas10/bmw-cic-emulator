/* moip-relay.c -- the emulated CIC's diagnosis service (127.0.0.1:10200), carried to the Mac: moip-relay HOST PORT.  Bytes only, both ways;
 * what is let through, and to what, is decided there (emulator/cic/features/engine.py, `cic run --engine`).  One client at a time, as the app is. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
static int copy(int from, int to)
{
    char b[2048]; int n = recv(from, b, sizeof b, 0), g = 0, r;
    if (n <= 0) return 0;
    while (g < n) { if ((r = send(to, b + g, n - g, 0)) <= 0) return 0; g += r; }
    return 1;
}
int main(int argc, char **argv)
{
    struct sockaddr_in a, h; int l, s, m, one = 1, i;
    if (argc != 3) return 2;
    signal(SIGPIPE, SIG_IGN); signal(SIGHUP, SIG_IGN);
    { static char b[1024]; setvbuf(stdout, b, _IOLBF, sizeof b); }       /* whole lines: size 0 means unbuffered on QNX */
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; h = a; a.sin_port = htons(10200); a.sin_addr.s_addr = htonl(0x7f000001UL);
    h.sin_port = htons(atoi(argv[2])); h.sin_addr.s_addr = inet_addr(argv[1]);
    l = socket(AF_INET, SOCK_STREAM, 0); setsockopt(l, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof one);
    if (bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 4)) { perror("MOIP relay"); return 1; }
    printf("MOIP RELAY UP\n");
    while ((s = accept(l, 0, 0)) >= 0) {
        m = socket(AF_INET, SOCK_STREAM, 0);
        for (i = 0; i < 30 && connect(m, (struct sockaddr *)&h, sizeof h); i++) { close(m); sleep(1); m = socket(AF_INET, SOCK_STREAM, 0); }     /* the network comes up after the HMI */
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one); setsockopt(m, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
        while (i < 30) {
            fd_set r; FD_ZERO(&r); FD_SET(s, &r); FD_SET(m, &r);
            if (select((s > m ? s : m) + 1, &r, 0, 0, 0) <= 0 || (FD_ISSET(s, &r) && !copy(s, m)) || (FD_ISSET(m, &r) && !copy(m, s))) break;
        }
        close(m); close(s);
    }
    return 0;
}
