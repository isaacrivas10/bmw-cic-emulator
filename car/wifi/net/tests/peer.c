/* peer.c -- TEST ONLY: stands in for the driver process.  Never install it on a car: it has no radio and no password.
 *   cicnet-peer tcp PORT    frames to and from one TCP connection (2 bytes of length, high byte first, then the frame);
 *                           tests/clients.py on the Mac plays the phones.  Link up while a connection is there.
 *   cicnet-peer reflect     plays any number of devices itself: answers every ARP request and every ping, and sends
 *                           every UDP packet back to its sender.  For speed runs without the Mac.
 *   cicnet-peer abuse       calls the node the wrong way in every way we thought of and prints what came back.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <devctl.h>
#include <netinet/tcp.h>
#include "../cicnet.h"

static int node;

static int link_set(int up) { return devctl(node, CICNET_SET_LINK, &up, sizeof up, NULL); }

static int all(int fd, const unsigned char *p, int n)
{
    while (n > 0) {
        int k = write(fd, p, n);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; return -1; }
        p += k; n -= k;
    }
    return 0;
}

static void run_tcp(int port)
{
    static unsigned char in[70000], f[2 + CICNET_MAX];
    struct sockaddr_in a;
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1, s, have, n;

    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(port);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 1)) { perror("listen"); exit(1); }
    printf("peer: waiting on port %d\n", port); fflush(stdout);
    for (;;) {
        if ((s = accept(ls, NULL, NULL)) < 0) continue;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        printf("peer: connected, link up rc %d\n", link_set(1)); fflush(stdout);
        have = 0;
        for (;;) {
            fd_set r;
            FD_ZERO(&r); FD_SET(s, &r); FD_SET(node, &r);
            if (select((s > node ? s : node) + 1, &r, NULL, NULL, NULL) < 0) { if (errno == EINTR) continue; break; }
            if (FD_ISSET(node, &r)) {
                while ((n = read(node, f + 2, CICNET_MAX)) > 0) {
                    f[0] = n >> 8; f[1] = n;
                    if (all(s, f, n + 2)) goto gone;
                }
            }
            if (FD_ISSET(s, &r)) {
                int k = read(s, in + have, sizeof in - have), o = 0;
                if (k <= 0) break;
                have += k;
                while (have - o >= 2) {
                    int len = in[o] << 8 | in[o + 1];
                    if (have - o < 2 + len) break;
                    if (write(node, in + o + 2, len) < 0 && errno != EMSGSIZE) printf("peer: write %d: %s\n", len, strerror(errno));
                    o += 2 + len;                           /* handed on as it came, any length: the module must refuse */
                }
                memmove(in, in + o, have - o); have -= o;
            }
        }
gone:
        link_set(0); close(s);
        printf("peer: connection gone, link down\n"); fflush(stdout);
    }
}

static unsigned csum(const unsigned char *p, int n)
{
    unsigned s = 0;
    for (; n > 1; p += 2, n -= 2) s += p[0] << 8 | p[1];
    if (n) s += p[0] << 8;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return ~s & 0xffff;
}

static void swap(unsigned char *a, unsigned char *b, int n) { unsigned char t[8]; memcpy(t, a, n); memcpy(a, b, n); memcpy(b, t, n); }

static void run_reflect(void)
{
    static unsigned char f[CICNET_MAX];
    int n;

    printf("peer: reflect, link up rc %d\n", link_set(1)); fflush(stdout);
    for (;;) {
        fd_set r;
        FD_ZERO(&r); FD_SET(node, &r);
        if (select(node + 1, &r, NULL, NULL, NULL) < 0) continue;
        while ((n = read(node, f, sizeof f)) > 0) {
            if (n >= 42 && f[12] == 8 && f[13] == 6 && f[21] == 1) {            /* ARP request: the address asked for is here */
                unsigned char mac[6] = { 0x02, 0xc1, f[38], f[39], f[40], f[41] }, ip[4];
                memcpy(ip, f + 38, 4);
                memcpy(f, f + 6, 6); memcpy(f + 6, mac, 6); f[21] = 2;
                memcpy(f + 32, f + 22, 10); memcpy(f + 22, mac, 6); memcpy(f + 28, ip, 4);
            } else if (n >= 34 && f[12] == 8 && f[13] == 0 && (f[14] & 15) == 5) {
                swap(f, f + 6, 6); swap(f + 26, f + 30, 4);
                if (f[23] == 1 && n >= 42 && f[34] == 8) {                      /* ping */
                    f[34] = 0; f[36] = f[37] = 0;
                    { unsigned c = csum(f + 34, n - 34); f[36] = c >> 8; f[37] = c; }
                } else if (f[23] == 17 && n >= 42) swap(f + 34, f + 36, 2);     /* UDP: back to the sender, sums stay right */
                else continue;
            } else continue;
            write(node, f, n);
        }
    }
}

