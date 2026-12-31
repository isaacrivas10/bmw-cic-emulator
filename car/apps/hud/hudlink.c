/* hudlink.c -- the one connection to the head-up display.  Started once by the hud app, then on its own until the CIC goes to sleep.
 *
 * It draws the picture in HUD_SHM (hudshm.h) through BMW's navigation, the gateway to the display (docs/hud.md).  The rules there:
 *   - LEAVING THE CHANNEL RESTARTS THE CIC.  So it ignores every signal it can, never ends once connected, and only leaves when the user
 *     asks for it on the app's dashboard (quit).  When the app is gone or silent it takes the picture away and waits for the next one.
 *   - no name_open: the channel's number comes from HmiMain's own connection (attach).  It never opens "mtp00-out".
 *   - it connects only when there is something to show, and only after BMW's own data said that this is the display we know (look).
 *   - BMW's guidance wins: our frame is hidden and nothing more is sent until it ends.
 *   - one failed send: never send again, stay connected.
 * Reads HmiMain's and the navigation's /proc/PID/as (O_RDONLY); writes its log (log/hudlink.log) and the shared memory. */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <sched.h>
#include <time.h>
#include <devctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include "hudshm.h"
#include "grow.h"
#define LOG "/mnt/hbuser/cicapps/log/hudlink.log"
#define MOST_ITEMS 40                                                      /* shapes added to a picture on show before it is drawn anew */

/* BMW's navigation, B1107-501-1123S and -1121A (the same code): its code, and its display object (car/tools/hudread.c, hudread_decode.py) */
enum { OBJ = 3684, BLOCK = 16384, MAX_MAPS = 4096, MAX_KB = 131072 };
#define CODE_AT 0x089cda2cUL
static const unsigned char CODE[8] = { 0x86, 0x2f, 0x53, 0x68, 0x96, 0x2f, 0x63, 0x69 };
#define VPTR0  0x09ad6238UL
#define VPTR24 0x09ad63ecUL
#define VPTR76 0x09ad6418UL
enum { O_BMW1 = 2804, O_DEV = 2824, O_CONN = 2848, O_BMW2 = 2852, O_KIND = 2948, O_AREAS = 2988 };
enum { FRAME, STREET, DIST, UNIT, ARROW_A, ARROW_B, NAREA };              /* six words at O_AREAS */
/* the displays we know, by BMW's number at O_KIND (from the car's coding GUIDING_KOMBI_HUD); docs/hud.md, "Kinds of display" */
static const struct Display { unsigned char kind, unit; const char *name; } DISPLAYS[] = {      /* unit: it has an area for the unit; else it goes behind the number */
    { 2, 1, "L6 Kombi HUD" }, { 1, 0, "Rueko mit HUD" } };
static const struct Display *disp;

static HudShm *H; static FILE *lg; static int nlog;
static pid_t srv, hmi; static int as_ = -1, coid = -1, dead;
static unsigned long obj; static unsigned dev, area[NAREA];
static HudScene on; static int clean_, framed, front, items;                     /* what the display shows; front: 0 = arrow A, 1 = arrow B */

static void say(const char *f, ...)
{
    va_list a; struct timespec t;
    if (!lg || nlog++ > 2000) return;
    clock_gettime(CLOCK_MONOTONIC, &t); fprintf(lg, "%ld.%03ld ", (long)t.tv_sec, t.tv_nsec / 1000000);
    va_start(a, f); vfprintf(lg, f, a); va_end(a); fputc('\n', lg); fflush(lg);
}
static unsigned ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned)(t.tv_sec * 1000ULL + t.tv_nsec / 1000000); }
static void state(unsigned s) { if (H->link_state != s) { H->link_state = s; say("state %u", s); } }

static int peek(unsigned long at, void *to, int n) { return lseek(as_, (off_t)at, SEEK_SET) == (off_t)at && read(as_, to, n) == n; }
static unsigned long word(const unsigned char *p) { return p[0] | p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24; }
static unsigned long wat(unsigned long at) { unsigned char b[4]; return peek(at, b, 4) ? word(b) : 0; }

