/* car.c -- the Car app (docs/car-data.md): what the car's control units say, live and as faults; it only reads, but for clearing a fault memory (prepare.sh).
 *   Live     a tile per ticked value; press: gauge, last five minutes, highest and lowest, on the head-up display or not
 *   Faults   the pages of josemalm32's cic-bmw-diagnostics (app.c): read, and cleared after a question, only when the user presses
 *   Values   which values are ticked (16 at most); kept in car.conf, like the ones for the head-up display
 *   Record   the ticked values into rec-NN.csv, also while the app is not on screen
 * Turn: select.  Press: do it.  Left/right: the next page.  BACK: one page back, then out.
 * The one program that asks the car: live values (live.c) stop while faults are read.  It is a source of the hud app (hudfeed.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "cicapps.h"
#include "hudfeed.h"
#include "lmgr.h"
#include "qnx_backend.h"
#include "pages.h"
#include "revband.h"
#include "app.h"
#include "transport_moip.h"
#define TAR "/mnt/EFS_RO/opt/bin/tar"
#define CONF "car.conf"
extern char **environ;
static volatile int g_stop, g_fresh = 1;
static CicApp *S; static Pages P, D;             /* now; as last drawn */
static CfQnxGfx G; static CfLmgr LM; static int g_open, g_inited, W, H;
static void on_term(int s) { (void)s; g_stop = 1; }
static unsigned ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned)(t.tv_sec * 1000ULL + t.tv_nsec / 1000000); }
static void status(const char *t) { if (strncmp(t, (const char *)S->status, sizeof S->status - 1)) { snprintf((char *)S->status, sizeof S->status, "%s", t); S->status_seq++; } }

/* ---- the user's choice ---- */
/* the units: BMW's file, but the last change heard from the menu while the file is still the one from before it (BMW saves it when the car goes to sleep) */
#define BMW_SETTINGS "/usr/Hmi/data/rw"
static Units U, U_heard, U_file;
static void units_log(const char *from) { printf("CAR UNITS %s: temperature %d distance %d pressure %d power %d torque %d\n", from, U.temp, U.dist, U.press, U.power, U.torque); }
static void units_start(void)
{
    Units f; memset(&f, 0, sizeof f); units_file(BMW_SETTINGS, &f);
    U = f; U.power = U_heard.power ? U_heard.power : 2; U.torque = U_heard.torque ? U_heard.torque : 1;        /* these two are not in the file; until heard: hp and Nm */
    if (U_heard.temp && !memcmp(&f, &U_file, sizeof f)) U = U_heard;
    U_file = f; units_set(&U); units_log("at the start");
}
static void conf_load(void)
{
    units_set(&U);                               /* V before anything looks a value up in it */
    FILE *f = fopen(CONF, "r"); char l[80], what[8], key[16]; int i, seen = 0, styled = 0, st;
    while (f && fgets(l, sizeof l, f)) {
        if (sscanf(l, "%7s %15s", what, key) != 2 || l[0] == '#') continue;
        if (!strcmp(what, "units")) { Units h, k; memset(&h, 0, sizeof h); memset(&k, 0, sizeof k); if (sscanf(l, "%*s %d %d %d %d %d %d %d %d", &h.temp, &h.dist, &h.press, &h.power, &h.torque, &k.temp, &k.dist, &k.press) == 8) { U_heard = h; U_file = k; } continue; }
        if (!strcmp(what, "band")) { P.band = atoi(key) == 1; continue; }
        if (!strcmp(what, "maxrpm")) { i = atoi(key); if (i >= RPM_LOW && i <= RPM_HIGH) P.rpm_max = i; continue; }
        for (i = 0; i < NV && strcmp(V[i].key, key); i++) ;
        if (i == NV) continue;
        if (!strcmp(what, "on")) P.on |= 1ULL << i; else if (!strcmp(what, "hud")) P.hud |= 1ULL << i;
        else if (!strcmp(what, "as")) { if (sscanf(l, "%*s %*s %d", &st) == 1 && st >= 0 && st < styles(i)) P.style[i] = (unsigned char)st; styled = 1; }
        seen = 1;
    }
    if (f) fclose(f);
    units_start();
    if (!P.rpm_max) for (i = 0; i < NV; i++) if (V[i].did == RPM_DID) P.rpm_max = (int)V[i].warn;
    if (!seen) P.on = 0xff;                      /* the first eight */
    if (!styled) for (i = 0; i < NV; i++) P.style[i] = V[i].did == RPM_DID ? S_LIGHTS : !strcmp(V[i].key, "boost") ? S_DIAL : S_TILE;
    P.hud &= P.on;
}
static void conf_save(void)
{
    int i, pass; FILE *f = 0;
    for (pass = 0; pass < 2; pass++) {           /* a new file, then its name; in place where rename is missing (emulator) */
        if (!(f = fopen(pass ? CONF : CONF ".tmp", "w"))) break;
        fprintf(f, "# written by the Car app: ticked values, which of them the head-up display shows, and how each is shown (as: 0 tile, 1 dial, 2 graph, 3 dial and shift lights)\n");
        fprintf(f, "maxrpm %d\nband %d\n", P.rpm_max, P.band);
        if (U_heard.temp) fprintf(f, "units %d %d %d %d %d %d %d %d\n", U_heard.temp, U_heard.dist, U_heard.press, U_heard.power, U_heard.torque, U_file.temp, U_file.dist, U_file.press);
        for (i = 0; i < NV; i++) { if (P.on >> i & 1) fprintf(f, "on %s\n", V[i].key); if (P.hud >> i & 1) fprintf(f, "hud %s\n", V[i].key); fprintf(f, "as %s %d\n", V[i].key, P.style[i]); }
        if (fclose(f)) break;
        if (!pass && !rename(CONF ".tmp", CONF)) { printf("CAR CONF saved on=%llx hud=%llx\n", P.on, P.hud); return; }
        if (!pass) unlink(CONF ".tmp");
    }
    printf("CAR CONF %s on=%llx hud=%llx\n", pass == 2 ? "saved" : "NOT SAVED", P.on, P.hud);
}
static void recordings(void)
{
    int i; char n[16]; struct stat st;
    for (i = 0; i < RECS; i++) {
        sprintf(n, "rec-%02d.csv", i + 1); P.rec[i].on = !stat(n, &st);
        if (!P.rec[i].on) continue;
        P.rec[i].kb = (int)((st.st_size + 1023) / 1024); strftime(P.rec[i].date, sizeof P.rec[i].date, "%Y-%m-%d %H:%M", localtime(&st.st_mtime));
    }
}

