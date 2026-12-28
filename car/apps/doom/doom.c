/* doom.c -- Doom (doomgeneric) as a platform app (car/platform/README.md, docs/native-apps.md).
 *
 * Started by the supervisor on Open.  The platform contract (cicapps.h):
 *   slot      CICAPP_SLOT + the shared memory CICAPPS_SHM; heartbeat app_beat; status text ("playing", "paused", "no WAD").
 *   screen    Doom draws into its own layermanager displayable (cid 301, lmgr.c + qnx_backend.c) and shows it alone while the slot
 *             has the focus (screen_owned = 1).  Focus lost (MENU, any hard key the HMI takes): the HMI's displayable (256) is shown
 *             again and the game pauses.  Exit (SIGTERM, Doom's own Quit): the HMI's displayable is shown and ours unregistered.
 *             After a crash or a kill the supervisor shows the HMI's displayable (screen_owned).
 *   keys      from the slot's key ring while focused: pad N/E/S/W -> the arrow keys (held while held), knob press -> FIRE and
 *             ENTER, knob rotation -> one LEFT/RIGHT tap per detent, BACK (WANT_BACK) -> ESCAPE (Doom's menu).  MENU leaves.
 *   files     the WAD (doom2.wad or doom.wad) in the app directory; Doom's own config and saves go to the app directory (its cwd).
 *             No WAD: status "no WAD", nothing is drawn, the next key leaves (WANT_LEAVE).
 * Threads: every gf_* / lmgr* call runs on the present thread (dg_present.c); the render thread (Doom) only writes canvas memory.
 * Output lines "DOOM ..." go to the supervisor's log (or the console in the emulator).  No settings. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/time.h>

#include "doomgeneric.h"
#include "doomkeys.h"
#include "cicapps.h"
#include "lmgr.h"
#include "qnx_backend.h"
#include "dg_scale.h"
#include "dg_present.h"

#define HMI_CID       256
#define FOCUS_MS      100u    /* the present thread looks at the focus this often */
#define REASSERT_MS   500u    /* ... and shows our displayable again this often while focused (the HMI takes it on hard keys) */
#define PRESENT_FAILS 3
#define GRACE_MS      5000u
#define NQ            64

enum { EV_BACK = 2, EV_PUSH = 8, EV_N = 9, EV_S = 10, EV_W = 11, EV_E = 12, EV_CW = 13, EV_CCW = 14 };

static CicApp *S;
static volatile sig_atomic_t s_stop;
static uint32_t s_ms0, s_paused_ms, s_pause_t;
static int s_paused;
static unsigned long s_frames;

/* ---- present thread state ---- */
static CfQnxGfx s_gfx;
static CfLmgr s_lmgr;
static int s_opened, s_inited, s_shown = 1;
static uint32_t s_last_re;
static uint32_t *s_canvas[DG_PRESENT_NCANVAS];
static size_t s_cstride;
static int s_dw, s_dh, s_rx, s_ry, s_rw, s_rh;
static DgPresent s_pr;
static int s_finished;

static uint32_t now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)((uint32_t)tv.tv_sec * 1000u + (uint32_t)(tv.tv_usec / 1000u));
}
static void status(const char *t)
{
    if (strncmp((const char *)S->status, t, CICAPPS_STATUS)) { snprintf((char *)S->status, sizeof S->status, "%s", t); S->status_seq++; }
}
static void beat(void) { S->app_beat++; }

