/* six.c -- the smallest program with IPv6 at the Wi-Fi driver's entrance, for tests and as an example (README.md "For apps"):
 *
 *   six [PORT | -PORT]...      asks for IPv6, opens (or closes again) these ports one after the other, then until it is ended:
 *                              answers pings; sends back what comes by UDP, mDNS to the group; says yes to a TCP connection and ends it;
 *                              and asks each address it hears of for the first time: who has you? are you there (ping)?
 *   six flood N [PORT]...      sends N UDP packets of 1400 bytes to the first address it hears of; large ones that come are only
 *                              counted, and told at the next ping
 *   six bad                    writes something that is no record: the driver closes the socket
 *
 * It is no IPv6 stack: every packet is answered from the packet itself.  Says what happens, one line each. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

static int S; static uint8_t MAC[6], IP[16], known[16][16]; static unsigned nknown, flood, count, counted; static struct timespec first, last;

static unsigned get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void put16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static int all(uint8_t *p, int n) { while (n > 0) { int k = read(S, p, n); if (k <= 0) return -1; p += k; n -= k; } return 0; }
static void record(char kind, const uint8_t *p, unsigned n)
{
    uint8_t b[3 + 1514]; int k, at = 0;
    put16(b, n + 1); b[2] = kind; memcpy(b + 3, p, n);
    for (n += 3; at < (int)n; at += k) if ((k = write(S, b + at, n - at)) <= 0) { printf("the driver has closed it\n"); exit(1); }
}
static const char *text(const uint8_t *ip) { static char t[60]; snprintf(t, sizeof t, "%x:%x:%x:%x:%x:%x:%x:%x", get16(ip), get16(ip + 2), get16(ip + 4), get16(ip + 6), get16(ip + 8), get16(ip + 10), get16(ip + 12), get16(ip + 14)); return t; }
static void sum(uint8_t *ip, unsigned at)       /* the check sum of what follows the IPv6 header, into its byte AT */
{
    unsigned n = get16(ip + 4), i; uint32_t s = n + ip[6];
    put16(ip + 40 + at, 0);
    for (i = 8; i < 40 + n; i++) s += i & 1 ? ip[i] : ip[i] << 8;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    put16(ip + 40 + at, ~s & 0xffff ? ~s : 0xffff);
}
static void packet(const uint8_t *to_mac, const uint8_t *to, unsigned next, const uint8_t *q, unsigned n, unsigned sum_at)
{
    uint8_t e[1514];
    memcpy(e, to_mac, 6); memcpy(e + 6, MAC, 6); put16(e + 12, 0x86dd);
    memset(e + 14, 0, 8); e[14] = 0x60; put16(e + 18, n); e[20] = next; e[21] = 255;
    memcpy(e + 22, IP, 16); memcpy(e + 38, to, 16); memcpy(e + 54, q, n); sum(e + 14, sum_at);
    record('F', e, 54 + n);
}
static void meet(const uint8_t *mac, const uint8_t *ip)         /* an address for the first time */
{
    uint8_t q[1408], g[16] = { 0xff, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0xff }, gm[6] = { 0x33, 0x33, 0xff }; unsigned i; clock_t t0;
    for (i = 0; i < nknown; i++) if (!memcmp(known[i], ip, 16)) return;
    if (nknown == 16) return;
    memcpy(known[nknown++], ip, 16); printf("new address %s\n", text(ip));
    memcpy(g + 13, ip + 13, 3); memcpy(gm + 3, ip + 13, 3);
    memset(q, 0, sizeof q); q[0] = 135; memcpy(q + 8, ip, 16); q[24] = 1; q[25] = 1; memcpy(q + 26, MAC, 6); packet(gm, g, 58, q, 32, 2);
    memset(q, 0, 64); q[0] = 128; q[5] = nknown; packet(mac, ip, 58, q, 16, 2);
    if (!flood) return;
    memset(q, 0x55, sizeof q); put16(q, 9000); put16(q + 2, 9); put16(q + 4, sizeof q);
    for (t0 = time(NULL), i = 0; i < flood; i++) packet(mac, ip, 17, q, sizeof q, 6);
    printf("flood: %u packets written in %u s\n", flood, (unsigned)(time(NULL) - t0)); flood = 0;
}
static void frame(uint8_t *e, unsigned n)
{
    uint8_t *ip = e + 14, *q = ip + 40, from[16], mac[6], t[20], p[2]; unsigned len = get16(ip + 4);
    if (n < 54 || 54 + len > n) { printf("a bad frame from the driver\n"); return; }
    memcpy(from, ip + 8, 16); memcpy(mac, e + 6, 6);
    if (ip[6] == 58 && q[0] == 136) { printf("who has %s: answered, %02x:%02x:%02x:%02x:%02x:%02x\n", text(q + 8), q[26], q[27], q[28], q[29], q[30], q[31]); return; }
    if (ip[6] == 58 && q[0] == 129) { printf("ping to %s: answered\n", text(from)); return; }
    if (count && ip[6] == 17 && len > 1000) { clock_gettime(CLOCK_MONOTONIC, &last); if (!counted++) first = last; return; }
    if (counted && ip[6] == 58) {
        double s = (last.tv_sec - first.tv_sec) + (last.tv_nsec - first.tv_nsec) / 1e9;
        printf("received: %u packets of 1400 bytes in %.1f s, %.2f Mbit/s\n", counted, s, s > 0 ? counted * 1462 * 8 / s / 1e6 : 0.0); counted = 0;
    }
    if (ip[6] == 58 && q[0] == 128) { printf("ping from %s\n", text(from)); q[0] = 129; packet(mac, from, 58, q, len, 2); }
    else if (ip[6] == 17) {
        memcpy(p, q, 2); memcpy(q, q + 2, 2); memcpy(q + 2, p, 2);
        printf("UDP to %u%s, %u bytes\n", get16(q), ip[24] == 0xff ? " of the group" : "", len - 8);
        if (ip[24] == 0xff) packet((const uint8_t *)"\x33\x33\x00\x00\x00\xfb", ip + 24, 17, q, len, 6); else packet(mac, from, 17, q, len, 6);
    } else if (ip[6] == 6) {
        printf("TCP to %u, %s\n", get16(q + 2), q[13] & 2 ? "a new connection" : q[13] & 4 ? "ended" : "goes on");
        if (!(q[13] & 2)) return;
        memset(t, 0, 20); memcpy(t, q + 2, 2); memcpy(t + 2, q, 2); memcpy(t + 8, q + 4, 4); t[4] = 1; if (!++t[11] && !++t[10] && !++t[9]) t[8]++;
        t[12] = 0x50; t[13] = 0x12; t[14] = 0x20; packet(mac, from, 6, t, 20, 16);
    }
    meet(mac, from);
}
int main(int argc, char **argv)
{
    struct sockaddr_un u; char l[100]; unsigned m[6], n = 0, i; uint8_t b[1600]; int a;
    setvbuf(stdout, NULL, _IOLBF, 0);
    memset(&u, 0, sizeof u); u.sun_family = AF_LOCAL; strcpy(u.sun_path, "/dev/shmem/wifi"); u.sun_len = SUN_LEN(&u);
    if ((S = socket(AF_LOCAL, SOCK_STREAM, 0)) < 0 || connect(S, (struct sockaddr *)&u, sizeof u)) { perror(u.sun_path); return 1; }
    write(S, "frames ipv6\n", 12);
    while (n < sizeof l - 1 && read(S, l + n, 1) == 1 && l[n] != '\n') n++;
    l[n] = 0; printf("%s\n", l);
    if (sscanf(l, "ok %x:%x:%x:%x:%x:%x", m, m + 1, m + 2, m + 3, m + 4, m + 5) != 6) return 1;
    for (i = 0; i < 6; i++) MAC[i] = m[i];
    IP[0] = 0xfe; IP[1] = 0x80; memcpy(IP + 8, MAC, 3); IP[8] ^= 2; IP[11] = 0xff; IP[12] = 0xfe; memcpy(IP + 13, MAC + 3, 3);
    a = 1;
    if (argc == 2 && !strcmp(argv[1], "bad")) { write(S, "\0\0\0\0", 4); a = 2; }
    if (argc >= 3 && !strcmp(argv[1], "flood")) { count = flood = atoi(argv[2]); a = 3; }
    for (; a < argc; a++) { uint8_t p[2]; put16(p, abs(atoi(argv[a]))); record(atoi(argv[a]) < 0 ? 'C' : 'O', p, 2); }
    while (!all(b, 2)) {
        n = get16(b); if (!n || n > 1515 || all(b, n)) break;
        switch (b[0]) {
        case 'F': frame(b + 1, n - 1); break;
        case 'O': printf("port %u: %s\n", get16(b + 1), b[3] ? "open" : "refused"); break;
        case 'J': case 'L': printf("%s %02x:%02x:%02x:%02x:%02x:%02x\n", b[0] == 'J' ? "here" : "gone", b[1], b[2], b[3], b[4], b[5], b[6]); break;
        default: printf("a record of another kind\n");
        }
    }
    printf("the driver has closed it\n");
    return 1;
}
