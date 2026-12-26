/* live.c -- see live.h.  Requests: 22 (read), and 2C 03 / 2C 01 for the temporary list (prepare.sh, the only ones let through).
 * Each value is read alone once: one the engine does not have never spoils a list.  Lists of eight in F303 and F302; refused: one by one.
 * When all do not fit into one list and the head-up display shows something, its values are the first list, read QUICK times as often as the rest. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "cicfw/diag.h"
#include "live.h"
#include "units.h"
#define ENGINE 0x12
#define ROUND_MS 30                              /* at least, from the start of one round to the next */
#define QUICK 3                                  /* readings of the head-up display's values for one of the others */
#define PARK_MS 600000u                          /* engine off, nobody looking: not asked any more, or the car could not go to sleep */
#ifndef LINGER_MS
#define LINGER_MS 30000u                         /* nobody looking any more: the line stays open this long, a new call takes seconds */
#endif
#define REC_MAX_KB 30000
typedef unsigned long long Bits;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, bus = PTHREAD_MUTEX_INITIALIZER;
static pthread_t th; static volatile int quit, yield_; static int held;
static Live L; static Bits need_shown, need_hud, rec_want, rec_what; static int page_; static volatile unsigned count_;
static float hist[NV][HIST]; static int hist_n, hist_at; static unsigned hist_t;
static CicFwMoip M; static unsigned route; static int is_open;
static signed char have[NV];                     /* 0 not tried in this session, 1 the engine has it, -1 not */
static FILE *rec; static unsigned rec_t0, rec_flushed;

static unsigned ms(void) { return cicfw_clock_ms(); }
static void set_state(int s) { pthread_mutex_lock(&mu); if (L.state != s) printf("CAR LIVE state %d\n", s); L.state = s; pthread_mutex_unlock(&mu); }

/* 0 answer, 1 refused, 2 silence, -1 connection lost */
static int ask(const unsigned char *q, unsigned n, unsigned char *a, unsigned *an, unsigned wait)
{
    static CicFwDiagFrame f; cicfw_u32 end; int i, r;
    if (cicfw_moip_send(&M, ENGINE, M.tester, q, n, ms() + 1000)) return -1;
    end = ms() + wait;
    for (i = 0; i < 64; i++) {
        r = cicfw_moip_receive(&M, &f, end);
        if (r == 0) return 2;
        if (r < 0) return M.most_error ? 2 : -1;
        if (f.source != ENGINE || !f.size) continue;
        if (f.size == 3 && f.bytes[0] == 0x7f && f.bytes[1] == q[0]) { if (f.bytes[2] == 0x78) { end = ms() + 5000; continue; } return 1; }
        if (f.bytes[0] != q[0] + 0x40 || f.size < 3 || (n > 2 && q[0] == 0x22 && (f.bytes[1] != q[1] || f.bytes[2] != q[2]))) continue;
        memcpy(a, f.bytes, f.size); *an = f.size;
        return 0;
    }
    return 2;
}
static void disconnect(void) { if (is_open) cicfw_moip_close(&M); is_open = 0; if (held) { held = 0; pthread_mutex_unlock(&bus); } }
static int nap(unsigned n) { unsigned t = ms(); while (!quit && !yield_ && ms() - t < n) usleep(20000); return !quit && !yield_; }