static pid_t find_hmi(void)
{
    DIR *d = opendir("/proc"); struct dirent *e; pid_t p = 0;
    while (d && !p && (e = readdir(d))) {
        struct { procfs_debuginfo i; char more[256]; } u; char as[40], *b; int fd, pid = atoi(e->d_name);
        if (pid <= 1) continue;
        sprintf(as, "/proc/%d/as", pid);
        if ((fd = open(as, O_RDONLY)) == -1) continue;
        memset(&u, 0, sizeof u);
        if (devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &u, sizeof u, 0) == EOK) {
            b = strrchr(u.i.path, '/'); b = b ? b + 1 : u.i.path;
            if (!strcmp(b, "HmiMain") || !strcmp(b, "HmiMain.elf")) p = pid;
        }
        close(fd);
    }
    if (d) closedir(d);
    return p;
}
/* HmiMain's two connections to the gateway (side channels 1 and 2; kernel query only) */
static int servers(struct _server_info *si)
{
    int i;
    for (i = 0; i < 2; i++) if (ConnectServerInfo(hmi, _NTO_SIDE_CHANNEL + 1 + i, &si[i]) == -1) return 0;
    return si[0].pid == si[1].pid && si[0].chid != si[1].chid;
}

/* finds BMW's display object; 1 found */
static int search(void)
{
    static procfs_mapinfo map[MAX_MAPS]; static unsigned char b[BLOCK]; int n = 0, i, k; long kb = 0, since = 0;
    if (devctl(as_, DCMD_PROC_MAPINFO, map, sizeof map, &n) != EOK) return 0;
    if (n > MAX_MAPS) n = MAX_MAPS;
    for (i = 0; i < n; i++) {
        unsigned long at = (unsigned long)map[i].vaddr, end = at + (unsigned long)map[i].size;
        if (map[i].flags & MAP_PHYS || !(map[i].flags & MAP_ANON) || (map[i].flags & MAP_TYPE) != MAP_PRIVATE) continue;
        while (at < end) {
            int want = end - at < BLOCK ? (int)(end - at) : BLOCK, got;
            got = lseek(as_, (off_t)at, SEEK_SET) == (off_t)at ? read(as_, b, want) : -1;
            if (got < 4) { at += 4096; continue; }
            for (k = 0; k + 4 <= got; k += 4)
                if (word(b + k) == VPTR0 && wat(at + k + 24) == VPTR24 && wat(at + k + 76) == VPTR76) { obj = at + k; return 1; }
            at += got & ~3; kb += got >> 10; since += got >> 10;
            if (since >= 128) { since = 0; delay(5); }                    /* as hudread: never a long stretch at once */
            if (kb > MAX_KB) return 0;
        }
    }
    return 0;
}
/* reads the terminal and the areas.  1: as we know it, 0: not there yet, -1: another display, never draw */
static int look(void)
{
    unsigned char r[OBJ], c[88], f[4]; unsigned a[NAREA], d; unsigned long t; int i, k; const struct Display *w = 0;
    if (!obj || !peek(obj, r, OBJ) || word(r) != VPTR0 || word(r + 24) != VPTR24 || word(r + 76) != VPTR76) { obj = 0; return 0; }
    if (!word(r + O_CONN) || !(t = word(r + O_DEV)) || !peek(t + 1932 + 172, f, 4) || !word(f) || !peek(word(f), c, sizeof c)) return 0;
    d = c[18] | c[19] << 8;
    if (!d || d == 0x7fff) return 0;
    for (i = 0; i < NAREA; i++) if (!(a[i] = (unsigned)word(r + O_AREAS + 4 * i)) && i != UNIT) return 0;
    for (i = 0; i < (int)(sizeof DISPLAYS / sizeof DISPLAYS[0]); i++) if (DISPLAYS[i].kind == r[O_KIND]) w = &DISPLAYS[i];
    if (c[16] != 0x82 || c[84] || !w) { say("another display: block %02x instance %02x kind %u", c[16], c[84], r[O_KIND]); return -1; }
    if (w->unit && !a[UNIT]) return 0;
    if (!w->unit && a[UNIT]) { say("areas not as expected"); return -1; }
    if (w != disp) say("display: kind %u, %s, address %04x", w->kind, w->name, d);
    for (i = 0; i < NAREA; i++) for (k = 0; k < i; k++) if (a[i] > 255 || a[k] == a[i]) { say("areas not as expected"); return -1; }
    if (coid != -1 && (d != dev || w != disp || memcmp(a, area, sizeof area))) { say("the display was set up again"); clean_ = framed = 0; }
    dev = d; disp = w; memcpy(area, a, sizeof area);
    return 1;
}
static int bmw_guides(void) { return wat(obj + O_BMW1) || wat(obj + O_BMW2); }