static void show(const char *what, int rc) { printf("%-44s rc %d %s\n", what, rc, rc < 0 ? strerror(errno) : ""); }

static void run_abuse(void)
{
    static unsigned char b[70000];
    struct cicnet_mac m;
    int up = 1, i, fd, r, big[64];

    memset(b, 0xff, sizeof b);
    show("write 60 bytes, link down", write(node, b, 60));
    show("second open for writing", open(CICNET_NODE, O_RDWR));
    show("link up", devctl(node, CICNET_SET_LINK, &up, sizeof up, NULL));
    show("link up, 1 byte of data", (r = devctl(node, CICNET_SET_LINK, &up, 1, NULL)) ? (errno = r, -1) : 0);
    show("unknown devctl", (r = devctl(node, __DIOT(_DCMD_MISC, 0x99, big), big, sizeof big, NULL)) ? (errno = r, -1) : 0);
    show("get mac", (r = devctl(node, CICNET_GET_MAC, &m, sizeof m, NULL)) ? (errno = r, -1) : 0);
    printf("mac %02x:%02x:%02x:%02x:%02x:%02x\n", m.mac[0], m.mac[1], m.mac[2], m.mac[3], m.mac[4], m.mac[5]);
    show("get mac, 2 bytes of room", (r = devctl(node, CICNET_GET_MAC, &m, 2, NULL)) ? (errno = r, -1) : 0);
    show("write 0", write(node, b, 0));
    show("write 1", write(node, b, 1));
    show("write 13", write(node, b, 13));
    show("write 14 (broadcast, type ffff)", write(node, b, 14));
    show("write 1514", write(node, b, 1514));
    show("write 1515", write(node, b, 1515));
    show("write 65535", write(node, b, 65535));
    show("write 70000", write(node, b, 70000));
    show("write from a bad address", write(node, (void *)4, 100));
    show("read, nothing there", read(node, b, 1514));
    show("read 0 bytes", read(node, b, 0));
    show("lseek", (int)lseek(node, 100, SEEK_SET));
    b[12] = 8; b[13] = 0; memset(b + 14, 0, 1500);                              /* IPv4 with nonsense inside */
    for (i = 0; i < 2000; i++) { b[14] = i; b[16] = i >> 3; b[17] = i * 7; b[23] = i; write(node, b, 14 + i % 1500); }
    show("2000 broken IPv4 frames written", 0);
    b[12] = 8; b[13] = 6; for (i = 0; i < 500; i++) { memset(b + 14, i, 60); write(node, b, 14 + i % 60); }
    show("500 broken ARP frames written", 0);
    for (i = 0; i < 300; i++) { fd = open(CICNET_NODE, O_RDONLY); if (fd < 0) break; if (i % 2) read(fd, b, 10); close(fd); }
    show("300 read-only opens", i == 300 ? 0 : -1);
    for (i = 0; i < 200; i++) { close(node); node = open(CICNET_NODE, O_RDWR | O_NONBLOCK); if (node < 0) break; link_set(1); write(node, b, 60); }
    show("200 times closed and opened again", node);
    printf("abuse done\n");
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    node = open(CICNET_NODE, O_RDWR | O_NONBLOCK);
    if (node < 0) { perror(CICNET_NODE); return 1; }
    if (argc > 2 && !strcmp(argv[1], "tcp")) run_tcp(atoi(argv[2]));
    else if (argc > 1 && !strcmp(argv[1], "reflect")) run_reflect();
    else if (argc > 1 && !strcmp(argv[1], "abuse")) run_abuse();
    else { fprintf(stderr, "cicnet-peer tcp PORT | reflect | abuse\n"); return 2; }
    return 0;
}