/* ---- present thread ---- */
static void fill_black(uint32_t *c)
{
    size_t n = s_cstride * (size_t)s_dh, i;
    for (i = 0; i < n; i++) c[i] = 0x000000FFu;    /* 0xRRGGBBAA opaque black */
}
static int pt_setup(void *u)
{
    int dw = 0, dh = 0, i;
    (void)u;
    memset(&s_gfx, 0, sizeof s_gfx);
    memset(&s_lmgr, 0, sizeof s_lmgr);
    if (cf_qnx_gfx_init(&s_gfx, &dw, &dh) != 0) { fprintf(stderr, "DOOM gfx_init failed\n"); return -1; }
    s_inited = 1;
    if (dw < 1 || dh < 1) { fprintf(stderr, "DOOM no display\n"); return -1; }
    if (cf_lmgr_open(&s_lmgr, &cf_qnx_lmgr_ops, &s_gfx, dw, dh) != 0) { fprintf(stderr, "DOOM lmgr_open failed\n"); return -1; }
    s_opened = 1;
    while (s_lmgr.ncanvas < DG_PRESENT_NCANVAS)
        if (cf_lmgr_add_canvas(&s_lmgr) < 0) { fprintf(stderr, "DOOM canvas failed\n"); return -1; }
    for (i = 0; i < DG_PRESENT_NCANVAS; i++) {
        unsigned stride = 0;
        unsigned char *c = cf_lmgr_canvas_at(&s_lmgr, i, &stride);
        if (!c || (stride & 3u) || (i && stride / 4u != s_cstride)) { fprintf(stderr, "DOOM canvas %d unusable\n", i); return -1; }
        s_canvas[i] = (uint32_t *)c;
        s_cstride = stride / 4u;
    }
    s_dw = dw; s_dh = dh;
    s_rh = dh; s_rw = dh * 4 / 3;                   /* Doom's 320x200 at its 4:3 shape: 640x480, centred */
    if (s_rw > dw) s_rw = dw;
    s_rx = (dw - s_rw) / 2; s_ry = (dh - s_rh) / 2;
    for (i = 0; i < DG_PRESENT_NCANVAS; i++) fill_black(s_canvas[i]);
    S->screen_owned = 1;                            /* the first commit shows our displayable */
    s_last_re = now_ms();
    return 0;
}
static int pt_present(void *u, int c, unsigned long frame, int snap)
{
    (void)u; (void)frame; (void)snap;
    return cf_lmgr_commit_from(&s_lmgr, c, s_rx, s_ry, s_rw, s_rh);
}
/* called every FOCUS_MS: the focus decides whose displayable is shown */
static int pt_reassert(void *u)
{
    uint32_t t = now_ms();
    int rc = 0;
    (void)u;
    if (S->focus) {
        if (!s_shown || t - s_last_re >= REASSERT_MS) {
            rc = cf_lmgr_reassert(&s_lmgr); s_last_re = t;
            if (!s_shown) fprintf(stderr, "DOOM focus: our displayable shown (rc %d)\n", rc);
            s_shown = 1; S->screen_owned = 1;
        }
    } else if (s_shown && s_lmgr.show_attempted) {
        rc = s_lmgr.ops->show(s_lmgr.user, HMI_CID);
        s_shown = 0; S->screen_owned = 0;
        fprintf(stderr, "DOOM focus lost: HMI displayable shown (rc %d)\n", rc);
    }
    return rc;
}
static void pt_teardown(void *u)
{
    (void)u;
    if (s_opened) {
        int rc = cf_lmgr_close(&s_lmgr);           /* shows the HMI's displayable, unregisters ours */
        s_opened = 0;
        fprintf(stderr, "DOOM display given back (rc %d)\n", rc);
    }
    if (s_inited) { cf_qnx_gfx_finish(&s_gfx); s_inited = 0; }
    S->screen_owned = 0;
    fflush(stderr);
}
static void pt_abandon(void *u)
{
    (void)u;
    fprintf(stderr, "DOOM exit: render thread unresponsive %u ms after stop (display given back)\n", GRACE_MS);
    fflush(stderr);
    _exit(2);
}
static const DgPresentOps s_pt_ops = { pt_setup, pt_present, pt_reassert, pt_teardown, pt_abandon, now_ms };

/* ---- render thread ---- */
static void dg_finish(void)
{
    if (s_finished) return;
    s_finished = 1;
    dg_present_stop(&s_pr);                         /* joins the present thread: its last act gives the display back */
    fprintf(stderr, "DOOM exit: frames=%lu presented=%lu\n", s_frames, s_pr.presented);
    fflush(stderr);
}
static void dg_quit(int code, const char *why)
{
    fprintf(stderr, "DOOM quit: %s\n", why);
    dg_finish();
    exit(code);
}
static void at_exit(void) { dg_finish(); }
static void on_stop(int sig) { (void)sig; s_stop = 1; }