static int connect_(void)                        /* 1: the engine we know answers */
{
    static const unsigned char who[3] = { 0x22, 0xf1, 0x50 }; char note[300]; unsigned char a[512]; unsigned n = 0; unsigned long id; int r;
    pthread_mutex_lock(&bus); held = 1;
    if (yield_ || quit) { disconnect(); return 0; }
    set_state(L_CONNECTING);
    r = cicfw_moip_open_auto(&M, 0, &route, 4000, note, sizeof note);       /* the CIC says hello within 10 ms, or not at all (car, 2026-12-23): then a new try is quicker than waiting */
    printf("CAR LIVE open %d %s\n", r, note);
    if (r) { held = 0; pthread_mutex_unlock(&bus); set_state(L_NO_SERVICE); return 0; }
    is_open = 1; memset(have, 0, sizeof have);
    r = ask(who, 3, a, &n, 1500);
    if (r || n < 6) { disconnect(); set_state(L_NO_ENGINE); return 0; }
    id = (unsigned long)a[3] << 16 | a[4] << 8 | a[5];
    if (id != ENGINE_INDEX) { pthread_mutex_lock(&mu); L.engine = id; pthread_mutex_unlock(&mu); disconnect(); set_state(L_OTHER_ENGINE); return 0; }
    return 1;
}
static double number(const unsigned char *p, int bytes)
{
    unsigned long u = 0; int n = bytes < 0 ? -bytes : bytes, i;
    for (i = 0; i < n; i++) u = u << 8 | p[i];
    if (bytes < 0 && u >> (8 * n - 1)) return (double)u - (double)(1UL << (8 * n));
    return (double)u;
}

/* ---- one round: the numbers needed, in lists ---- */
typedef struct { unsigned did; int bytes, ok; double v; } Item;
static Item it[2 * NV + 1]; static int ni, nquick, listed;             /* the first nquick are the head-up display's */
static struct { int from, n; } rq[2 * NV + 1]; static int nrq, nfast, turn, next_;     /* the requests of a whole round; the first nfast hold the quick ones */
static signed char grouped = 1;
static int size_of(unsigned did) { int i; for (i = 0; i < NV; i++) if (BASE[i].did == did || BASE[i].diff == did) return abs(BASE[i].bytes); return 2; }
static void item(unsigned did, int bytes) { int i; for (i = 0; i < ni; i++) if (it[i].did == did) return; it[ni].did = did; it[ni].bytes = bytes; it[ni].ok = 0; ni++; }
static int find(unsigned did) { int i; for (i = 0; i < ni; i++) if (it[i].did == did) return i; return -1; }
static int single(int i)
{
    unsigned char q[3], a[512]; unsigned n = 0; int r;
    q[0] = 0x22; q[1] = it[i].did >> 8; q[2] = it[i].did;
    r = ask(q, 3, a, &n, 700);
    if (!r && (int)n >= 3 + it[i].bytes) { it[i].v = number(a + 3, it[i].bytes); it[i].ok = 1; } else it[i].ok = r == 1 || !r ? -1 : 0;
    return r < 0 ? -1 : 0;
}
static void items(Bits b)
{
    int i;
    for (i = 0; i < NV; i++) if (b >> i & 1) { item(BASE[i].did, abs(BASE[i].bytes)); if (BASE[i].diff) item(BASE[i].diff, size_of(BASE[i].diff)); if (BASE[i].times) item(BASE[i].times, size_of(BASE[i].times)); }
}
/* it[] -> rq[]: the first list holds the quick ones, and of the others only what the second has no room for */
static void requests(void)
{
    int i, first = !nquick || ni <= 8 ? 8 : nquick > ni - 8 ? nquick : ni - 8;
    if (first > 8) first = 8;
    for (i = nrq = 0; i < ni; i += rq[nrq++].n) {
        int most = grouped <= 0 || nrq > 1 ? 1 : nrq ? 8 : first;
        rq[nrq].from = i; rq[nrq].n = ni - i < most ? ni - i : most;
    }
    for (nfast = 0; nfast < nrq && rq[nfast].from < nquick; nfast++) ;
    turn = 0; next_ = nfast;
}
/* the numbers that count now -> it[]; tries each new one alone; then writes the lists.  -1 lost */
static int plan(Bits want, Bits quick)
{
    static signed char known[2 * NV + 1]; static unsigned kdid[2 * NV + 1]; static int nk; int i, k, j, r; unsigned n; unsigned char q[36], a[512];
    if (!listed) nk = 0;                          /* a new connection */
    ni = 0; item(RPM_DID, 2); items(quick); nquick = quick ? ni : 0; items(want);
    for (i = 0; i < ni; i++) {
        for (k = 0; k < nk && kdid[k] != it[i].did; k++) ;
        if (k == nk) { if (single(i)) return -1; if (!it[i].ok) return 1; kdid[nk] = it[i].did; known[nk++] = it[i].ok; if (it[i].ok < 0) printf("CAR LIVE the engine has no %04X\n", it[i].did); }
        it[i].ok = known[k];
    }
    for (i = j = r = 0; i < ni; i++) if (it[i].ok > 0) { r += i < nquick; it[j++] = it[i]; }
    ni = j; nquick = r; listed = 1;
    requests();
    for (j = 0; grouped > 0 && j < nrq && j < 2; j++) {
        i = rq[j].from; q[0] = 0x2c; q[1] = 3; q[2] = 0xf3; q[3] = j ? 2 : 3;
        if ((r = ask(q, 4, a, &n, 700)) < 0) return -1;
        q[1] = 1;
        for (k = 0; k < rq[j].n; k++) { q[4 + 4 * k] = it[i + k].did >> 8; q[5 + 4 * k] = it[i + k].did; q[6 + 4 * k] = 1; q[7 + 4 * k] = it[i + k].bytes; }
        if ((r = ask(q, 4 + 4 * k, a, &n, 700)) < 0) return -1;
        if (r) { grouped = -1; printf("CAR LIVE no lists (%d): one by one\n", r); requests(); }
    }
    printf("CAR LIVE %d numbers, %s: %d requests, %d quick\n", ni, grouped > 0 ? "in lists" : "one by one", nrq, nfast);
    return 0;
}
static int fetch(int j)                          /* 0 fine, 1 make the plan again, -1 lost */
{
    unsigned char q[3], a[512]; unsigned n = 0, at = 3; int i = rq[j].from, k, r;
    if (grouped <= 0 || j > 1) return single(i);
    q[0] = 0x22; q[1] = 0xf3; q[2] = j ? 2 : 3;
    if ((r = ask(q, 3, a, &n, 700)) != 0) return r < 0 ? -1 : 1;
    for (k = 0; k < rq[j].n; k++) { if (at + it[i + k].bytes > n) return 1; it[i + k].v = number(a + at, it[i + k].bytes); at += it[i + k].bytes; }
    return 0;
}
/* whole: every request.  Else the quick ones, and every QUICK rounds one of the others.  *all: every value has been read again */
static int round_(int whole, int *all)
{
    int j, r, some = nfast && nfast < nrq && !whole;
    for (j = 0; j < (some ? nfast : nrq); j++) if ((r = fetch(j))) return r;
    *all = !some;
    if (some && ++turn >= QUICK) { turn = 0; if ((r = fetch(next_))) return r; if (++next_ >= nrq) { next_ = nfast; *all = 1; } }
    return 0;
}

