/* example.c -- the minimal platform app (car/platform/README.md): everything an app has to do, nothing else.
 *   1. find its slot: CICAPP_SLOT from the supervisor, the shared memory CICAPPS_SHM (cicapps.h)
 *   2. beat: app_beat++ at least every second (the supervisor kills an app whose heartbeat stops for hang_ms, then restores)
 *   3. status: a short text the shim shows as "Status: <text>" on the app's page
 *   4. settings (appset.h): declare them, keep cur/live current, take a choice (want_seq != ack_seq), store it in the app's own file
 *   5. screen + keys: while focus == 1 the app owns the screen and iDrive; keys arrive in the slot's ring (widx/ridx)
 *   6. SIGTERM: exit(0) (a clean exit: the app restored whatever it changed itself)
 *      SIGUSR1: ask to come on screen without a button press (open_req++); only with can_open_itself=yes in app.conf, and never while
 *      the rear-view camera or another app is on screen.  Nothing comes back: the focus arrives or it does not
 *   7. settings without running (app.conf settings=example): `example --settings` declares and publishes them from example.conf and
 *      exits; `example --set greeting=VALUE` (a value name or its index) stores one choice and publishes; the supervisor runs both
 *      The screen is drawn the way the status app and Doom draw theirs (car/apps/doom lmgr.c, qnx_backend.c: layermanager displayable
 *      301; car/apps/status/status.c has the same open/render/close and font): opened when the focus arrives, redrawn on a key or a
 *      setting change, reasserted twice a second, given back (cf_lmgr_close) when the focus goes, on SIGTERM and on exit.
 *   8. optional, the head-up display (hudfeed.h): a source of its own, here the greeting and the key count; the user orders and switches the sources there
 * This one draws "Example", the greeting, the key count, the last key and "MENU to exit", counts keys and keeps one setting in example.conf.
 * Output lines "EXAMPLE ..." go to the supervisor's log/example.log.  Writes only its own directory (example.conf); the screen code
 * notes its pid in RAM (/dev/shmem/cicapps-screen.pid). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/mman.h>
#include <stdint.h>
#include "cicapps.h"
#include "lmgr.h"
#include "qnx_backend.h"
#include "font8x8.h"
#include "hudfeed.h"

#define CONF "example.conf"                     /* in the app directory (the supervisor starts the app there) */
static const char *const VAL[] = { "hello", "hi", "hey" }, *const TXT[] = { "Hello", "Hi", "Hey" };
static volatile int g_stop;
static CicApp *S;
static void on_sig(int s) { if (s == SIGUSR1) S->open_req++; else g_stop = 1; }
static volatile int g_speak;                    /* SIGUSR2: the voice connection wanted / given back, also behind BMW's pages (tests) */
static void on_usr2(int s) { (void)s; g_speak ^= 1; }

