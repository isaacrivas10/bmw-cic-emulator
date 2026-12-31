/* pages.c -- see pages.h.  1280 x 480 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pages.h"
static const char *const TAB[TABS] = { "Live", "Faults", "Values", "Record" }, *const STYLE[] = { "Tile", "Dial", "Graph", "Dial and shift lights" };

static int rpm_;                                 /* Max rpm of the page being drawn */
double value_top(int v, int m) { return v == RPM && m ? (m / 1000 + 1) * 1000 : V[v].hi; }
double value_warn(int v, int m) { return v == RPM && m ? m : V[v].warn; }
#define TOP(v) value_top(v, rpm_)
#define WARN(v) value_warn(v, rpm_)
static int is_rpm(int v) { return v == RPM; }

void value_text(char *to, int v, double x)
{
    if (x == NOVAL) { strcpy(to, "-"); return; }
    if (!strcmp(V[v].key, "gear") && x == 0) { strcpy(to, "N"); return; }
    if (x < 0 && x > -0.5 / (V[v].dec == 2 ? 100 : V[v].dec ? 10 : 1)) x = 0;                  /* never "-0" */
    snprintf(to, 16, "%.*f", V[v].dec, x);
}
static int count(unsigned long long b) { int n = 0; for (; b; b &= b - 1) n++; return n; }
int tile_value(const Pages *p, int item) { int i; for (i = 0; i < NV; i++) if (p->on >> i & 1 && item-- == 0) return i; return -1; }
int row_value(int item) { int g, i; for (g = 0; g < 6; g++) for (i = 0; i < NV; i++) if (V[i].group == g && offered(i) && item-- == 0) return i; return -1; }
int page_items(const Pages *p)
{
    if (p->tab == T_LIVE) return p->detail >= 0 ? 3 + is_rpm(p->detail) : count(p->on);
    return p->tab == T_FAULTS ? p->nfault : p->tab == T_VALUES ? count(offered_bits()) : 1;
}
const char *live_word(const Pages *p, char *b, int size)
{
    const Live *l = &p->live;
    switch (l->state) {
    case L_CONNECTING: return "Connecting";
    case L_NO_SERVICE: return "No connection to the car";
    case L_NO_ENGINE: return "Engine does not answer: ignition on?";
    case L_OTHER_ENGINE: snprintf(b, size, "Unknown engine computer %06lX", l->engine); return b;
    case L_READING: if (l->rate <= 0) return "Reading"; snprintf(b, size, "%.1f times a second", l->rate); return b;
    case L_PARKED: return "Paused: engine off";
    }
    return "";
}
static void head(Canvas *c, const Pages *p)
{
    int i, x = 32; char b[64]; char f[32]; const char *w = p->tab == T_FAULTS ? f : live_word(p, b, sizeof b);
    f[0] = 0; if (p->nfault > 8) snprintf(f, sizeof f, "%d/%d", p->sel + 1, p->nfault);
    box(c, 0, 0, c->w, 57, C_BAR); box(c, 0, 57, c->w, 2, C_LINE);
    for (i = 0; i < TABS; i++) {
        int e = text(c, MID, x, 11, TAB[i], i == p->tab ? C_CREAM : C_GREY, 0);
        if (i == p->tab) box(c, x, 53, e - x, 5, C_FOCUS);
        x = e + 44;
    }
    if (p->live.rec) { char t[32]; snprintf(t, sizeof t, "Recording %u:%02u", p->live.rec_s / 60, p->live.rec_s % 60); disc(c, x + 20, 28, 8, C_FOCUS); text(c, SMALL, x + 38, 15, t, C_WHITE, 0); }
    text_r(c, SMALL, c->w - 32, 15, w, C_GREY);
}
static void bar(Canvas *c, int x, int y, int w, int v, double now)
{
    double k = now == NOVAL ? 0 : (now - V[v].lo) / (TOP(v) - V[v].lo); int f = (int)((k < 0 ? 0 : k > 1 ? 1 : k) * w);
    box(c, x, y, w, 8, C_LINE); box(c, x, y, f, 8, WARN(v) && now >= WARN(v) ? C_ORANGE : V[v].group == 1 || V[v].group == 4 ? C_GREEN : C_CREAM);
}
/* ---- the live page: four columns, two rows.  A tile takes one place, a dial two on top of each other, a graph two side by side; in the order of
 * the values, each into the first free place that fits; a new page when none does, and then no way back (the knob would flip between pages) ---- */