/* key queue: ring events -> Doom key events */
static unsigned char q_key[NQ], q_down[NQ];
static unsigned q_r, q_w;
static void push(int down, unsigned char k) { if (q_w - q_r < NQ) { q_key[q_w % NQ] = k; q_down[q_w % NQ] = (unsigned char)down; q_w++; } }
static void keys_in(void)
{
    while (S->ridx != S->widx) {
        CicEv k = S->ev[S->ridx % CICAPPS_NEV]; unsigned n;
        S->ridx++;
        switch (k.code) {
        case EV_N: push(k.down != 0, KEY_UPARROW); break;
        case EV_S: push(k.down != 0, KEY_DOWNARROW); break;
        case EV_W: push(k.down != 0, KEY_LEFTARROW); break;
        case EV_E: push(k.down != 0, KEY_RIGHTARROW); break;
        case EV_PUSH: push(k.down != 0, KEY_FIRE); push(k.down != 0, KEY_ENTER); break;
        case EV_BACK: if (k.down) { push(1, KEY_ESCAPE); push(0, KEY_ESCAPE); } break;
        case EV_CW: case EV_CCW:
            for (n = 0; n < (k.steps ? k.steps : 1) && n < 8; n++) {
                push(1, k.code == EV_CW ? KEY_RIGHTARROW : KEY_LEFTARROW); push(0, k.code == EV_CW ? KEY_RIGHTARROW : KEY_LEFTARROW);
            }
            break;
        default: break;
        }
        fprintf(stderr, "DOOM key %u down %u steps %u\n", k.code, k.down, k.steps);
    }
}

void DG_Init(void)
{
    memset(&s_pr, 0, sizeof s_pr);
    s_pr.ops = &s_pt_ops;
    s_pr.reassert_ms = FOCUS_MS;
    s_pr.grace_ms = GRACE_MS;
    s_pr.max_fails = PRESENT_FAILS;
    s_pr.ext_stop = &s_stop;
    if (dg_present_start(&s_pr) != 0) dg_quit(1, "display not available");
    if (dg_scale_init(DOOMGENERIC_RESX, DOOMGENERIC_RESY, s_rw, s_rh) != 0) dg_quit(1, "unsupported geometry");
    fprintf(stderr, "DOOM display %dx%d, game %dx%d at %d,%d\n", s_dw, s_dh, s_rw, s_rh, s_rx, s_ry);
}
void DG_DrawFrame(void)
{
    int c;
    beat();
    if (s_stop) dg_quit(0, "signal");
    c = dg_present_acquire(&s_pr, NULL);
    if (c < 0) { if (s_stop) dg_quit(0, "signal"); dg_quit(1, s_pr.failed ? "present failed" : "present thread stopped"); }
    dg_scale_frame(DG_ScreenBuffer, s_canvas[c] + (size_t)s_ry * s_cstride + (size_t)s_rx, s_cstride);
    dg_present_submit(&s_pr, c, s_frames + 1, 0);
    s_frames++;
    if (s_frames % 350u == 0) fprintf(stderr, "DOOM f=%lu presented=%lu\n", s_frames, s_pr.presented);
}
void DG_SleepMs(uint32_t ms) { beat(); if (ms) usleep((useconds_t)ms * 1000u); }
/* game time stands still while paused (unfocused): no catch-up burst of tics at the return */
uint32_t DG_GetTicksMs(void) { return (s_paused ? s_pause_t : now_ms()) - s_ms0 - s_paused_ms; }
int DG_GetKey(int *pressed, unsigned char *key)
{
    if (S->focus) keys_in(); else S->ridx = S->widx;          /* without the focus the keys are the HMI's */
    if (q_r == q_w) return 0;
    *key = q_key[q_r % NQ]; *pressed = q_down[q_r % NQ]; q_r++;
    return 1;
}
void DG_SetWindowTitle(const char *title) { (void)title; }

static const char *wad(char *b, size_t n)
{
    static const char *const names[] = { "doom2.wad", "doom.wad", "doom1.wad", "freedoom2.wad", "freedoom1.wad" };
    unsigned i;
    for (i = 0; i < sizeof names / sizeof names[0]; i++)
        if (access(names[i], R_OK) == 0) { snprintf(b, n, "%s", names[i]); return b; }
    return NULL;
}

/* The version of the IWAD's attract demos (first byte of lump DEMO1): 106 = v1.666, 107 = v1.7, 108 = v1.8, 109 = v1.9.  The engine
 * emulates v1.9 unless told otherwise, and a demo of another version desyncs and ends the game with an I_Error (seen with a v1.666
 * doom2.wad: "R_DrawSpriteRange: bad texturecolumn").  Returns the -gameversion value for it, or NULL for the default. */
