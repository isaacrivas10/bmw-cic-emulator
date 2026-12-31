/* units.c -- see units.h, docs/car-data.md "The car's units" */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include "live.h"
#include "units.h"
#ifndef TRACE_PORT
#define TRACE_PORT 7331
#endif
Value V[NV]; int units_gen, engine_now;
static double mul_[NV], add_[NV];

static void as(int i, const char *unit, double mul, double add, int dec, double round)
{
    Value *v = &V[i]; double lo = v->lo, hi = v->hi, warn = v->warn;
    mul_[i] = mul; add_[i] = add; v->unit = unit; v->dec = dec; v->warn = warn ? warn * mul + add : 0;
    v->lo = floor((lo * mul + add) / round + 1e-6) * round; v->hi = ceil((hi * mul + add) / round - 1e-6) * round;       /* a scale with round ends */
}
void units_set(const Units *u)
{
    int i;
    for (i = 0; i < NV; i++) {
        const char *b = BASE[i].unit; double bar = !strcmp(b, "hPa") ? 0.001 : !strcmp(BASE[i].key, "boost") || !strcmp(BASE[i].key, "target") ? 1 : 0;          /* brake and rail stay in bar (user) */
        const Read *r = &ENGINES[engine_now].r[i];
        V[i] = BASE[i]; mul_[i] = 1; add_[i] = 0;
        if (r->hi) { V[i].lo = r->lo; V[i].hi = r->hi; V[i].warn = r->warn; }
        if (!strcmp(b, "\177C") && u->temp == 2) as(i, "\177F", 1.8, 32, BASE[i].dec, 10);
        else if (!strcmp(b, "km/h") && u->dist == 2) as(i, "mph", 0.62137119, 0, 0, 20);
        else if (bar && u->press == 1) as(i, "bar", bar, 0, 2, 0.2);
        else if (bar && u->press == 2) as(i, "kPa", bar * 100, 0, 0, 20);
        else if (bar && u->press == 3) as(i, "psi", bar * 14.5037738, 0, 1, 2);
        else if (!strcmp(b, "PS") && u->power == 1) as(i, "kW", 0.73549875, 0, 0, 50);
        else if (!strcmp(b, "PS") && u->power == 2) as(i, "hp", 0.98632007, 0, 0, 50);
        else if (!strcmp(b, "Nm") && u->torque == 2) as(i, "lb-ft", 0.73756215, 0, 0, 50);
    }
    units_gen++;
}
int offered(int v) { return ENGINES[engine_now].r[v].did != 0; }
unsigned long long offered_bits(void) { unsigned long long b = 0; int i; for (i = 0; i < NV; i++) if (offered(i)) b |= 1ULL << i; return b; }
double shown(int v, double x) { return x <= NOVAL / 2 ? x : x * mul_[v] + add_[v]; }

/* BMW's registry reg_hu: a block C0 3C, 32 bytes long, of eight numbers: language, date, time, temperature, distance, consumption, pressure, fuel.  Written in turn into .0 and .1 */
int units_file(const char *dir, Units *u)
{
    static unsigned char b[32768]; char p[200]; struct stat st; time_t best = 0; int k, i, j, n, fd, got = 0;
    for (k = 0; k < 2; k++) {
        snprintf(p, sizeof p, "%s/reg_hu.efs.ffs.%d", dir, k);
        if ((fd = open(p, O_RDONLY)) < 0) continue;
        n = fstat(fd, &st) ? 0 : (int)read(fd, b, sizeof b); close(fd);
        if (got && st.st_mtime <= best) continue;
        for (i = 0; i + 36 <= n; i++) {
            unsigned long v[8];
            if (b[i] != 0xc0 || b[i + 1] != 0x3c || b[i + 2] || b[i + 3] != 32) continue;
            for (j = 0; j < 8; j++) { const unsigned char *q = b + i + 4 + 4 * j; v[j] = (unsigned long)q[0] << 24 | (unsigned long)q[1] << 16 | (unsigned long)q[2] << 8 | q[3]; if (v[j] > 64) break; }
            if (j < 8 || v[3] < 1 || v[3] > 2 || v[4] < 1 || v[4] > 2 || v[6] < 1 || v[6] > 3) continue;
            u->temp = (int)v[3]; u->dist = (int)v[4]; u->press = (int)v[6]; best = st.st_mtime; got = 1;
            break;
        }
    }
    return got;
}
/* [05:00=>HMI 0:22:32.676] 0xC1F 0xC - (0012) 03 02 01 02 04 03 01 03 02 02 02 01 */
int units_line(const char *l, Units *u)
{
    unsigned b[12]; const char *p;
    if (strncmp(l, "[05:00=>HMI ", 12) || !(p = strstr(l, "] 0xC1F 0xC - (0012) "))) return 0;
    if (sscanf(p + 21, "%x %x %x %x %x %x %x %x %x %x %x %x", b, b + 1, b + 2, b + 3, b + 4, b + 5, b + 6, b + 7, b + 8, b + 9, b + 10, b + 11) != 12) return 0;
    if (!b[3] || b[3] > 2 || !b[6] || b[6] > 2 || !b[7] || b[7] > 3) return 0;
    u->temp = (int)b[3]; u->dist = (int)b[6]; u->press = (int)b[7]; u->power = (int)b[9]; u->torque = (int)b[10];
    return 1;
}
int units_poll(Units *u)
{
    static int s = -1, n, skip, tries; static time_t next; static char l[256]; char b[2048]; int i, r, k, got = 0; struct timespec t; struct sockaddr_in a;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (s < 0) {
        if (t.tv_sec < next) return 0;
        next = t.tv_sec + (++tries < 6 ? 10 : 60); n = skip = 0;
        if ((s = socket(AF_INET, SOCK_STREAM, 0)) < 0) return 0;
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); fcntl(s, F_SETFD, FD_CLOEXEC);
        memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(TRACE_PORT); a.sin_addr.s_addr = htonl(0x7f000001);
        if (connect(s, (struct sockaddr *)&a, sizeof a) && errno != EINPROGRESS) { close(s); s = -1; }
        return 0;
    }
    for (k = 0; k < 8; k++) {                    /* a bounded piece of work each time */
        r = (int)recv(s, b, sizeof b, 0);
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ENOTCONN || errno == EINPROGRESS)) break;
        if (r <= 0) { close(s); s = -1; break; }
        tries = 0;
        for (i = 0; i < r; i++) {
            if (b[i] == '\n') { if (!skip) { l[n] = 0; got |= units_line(l, u); } n = skip = 0; }
            else if (n < (int)sizeof l - 1) l[n++] = b[i]; else skip = 1;         /* a long line is none of ours */
        }
    }
    return got;
}