/* The gateway's "in" channel: the one of HmiMain's two that no HmiMain thread waits on.  Anything unexpected: not connected */
static int attach(void)
{
    struct _server_info si[2]; procfs_status st; char as[32]; int i, fd, out = 0;
    if (!servers(si) || si[0].pid != srv) return 0;
    sprintf(as, "/proc/%d/as", (int)hmi);
    if ((fd = open(as, O_RDONLY)) == -1) return 0;
    for (i = 1; i < 200 && !out; i++) {
        memset(&st, 0, sizeof st); st.tid = i;
        if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, 0) != EOK) break;
        i = st.tid;
        if ((st.state == STATE_REPLY || st.state == STATE_SEND) && st.blocked.connect.pid == srv) out = st.blocked.connect.chid;
    }
    close(fd);
    if (out != si[0].chid && out != si[1].chid) return 0;
    coid = ConnectAttach(0, srv, out == si[0].chid ? si[1].chid : si[0].chid, _NTO_SIDE_CHANNEL, 0);
    say("connected %d (out chid %d of %d, %d)", coid, out, si[0].chid, si[1].chid);
    return coid != -1;
}

static int cmd(unsigned fkt, unsigned a, const unsigned char *d, int n)
{
    unsigned char b[96]; int len = 14 + n, back = 0, rc; _Uint64t lim = 3000000000ULL;
    if (dead) return 0;
    b[0] = 0; b[1] = len; b[2] = 2; b[3] = 1;
    b[4] = dev >> 8; b[5] = dev; b[6] = 0x82; b[7] = 0;
    b[8] = fkt >> 8; b[9] = fkt; b[10] = 6; b[11] = 1; b[12] = 0; b[13] = a;
    memcpy(b + 14, d, n);
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &lim, NULL);
    rc = MsgSend_r(coid, b, len, &back, sizeof back);
    if (rc < 0 || back != len) { dead = 1; say("send failed, never again: function %03x rc %d back %d", fkt, rc, back); state(LINK_FAILED); return 0; }
    { unsigned p = H->pace; delay(p < PACE_MIN || p > PACE_SLOW ? PACE_SLOW : p); }
    return 1;
}
static int show(unsigned a, int yes) { unsigned char v = yes; return cmd(0x204, a, &v, 1); }
static int text(unsigned a, const unsigned short *t)
{
    unsigned char d[64]; int n = 1;
    for (d[0] = 0; *t && n < 60; t++) { d[n++] = *t >> 8; d[n++] = *t; }
    d[n++] = 0; d[n++] = 0;
    return cmd(0x210, a, d, n);
}
/* the number and its unit, if they are not what is on show */
static int value(const HudScene *s)
{
    int unit = memcmp(s->unit, on.unit, sizeof on.unit), dist = memcmp(s->dist, on.dist, sizeof on.dist);
    if (disp->unit) {
        if (unit) { if (!text(area[UNIT], s->unit)) return 0; memcpy(on.unit, s->unit, sizeof on.unit); }
        if (dist && !text(area[DIST], s->dist)) return 0;
    } else if (unit || dist) {
        unsigned short t[20]; int n = 0, i;
        for (i = 0; i < 11 && s->dist[i]; i++) t[n++] = s->dist[i];
        if (n && s->unit[0]) t[n++] = ' ';
        for (i = 0; i < 5 && s->unit[i]; i++) t[n++] = s->unit[i];
        t[n] = 0;
        if (!text(area[DIST], t)) return 0;
        memcpy(on.unit, s->unit, sizeof on.unit);
    }
    memcpy(on.dist, s->dist, sizeof on.dist);
    return 1;
}
static int number(int means) { int n = means >= HUD_NUMBER ? means - HUD_NUMBER : H->number[means]; return n > 15 ? COLOUR_BMW : n; }
static int shape(unsigned a, const HudPoly *p, int item, int *colour)
{
    unsigned char d[4 + 4 * HUD_POINTS], c = number(p->colour); unsigned k;
    if (c != *colour) { if (!cmd(0x21b, a, &c, 1)) return 0; *colour = c; }
    d[0] = 0; d[1] = item; d[2] = 3; d[3] = p->n;
    for (k = 0; k < 2u * p->n; k++) { d[4 + 2 * k] = 0; d[5 + 2 * k] = p->xy[k]; }
    return cmd(0x21d, a, d, 4 + 4 * p->n);
}
/* a long picture under way: the number does not wait for its end */
static int number_now(void)
{
    static HudScene s;
    if (!framed || !hud_scene_copy(&s, (const HudScene *)&H->scene, &H->seq) || !s.visible || memcmp(s.street, on.street, sizeof s.street) || !memcmp(s.dist, on.dist, sizeof s.dist)) return 1;
    return value(&s);
}
/* what only grows is painted over what is on show: one or two commands, not a new picture.  1 done, 0 failed, -1 it needs a new picture */
static int grow(const HudScene *s)
{
    int todo[HUD_POLYS], n = 0, colour = -1, i;
    if (!framed || (n = hud_grown(s, &on, todo)) < 0 || n > 4 || items + n > MOST_ITEMS) return -1;
    for (i = 0; i < n; i++) if (!shape(area[ARROW_A + front], &s->poly[todo[i]], ++items, &colour)) return 0;
    return 1;
}
/* shapes from I on as they are by now, when those already drawn are still right: what changes most comes last (the rev band) */
static void newest(HudScene *s, unsigned i)
{
    static HudScene f;
    if (!i || !hud_scene_copy(&f, (const HudScene *)&H->scene, &H->seq) || !f.visible || f.npoly <= i || memcmp(f.poly, s->poly, i * sizeof f.poly[0])) return;
    s->npoly = f.npoly; memcpy(s->poly + i, f.poly + i, (HUD_POLYS - i) * sizeof f.poly[0]);
}
static int polygons(HudScene *s)                                          /* into the hidden arrow area, then the switch */
{
    unsigned char to[2]; unsigned i, a = area[ARROW_A + !front], t = ms(); int colour = -1;
    if (!cmd(0x220, a, to, 0)) return 0;
    for (i = 0; i < s->npoly; i++) {
        newest(s, i);
        if (!shape(a, &s->poly[i], i + 1, &colour)) return 0;
        if (i % 4 == 3 && !number_now()) return 0;
    }
    items = s->npoly; H->took = ms() - t + H->pace;
    to[0] = 0; to[1] = a;
    if (!cmd(0x20e, area[ARROW_A + front], to, 2)) return 0;
    front = !front;
    return 1;
}
static int start_clean(void)
{
    static const unsigned short none[1] = { 0 };
    memset(&on, 0, sizeof on); front = 1; framed = 0;
    return show(area[FRAME], 0) && cmd(0x220, area[ARROW_A], 0, 0) && cmd(0x220, area[ARROW_B], 0, 0) && show(area[ARROW_A], 0) && show(area[ARROW_B], 1) &&
           text(area[STREET], none) && text(area[DIST], none) && (!disp->unit || text(area[UNIT], none)) &&
           show(area[STREET], 1) && show(area[DIST], 1) && (!disp->unit || show(area[UNIT], 1)) && (clean_ = 1);
}
static int hide(void) { if (framed && show(area[FRAME], 0)) framed = 0; return !framed; }