/* ---- recording ---- */
static void rec_name(char *b, int k) { sprintf(b, "rec-%02d.csv", k); }
static void rec_open(Bits what)
{
    struct stat st; char b[32], d[40] = ""; int k, best = 1, i; time_t old = 0, t = time(0); struct tm *tm = localtime(&t);
    for (k = 1; k <= RECS; k++) { rec_name(b, k); if (stat(b, &st)) { best = k; break; } if (k == 1 || st.st_mtime < old) { old = st.st_mtime; best = k; } }
    rec_name(b, best); rec = fopen(b, "w");
    if (tm) strftime(d, sizeof d, "%Y-%m-%d %H:%M:%S", tm);
    if (rec) { fprintf(rec, "seconds"); for (i = 0; i < NV; i++) if (what >> i & 1) fprintf(rec, ",%s%s%s%s", BASE[i].name, *BASE[i].unit ? " [" : "", BASE[i].unit[0] == 127 ? (BASE[i].unit[1] ? "degC" : "deg") : BASE[i].unit, *BASE[i].unit ? "]" : ""); fprintf(rec, ",started %s\n", d); }
    pthread_mutex_lock(&mu); L.rec = rec ? best : 0; L.rec_err = !rec; L.rec_s = L.rec_kb = 0; pthread_mutex_unlock(&mu);
    rec_t0 = rec_flushed = ms(); rec_what = what; printf("CAR REC %s %s\n", rec ? "started" : "cannot write", b);
}
static void rec_close(void)
{
    if (!rec) return;
    fclose(rec); rec = 0; printf("CAR REC stopped after %u s\n", (ms() - rec_t0) / 1000);
    pthread_mutex_lock(&mu); L.rec = 0; pthread_mutex_unlock(&mu);
}
static void rec_row(const double *v)
{
    int i, bad; long at; unsigned t = ms();
    fprintf(rec, "%.2f", (t - rec_t0) / 1000.0);
    for (i = 0; i < NV; i++) if (rec_what >> i & 1) { if (v[i] == NOVAL) fputc(',', rec); else fprintf(rec, ",%.*f", BASE[i].dec + 1, v[i]); }
    bad = fputc('\n', rec) == EOF;
    if (t - rec_flushed >= 5000) { bad |= fflush(rec) != 0; rec_flushed = t; }       /* a sudden end loses 5 s */
    at = ftell(rec);
    pthread_mutex_lock(&mu); L.rec_s = (t - rec_t0) / 1000; L.rec_kb = at > 0 ? (unsigned)(at / 1024) : 0; if (bad) L.rec_err = 1; pthread_mutex_unlock(&mu);
    if (bad || at / 1024 > REC_MAX_KB) { pthread_mutex_lock(&mu); rec_want = 0; pthread_mutex_unlock(&mu); }
}

