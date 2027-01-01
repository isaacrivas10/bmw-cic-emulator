/* bt.c -- the page of the CIC's own Bluetooth (car/bluetooth): make the CIC visible, compare and confirm the code of a phone, the phones
 * it remembers, remove one.  It starts cicbt and starts it again when it ended or gives no sign of life; everything else is cicbt's.
 * Knob: turn = choose, press = do.  A question starts on "No", and a press in its first second counts for nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include "cicapps.h"
#include "btshm.h"
#include "lmgr.h"
#include "qnx_backend.h"
#include "font8x8.h"
extern char **environ;

#define BG     0x101828FFu
#define WHITE  0xFFFFFFFFu
#define GOLD   0xFFD060FFu
#define GREY   0x98A0B0FFu
#define BAR    0x2A4A80FFu
static volatile int g_stop; static CicApp *S; static BtShm *H;
static CfQnxGfx G; static CfLmgr LM; static int g_open, g_inited, g_dw, g_dh;
static uint32_t *C; static unsigned g_stride;
static void on_term(int s) { (void)s; g_stop = 1; }
static unsigned ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned)(t.tv_sec * 1000ULL + t.tv_nsec / 1000000); }

static int shm_map(void)
{
    int fd = shm_open(BTSHM, O_RDWR | O_CREAT, 0600);
    if (fd < 0 || (ftruncate(fd, sizeof *H) && errno != EINVAL)) return 0;
    H = mmap(0, sizeof *H, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (H == MAP_FAILED) return 0;
    if (!BTSHM_VALID(H)) { memset(H, 0, sizeof *H); H->version = BTSHM_VERSION; H->size = sizeof *H; H->magic = BTSHM_MAGIC; }
    return 1;
}

/* ---- cicbt ---- */
static pid_t child; static unsigned next_try, pause_ms = 1000, beat, beat_t;
static void keep_running(void)
{
    unsigned now = ms(); int st;
    if (child > 0 && waitpid(child, &st, WNOHANG) == child) { printf("BT cicbt ended (%x), again in %u s\n", st, pause_ms / 1000); child = 0; H->state = 0; next_try = now + pause_ms; if (pause_ms < 60000) pause_ms *= 2; }
    if (child > 0) {
        if (H->beat != beat) { beat = H->beat; beat_t = now; if (now - next_try > 120000) pause_ms = 1000; }
        else if (now - beat_t > 20000) { printf("BT cicbt gives no sign of life: ended\n"); kill(child, SIGKILL); beat_t = now; }
        return;
    }
    if ((int)(now - next_try) >= 0) {
        char d[] = ".", *av[3] = { "cicbt", d, 0 }; int fds[3]; struct inheritance inh;
        if (H->pid && kill(H->pid, 0) == 0) { kill(H->pid, SIGKILL); usleep(300000); }      /* one of an earlier page that died */
        memset(&inh, 0, sizeof inh); fds[0] = open("/dev/null", O_RDONLY); fds[1] = 1; fds[2] = 2;
        child = spawn("./cicbt", 3, fds, &inh, av, environ); close(fds[0]);
        printf("BT cicbt started: pid %d\n", (int)child);
        beat = H->beat; beat_t = now; next_try = now + (child > 0 ? 0 : 5000);
        if (child < 0) child = 0;
    }
}
static void order(unsigned cmd, unsigned arg) { H->cmd = cmd; H->arg = arg; __asm__ __volatile__("" ::: "memory"); H->cmd_seq++; printf("BT DO %u\n", cmd); }

/* ---- screen ---- */
static void disp_close(void) { if (g_open) { cf_lmgr_close(&LM); g_open = 0; printf("BT screen given back\n"); } if (g_inited) { cf_qnx_gfx_finish(&G); g_inited = 0; } S->screen_owned = 0; }
static int disp_open(void)
{
    int w = 0, h = 0;
    memset(&G, 0, sizeof G); memset(&LM, 0, sizeof LM);
    if (cf_qnx_gfx_init(&G, &w, &h)) return -1;
    g_inited = 1;
    if (cf_lmgr_open(&LM, &cf_qnx_lmgr_ops, &G, w, h)) { disp_close(); return -1; }
    g_open = 1; g_dw = w; g_dh = h;
    return 0;
}
static void box(int x, int y, int w, int h, uint32_t c) { int i, j; for (j = y < 0 ? 0 : y; j < y + h && j < g_dh; j++) for (i = x < 0 ? 0 : x; i < x + w && i < g_dw; i++) C[(size_t)j * g_stride + i] = c; }
static void text(int x, int y, const char *s, uint32_t c, int sc)
{
    for (; *s; s++, x += 8 * sc) { const unsigned char *g = FONT8X8[(*s >= 32 && *s < 127 ? *s : '?') - 32]; int r, q; for (r = 0; r < 8; r++) for (q = 0; q < 8; q++) if (g[r] >> q & 1) box(x + q * sc, y + r * sc, sc, sc, c); }
}