static const char *demo_gameversion(const char *path)
{
    FILE *f = fopen(path, "rb"); unsigned char h[12], d[16], v = 0; long n, off, i;
    if (!f) return NULL;
    if (fread(h, 1, 12, f) == 12 && (!memcmp(h, "IWAD", 4) || !memcmp(h, "PWAD", 4))) {
        n = h[4] | h[5] << 8 | h[6] << 16 | (long)h[7] << 24; off = h[8] | h[9] << 8 | h[10] << 16 | (long)h[11] << 24;
        if (n > 0 && n < 100000 && fseek(f, off, SEEK_SET) == 0)
            for (i = 0; i < n && fread(d, 1, 16, f) == 16; i++)
                if (!memcmp(d + 8, "DEMO1\0\0\0", 8)) {
                    long pos = d[0] | d[1] << 8 | d[2] << 16 | (long)d[3] << 24;
                    if (fseek(f, pos, SEEK_SET) != 0 || fread(&v, 1, 1, f) != 1) v = 0;
                    break;
                }
    }
    fclose(f);
    return v == 106 ? "1.666" : v == 107 ? "1.7" : v == 108 ? "1.8" : NULL;
}

int main(int argc, char **argv)
{
    const char *e = getenv("CICAPP_SLOT"); CicAppsShm *P; int fd, slot = e ? atoi(e) : -1; char w[32];
    char *dargv[8]; int dargc = 0; const char *gv;
    uint32_t next, frame_ms = 1000u / 35u;          /* Doom's own tic rate */
    (void)argc;
    { static char b[1024]; setvbuf(stderr, b, _IOLBF, sizeof b); }       /* whole lines: size 0 means unbuffered on QNX */
    signal(SIGHUP, SIG_IGN); signal(SIGINT, on_stop); signal(SIGTERM, on_stop); signal(SIGPIPE, SIG_IGN);
    if (slot < 0 || slot >= CICAPPS_MAX || (fd = shm_open(CICAPPS_SHM, O_RDWR, 0)) < 0) { fprintf(stderr, "DOOM no slot: started by the supervisor only\n"); return 2; }
    P = mmap(0, sizeof *P, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (P == MAP_FAILED || !CICAPPS_VALID(P)) { fprintf(stderr, "DOOM shared memory is not platform version %d\n", CICAPPS_VERSION); return 2; }
    S = &P->app[slot];
    S->ridx = S->widx; S->app_want = WANT_BACK; S->screen_owned = 0;
    S->set.version = 0; S->set.n = 0;               /* no settings */
    fprintf(stderr, "DOOM UP pid=%d slot=%d\n", getpid(), slot);
    if (!wad(w, sizeof w)) {
        fprintf(stderr, "DOOM no WAD: put doom2.wad (or doom.wad) into the app directory; nothing drawn\n");
        status("no WAD"); S->app_want = WANT_LEAVE;
        while (!s_stop) { beat(); if (!S->focus) S->ridx = S->widx; usleep(200000); }
        return 0;
    }
    status("starting");
    dargv[dargc++] = argv[0]; dargv[dargc++] = "-iwad"; dargv[dargc++] = w;
    if ((gv = demo_gameversion(w))) { dargv[dargc++] = "-gameversion"; dargv[dargc++] = (char *)gv; }
    dargv[dargc] = NULL;
    atexit(at_exit);
    s_ms0 = now_ms();
    doomgeneric_Create(dargc, dargv);                /* DG_Init takes the display */
    fprintf(stderr, "DOOM running: %s%s%s\n", w, gv ? " as v" : "", gv ? gv : "");
    next = DG_GetTicksMs();
    for (;;) {
        uint32_t now;
        beat();
        if (s_stop) dg_quit(0, "signal");
        if (!S->focus) {                             /* paused: the HMI has the screen (shown by the present thread) */
            if (!s_paused) { s_paused = 1; s_pause_t = now_ms(); fprintf(stderr, "DOOM paused (focus lost)\n"); }
            status("paused"); S->ridx = S->widx;
            usleep(50000);
            continue;
        }
        if (s_paused) { s_paused = 0; s_paused_ms += now_ms() - s_pause_t; next = DG_GetTicksMs(); fprintf(stderr, "DOOM resumed\n"); }
        status("playing");
        doomgeneric_Tick();
        next += frame_ms;
        now = DG_GetTicksMs();
        if ((int32_t)(next - now) > 0) DG_SleepMs(next - now);
        else if ((int32_t)(now - next) > 250) next = now;
    }
    return 0;
}