static void take_round(Bits want, int all)
{
    double v[NV]; unsigned t = ms(); int i, a, b;
    for (i = 0; i < NV; i++) {
        v[i] = NOVAL;
        if (!(want >> i & 1) || (a = find(BASE[i].did)) < 0 || it[a].ok <= 0) continue;
        /* power: torque of the slow list times an engine speed read later would be wrong: it waits until both are read again */
        if (!all && BASE[i].times && a >= rq[nfast - 1].from + rq[nfast - 1].n) { v[i] = L.now[i]; continue; }
        v[i] = it[a].v;
        if (BASE[i].bytes < 0 && v[i] >= (double)(1UL << (8 * -BASE[i].bytes - 1))) v[i] -= (double)(1UL << (8 * -BASE[i].bytes));
        if (BASE[i].diff) { if ((b = find(BASE[i].diff)) < 0 || it[b].ok <= 0) { v[i] = NOVAL; continue; } v[i] -= it[b].v; }
        if (BASE[i].times) { if ((b = find(BASE[i].times)) < 0 || it[b].ok <= 0) { v[i] = NOVAL; continue; } v[i] *= it[b].v; }
        v[i] = v[i] * BASE[i].mul + BASE[i].add;
    }
    pthread_mutex_lock(&mu);
    for (i = 0; i < NV; i++) {
        L.now[i] = v[i];
        if (v[i] == NOVAL) continue;
        if (L.hi[i] == NOVAL || v[i] > L.hi[i]) L.hi[i] = v[i];
        if (L.lo[i] == NOVAL || v[i] < L.lo[i]) L.lo[i] = v[i];
    }
    if (!hist_n || t - hist_t >= 1000) {
        hist_t = t;
        for (i = 0; i < NV; i++) hist[i][hist_at] = (float)v[i];
        hist_at = (hist_at + 1) % HIST; if (hist_n < HIST) hist_n++;
    }
    count_++;
    pthread_mutex_unlock(&mu);
    if (rec && all) rec_row(v);
}
static void forget(void) { int i; pthread_mutex_lock(&mu); for (i = 0; i < NV; i++) L.now[i] = NOVAL; L.rate = 0; pthread_mutex_unlock(&mu); }