/* ---- the screen ---- */
static void screen_close(void)
{
    if (g_open) { cf_lmgr_close(&LM); g_open = 0; printf("CAR screen given back\n"); }
    if (g_inited) { cf_qnx_gfx_finish(&G); g_inited = 0; }
    S->screen_owned = 0;
}
static int screen_open(void)
{
    if (g_open) return 0;
    memset(&G, 0, sizeof G); memset(&LM, 0, sizeof LM);
    if (cf_qnx_gfx_init(&G, &W, &H) != 0) { printf("CAR screen: gfx init failed\n"); return -1; }
    g_inited = 1;
    if (cf_lmgr_open(&LM, &cf_qnx_lmgr_ops, &G, W, H) != 0) { printf("CAR screen: display not available\n"); screen_close(); return -1; }
    g_open = 1; memset(&D, 0xff, sizeof D);
    return 0;
}
static void ascii(char *to, int size, const char *from)      /* UTF-8 -> the font's letters */
{
    static const char L[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy"; const unsigned char *p = (const unsigned char *)from; int n = 0;
    while (*p && n < size - 1) {
        unsigned v = *p++; int more = v >= 0xf0 ? 3 : v >= 0xe0 ? 2 : v >= 0xc0 ? 1 : 0;
        if (more) v &= 0x3f >> more;
        while (more-- > 0 && (*p & 0xc0) == 0x80) v = v << 6 | (*p++ & 0x3f);
        to[n++] = v < 127 ? (char)v : v == 0x2039 ? '<' : v == 0x203a ? '>' : v == 0xb7 ? '-' : v == 0xb0 ? 127 : v >= 0xc0 && v <= 0xff ? L[v - 0xc0] : '?';
    }
    to[n] = 0;
}
static void draw(void)
{
    Canvas c; unsigned stride = 0, t0 = ms(); char a[16], b[16]; int i, only;
    c.px = (uint32_t *)cf_lmgr_canvas(&LM, &stride); c.pitch = stride / 4; c.w = W; c.h = H;
    if (!c.px) return;
    /* the live page with nothing new but numbers: only the tiles whose number changed */
    only = P.tab == T_LIVE && P.detail < 0 && D.tab == T_LIVE && D.detail < 0 && P.sel == D.sel && P.on == D.on && P.hud == D.hud && !memcmp(P.style, D.style, sizeof P.style) &&
           P.live.state == D.live.state && P.live.rec_s == D.live.rec_s && P.live.rec == D.live.rec && P.live.rate == D.live.rate;
    if (only) {
        int n = 0, v;
        for (i = 0; (v = tile_value(&P, i)) >= 0; i++) {
            value_text(a, v, P.live.now[v]); value_text(b, v, D.live.now[v]);
            if (strcmp(a, b)) { tile_draw(&c, &P, i); n++; }                                      /* also a graph: it moves with the next number */
        }
        if (!n) return;
        lights_draw(&c, &P);
    } else page_draw(&c, &P);
    if (cf_lmgr_commit(&LM, 0, 0, W, H) == 0) S->screen_owned = 1; else printf("CAR screen: commit failed\n");
    if (P.tab != D.tab || P.sel != D.sel || P.detail != D.detail) printf("CAR PAGE tab %d sel %d detail %d (%u ms)\n", P.tab, P.sel, P.detail, ms() - t0);
    D = P;
}
static int changed(void)
{
    if (P.tab != D.tab || P.sel != D.sel || P.detail != D.detail || P.on != D.on || P.hud != D.hud || memcmp(P.style, D.style, sizeof P.style) || P.rpm_max != D.rpm_max || P.edit != D.edit || P.band != D.band) return 1;
    if (P.tab == T_FAULTS) return P.nfault != D.nfault || memcmp(P.fault, D.fault, sizeof P.fault) || P.live.rec_s != D.live.rec_s || P.live.rec != D.live.rec;
    if (P.tab == T_RECORD && memcmp(P.rec, D.rec, sizeof P.rec)) return 1;
    return memcmp(&P.live, &D.live, sizeof P.live) != 0 || P.hist_n != D.hist_n;
}

/* catalog/ out of catalog.tar, again after an update of it.  0 ready, 1 at it, -1 failed */
static int unpack(void)
{
    static pid_t p; static char want[64]; struct stat st; char have[64] = ""; int fd, n, rc;
    if (!p) {
        if (stat("catalog.tar", &st)) return -1;
        snprintf(want, sizeof want, "%ld %ld", (long)st.st_size, (long)st.st_mtime);
        if ((fd = open("catalog.stamp", O_RDONLY)) >= 0) { n = read(fd, have, sizeof have - 1); have[n > 0 ? n : 0] = 0; close(fd); }
        if (!strcmp(have, want)) return 0;
        { char *av[] = { "tar", "-xf", "catalog.tar", 0 }; struct inheritance inh; int map[3]; memset(&inh, 0, sizeof inh);
          map[0] = map[1] = map[2] = open("/dev/null", O_RDWR);                                     /* the exit status says enough */
          p = map[0] < 0 ? -1 : spawn(TAR, 3, map, &inh, av, environ); if (map[0] >= 0) close(map[0]); }
        if (p <= 0) { printf("CAR tar: %s\n", strerror(errno)); p = 0; return -1; }
        printf("CAR catalog: unpacking\n");
    }
    n = waitpid(p, &rc, WNOHANG);
    if (!n) return 1;
    p = 0;
    if (n < 0 || rc) { printf("CAR catalog: tar ended with 0x%x\n", rc); return -1; }
    if ((fd = open("catalog.stamp", O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) { write(fd, want, strlen(want)); close(fd); }
    printf("CAR catalog: ready\n");
    return 0;
}

/* ---- the fault reader, with the connection to itself ---- */
static BdTransport real_; static int yielding;
static int f_open(void *ctx, int clear) { int r; if (!yielding) { yielding = 1; live_yield(1); } r = real_.open(ctx, clear); if (r) { yielding = 0; live_yield(0); } return r; }
static void f_close(void *ctx) { real_.close(ctx); yielding = 0; live_yield(0); }
static void on_refresh(void *ctx) { (void)ctx; g_fresh = 1; }
static void on_log(void *ctx, const char *l) { (void)ctx; printf("CAR FAULTS %s\n", l); }
static void on_sleep(unsigned n) { (void)n; }
static void faults(BdApp *app, int cat)
{
    static char row[BD_ROWS_MAX][BD_ROW_MAX]; char was[FROWS][64]; int i;
    memcpy(was, P.fault, sizeof was); memset(P.fault, 0, sizeof P.fault);
    if (app) { P.nfault = bd_rows(app, row, BD_ROWS_MAX); P.fback = bd_has_back(app); for (i = 0; i < P.nfault; i++) ascii(P.fault[i], sizeof P.fault[i], row[i]); }
    else { P.nfault = 1; P.fback = 0; strcpy(P.fault[0], cat == 1 ? "First start: the fault tables are being unpacked" : "The fault tables are missing: install the app again"); }
    if (memcmp(was, P.fault, sizeof was)) for (i = 0; i < P.nfault; i++) printf("CAR ROW %d %s\n", i, P.fault[i]);
}

/* what the head-up display gets.  A thread of its own hands on every reading at once: the pages take up to a tenth of a second to draw */
typedef struct { unsigned long long hud; int band, rpm_max; Live live; } Shown;
static pthread_mutex_t shown_mu = PTHREAD_MUTEX_INITIALIZER; static Shown Q;         /* Q but for .live, and V (units): under shown_mu */
/* ---- the head-up display: the first ticked value as a bar with its number, the second one in the line above ---- */
static void hud(HudFeed *f, const Shown *p)
{
    HudScene s; char t[40], n[16]; int i, a = -1, b = -1, w;
    memset(&s, 0, sizeof s);
    for (i = 0; i < NV; i++) if (p->hud >> i & 1) { if (a < 0) a = i; else if (b < 0) b = i; }
    for (i = 0; p->band && i < NV; i++) if (V[i].did == RPM_DID && p->hud >> i & 1 && i != a) { b = a; a = i; }      /* the band is the picture, the other one the line above */
    if (a >= 0 && p->live.now[a] != NOVAL) {
        double k = (p->live.now[a] - V[a].lo) / (value_top(a, p->rpm_max) - V[a].lo);
        s.visible = 1; k = k < 0 ? 0 : k > 1 ? 1 : k;
        value_text(n, a, p->live.now[a]); hud_text(s.dist, 12, n);
        hud_text(s.unit, 6, V[a].unit[0] == 127 ? (V[a].unit[1] == 'F' ? "\xc2\xb0" "F" : V[a].unit[1] ? "\xc2\xb0" "C" : "\xc2\xb0") : V[a].unit);
        if (b >= 0 && p->live.now[b] != NOVAL) { value_text(n, b, p->live.now[b]); snprintf(t, sizeof t, "%s %s%s", V[b].name, n, V[b].unit[0] == 127 ? "\xc2\xb0" : ""); hud_text(s.street, 22, t); }
        else hud_text(s.street, 22, V[a].name);
        if (p->band && V[a].did == RPM_DID) { for (i = 0; i < NV && strcmp(V[i].key, "gear"); i++) ;
            revband(&s, p->live.now[a], p->rpm_max, value_top(a, p->rpm_max), i < NV && p->live.now[i] != NOVAL ? (int)p->live.now[i] : -1); hudfeed_put(f, &s); return; }
        w = (int)(k * 16 + 0.5) * 4;             /* sixteen steps */
        { static const unsigned char base[8] = { 31, 84, 95, 84, 95, 88, 31, 88 }; s.poly[0].n = 4; memcpy(s.poly[0].xy, base, 8); s.npoly = 1; }
        if (w) { unsigned char r[8] = { 31, 58, 0, 58, 0, 80, 31, 80 }; r[2] = r[4] = 31 + w; s.poly[1].n = 4; memcpy(s.poly[1].xy, r, 8); s.npoly = 2; }
    }
    hudfeed_put(f, &s);
}

static void *feeder(void *arg)
{
    HudFeed *f = arg; unsigned n = live_count() - 1, t = 0;
    while (!g_stop) {
        if (live_count() != n || ms() - t >= 200) {          /* also without a reading: the hud app wants to hear from us */
            n = live_count(); t = ms();
            pthread_mutex_lock(&shown_mu); live_get(&Q.live); hud(f, &Q); pthread_mutex_unlock(&shown_mu);
        }
        usleep(Q.hud ? 10000 : 100000);
    }
    return 0;
}
/* the rev band shows the gear, ticked or not */
static unsigned long long with_band(void)
{
    int i; unsigned long long b = 0, rpm = 0;
    for (i = 0; i < NV; i++) { if (V[i].did == RPM_DID) rpm = 1ULL << i; if (!strcmp(V[i].key, "gear")) b = 1ULL << i; }
    return P.band && P.hud & rpm ? b : 0;
}
static int plain(void) { int i; for (i = 0; i < NV; i++) if (P.on >> i & 1 && P.style[i] != S_TILE) return 0; return 1; }
static void press(BdApp *app)
{
    int v;
    if (P.tab == T_LIVE && P.detail >= 0) {
        v = P.detail;
        if (P.sel == 0) {                         /* engine speed: off, bar, rev band */
            if (V[v].did != RPM_DID) P.hud ^= 1ULL << v;
            else if (!(P.hud >> v & 1)) { P.hud |= 1ULL << v; P.band = 0; } else if (!P.band) P.band = 1; else { P.hud ^= 1ULL << v; P.band = 0; }
            conf_save();
        }
        else if (P.sel == 1) { P.style[v] = (unsigned char)((P.style[v] + 1) % styles(v)); conf_save(); printf("CAR STYLE %s %d\n", V[v].key, P.style[v]); }
        else if (V[v].did == RPM_DID && P.sel == ROW_RPM) { static int before; if (!P.edit) before = P.rpm_max; else if (before != P.rpm_max) conf_save(); P.edit = !P.edit; printf("CAR MAX RPM %d %s\n", P.rpm_max, P.edit ? "turn" : "kept"); }
        else live_reset(v);
    } else if (P.tab == T_LIVE) { if ((v = tile_value(&P, P.sel)) >= 0) { P.detail = v; P.sel = 0; } }
    else if (P.tab == T_FAULTS) { if (app && P.sel < P.nfault) { printf("CAR PRESS %s\n", P.fault[P.sel]); bd_select(app, P.sel); P.sel = 0; } }
    else if (P.tab == T_VALUES) {
        int n = 0, i; v = row_value(P.sel);
        for (i = 0; i < NV; i++) n += P.on >> i & 1;
        if (P.on >> v & 1 || n < ON_MAX) { P.on ^= 1ULL << v; P.hud &= P.on; conf_save(); }
    } else live_record(P.live.rec ? 0 : P.on);
}

int main(void)
{
    const char *e = getenv("CICAPP_SLOT"); CicAppsShm *M; BdApp *app = 0; BdConfig cfg; HudFeed *f; int fd, slot = e ? atoi(e) : -1, cat = 1, noscreen = 0, n; unsigned was = 0, kept = 0, looked = 0, drawn = 0; int tab_sel[TABS] = { 0 };
    setvbuf(stdout, 0, _IOLBF, 0);
    signal(SIGTERM, on_term); signal(SIGHUP, SIG_IGN); signal(SIGPIPE, SIG_IGN);
    if (slot < 0 || slot >= CICAPPS_MAX || (fd = shm_open(CICAPPS_SHM, O_RDWR, 0)) < 0) { printf("CAR no slot: started by the supervisor only\n"); return 2; }
    M = mmap(0, sizeof *M, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (M == MAP_FAILED || !CICAPPS_VALID(M)) { printf("CAR another platform version\n"); return 2; }
    S = &M->app[slot]; S->ridx = S->widx; S->app_want = 0; S->set.version = 0;
    memset(&P, 0, sizeof P); P.detail = -1; conf_load(); recordings();
    f = hudfeed_open("car", "Car values");
    if (live_start()) { printf("CAR no thread\n"); return 1; }
    { pthread_t t; Q.hud = P.hud; Q.band = P.band; Q.rpm_max = P.rpm_max; if (f && pthread_create(&t, 0, feeder, f)) { printf("CAR no thread\n"); return 1; } }
    printf("CAR UP pid=%d on=%llx hud=%llx\n", getpid(), P.on, P.hud);
    while (!g_stop) {
        S->app_beat++;
        if (cat == 1 && (cat = unpack()) == 0) {
            memset(&cfg, 0, sizeof cfg); bd_moip_transport(&real_); cfg.transport = real_; cfg.transport.open = f_open; cfg.transport.close = f_close;
            cfg.refresh = on_refresh; cfg.log = on_log; cfg.sleep_ms = on_sleep; cfg.data_dir = "."; cfg.catalog_dir = ".";
            if (!(app = bd_create(&cfg))) cat = -1; else bd_language(app, BD_EN);
            g_fresh = 1;
        }
        live_need(P.on, P.hud | with_band(), S->focus);        /* on every page: only a reading of the faults needs the line for itself (live_yield) */
        if (units_poll(&U)) { U_heard = U; pthread_mutex_lock(&shown_mu); units_set(&U); pthread_mutex_unlock(&shown_mu); units_log("changed"); conf_save(); g_fresh = 1; memset(&D, 0xff, sizeof D); }
        live_get(&P.live);
        if (Q.hud != P.hud || Q.band != P.band || Q.rpm_max != P.rpm_max) { pthread_mutex_lock(&shown_mu); Q.hud = P.hud; Q.band = P.band; Q.rpm_max = P.rpm_max; pthread_mutex_unlock(&shown_mu); }
        { char b[48]; const char *t = live_word(&P, b, sizeof b); status(P.live.rec ? "recording" : app && !bd_idle(app) ? "reading faults" : *t ? t : "ready"); }
        if (S->focus != was) { was = S->focus; noscreen = 0; g_fresh = 1; memset(&D, 0xff, sizeof D); printf("CAR focus %u\n", was); if (!was && P.edit) { P.edit = 0; conf_save(); } }
        if (!S->focus) { screen_close(); S->app_want = 0; S->ridx = S->widx; usleep(100000); continue; }
        S->app_want = noscreen ? WANT_LEAVE : P.detail >= 0 || (P.tab == T_FAULTS && P.fback) ? WANT_BACK : 0;
        while (S->ridx != S->widx) {
            CicEv v = S->ev[S->ridx % CICAPPS_NEV]; int step = 0; S->ridx++;
            if (v.code == 13 || v.code == 14) step = (int)(v.steps ? v.steps : 1) * (v.code == 13 ? 1 : -1);
            else if (v.down) continue;
            else if (v.code == 9 || v.code == 10) step = (v.code == 10 ? 1 : -1) * (P.tab == T_LIVE && P.detail < 0 && plain() ? 4 : 1);
            else if (v.code == 8) press(app);
            else if ((v.code == 11 || v.code == 12) && P.detail < 0) {
                tab_sel[P.tab] = P.sel; P.tab = (P.tab + (v.code == 12 ? 1 : TABS - 1)) % TABS; P.sel = tab_sel[P.tab];
                if (P.tab == T_RECORD) recordings();
            } else if (v.code == 2) {
                if (P.edit) { P.edit = 0; conf_save(); }
                if (P.detail >= 0) { for (n = 0; n < NV && tile_value(&P, n) != P.detail; n++) ; P.sel = n < NV ? n : 0; P.detail = -1; }
                else if (P.tab == T_FAULTS && P.fback) { bd_select(app, 0); P.sel = 0; }
            }
            g_fresh = 1; if (P.tab == T_FAULTS) faults(app, cat);
            if (P.edit) { P.rpm_max += step * RPM_STEP; P.rpm_max = P.rpm_max < RPM_LOW ? RPM_LOW : P.rpm_max > RPM_HIGH ? RPM_HIGH : P.rpm_max; step = 0; }
            n = page_items(&P); P.sel += step; P.sel = P.sel < 0 ? 0 : n && P.sel >= n ? n - 1 : P.sel;
        }
        if (P.tab == T_FAULTS && (g_fresh || ms() - looked >= 500)) { looked = ms(); faults(app, cat); if (P.sel >= P.nfault) P.sel = P.nfault ? P.nfault - 1 : 0; }
        if (P.tab == T_RECORD && ms() - looked >= 2000) { looked = ms(); recordings(); }
        if (P.detail >= 0) P.hist_n = live_history(P.detail, P.hist);
        else if (P.tab == T_LIVE && (P.gn = live_graphs(&P, P.gv)) > 0) for (n = 0; n < P.gn; n++) P.hist_n = live_history(P.gv[n], P.gh[n]);
        if (!noscreen && screen_open()) noscreen = 1;
        if (!noscreen && ms() - kept >= 500) { kept = ms(); cf_lmgr_reassert(&LM); }
        if (!noscreen && (g_fresh || ms() - drawn >= 100) && changed()) { drawn = ms(); draw(); }
        g_fresh = 0;
        usleep(30000);
    }
    screen_close(); live_record(0); live_stop();
    printf("CAR EXIT clean\n");
    _exit(0);                                    /* a fault reading or clearing under way is not waited for: clearing is one request per unit, it has gone out or not */
}