typedef struct { int page, col, row; } Place;
int styles(int v) { return v == RPM ? 4 : 3; }
static int places(const Pages *p, Place *at)     /* -> how many pages */
{
    unsigned char used[ON_MAX + 1]; int i, n = count(p->on), last = 0; memset(used, 0, sizeof used);
    for (i = 0; i < n && i < NV; i++) {
        int s = p->style[tile_value(p, i)], g, x, y, found = 0;
        for (g = last; !found && g <= ON_MAX; g++) for (x = 0; !found && x < 4; x++) for (y = 0; !found && y < 2; y++) {
            unsigned m = 1u << (2 * x + y);
            if (s == S_DIAL || s == S_LIGHTS) { if (y) continue; m |= m << 1; } else if (s == S_GRAPH) { if (x == 3) continue; m |= m << 2; }
            if (used[g] & m) continue;
            used[g] |= m; at[i].page = g; at[i].col = x; at[i].row = y; found = 1; if (g > last) last = g;
        }
    }
    return last + 1;
}
int live_page(const Pages *p, int item) { Place at[NV]; memset(at, 0, sizeof at); places(p, at); return item >= 0 && item < NV ? at[item].page : 0; }
int live_graphs(const Pages *p, int *v)
{
    Place at[NV]; int i, n = count(p->on), k = 0; places(p, at);
    for (i = 0; i < n && k < GRAPHS; i++) if (at[i].page == at[p->sel].page && p->style[tile_value(p, i)] == S_GRAPH) v[k++] = tile_value(p, i);
    return k;
}
static uint32_t level(int v, double x) { return x == NOVAL || !WARN(v) || x < WARN(v) ? C_WHITE : C_ORANGE; }
static double share(int v, double x) { double k = x == NOVAL ? 0 : (x - V[v].lo) / (TOP(v) - V[v].lo); return k < 0 ? 0 : k > 1 ? 1 : k; }
static void number(Canvas *c, int x, int y, int v, double now)
{
    char t[16]; int e; value_text(t, v, now); e = text(c, BIG, x, y, t, level(v, now), 0); text(c, MID, e + 6, y + 19, V[v].unit, C_GREY, 0);
}
/* the dial without its needle is kept: drawing the ring takes longer than everything else */
#define DW 292
#define DH 384
#define DX 146
#define DY 196
#define DR 122
static double turn(double k) { return (150 + 240 * k) / 57.29578; }
static void face(Canvas *c, int v, int hud, int sel)
{
    double span = TOP(v) - V[v].lo, warn = WARN(v) ? (WARN(v) - V[v].lo) / span : 1, soon = WARN(v) ? warn - 0.1 : 1, step = 1, x, big = TOP(v) >= 2000 ? 1000 : 1; char t[16];
    panel(c, 0, 0, DW, DH, C_PANEL, sel ? C_FOCUS : C_LINE, sel ? 4 : 1);
    text(c, SMALL, 20, 14, V[v].name, C_CREAM, 200); if (hud) text_r(c, SMALL, 274, 14, "HUD", C_FOCUS);
    arc(c, DX, DY, DR, 11, 150, 150 + 240 * soon, C_CREAM);
    if (WARN(v)) { arc(c, DX, DY, DR, 11, 150 + 240 * soon, 150 + 240 * warn, C_ORANGE); arc(c, DX, DY, DR, 11, 150 + 240 * warn, 390, C_RED); }
    while (span / step > 8) step *= 10;
    while (span / step < 0.8) step /= 10;
    if (span / step < 1.6) step /= 5; else if (span / step < 4) step /= 2;
    for (x = ceil(V[v].lo / step - 1e-6) * step; x <= TOP(v) + step * 1e-6; x += step) {
        double a = turn((x - V[v].lo) / span), cs = cos(a), sn = sin(a);
        spoke(c, DX + (DR - 14) * cs, DY + (DR - 14) * sn, DX + (DR - 26) * cs, DY + (DR - 26) * sn, 3, 3, C_WHITE);
        snprintf(t, sizeof t, "%.*f", step < 1 ? 1 : 0, fabs(x) < step / 100 ? 0 : x / big);
        text_c(c, SMALL, (int)(DX + (DR - 44) * cs), (int)(DY + (DR - 44) * sn) - text_h(SMALL) / 2, t, C_GREY);
    }
}
static void dial(Canvas *c, const Pages *p, int item, int x, int y)
{
    static struct { int v, how, rpm, units; uint32_t *px; } kept[4]; static int next; int v = tile_value(p, item), how = (p->hud >> v & 1) | (item == p->sel) << 1 | 4, i, j; Canvas f; double a = turn(share(v, p->live.now[v])); char t[16];
    f.w = f.pitch = DW; f.h = DH;
    for (i = 0; i < 4 && !(kept[i].px && kept[i].v == v && kept[i].how == how && kept[i].rpm == rpm_ && kept[i].units == units_gen); i++) ;
    if (i == 4) {
        i = next; next = (next + 1) % 4; kept[i].v = v; kept[i].how = how; kept[i].rpm = rpm_; kept[i].units = units_gen;
        if (!kept[i].px && !(kept[i].px = (uint32_t *)malloc(DW * DH * 4))) return;
        f.px = kept[i].px; box(&f, 0, 0, DW, DH, C_BG); face(&f, v, how & 1, how & 2);
    }
    for (j = 0; j < DH && y + j < c->h; j++) memcpy(c->px + (size_t)(y + j) * c->pitch + x, kept[i].px + j * DW, DW * 4);
    if (p->live.now[v] != NOVAL) spoke(c, x + DX - 16 * cos(a), y + DY - 16 * sin(a), x + DX + (DR - 14) * cos(a), y + DY + (DR - 14) * sin(a), 10, 2, C_FOCUS);
    disc(c, x + DX, y + DY, 11, C_FOCUS);
    value_text(t, v, p->live.now[v]); text_c(c, BIG, x + DX, y + 268, t, level(v, p->live.now[v])); text_c(c, SMALL, x + DX, y + 338, V[v].unit, C_GREY);
}
static void fit(Canvas *c, int x, int y, int w, int h, const float *q, int n, int v)
{
    double span = TOP(v) - V[v].lo, lo = 1e9, hi = -1e9; int i;
    for (i = 0; i < n; i++) if (q[i] > -1e8f) { if (q[i] < lo) lo = q[i]; if (q[i] > hi) hi = q[i]; }
    if (hi >= lo) {                              /* the picture fits the values, but a steady one stays a flat line */
        double pad = (hi - lo) * 0.1, least = span * 0.1;
        if (hi - lo + 2 * pad < least) pad = (least - (hi - lo)) / 2;
        graph(c, x, y, w, h, q, n, HIST, lo - pad, hi + pad, C_CREAM);
    } else graph(c, x, y, w, h, q, 0, HIST, 0, 1, C_CREAM);
}
void tile_draw(Canvas *c, const Pages *p, int item)
{
    Place at[NV]; int v = tile_value(p, item), x, y, w, i;
    if (v < 0) return;
    rpm_ = p->rpm_max; places(p, at);
    if (at[item].page != at[p->sel].page) return;
    x = 28 + at[item].col * 308; y = 76 + at[item].row * 200;
    if (p->style[v] == S_DIAL || p->style[v] == S_LIGHTS) { dial(c, p, item, x, y); return; }
    w = p->style[v] == S_GRAPH ? 600 : 292;
    panel(c, x, y, w, 184, C_PANEL, item == p->sel ? C_FOCUS : C_LINE, item == p->sel ? 4 : 1);
    text(c, SMALL, x + 20, y + 14, V[v].name, C_CREAM, 200);
    if (p->hud >> v & 1) text_r(c, SMALL, x + w - 18, y + 14, "HUD", C_FOCUS);
    number(c, x + 18, y + 66, v, p->live.now[v]);
    if (w == 292) { bar(c, x + 20, y + 150, 252, v, p->live.now[v]); return; }
    for (i = 0; i < p->gn && p->gv[i] != v; i++) ;
    fit(c, x + 230, y + 48, 350, 118, i < p->gn ? p->gh[i] : p->hist, i < p->gn ? p->hist_n : 0, v);
}
/* twenty lights between the header and the tiles, the last ones from the warning on */
void lights_draw(Canvas *c, const Pages *p)
{
    int i, v; double k; rpm_ = p->rpm_max;
    for (v = 0; v < NV && !(p->on >> v & 1 && p->style[v] == S_LIGHTS); v++) ;
    if (v == NV) return;
    k = p->live.now[v] == NOVAL ? 0 : p->live.now[v] / WARN(v);           /* 1: all on */
    for (i = 0; i < 20; i++) box(c, 28 + i * 1224 / 20, 63, 54, 9, k * 20 < i + 1 ? 0x2A2A2AFFu : i < 13 ? C_GREEN : i < 17 ? C_ORANGE : C_RED);
}
static void page_live(Canvas *c, const Pages *p)
{
    Place at[NV]; int i, n = page_items(p), pages;
    if (!n) { text_c(c, MID, 640, 210, "No values are ticked. Tick some under Values.", C_GREY); return; }
    pages = places(p, at); lights_draw(c, p);
    for (i = 0; i < n; i++) tile_draw(c, p, i);
    for (i = 0; pages > 1 && i < pages; i++) disc(c, 640 + 20 * i - 10 * (pages - 1), 469, 4, i == at[p->sel].page ? C_FOCUS : C_GREY);
}
static void with_unit(char *to, int v, double x) { value_text(to, v, x); if (x != NOVAL && *V[v].unit) { strcat(to, " "); strcat(to, V[v].unit); } }
static void page_detail(Canvas *c, const Pages *p)
{
    int v = p->detail, i; double now = p->live.now[v], span = TOP(v) - V[v].lo; char t[32];
    gauge(c, 310, 318, 205, 24, now == NOVAL ? 0 : (now - V[v].lo) / span, WARN(v) ? (WARN(v) - V[v].lo) / span : 2);
    value_text(t, v, now); text_c(c, HUGE_, 310, 240, t, C_WHITE); text_c(c, MID, 310, 340, V[v].unit, C_GREY);
    snprintf(t, sizeof t, "%.*f", V[v].dec ? 1 : 0, V[v].lo); text_c(c, SMALL, 128, 402, t, C_GREY);
    snprintf(t, sizeof t, "%.*f", V[v].dec ? 1 : 0, TOP(v)); text_c(c, SMALL, 492, 402, t, C_GREY);
    text(c, MID, 660, 72, V[v].name, C_CREAM, 0); text_r(c, SMALL, 1236, 78, "Last 5 minutes", C_GREY);
    fit(c, 660, 112, 576, 132, p->hist, p->hist_n, v);
    text(c, SMALL, 660, 262, "Highest", C_GREY, 0); with_unit(t, v, p->live.hi[v]); text(c, SMALL, 750, 262, t, C_WHITE, 0);
    with_unit(t, v, p->live.lo[v]); text_r(c, SMALL, 1236, 262, t, C_WHITE); text(c, SMALL, 960, 262, "Lowest", C_GREY, 0);
    for (i = 0; i < page_items(p); i++) {        /* HUD, style, (Max rpm), start again */
        int four = is_rpm(v), step = four ? 42 : 54, h = four ? 38 : 48, y = (four ? 298 : 306) + step * i, ty = y + (h - text_h(SMALL)) / 2, k = !four && i == 2 ? 3 : four && i == ROW_RPM ? 2 : i; const char *b = ""; uint32_t col = C_CREAM;
        static const char *const ROW[] = { "Show on HUD", "Shown as", "Max rpm", "Start highest and lowest again" };
        if (k == 0) { b = !(p->hud >> v & 1) ? "Off" : !four ? "On" : p->band ? "Rev band" : "Bar"; col = p->hud >> v & 1 ? C_CREAM : C_GREY; }
        else if (k == 1) b = STYLE[p->style[v]];
        else if (k == 2) { snprintf(t, sizeof t, p->edit ? "<  %d  >" : "%d", p->rpm_max); b = t; if (p->edit) col = C_WHITE; }
        panel(c, 646, y, 604, h, k == 2 && p->edit ? C_FOCUS : C_PANEL, i == p->sel ? C_FOCUS : C_LINE, i == p->sel ? 4 : 1);
        text(c, SMALL, 668, ty, ROW[k], C_WHITE, 0); text_r(c, SMALL, 1228, ty, b, col);
    }
}
/* the fault reader's rows: "3 x  name" gets its number in a disc, everything after "Without faults" is green */
static void page_faults(Canvas *c, const Pages *p)
{
    enum { ROW = 50, FIT = 8 }; int i, top = p->sel < FIT ? 0 : p->sel - FIT + 1, fine = 0;
    for (i = 0; i < p->nfault; i++) {
        const char *r = p->fault[i]; int y = 68 + (i - top) * ROW, on = i == p->sel, x = 52, n = 0, k = 0; char num[8]; uint32_t col;
        if (!strncmp(r, "Without faults", 14)) fine = 1;
        if (i < top || i >= top + FIT) continue;
        col = fine && strncmp(r, "Without", 7) ? C_GREEN : fine ? C_CREAM : C_WHITE;
        panel(c, 28, y, 1224, ROW - 6, on ? C_PANEL : C_BG, on ? C_FOCUS : C_BG, on ? 4 : 1);
        while (r[k] >= '0' && r[k] <= '9' && k < 5) { num[k] = r[k]; k++; }
        num[k] = 0; n = k && r[k] == ' ' && r[k + 1] == 'x' && r[k + 2] == ' ';
        if (n) { disc(c, 66, y + 22, 17, C_ORANGE); text_c(c, SMALL, 66, y + 8, num, C_BG); r += k + 2; while (*r == ' ') r++; x = 98; }
        text(c, SMALL, x, y + 8, r, col, 1180 - x);
    }
}
static void page_values(Canvas *c, const Pages *p)
{
    enum { ROW = 44, FIT = 9 }; int i, line = 0, g = -1, want = 0, at[NV], n = page_items(p); char t[32];
    for (i = 0; i < n; i++) { int v = row_value(i); if (V[v].group != g) { g = V[v].group; line++; } at[i] = line++; }
    want = at[p->sel] < FIT - 1 ? 0 : at[p->sel] - FIT + 2;
    if (want + FIT > line) want = line - FIT;
    for (g = -1, i = 0; i < n; i++) {
        int v = row_value(i), y = 70 + (at[i] - want) * ROW, on = p->on >> v & 1;
        if (V[v].group != g) { g = V[v].group; if (at[i] - 1 >= want && at[i] - 1 < want + FIT) text(c, SMALL, 40, y - ROW + 8, GROUP[g], C_CREAM, 0); }
        if (at[i] < want || at[i] >= want + FIT) continue;
        panel(c, 28, y, 1224, ROW - 4, i == p->sel ? C_PANEL : C_BG, i == p->sel ? C_FOCUS : C_BG, i == p->sel ? 4 : 1);
        panel(c, 52, y + 9, 22, 22, on ? C_CREAM : C_BG, on ? C_CREAM : C_GREY, 2);
        text(c, SMALL, 96, y + 6, V[v].name, on ? C_WHITE : C_GREY, 0);
        if (p->hud >> v & 1) text(c, SMALL, 520, y + 6, "HUD", C_FOCUS, 0);
        with_unit(t, v, on ? p->live.now[v] : NOVAL); text_r(c, SMALL, 1228, y + 6, on ? t : V[v].unit, on ? C_WHITE : C_GREY);
    }
    snprintf(t, sizeof t, "%d of %d", count(p->on), ON_MAX); text_r(c, SMALL, 900, 15, t, C_GREY);
}
static void page_record(Canvas *c, const Pages *p)
{
    int i, n = 0; char t[80]; const Live *l = &p->live;
    panel(c, 28, 76, 1224, 74, C_PANEL, C_FOCUS, 4);
    disc(c, 74, 113, 14, l->rec ? C_FOCUS : C_GREY);
    text(c, MID, 108, 94, l->rec ? "Stop recording" : "Start recording", C_WHITE, 0);
    if (l->rec) snprintf(t, sizeof t, "%u:%02u    %u KB", l->rec_s / 60, l->rec_s % 60, l->rec_kb);
    else snprintf(t, sizeof t, l->rec_err ? "Could not write: disk full?" : "%d ticked values", count(p->on));
    text_r(c, MID, 1224, 94, t, l->rec_err ? C_ORANGE : C_GREY);
    text(c, SMALL, 40, 168, "Recordings", C_CREAM, 0);
    for (i = 0; i < RECS; i++) {
        int x = 40 + n % 2 * 620, y = 204 + n / 2 * 40;
        if (!p->rec[i].on) continue;
        snprintf(t, sizeof t, "rec-%02d.csv", i + 1); text(c, SMALL, x, y, t, C_WHITE, 0); text(c, SMALL, x + 150, y, p->rec[i].date, C_GREY, 0);
        snprintf(t, sizeof t, "%d KB", p->rec[i].kb); text_r(c, SMALL, x + 560, y, t, C_GREY); n++;
    }
    if (!n) text(c, SMALL, 40, 204, "None yet. The newest twelve are kept.", C_GREY, 0);
}
void page_draw(Canvas *c, const Pages *p)
{
    rpm_ = p->rpm_max; box(c, 0, 0, c->w, c->h, C_BG); head(c, p);
    if (p->tab == T_LIVE) { if (p->detail >= 0) page_detail(c, p); else page_live(c, p); }
    else if (p->tab == T_FAULTS) page_faults(c, p);
    else if (p->tab == T_VALUES) page_values(c, p);
    else page_record(c, p);
}