static void *run(void *arg)
{
    Bits want, quick, planned = 0, planned_q = 0; int fresh = 0, all = 0, r, page, silent = 0, rounds = 0, misses = 0; unsigned t, used = ms(), wanted = used, t_rate = 0; (void)arg;
    while (!quit) {
        pthread_mutex_lock(&mu); want = need_hud | (page_ ? need_shown : 0) | rec_want; quick = need_hud; page = page_;
        { Bits rw = rec_want; pthread_mutex_unlock(&mu); if (rec && rw != rec_what) rec_close(); if (!rec && rw && L.state == L_READING) rec_open(rw); }
        if (page) used = ms();
        if (want) wanted = ms();
        if (yield_ || !want || (!page && ms() - used > PARK_MS)) {
            if (is_open && !yield_ && !want && ms() - wanted < LINGER_MS) { usleep(50000); continue; }
            if (is_open) { disconnect(); forget(); }
            if (!yield_) set_state(want ? L_PARKED : L_OFF);
            usleep(50000); continue;
        }
        if (!is_open) {
            if (!connect_()) { forget(); nap(L.state == L_OTHER_ENGINE ? 30000 : L.state == L_NO_SERVICE && misses++ < 5 ? 500 : 5000); continue; }
            misses = 0;
            fresh = 0; listed = 0; silent = 0; grouped = 1; rounds = 0; t_rate = ms();
        }
        t = ms(); r = 0;
        { int new_ = !fresh || want != planned || quick != planned_q;
          if (new_) { r = plan(want, quick); planned = want; planned_q = quick; fresh = r == 0; }
          if (!r) r = round_(new_ || rec, &all); }       /* a recording has every value of a line from the same round */
        if (!r) {
            int k = find(RPM_DID);
            silent = 0; set_state(L_READING); take_round(want, all);
            if (k >= 0 && it[k].ok > 0 && it[k].v > 0) used = ms();
            rounds++;
            if (ms() - t_rate >= 2000) {
                pthread_mutex_lock(&mu); L.rate = rounds * 1000.0 / (ms() - t_rate); L.grouped = grouped > 0; pthread_mutex_unlock(&mu);
                rounds = 0; t_rate = ms();
            }
        } else if (r < 0 || ++silent >= 3) { printf("CAR LIVE connection given up (%d)\n", r); disconnect(); forget(); set_state(L_NO_ENGINE); nap(3000); continue; }
        else fresh = 0;
        t = ms() - t;
        if (t < ROUND_MS) usleep((ROUND_MS - t) * 1000);
    }
    rec_close(); disconnect();
    return 0;
}

int live_start(void) { int i; memset(&L, 0, sizeof L); for (i = 0; i < NV; i++) L.now[i] = L.hi[i] = L.lo[i] = NOVAL; return pthread_create(&th, 0, run, 0); }
void live_stop(void) { quit = 1; pthread_join(th, 0); }
void live_need(Bits s, Bits h, int p) { pthread_mutex_lock(&mu); need_shown = s; need_hud = h; page_ = p; pthread_mutex_unlock(&mu); }
void live_yield(int on)
{
    if (on) { yield_ = 1; pthread_mutex_lock(&bus); pthread_mutex_unlock(&bus); }     /* its thread closes before it lets go */
    else yield_ = 0;
}
unsigned live_count(void) { return count_; }
void live_get(Live *to)
{
    int i;
    pthread_mutex_lock(&mu); *to = L; pthread_mutex_unlock(&mu);
    for (i = 0; i < NV; i++) { to->now[i] = shown(i, to->now[i]); to->hi[i] = shown(i, to->hi[i]); to->lo[i] = shown(i, to->lo[i]); }
}
int live_history(int v, float *to)
{
    int i, n;
    pthread_mutex_lock(&mu); n = hist_n;
    for (i = 0; i < n; i++) to[i] = hist[v][(hist_at - n + i + HIST) % HIST];
    pthread_mutex_unlock(&mu);
    for (i = 0; i < n; i++) to[i] = (float)shown(v, to[i]);
    return n;
}
void live_record(Bits what) { pthread_mutex_lock(&mu); rec_want = what; L.rec_err = 0; pthread_mutex_unlock(&mu); }
void live_reset(int v) { pthread_mutex_lock(&mu); L.hi[v] = L.lo[v] = L.now[v]; pthread_mutex_unlock(&mu); }