enum { P_LIST, P_CODE, P_REMOVE };
typedef struct { char t[48], r[16]; } Row;
static int page, sel, which; static unsigned page_t, asked;

static int rows(Row *o)                                 /* what can be chosen now */
{
    int n = 0, i;
    if (page != P_LIST) { snprintf(o[0].t, 48, "No"); snprintf(o[1].t, 48, page == P_CODE ? "Yes, pair" : "Yes, remove"); o[0].r[0] = o[1].r[0] = 0; return 2; }
    if (H->state != 2) return 0;
    if (H->visible_s) { snprintf(o[n].t, 48, "Visible now: press to hide"); snprintf(o[n++].r, 16, "%u s", H->visible_s); } else { snprintf(o[n].t, 48, "Make visible"); o[n++].r[0] = 0; }
    for (i = 0; i < BTSHM_PHONES; i++) if (H->phone[i].used) { snprintf(o[n].t, 48, "%.30s", H->phone[i].name[0] ? H->phone[i].name : "Phone"); snprintf(o[n++].r, 16, "%s", H->phone[i].connected ? "connected" : ""); }
    return n;
}
static int phone_of(int row) { int i, n = 1; for (i = 0; i < BTSHM_PHONES; i++) if (H->phone[i].used && n++ == row) return i; return -1; }

static void render(void)
{
    static const char *const ST[] = { "No stick, or not answering", "Starting", "", "Not working: trying again" };
    Row r[2 + BTSHM_PHONES]; int n = rows(r), i, sc, m = g_dw / 24, y, lh; char a[64]; const char *head = "Bluetooth", *l1 = "", *l2 = "";
    if (!(C = (uint32_t *)cf_lmgr_canvas(&LM, &g_stride))) return;
    g_stride /= 4; sc = g_dw >= 1000 ? 3 : 2; lh = 14 * sc;
    if (sel >= n) sel = n ? n - 1 : 0;
    box(0, 0, g_dw, g_dh, BG);
    if (page == P_CODE) { head = "Pair with this phone?"; l1 = "Is the same number on the phone?"; }
    else if (page == P_REMOVE) { head = "Remove this phone?"; l1 = H->phone[which].name; l2 = "It must be paired again after that."; }
    else if (H->state != 2) l1 = ST[H->state & 3];
    else l1 = H->visible_s ? "Search for new devices on the phone now" : "Paired phones connect by themselves";
    text(m, m / 2, head, GOLD, sc + 1); y = m / 2 + 16 * sc;
    if (page == P_CODE) { snprintf(a, sizeof a, "%03u %03u", asked / 1000, asked % 1000); text(m, y, a, WHITE, sc * 3); y += 30 * sc; }
    text(m, y, l1, GREY, sc); y += lh; if (*l2) { text(m, y, l2, GREY, sc); y += lh; }
    y += 4 * sc;
    for (i = 0; i < n; i++, y += lh) { if (i == sel) box(m / 2, y - 3 * sc, g_dw - m, lh, BAR); text(m, y, r[i].t, WHITE, sc); text(g_dw - m - 8 * sc * (int)strlen(r[i].r), y, r[i].r, GREY, sc); }
    text(m, g_dh - 12 * sc, "MENU to leave", GREY, sc > 2 ? 2 : 1);
    if (cf_lmgr_commit(&LM, 0, 0, g_dw, g_dh) == 0) S->screen_owned = 1;
    { static int was = -1; int is = page << 16 | sel << 8 | n; if (is != was) { was = is; printf("BT SCREEN page %d sel %d rows %d%s\n", page, sel, n, page == P_CODE ? " (a code)" : ""); } }      /* not every second of the countdown */
}

