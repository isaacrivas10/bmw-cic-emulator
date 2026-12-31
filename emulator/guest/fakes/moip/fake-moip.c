/* fake-moip.c -- the CIC's diagnosis service on 127.0.0.1:10200 with four control units of an F-series car, as tests/car_sim.py: what
 * car/apps/car needs; `fake-moip e60`: the two of an E60 535d, which speak KWP2000 (numbers and answers as BMW's d62m57a0.prg).  The engine's values move.  Started by `cic test car`.  Prints every request but the reads of the lists and blocks ("MOIP REQ unit bytes") on stdout.  One client at a time. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <math.h>
#include <time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
static const struct { unsigned char a, id[3], n, dtc[12]; } U[] = {
    { 0x12, { 0x0f, 0x10, 0x90 }, 2, { 0x02, 0x12, 0x01, 0x2c, 0x02, 0x12, 0x04, 0x2f } }, { 0x10, { 0x0f, 0x11, 0x90 }, 0, { 0 } },
    { 0x40, { 0x0f, 0x0a, 0x00 }, 1, { 0x93, 0x0a, 0x11, 0x28 } }, { 0x60, { 0x0f, 0x0b, 0x00 }, 0, { 0 } } };
/* the engine's numbers: 2 bytes, or 1 */
static int number(unsigned did, unsigned char *o)
{
    struct timespec t; double s; int v, n = 2;
    clock_gettime(CLOCK_MONOTONIC, &t); s = t.tv_sec % 10000 + t.tv_nsec / 1e9;
    switch (did) {
    case 0x4201: v = 11457; break; case 0x4202: v = (int)(16500 + 6000 * sin(s / 4)); break; case 0x4402: v = 1043; break; case 0x586A: v = 127; n = 1; break;
    case 0x4807: v = (int)(3900 + 3100 * sin(s / 5)); break; case 0x4300: v = 192; n = 1; break; case 0x4200: v = 105; n = 1; break;
    case 0x4A4B: v = (int)(120 + 100 * sin(s / 4)); n = 1; break; case 0x583B: v = 38; n = 1; break; case 0x5881: v = 1 + t.tv_sec / 6 % 6; n = 1; break; case 0x58AC: v = 24; n = 1; break; default: return 0;
    }
    if (n == 2) { o[0] = v >> 8; o[1] = v; } else o[0] = v;
    return n;
}
/* the E60's: two bytes each */
static int diesel(unsigned did)
{
    struct timespec t; double s; clock_gettime(CLOCK_MONOTONIC, &t); s = t.tv_sec % 10000 + t.tv_nsec / 1e9;
    switch (did) {
    case 0x009E: return (int)(20000 + 14000 * sin(s / 5)); case 0x0091: return (int)(16000 + 8000 * sin(s / 4)); case 0x008B: return 8000; case 0x00C1: return 8800; case 0x0095: return 8500;
    case 0x0093: return 5709; case 0x00AD: return 5000; case 0x00AE: return 6000; case 0x00DF: return 40960; case 0x0097: return 26000; case 0x00E5: return 32000;
    case 0x00F2: return (int)(13107 + 2600 * sin(s / 3)); case 0x00FE: return 840; default: return -1;
    }
}
static int kwp(const unsigned char *q, int n, int u, unsigned char *r)       /* 0: refused */
{
    int i, m = 2, v;
    if (n == 2 && q[0] == 0x1a && q[1] == 0x80) { memset(r, 0, 34); r[0] = 0x5a; r[1] = 0x80; r[11] = u ? 0x10 : 0x50; r[12] = u ? 0x30 : 0x4c; r[13] = u ? 0x31 : 0x53; return 34; }
    if (q[0] == 0x18) { r[0] = 0x58; r[1] = !u; r[2] = 0x42; r[3] = 0x32; r[4] = 0x64; return u ? 2 : 5; }
    if (!u && n == 3 && q[0] == 0x22 && q[1] == 0x40 && q[2] == 0x23) { memset(r, 0x11, 44); r[0] = 0x62; r[1] = 0x40; r[2] = 0x23; r[3] = 90; r[4] = 0x8d; r[20] = 210; return 44; }     /* the battery sensor */
    if (u || q[0] != 0x2c || q[1] != 0x10 || n < 4) return 0;
    r[0] = 0x6c; r[1] = 0x10;
    for (i = 2; i + 1 < n; i += 2) { if ((v = diesel(q[i] << 8 | q[i + 1])) < 0) return 0; r[m++] = v >> 8; r[m++] = v; }
    return m;
}
static unsigned list_[2][8]; static int listed[2];
/* the engine's answer to 22 and 2C, 0: refused */
static int engine(const unsigned char *q, int n, unsigned char *r)
{
    int i, k, m; unsigned did;
    memcpy(r, q, 4); r[0] += 0x40;
    if (q[0] == 0x22 && n == 3) {
        did = q[1] << 8 | q[2];
        if (did == 0x402b || did == 0x403b) { memset(r + 3, 0x11, 40); if (did == 0x402b) { r[7] = 0x09; r[8] = 0x4c; } else { r[3] = 90; r[10] = 72; } return 43; }      /* the battery sensor */
        if (did != 0xf302 && did != 0xf303) return (k = number(did, r + 3)) ? 3 + k : 0;
        for (i = 0, m = 3, k = did & 1; i < listed[k]; i++) m += number(list_[k][i], r + m);
        return m > 3 ? m : 0;
    }
    if (q[0] != 0x2c || q[2] != 0xf3) return 0;
    k = q[3] & 1;
    if (q[1] == 3) listed[k] = 0; else for (i = 4; i + 3 < n && listed[k] < 8; i += 4) { did = q[i] << 8 | q[i + 1]; if (number(did, r + 8) != q[i + 3]) return 0; list_[k][listed[k]++] = did; }
    return 4;
}
static int all(int s, unsigned char *b, int n) { int g = 0, r; while (g < n) { if ((r = recv(s, b + g, n - g, 0)) <= 0) return 0; g += r; } return 1; }
static void answer(int s, unsigned tester, unsigned char u, const unsigned char *a, int n)
{
    unsigned char o[64] = { 0, 0, 2, 0xdb, 0, 0, 6, 0, 0, 0x50, 0x0c, 0 };
    o[1] = 14 + n; o[7] = tester; o[12] = u; o[13] = tester; memcpy(o + 14, a, n); send(s, o, 14 + n, 0);
}
int main(int argc, char **argv)
{
    static const unsigned char hello[] = { 0, 8, 6, 0xdb, 0, 1, 0, 2, 0, 4, 3, 4, 0, 20, 2, 0xdb, 0, 0, 2, 0, 10, 1, 12, 0, 0, 0, 6, 0xf7, 0, 0, 6, 0xfa };
    int e60 = argc > 1 && !strcmp(argv[1], "e60"); struct sockaddr_in a; int l = socket(AF_INET, SOCK_STREAM, 0), one = 1, s, n; unsigned i, k; unsigned char b[600], r[64];
    signal(SIGPIPE, SIG_IGN); signal(SIGHUP, SIG_IGN);
    { static char b[1024]; setvbuf(stdout, b, _IOLBF, sizeof b); }       /* whole lines: size 0 means unbuffered on QNX */
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(10200); a.sin_addr.s_addr = htonl(0x7f000001UL);
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof one);
    if (bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 4)) { perror("MOIP"); return 1; }
    printf("MOIP UP\n");
    while ((s = accept(l, 0, 0)) >= 0) {
        while (all(s, b, 2) && (n = b[0] << 8 | b[1]) >= 4 && n <= (int)sizeof b && all(s, b + 2, n - 2)) {
            if (b[2] == 6) send(s, hello, sizeof hello, 0);
            if (b[2] != 2 || b[6] != 6 || b[9] != 0x50 || n < 15) continue;
            if ((b[14] == 0x22 && (b[15] == 0xf3 || (b[15] == 0x40 && n == 17))) || (b[14] == 0x2c && b[15] == 0x10 && n > 18)) ; else {
            printf("MOIP REQ %02X", b[13]); for (i = 14; i < (unsigned)n; i++) printf(" %02X", b[i]); printf("\n"); }
            for (i = 0; e60 && i < 2; i++) {
                static const unsigned char at[2] = { 0x12, 0x40 }; int group = b[13] == 0xdf || b[13] == 0xef;
                if (!group && b[13] != at[i]) continue;
                if (!(k = kwp(b + 14, n - 14, i, r))) { if (group) continue; r[0] = 0x7f; r[1] = b[14]; r[2] = 0x11; k = 3; }
                answer(s, b[12], at[i], r, k);
            }
            for (i = 0; !e60 && i < sizeof U / sizeof U[0]; i++) {
                int group = b[13] == 0xdf || b[13] == 0xef;
                if (!group && b[13] != U[i].a) continue;
                if (n == 17 && b[14] == 0x22 && b[15] == 0xf1 && b[16] == 0x50) { r[0] = 0x62; r[1] = 0xf1; r[2] = 0x50; memcpy(r + 3, U[i].id, 3); k = 6; }
                else if (b[14] == 0x19 && b[15] == 2) { r[0] = 0x59; r[1] = 2; r[2] = 0xff; memcpy(r + 3, U[i].dtc, 4 * U[i].n); k = 3 + 4 * U[i].n; }
                else if (b[13] == 0x12 && (k = engine(b + 14, n - 14, r)) != 0) ;
                else { if (group) continue; r[0] = 0x7f; r[1] = b[14]; r[2] = 0x11; k = 3; }
                answer(s, b[12], U[i].a, r, k);
            }
        }
        close(s);
    }
    return 0;
}