static void draw(HudScene *s)
{
    static unsigned colours_on; unsigned colours = H->number[HUD_PLAIN] | H->number[HUD_WARN] << 8 | H->number[HUD_RED] << 16 | (unsigned)H->number[HUD_GREEN] << 24;
    if (!clean_ && !start_clean()) return;
    if (memcmp(s->street, on.street, sizeof on.street)) { if (!text(area[STREET], s->street)) return; memcpy(on.street, s->street, sizeof on.street); }
    if (!value(s)) return;
    if (s->npoly != on.npoly || memcmp(s->poly, on.poly, sizeof on.poly) || colours != colours_on) {
        int g = colours != colours_on ? -1 : grow(s);
        if (!g || (g < 0 && !polygons(s))) return;
        on.npoly = s->npoly; memcpy(on.poly, s->poly, sizeof on.poly); colours_on = colours;
    }
    if (!framed && show(area[FRAME], 1)) framed = 1;
}

int main(void)
{
    struct sched_param sp; struct _server_info si[2]; unsigned char c[8]; char as[32]; HudScene s; int i, fd, k; unsigned beat, beat_t, looked = 0, tried = 0;
    if ((fd = shm_open(HUD_SHM, O_RDWR, 0)) < 0) return 2;
    H = mmap(0, sizeof *H, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (H == MAP_FAILED || !HUD_VALID(H)) return 2;
    if (H->link_pid && kill(H->link_pid, 0) == 0) return 0;               /* one is enough */
    setsid();
    for (i = 1; i < 32; i++) signal(i, SIG_IGN);
    for (i = 0; i < 3; i++) { close(i); open("/dev/null", O_RDWR); }
    chdir("/");
    sp.sched_priority = 8; sched_setscheduler(0, SCHED_RR, &sp);
    H->link_pid = getpid(); H->link_state = LINK_NONE;
    if ((fd = open(LOG, O_CREAT | O_TRUNC | O_WRONLY, 0644)) >= 0) lg = fdopen(fd, "w");
    say("hudlink pid %d", getpid());
    state(LINK_WAIT);
    beat = H->beat; beat_t = ms();
    for (;;) {
        int want, fresh; unsigned t = ms();
        if (H->quit) {
            say("quit: leaving%s", coid == -1 ? "" : " the channel, the CIC restarts");
            H->link_pid = 0; H->link_state = LINK_NONE; H->quit = 0;
            _exit(0);
        }
        if (H->beat != beat) { beat = H->beat; beat_t = t; }
        fresh = t - beat_t < HUD_STALE_MS;
        want = fresh && hud_scene_copy(&s, (const HudScene *)&H->scene, &H->seq) && s.visible;
        if (dead || H->link_state == LINK_REFUSED) { delay(500); continue; }
        /* the display: found once, then read again every second */
        if (as_ == -1 || !obj) {
            if (!want || (tried && t - tried < 5000)) { delay(200); continue; }
            tried = t ? t : 1;
            if (as_ == -1) {
                if (!(hmi = find_hmi()) || !servers(si)) { say("HmiMain is not connected yet"); continue; }
                srv = si[0].pid; sprintf(as, "/proc/%d/as", (int)srv);
                if ((as_ = open(as, O_RDONLY)) == -1) continue;
                if (!peek(CODE_AT, c, 8) || memcmp(c, CODE, 8)) { say("pid %d is not the navigation we know", (int)srv); state(LINK_REFUSED); continue; }
            }
            k = search(); say("display object %s after %u ms", k ? "found" : "not found", ms() - t);
            if (!k) continue;
            looked = 0;
        }
        if (!looked || t - looked >= 1000) {
            looked = t ? t : 1;
            if ((k = look()) < 0) { state(LINK_REFUSED); continue; }
            if (!k) { looked = 0; state(LINK_WAIT); delay(1000); continue; }
        }
        if (bmw_guides()) {                                               /* hidden once, then not a word until it ends */
            if (coid != -1) hide();
            clean_ = 0; state(LINK_BMW); delay(500); continue;
        }
        if (want && coid == -1 && !attach()) { delay(1000); continue; }
        if (want) { state(LINK_DRAWING); draw(&s); }
        else { if (coid != -1) hide(); state(LINK_IDLE); }
        delay(want && H->pace < 50 ? 20 : 100);
    }
}