static void go(int p) { page = p; sel = 0; page_t = ms(); }
static void press(void)
{
    if (page != P_LIST) {
        if (ms() - page_t < 1000) return;
        if (page == P_CODE) order(sel ? BTC_YES : BTC_NO, asked); else if (sel) order(BTC_FORGET, which);
        go(P_LIST);
    } else if (H->state == 2) {
        if (!sel) order(H->visible_s ? BTC_HIDE : BTC_VISIBLE, 0);
        else if ((which = phone_of(sel)) >= 0) go(P_REMOVE);
    }
}

int main(void)
{
    const char *e = getenv("CICAPP_SLOT"); CicAppsShm *P; int fd, slot = e ? atoi(e) : -1, noscreen = 0, i, n; unsigned was = 0, dirty = 0, gen = 0, t_re = 0; char st[CICAPPS_STATUS];
    { static char b[1024]; setvbuf(stdout, b, _IOLBF, sizeof b); }
    signal(SIGTERM, on_term); signal(SIGHUP, SIG_IGN);
    if (slot < 0 || slot >= CICAPPS_MAX || (fd = shm_open(CICAPPS_SHM, O_RDWR, 0)) < 0) { printf("BT no slot: started by the supervisor only\n"); return 2; }
    P = mmap(0, sizeof *P, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (P == MAP_FAILED || !CICAPPS_VALID(P)) { printf("BT another platform version\n"); return 2; }
    S = &P->app[slot]; S->ridx = S->widx; S->app_want = 0; S->set.version = 0;
    if (!shm_map()) { printf("BT no shared memory\n"); return 2; }
    H->state = 0; next_try = ms();
    printf("BT UP pid=%d slot=%d\n", getpid(), slot);
    while (!g_stop) {
        S->app_beat++; H->page_beat++;
        keep_running();
        if (H->ask && page != P_CODE) { asked = H->code; go(P_CODE); dirty = 1; }
        if (page == P_CODE && (!H->ask || H->code != asked)) { go(P_LIST); dirty = 1; }
        if (page == P_REMOVE && !H->phone[which].used) { go(P_LIST); dirty = 1; }
        if (H->gen != gen) { gen = H->gen; dirty = 1; }
        for (i = 0, n = 0; i < BTSHM_PHONES; i++) n += H->phone[i].used && H->phone[i].connected;
        if (H->ask) snprintf(st, sizeof st, "open it: a phone wants to pair"); else if (H->state != 2) snprintf(st, sizeof st, "%s", H->state == 1 ? "starting" : H->state == 3 ? "not working" : "no stick");
        else if (H->visible_s) snprintf(st, sizeof st, "visible"); else snprintf(st, sizeof st, "%d connected", n);
        if (strncmp(st, (const char *)S->status, sizeof st)) { snprintf((char *)S->status, sizeof S->status, "%s", st); S->status_seq++; printf("BT STATUS %s\n", st); }
        if (S->focus != was) { was = S->focus; noscreen = 0; dirty = 1; if (page == P_REMOVE) go(P_LIST); }
        if (S->focus) {
            while (S->ridx != S->widx) {
                CicEv k = S->ev[S->ridx % CICAPPS_NEV]; Row r[2 + BTSHM_PHONES]; S->ridx++; n = rows(r);
                if (k.down) continue;                   /* presses count when released */
                if (k.code == 13 || k.code == 10) { sel += k.code == 13 && k.steps ? k.steps : 1; if (sel >= n) sel = n ? n - 1 : 0; }
                else if (k.code == 14 || k.code == 9) { sel -= k.code == 14 && k.steps ? k.steps : 1; if (sel < 0) sel = 0; }
                else if (k.code == 8) press();
                dirty = 1;
            }
            if (!g_open && !noscreen && disp_open()) { noscreen = 1; S->app_want = WANT_LEAVE; printf("BT screen: not available\n"); }
            if (g_open && dirty) { dirty = 0; render(); }
            if (g_open && ms() - t_re >= 500) { t_re = ms(); cf_lmgr_reassert(&LM); }
        } else { if (g_open || g_inited) disp_close(); S->app_want = 0; S->ridx = S->widx; }
        usleep(50000);
    }
    disp_close();
    if (child > 0) { kill(child, SIGTERM); for (i = 0; i < 20 && waitpid(child, &n, WNOHANG) != child; i++) usleep(100000); if (i == 20) { kill(child, SIGKILL); waitpid(child, &n, 0); } }
    printf("BT EXIT clean\n");
    return 0;
}