static int conf_read(void)                      /* "greeting = hello|hi|hey"; anything else: hello */
{
    char b[128]; int fd = open(CONF, O_RDONLY), n, i;
    if (fd < 0) return 0;
    n = read(fd, b, sizeof b - 1); close(fd); b[n > 0 ? n : 0] = 0;
    for (i = 2; i >= 0; i--) { char k[32]; snprintf(k, sizeof k, "= %s", VAL[i]); if (strstr(b, k)) return i; }
    return 0;
}
static int conf_write(int v)                    /* temp + rename (atomic on the car's qnx6); in place where rename is missing */
{
    char b[64]; int n = snprintf(b, sizeof b, "greeting = %s\n", VAL[v]), fd = open(CONF ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644), e = 0;
    if (fd < 0) return errno;
    if (write(fd, b, n) != n) e = EIO;
    close(fd);
    if (!e && rename(CONF ".tmp", CONF)) {
        e = errno;
        /* no rename (the emulator's RAM stand-in for the HDD): rewritten in place */
        if ((fd = open(CONF, O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) { e = write(fd, b, n) == n ? 0 : EIO; close(fd); }
    }
    unlink(CONF ".tmp");
    return e;
}
#define REASSERT_MS 500
#define BG 0x101828FFu
static CfQnxGfx G; static CfLmgr LM; static int g_open, g_inited, g_failed, g_dw, g_dh;
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }
static void disp_close(void) {
    if (g_open) { int rc = cf_lmgr_close(&LM); g_open = 0; printf("EXAMPLE screen given back (rc %d)\n", rc); }
    if (g_inited) { cf_qnx_gfx_finish(&G); g_inited = 0; }
    S->screen_owned = 0;
}
static int disp_open(void) {
    int w = 0, h = 0;
    memset(&G, 0, sizeof G); memset(&LM, 0, sizeof LM);
    if (cf_qnx_gfx_init(&G, &w, &h) != 0) { printf("EXAMPLE screen: gfx init failed\n"); return -1; }
    g_inited = 1;
    if (cf_lmgr_open(&LM, &cf_qnx_lmgr_ops, &G, w, h) != 0) { printf("EXAMPLE screen: display not available\n"); disp_close(); return -1; }
    g_open = 1; g_dw = w; g_dh = h;
    return 0;
}
static void text(uint32_t *c, unsigned stride, int x, int y, const char *s, uint32_t fg, int sc) {
    for (; *s; s++, x += 8 * sc) {
        const unsigned char *g = FONT8X8[(*s >= 32 && *s < 127 ? *s : '?') - 32]; int r, q, i, j;
        for (r = 0; r < 8; r++) for (q = 0; q < 8; q++) if (g[r] >> q & 1)
            for (j = 0; j < sc; j++) for (i = 0; i < sc; i++) c[(size_t)(y + r * sc + j) * stride + (size_t)(x + q * sc + i)] = fg;
    }
}
static void render(const char *const *ln, int n)   /* one line per string, big, centred vertically */
{
    unsigned stride = 0; uint32_t *c = (uint32_t *)cf_lmgr_canvas(&LM, &stride); int i, sc = g_dw >= 1000 ? 4 : 2, lh = 12 * sc, y0; size_t k, m;
    if (!c) return;
    stride /= 4; m = (size_t)stride * (size_t)g_dh;
    for (k = 0; k < m; k++) c[k] = BG;
    y0 = (g_dh - n * lh) / 2; if (y0 < 0) y0 = 0;
    for (i = 0; i < n; i++) {
        char s[64]; snprintf(s, sizeof s, "%.*s", (g_dw - 32) / (8 * sc), ln[i]);
        if (y0 + i * lh + 8 * sc <= g_dh) text(c, stride, 16, y0 + i * lh, s, i == 0 ? 0xFFD060FFu : 0xFFFFFFFFu, sc);
    }
    if (cf_lmgr_commit(&LM, 0, 0, g_dw, g_dh) == 0) S->screen_owned = 1; else printf("EXAMPLE screen: commit failed\n");
}
static void status(const char *t) { snprintf((char *)S->status, sizeof S->status, "%s", t); S->status_seq++; }

int main(int argc, char **argv)
{
    const char *e = getenv("CICAPP_SLOT"); CicAppsShm *P; AppSettings *st; AppSet *g; int fd, slot = e ? atoi(e) : -1, v; HudFeed *hud; HudScene hs;
    unsigned keys = 0, was = 0, err = 0, lastc = 0, lastd = 0, have = 0, dirty = 0; long t_re = 0; char t[CICAPPS_STATUS];
    int mode = argc > 1 ? (!strcmp(argv[1], "--settings") ? 1 : !strcmp(argv[1], "--set") ? 2 : 0) : 0;
    { static char b[1024]; setvbuf(stdout, b, _IOLBF, sizeof b); }       /* whole lines: size 0 means unbuffered on QNX */
    signal(SIGTERM, on_sig); signal(SIGHUP, SIG_IGN);
    if (slot < 0 || slot >= CICAPPS_MAX || (fd = shm_open(CICAPPS_SHM, O_RDWR, 0)) < 0) { printf("EXAMPLE no slot / shared memory: started by the supervisor only\n"); return 2; }
    P = mmap(0, sizeof *P, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (P == MAP_FAILED || !CICAPPS_VALID(P)) { printf("EXAMPLE shared memory layout is not platform version %d\n", CICAPPS_VERSION); return 2; }
    S = &P->app[slot]; st = &S->set; g = &st->s[0];
    if (mode == 2) {                            /* --set greeting=VALUE: store, then publish below */
        const char *a = argc > 2 ? argv[2] : "", *x = strchr(a, '=');
        v = -1;
        if (x && !strncmp(a, "greeting=", 9)) {
            for (v = 2; v >= 0 && strcmp(x + 1, VAL[v]); v--) ;
            if (v < 0 && x[1] >= '0' && x[1] <= '2' && !x[2]) v = x[1] - '0';
        }
        if (v < 0) { printf("EXAMPLE --set %s: expected greeting=hello|hi|hey\n", a); return 2; }
        err = (unsigned)conf_write(v);
        printf("EXAMPLE SET greeting = %s: %s (not running: from the next Open)\n", VAL[v], err ? strerror((int)err) : "example.conf written");
    }
    if (mode) S->set.version = 0;               /* re-declared below from the file */
    else { S->ridx = S->widx; S->app_want = 0; }
    /* declare the one setting: fields first, then n, then version (the shim reads nothing before version) */
    st->version = 0; st->n = 0;
    snprintf(g->key, sizeof g->key, "greeting"); snprintf(g->label, sizeof g->label, "Greeting");
    g->type = APPSET_CHOICE; g->nval = 3;
    for (v = 0; v < APPSET_NVAL; v++) snprintf(g->vtext[v], sizeof g->vtext[v], "%s", v < 3 ? TXT[v] : "");
    g->cur = g->live = (unsigned)conf_read(); g->now_mask = 7; g->ack_seq = g->want_seq; st->err = 0; st->note[0] = 0;
    st->n = 1; __asm__ __volatile__("" ::: "memory"); st->version = APPSET_VERSION;
    if (mode) { st->err = err; printf("EXAMPLE SETTINGS published: greeting=%s\n", VAL[g->cur]); return 0; }
    signal(SIGUSR1, on_sig); signal(SIGUSR2, on_usr2);
    printf("EXAMPLE UP pid=%d slot=%d greeting=%s\n", getpid(), slot, VAL[g->cur]);
    status("ready");
    hud = hudfeed_open("example", "Example");
    while (!g_stop) {
        S->app_beat++;
        if (g->want_seq != g->ack_seq) {        /* a choice on the page */
            unsigned seq = g->want_seq; v = (int)g->want;
            if (v >= 0 && v < 3) {
                int r = conf_write(v); st->err = (unsigned)r;
                if (!r) { g->cur = g->live = (unsigned)v; st->gen++; dirty = 1; }
                printf("EXAMPLE SET greeting = %s: %s\n", VAL[v], r ? strerror(r) : "example.conf written");
            }
            g->ack_seq = seq;
        }
        { static unsigned vn; static int known; if (known && S->voice_n != vn) { S->conn_want = S->conn_want ? 0 : CONN_MIC; printf("EXAMPLE voice button %u: microphone %s\n", S->voice_n, S->conn_want ? "wanted" : "given back"); } vn = S->voice_n; known = 1; }
        S->hmi_want = HMI_VOICE_BUTTON | HMI_CALLS | HMI_VOICE_MIC | HMI_SOUND; { static int was_sp; if (g_speak != was_sp) { was_sp = g_speak; S->conn_want = g_speak ? CONN_VOICE : 0; } }          /* the wheel's voice button comes here while it is on screen */
        if (S->focus != was) { was = S->focus; printf("EXAMPLE focus %u\n", was); g_failed = 0; dirty = 1; }
        if (S->focus) {
            while (S->ridx != S->widx) {
                CicEv k = S->ev[S->ridx % CICAPPS_NEV]; S->ridx++;
                keys++; lastc = k.code; lastd = k.down; have = 1; dirty = 1; printf("EXAMPLE key %u down %u (%s)\n", k.code, k.down, VAL[g->cur]);
            }
            if (!g_open && !g_failed && disp_open()) { g_failed = 1; S->app_want = WANT_LEAVE; }
            if (g_open && dirty) {
                char a[32], b[32], d[48]; const char *ln[5] = { "Example", a, b, d, "MENU to exit" };
                snprintf(a, sizeof a, "%s!", TXT[g->cur]); snprintf(b, sizeof b, "Keys: %u", keys);
                if (have) snprintf(d, sizeof d, "Last key: %u %s", lastc, lastd ? "down" : "up"); else snprintf(d, sizeof d, "Last key: none");
                dirty = 0; render(ln, 5);
                printf("EXAMPLE SCREEN %dx%d | %s | %s | %s\n", g_dw, g_dh, a, b, d);
            }
            if (g_open && now_ms() - t_re >= REASSERT_MS) { t_re = now_ms(); cf_lmgr_reassert(&LM); }   /* the HMI takes the screen on hard keys */
        } else {
            if (g_open || g_inited) disp_close();
            S->app_want = 0; S->ridx = S->widx;  /* without the focus the keys are the HMI's */
        }
        snprintf(t, sizeof t, "%s, %u keys", TXT[g->cur], keys);
        if (strncmp(t, (const char *)S->status, sizeof t)) status(t);
        memset(&hs, 0, sizeof hs); hs.visible = 1;
        hud_text(hs.street, 24, TXT[g->cur]); snprintf(t, sizeof t, "%u", keys); hud_text(hs.dist, 12, t); hud_text(hs.unit, 6, "keys");
        hudfeed_put(hud, &hs);
        usleep(50000);
    }
    disp_close();
    printf("EXAMPLE EXIT clean\n");
    return 0;
}
