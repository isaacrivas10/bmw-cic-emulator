/* shim.cpp -- the platform shim (Plugins/APP/CicApps.so): the ONLY code of ours that runs inside HmiMain (car/platform/README.md).
 * One shim serves every installed app.  It owns no pixels, no sockets, no files, no threads; on the HMI thread it only reads and
 * writes the platform's shared memory (cicapps.h, RAM) and calls the plugin framework.
 *
 *   create()   framework PluginApp + handler registrations + a per-instance vtable copy whose start() slot calls the framework's
 *              start() and then makes ONE PluginApp::post() of the boot hook (a post before start() is dropped by the framework:
 *              PluginAppHandler::enqueue drops while the handler is not started, archive/analysis/libs/libAppFramework.A.so.dis 0xeb8a,
 *              0xee4c, 0xf050, 0xa71c).  Nothing else: no file, no shm, no thread, no spawn.
 *   boot hook  right after the framework started the app, a posted closure on the HMI's dispatcher thread, once per HmiMain process: spawns
 *              /bin/ksh (boot IFS = RAM) with a fixed launcher that, in its own process, waits for the HDD and runs
 *              /mnt/hbuser/cicapps/boot.sh (kill switch, then the supervisor).  Child: fds 0-2 closed, no zombie, own session,
 *              priority below the HMI's.  It then posts the tick.
 *   tick       every TICK_MS: compares one word per slot (open_until) in the shared memory and posts itself again.  A new value is
 *              the supervisor's permission for an app to come on screen by itself: the state of a user's Open, then the RHMI
 *              focusEvent 208: HmiMain refuses an actionEvent that comes from the main menu.  It then still counts the main menu
 *              as the opener and refuses our other actionEvents too, so from there on every page jump uses the focusEvents.
 *   entry      CD/Multimedia -> "Apps" (fixed XML text: the list entry and the page titles do not take a runtime string, see
 *              car/platform/README.md).  Page 10: one app installed -> that app's page; several -> a list of their titles leading to
 *              page 30 (the chosen app's page).  A list button stored on one of the car's favourite buttons 1-8 opens its app directly.  An app page: "Open <title>", Status (the app's own status text), the app's settings
 *              (appset.h) as buttons
 *              ("Label: Value", hidden / greyed through the RHMI visible / enabled properties), a hint line.
 *   Open       n_opens++ in the app's slot (the supervisor starts the app) and the terminalUI page 210, whose focus hands screen +
 *              iDrive to the app: focus word + key ring in the app's slot.  The page is left on a release edge only: when the app
 *              is not running (and not being started), when it asks to (WANT_LEAVE; the tick leaves too), on BACK unless the app takes BACK
 *              (WANT_BACK: a short BACK goes to the app, BACK held >= BACK_LEAVE_MS leaves).
 * Every handler is O(CICAPPS_MAX + APPSET_MAX) with fixed buffers; the only object built is a bmw::Parcel in a stack buffer.
 * Emulator builds only (-DCICAPPS_RAMLOG): a RAM log /dev/shmem/cicapps-shim.log for the tests.  Fault-injection builds only
 * (-DSHIM_CRASH, -DSHIM_CRASH_HOOK): a NULL write in create() / the boot hook.  Neither is ever installed on a car.
 * ABI: framework classes of the car's libAppFramework.A.so / libCoreFramework.A.so (imports checked by build.sh against the car's
 * symbol lists); delegate = {object, stub}; 20-byte pluginAppInfo (HmiMain 0x8e597ec); the boot hook uses the exported
 * bmw::newRunnable<bmw::PluginApp>(PluginApp&, void (PluginApp::*)()) and PluginApp::post(Runnable*, unsigned) with a member-function
 * pointer built from a plain function (GCC ABI {pfn, delta}, pfn even = non-virtual, this in r4; MethodClosure0::run 0xdbc4 deletes
 * the closure after the call). */
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <spawn.h>
#include <sched.h>
#include <time.h>
#include <sys/mman.h>
#include "cicapps.h"

namespace bmw {
class IDispatcher; class Bundle; class Parcel; class Runnable; class PluginApp;
class Variant { public: unsigned int type() const; };
template <class K, class V> class Map { public: void* getAssocAt(const K&, unsigned int&) const; };
template <class T> class BasicString { public: explicit BasicString(const T*); ~BasicString(); private: T* data; };
template <class R, class A1, class A2, class A3, class A4> class Delegate { public: void* object; R (*stub)(void*, A1); };
template <class T> Runnable* newRunnable(T&, void (T::*)());
class PluginApp {
public:
    PluginApp(IDispatcher&, BasicString<char>, const Bundle&, const Bundle&);
    void addHandler(unsigned, const Delegate<bool, const Parcel&, void, void, void>&);
    void addHandlerWithMap(unsigned, const Delegate<bool, const Map<unsigned, Variant>&, void, void, void>&);
    void addHandlerWithMap(unsigned, unsigned, const Delegate<bool, const Map<unsigned, Variant>&, void, void, void>&);
    void updateModel(unsigned, const char*);
    void triggerEvent(unsigned);
    void setProperty(unsigned, unsigned, const Parcel&);
    void post(Runnable*, unsigned);
private:
    unsigned int reserved[128];
};
}
/* bmw::Parcel(bool) and its destructor, called by symbol (libCoreFramework exports C1Eb and the D2 destructor; no class layout is
   assumed: the object lives in a buffer larger than any Parcel) */
extern void parcel_ctor_bool(void*, bool) __asm__("_ZN3bmw6ParcelC1Eb");
extern void parcel_dtor(void*) __asm__("_ZN3bmw6ParcelD2Ev");
typedef bmw::Map<unsigned, bmw::Variant> KeyMap;
typedef bmw::Delegate<bool, const bmw::Parcel&, void, void, void> Handler;
typedef bmw::Delegate<bool, const KeyMap&, void, void, void> KeyHandler;
typedef void (bmw::PluginApp::*Pmf)();

/* ids = CicApps.xml (audit_shim.py checks both agree) */
enum { PAGE_MAIN = 10, PAGE_APP = 30, PAGE_TUI = 210, ACT_KEYS = 211,
       CMP_ROW1 = 301, ACT_ROW1 = 321, MODEL_ROW1 = 341,              /* page 10 list: the rows of slots 1-15 (the first app = the Open button) */
       EV_OPEN = 202, EV_MAIN = 206, EV_APP = 207,        /* actionEvents -> page 210, 10, 30 */
       EV_FOPEN = 208, EV_FMAIN = 204, EV_FAPP = 205 };               /* focusEvents -> the same pages, from any HMI page */
/* the two app pages: Open button, status label, APPSET_MAX setting buttons, hint label */
struct PageIds { unsigned page, cmp_open, act_open, model_open, cmp_status, model_status, cmp_slot0, act_slot0, model_slot0, cmp_hint, model_hint; };
static const PageIds P10 = { PAGE_MAIN, 11, 181, 183, 13, 182, 401, 421, 441, 29, 239 };
static const PageIds P30 = { PAGE_APP, 51, 191, 193, 53, 192, 501, 521, 541, 69, 279 };
/* RHMI component properties (setProperty(component, id, Parcel(bool))): 1 enabled, 3 visible (emulator-proven) */
enum { PROP_ENABLED = 1, PROP_VISIBLE = 3, NCMP = 520 };
#ifndef BOOT_DELAY_MS
#define BOOT_DELAY_MS 0                  /* after the framework's start(): no wait (user, 2026-12-24); still a posted closure, on the HMI thread */
#endif
#ifndef BOOT_PRIO
#define BOOT_PRIO 9                      /* HmiMain runs at 11 */
#endif
#define BACK_LEAVE_MS 1000
#define TICK_MS 1000
/* the launcher: runs in its own ksh process; waits up to 120 s for the HDD file, then hands over to boot.sh (kill switch there) */
static const char LAUNCH[] =
    "B=/mnt/hbuser/cicapps;i=0;"
    "while [ ! -f $B/boot.sh ] && [ $i -lt 120 ];do /mnt/EFS_RO/bin/sleep 1;i=$((i+1));done;"
    "[ -f $B/boot.sh ] && exec /bin/ksh $B/boot.sh";

static CicAppsShm* g_shm = 0;
static bmw::PluginApp* g_app = 0;
static unsigned g_seq = 0, g_keys_since_open = 0, g_sel = 0, g_from = PAGE_MAIN;
static long g_back_t = -1;               /* time of the BACK press (ms), -1 = none */
static int g_boot_done = 0;
static int g_self = 0;                   /* 1 once a page was opened from outside our pages: page jumps by the focusEvents */
static int g_main = 0, g_held = 0;       /* page 10 has the focus; a key is held down on page 210 */
static signed char g_vis[NCMP], g_en[NCMP];   /* last property sent per component (0/1), -1 = never sent */

#ifdef CICAPPS_RAMLOG
static int g_log = -1;
static unsigned put_s(char* b, unsigned n, const char* s) { while (*s && n < 250) b[n++] = *s++; return n; }
static unsigned put_u(char* b, unsigned n, unsigned v) { char t[12]; int i = 0; do { t[i++] = '0' + v % 10; v /= 10; } while (v); while (i && n < 250) b[n++] = t[--i]; return n; }
static void slog(const char* s, unsigned v = 0, const char* s2 = 0, unsigned v2 = 0) {
    if (g_log < 0) g_log = open("/dev/shmem/cicapps-shim.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (g_log < 0) return;
    char b[256]; unsigned n = put_s(b, 0, "SHIM "); n = put_s(b, n, s); n = put_s(b, n, " "); n = put_u(b, n, v);
    if (s2) { n = put_s(b, n, " "); n = put_s(b, n, s2); n = put_s(b, n, " "); n = put_u(b, n, v2); }
    b[n++] = '\n'; write(g_log, b, n);
}
#else
static inline void slog(const char*, unsigned = 0, const char* = 0, unsigned = 0) {}
#endif

static long now_ms() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }
static CicAppsShm* shm() {                /* /dev/shmem is procnto (RAM): no disk on this path */
    if (g_shm) return g_shm;
    int f = shm_open(CICAPPS_SHM, O_RDWR | O_CREAT, 0666);
    if (f < 0) return 0;
    ftruncate(f, sizeof(CicAppsShm));
    void* p = mmap(0, sizeof(CicAppsShm), PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
    close(f);
    if (p == MAP_FAILED) return 0;
    g_shm = static_cast<CicAppsShm*>(p);
    if (!CICAPPS_VALID(g_shm)) {
        memset(p, 0, sizeof(CicAppsShm));
        g_shm->active = CICAPPS_NONE; g_shm->size = sizeof(CicAppsShm); g_shm->max_apps = CICAPPS_MAX;
        g_shm->version = CICAPPS_VERSION; g_shm->magic = CICAPPS_MAGIC;
    }
    return g_shm;
}
static int pid_alive(unsigned pid) { return pid && kill((pid_t)pid, 0) == 0; }
static int sup_alive(CicAppsShm* s) { return s && pid_alive(s->sup_pid); }
static CicApp* slot(CicAppsShm* s, unsigned i) { return s && i < CICAPPS_MAX && s->app[i].present ? &s->app[i] : 0; }
static int app_alive(CicApp* a) { return a && a->app_state == APP_RUNNING && pid_alive(a->app_pid); }
static int app_starting(CicAppsShm* s, CicApp* a) { return a && sup_alive(s) && a->n_opens != a->opens_seen; }
/* an app with a page: in the list */
static CicApp* listed(CicAppsShm* s, unsigned i) { CicApp* a = slot(s, i); return a && !a->hidden ? a : 0; }
static unsigned first(CicAppsShm* s) {
    for (unsigned i = 0; i < CICAPPS_MAX; ++i) if (listed(s, i)) return i;
    return CICAPPS_NONE;
}
static unsigned count(CicAppsShm* s, unsigned* only) {
    unsigned n = 0;
    for (unsigned i = 0; i < CICAPPS_MAX; ++i) if (listed(s, i)) { n++; *only = i; }
    return n;
}
static unsigned cat(char* b, unsigned n, unsigned cap, const char* src, unsigned max) {   /* bounded append, keeps the NUL */
    for (unsigned k = 0; k < max && src[k] && n + 1 < cap; ++k) b[n++] = src[k];
    b[n] = 0; return n;
}
static void prop(bmw::PluginApp* app, unsigned cmp, unsigned id, bool v) {
    unsigned int buf[64];                                  /* a Parcel is far smaller; constructed and destroyed here */
    parcel_ctor_bool(buf, v); app->setProperty(cmp, id, *reinterpret_cast<const bmw::Parcel*>(buf)); parcel_dtor(buf);
}
static void props(bmw::PluginApp* app, unsigned cmp, int vis, int en) {
    if (cmp >= NCMP) return;
    if (g_vis[cmp] != vis) { g_vis[cmp] = (signed char)vis; prop(app, cmp, PROP_VISIBLE, vis); }
    if (g_en[cmp] != en) { g_en[cmp] = (signed char)en; prop(app, cmp, PROP_ENABLED, en); }
}
static void title_of(CicApp* a, char* b) { b[0] = 0; if (a) cat(b, 0, CICAPPS_TITLE, a->title, CICAPPS_TITLE); }

/* ---- an app's page (page 10 with one app, page 30) ---- */
static void status_text(CicAppsShm* s, CicApp* a, char* b, unsigned cap) {
    unsigned n = cat(b, 0, cap, "Status: ", 8);
    if (app_alive(a)) cat(b, n, cap, a->status[0] ? a->status : "running", CICAPPS_STATUS);
    else if (app_starting(s, a)) cat(b, n, cap, "starting", 8);
    else if (a && a->app_state == APP_UNAVAILABLE) cat(b, n, cap, "not available", 13);
    else if (!sup_alive(s)) cat(b, n, cap, "supervisor not running", 22);
    else cat(b, n, cap, "not running", 11);
}
static AppSettings* settings(CicApp* a) { return a && a->set.version == APPSET_VERSION ? &a->set : 0; }
/* "Label: Value" + " *" when the value takes effect later (the hint line explains the star) */
static void slot_text(bmw::PluginApp* app, const PageIds& p, unsigned i, const AppSet* e, unsigned v, bool pending) {
    char b[APPSET_LABEL + APPSET_VTXT + 8]; unsigned n = 0;
    n = cat(b, n, sizeof b, e->label, APPSET_LABEL); n = cat(b, n, sizeof b, ": ", 2);
    n = cat(b, n, sizeof b, v < APPSET_NVAL ? e->vtext[v] : "?", APPSET_VTXT);
    if (pending) n = cat(b, n, sizeof b, " *", 2);
    app->updateModel(p.model_slot0 + i, b); slog(b, i);
}
static void render_app(bmw::PluginApp* app, const PageIds& p, unsigned k, const char* why) {
    CicAppsShm* s = shm(); CicApp* a = slot(s, k); AppSettings* st = settings(a);
    unsigned n = st ? st->n : 0; bool alive = app_alive(a) != 0, star = false; char b[64];
    char t[CICAPPS_TITLE + 8]; unsigned m = cat(t, 0, sizeof t, "Open ", 5);
    if (a) cat(t, m, sizeof t, a->title, CICAPPS_TITLE);
    app->updateModel(p.model_open, t); slog(t, k);
    props(app, p.cmp_status, a != 0, 1);
    status_text(s, a, b, sizeof b); app->updateModel(p.model_status, b); slog(b, k);
    if (n > APPSET_MAX) n = APPSET_MAX;
    for (unsigned i = 0; i < APPSET_MAX; ++i) {
        if (i >= n) { props(app, p.cmp_slot0 + i, 0, 0); continue; }
        const AppSet* e = &st->s[i]; unsigned nv = e->nval;
        if (!nv || nv > APPSET_NVAL) { props(app, p.cmp_slot0 + i, 0, 0); continue; }
        bool waiting = e->want_seq != e->ack_seq;          /* the app has not taken the last choice yet */
        unsigned v = waiting ? e->want : e->cur;
        bool pending = alive && (waiting ? !(v < 32 && (e->now_mask >> v & 1)) : e->live != e->cur);
        slot_text(app, p, i, e, v, pending); star = star || pending;
        props(app, p.cmp_slot0 + i, 1, alive || sup_alive(s));   /* changeable while the app or the supervisor runs (it stores it) */
    }
    char note[APPSET_NOTE + 1]; note[0] = 0;
    if (st) cat(note, 0, sizeof note, st->note, APPSET_NOTE);
    /* page width ~30 characters */
    const char* hint = !a ? "Not installed" : !n ? "" : !alive ? "Not running: Open starts it"
                     : st->err ? "Could not save the change" : star ? (note[0] ? note : "* takes effect later") : "";
    app->updateModel(p.model_hint, hint); slog(hint, n);
    props(app, p.cmp_hint, 1, 1);
    slog(why, n, "alive", alive);
}
/* page 10: one app -> its page; none or several -> the list.  The page's first component (the Open button, where the HMI puts the
   focus on entry) is never hidden or greyed: in list mode it is the first app; every other app has the button of its slot, which it keeps:
   a favourite button (1-8) stores that button (property 22 in CicApps.xml). */
static void render_main(bmw::PluginApp* app, const char* why) {
    CicAppsShm* s = shm(); unsigned only = 0, n = count(s, &only); char t[CICAPPS_TITLE];
    for (unsigned r = 1; r < CICAPPS_MAX; ++r) {
        CicApp* a = n >= 2 && r != first(s) ? listed(s, r) : 0;
        if (a) { title_of(a, t); app->updateModel(MODEL_ROW1 + r - 1, t); slog(t, r, "row", r); }
        props(app, CMP_ROW1 + r - 1, a != 0, 1);
    }
    if (n == 1) { render_app(app, P10, only, why); return; }
    if (n) title_of(slot(s, first(s)), t); else cat(t, 0, sizeof t, "No apps installed", 17);
    app->updateModel(P10.model_open, t); slog(t, 0, "row", first(s));
    props(app, P10.cmp_status, 0, 1);
    for (unsigned i = 0; i < APPSET_MAX; ++i) props(app, P10.cmp_slot0 + i, 0, 0);
    props(app, P10.cmp_hint, 0, 1);
    slog(why, n, "apps", n);
}
static void render_sel(bmw::PluginApp* app, const char* why) {
    render_app(app, P30, g_sel, why);
}
/* the app a page shows: page 10 = the only app (CICAPPS_NONE with none or several), page 30 = the chosen one */
static unsigned page_app(unsigned page) {
    unsigned only = 0;
    if (page == PAGE_APP) return g_sel;
    return count(shm(), &only) == 1 ? only : CICAPPS_NONE;
}

/* ---- the car's HmiMain ----
 * What the shim uses of it (functions, vtables, slots) is at other places in every version: hmi_map.h has one row per version we know, made by
 * hmimap.py.  The row is chosen by HmiMain's own ELF header (entry and segment sizes, always mapped at the same place), once, when an app first
 * needs one of these things, never at boot.  An unknown version: none of them is used, the rest of the platform works.  Each user checks the
 * code of its functions on top (hooks_known). */
#include "build/hmi_map.h"
static const HmiMap* g_hmi = 0; static int g_hmi_bad = 0;
static unsigned sum(unsigned long at, unsigned n) {
    const unsigned* w = reinterpret_cast<const unsigned*>(at); unsigned h = 0x811c9dc5u;
    for (unsigned i = 0; i < n; ++i) h = (h ^ w[i]) * 0x01000193u;
    return h;
}
static bool hmi_known(unsigned n) {
    if (g_hmi || g_hmi_bad) return g_hmi != 0;
    const unsigned long* eh = reinterpret_cast<const unsigned long*>(0x08040000);       /* ELF header, then the segments: text, data */
    const unsigned long* ph = reinterpret_cast<const unsigned long*>(0x08040000 + eh[7]);
    unsigned long size[2] = {0, 0}, data_at = 0; unsigned k = 0;
    for (unsigned i = 0; i < 16 && i < (eh[11] & 0xffff); ++i) if (ph[8 * i] == 1 && k < 2) { size[k++] = ph[8 * i + 4]; data_at = ph[8 * i + 2]; }
    for (unsigned i = 0; i < n; ++i)
        if (HMI[i].entry == eh[6] && HMI[i].text == size[0] && HMI[i].data == size[1] && HMI[i].data_at == data_at) { g_hmi = &HMI[i]; slog(g_hmi->name); return true; }
    g_hmi_bad = 1; slog("HMI: not a version we know");
    return false;
}

/* ---- the wheel's voice button ----
 * HmiMain hands every message of the button to the handler in slot 6 of CPxyControlElementsMFL::CPTTButton1's
 * vtable, on its own thread.  Once an app on screen asks for the button (HMI_VOICE_BUTTON) the tick puts ours there: never at boot, only
 * if the slot and the three functions are byte for byte the analysed ones, and only once.  Ours calls the car's handler unless that app is
 * on screen; then it reads the message the way the car's does and tells the app instead of BMW's voice control (the way of upstream's
 * plugin, bmw-cic-androidauto AAPlugin.cpp ptt_hook, car-tested there). */
typedef int (*BtnFn)(void*, void*);
static BtnFn g_btn = 0;                  /* the car's handler; 0 = ours is not in place */
static int g_btn_bad = 0, g_btn_was = 0;
enum { BTN_VALUE = 124 };
typedef int (*HmiFn3)(void*, void*, void*);
enum { NO_SLOT = -1 };
struct Hook { int slot, fn; HmiFn3 mine; };     /* SLOT_*, FN_*; NO_SLOT: only code that must be the known one */
static unsigned long* slot_at(int slot) { return reinterpret_cast<unsigned long*>(g_hmi->at[slot]); }
static unsigned hooks_known(const Hook* h, unsigned n) {      /* how many of them, from the first on, are the analysed code */
    if (!hmi_known(NHMI)) return 0;
    for (unsigned i = 0; i < n; ++i)
        if ((h[i].slot != NO_SLOT && *slot_at(h[i].slot) != g_hmi->fn[h[i].fn]) || sum(g_hmi->fn[h[i].fn], FN_WORDS[h[i].fn]) != g_hmi->sum[h[i].fn]) return i;
    return n;
}
/* the app on screen, if it asked for this control of the car's (HMI_*) */
static CicApp* hmi_app(unsigned what) { CicAppsShm* s = g_shm; CicApp* a = s ? slot(s, s->active) : 0; return a && a->focus && (a->hmi_want & what) && app_alive(a) ? a : 0; }
static void pu_note();
static void mic_now();
static int on_button(void* self, void* msg) {
    CicApp* a = hmi_app(HMI_VOICE_BUTTON);
    if (!a || static_cast<unsigned char*>(msg)[8] != 12) return g_btn(self, msg);
    pu_note();                                  /* only with an app on screen that asked for the button (CLAUDE.md G2b 4) */
    int* value = reinterpret_cast<int*>(static_cast<char*>(self) + BTN_VALUE);
    reinterpret_cast<void (*)(void*, int)>(g_hmi->fn[FN_BTN_VALID])(self, 0);
    if (!reinterpret_cast<int (*)(void*, void*, int)>(g_hmi->fn[FN_BTN_DECODE])(msg, value, 3)) return 0;
    reinterpret_cast<void (*)(void*, int)>(g_hmi->fn[FN_BTN_VALID])(self, 1);
    if (*value == 1 && g_btn_was != 1) { a->voice_n++; slog("voice button to app", g_shm->active); if (a->hmi_want & HMI_VOICE_MIC) mic_now(); }   /* (each press comes several times) */
    g_btn_was = *value;
    return 1;
}
static const Hook BTN_CODE[] = { {SLOT_BUTTON, FN_BUTTON, 0}, {NO_SLOT, FN_BTN_VALID, 0}, {NO_SLOT, FN_BTN_DECODE, 0} };
enum { NBTN = sizeof BTN_CODE / sizeof BTN_CODE[0] };
static void button_hook() {
    if (g_btn || g_btn_bad || !hmi_app(HMI_VOICE_BUTTON)) return;
    if (hooks_known(BTN_CODE, NBTN) != NBTN) { g_btn_bad = 1; slog("voice button: not the known HMI"); return; }
    g_btn = reinterpret_cast<BtnFn>(g_hmi->fn[FN_BUTTON]);
    __asm__ __volatile__("" ::: "memory");
    *slot_at(SLOT_BUTTON) = reinterpret_cast<unsigned long>(&on_button);
    slog("voice button: hooked");
}

/* ---- a sound connection for the app on screen (CONN_*) ----
 * The microphone reaches io-audio only while the car's connection master (FBlock 03) holds a connection, and only HmiMain can ask for one,
 * on its own thread: its services are per thread (asked from a thread of the plugin framework HmiMain died).  So: a handler that runs
 * there notes the HMI's processing unit, never at boot: the voice button's at a press, or, once an app says it will need sound (HMI_SOUND),
 * the one for a container's id, which the HMI calls all the time.  From then on the tick can put one job at a time into that unit's queue, as upstream's plugin does (bmw-cic-androidauto AAPlugin.cpp iba_queue), and the job calls the HMI's own proxy: build
 * or remove a connection.  The answer is read from the table of connections the HMI keeps. */
enum { CM_BUILD = 0x6c8, CM_REMOVE = 0x760, CM_TABLE = 0x890 };            /* members of CPxyConnectionMaster */
/* FN_THREAD: the HMI's object of this thread, 0 on others'; VT_UNIT: the type of its main unit */
static const Hook CONN_CODE[] = { {NO_SLOT, FN_PU, 0}, {NO_SLOT, FN_ADD, 0}, {NO_SLOT, FN_CM, 0}, {NO_SLOT, FN_BUILD, 0}, {NO_SLOT, FN_REMOVE, 0},
    {NO_SLOT, FN_ROLE, 0}, {NO_SLOT, FN_THREAD, 0} };
enum { NCONN = sizeof CONN_CODE / sizeof CONN_CODE[0] };
static char* volatile g_pu = 0;                 /* the HMI's processing unit, noted at a press of the voice button */
static char* volatile g_exec = 0;               /* its queue */
static int g_pu_bad = 0;
static volatile int g_job = 0;                  /* a job is queued or runs */
static volatile unsigned g_conn_do = 0;         /* what the job is to do: the connection wanted (0 = give back) */
static volatile unsigned g_conn = 0;            /* the connection asked for (0 = none) */
static unsigned g_conn_seq = 0;
static CicApp* volatile g_conn_app = 0;         /* the app it is for */
static volatile long g_mic_until = 0;           /* a press asked for the microphone: kept until then without the app's conn_want */
static unsigned long word(const void* p, unsigned off) { return *reinterpret_cast<const unsigned long*>(static_cast<const char*>(p) + off); }
static char* exec_of(char* pu, unsigned n) {    /* the queue is a member of the unit: the one word that is its vtable */
    for (unsigned i = 0; i < n; ++i) if (word(pu, 0xfc + 4 * i) == g_hmi->at[VT_EXEC]) return pu + 0xfc + 4 * i;
    return 0;
}
static void pu_note() {                         /* on the HMI's thread */
    if (g_exec || g_pu_bad) return;
    if (hooks_known(CONN_CODE, NCONN) != NCONN) { g_pu_bad = 1; slog("connections: not the known HMI"); return; }
    char* pu = static_cast<char*>(reinterpret_cast<void* (*)()>(g_hmi->fn[FN_PU])());
    char* ex = pu ? exec_of(pu, 449) : 0;
    if (!ex) { g_pu_bad = 1; slog("connections: no queue"); return; }
    g_pu = pu; g_exec = ex;
    slog("connections: queue at", static_cast<unsigned>(ex - pu));
}
static volatile int g_learn = 0;                /* an app will need sound and the unit is not known yet */
static void unit_note() {                       /* from a handler the HMI calls on any of its threads: only its main unit's counts */
    if (!g_learn || g_exec || g_pu_bad) return;
    if (hooks_known(CONN_CODE, NCONN) != NCONN) { g_pu_bad = 1; slog("connections: not the known HMI"); return; }
    void* th = reinterpret_cast<void* (*)()>(g_hmi->fn[FN_THREAD])();
    if (th && word(th, 0) == g_hmi->at[VT_UNIT]) { g_learn = 0; pu_note(); }
}
/* the app whose connection counts: the one on screen, else one that speaks behind BMW's pages */
static CicApp* sound_app() {
    CicAppsShm* s = g_shm; CicApp* a = s ? slot(s, s->active) : 0;
    if (a && a->focus && app_alive(a)) if (a->conn_want || g_mic_until) return a;
    for (unsigned i = 0; i < CICAPPS_MAX; ++i) { a = slot(s, i); if (a && (a->hmi_want & HMI_SOUND) && a->conn_want == CONN_VOICE && app_alive(a)) return a; }
    return 0;
}
static bool sound_soon() {                      /* does a running app say it will need sound? */
    for (unsigned i = 0; i < CICAPPS_MAX; ++i) { CicApp* a = slot(g_shm, i); if (a && (a->hmi_want & HMI_SOUND) && app_alive(a)) return true; }
    return false;
}
/* is this connection in the HMI's table?  1, 0, or -1 = the table is not known */
static int conn_row(const unsigned char* rows, unsigned n, unsigned id) {
    for (unsigned i = 0; i < n; ++i) if (*reinterpret_cast<const unsigned short*>(rows + 8 * i) == id) return 1;
    return 0;
}
static int conn_listed(const char* cm, unsigned id) {
    const char* t = cm + CM_TABLE;
    if (word(t, 0) != g_hmi->at[VT_TABLE] || !word(t, 100)) return -1;
    unsigned n = static_cast<unsigned char>(t[116]); unsigned long rows = word(t, 132);
    if (n && (!rows || (rows & 3))) return -1;
    return conn_row(reinterpret_cast<const unsigned char*>(rows), n, id);
}
static int conn_call(int fn, void* method, unsigned id) {        /* handle: as the HMI makes its own, from its role and a counter */
    unsigned h = (((static_cast<unsigned>(reinterpret_cast<unsigned short (*)()>(g_hmi->fn[FN_ROLE])()) << 4) | 0xf000U) + (g_conn_seq++ & 15U)) & 0xffffU;
    return reinterpret_cast<int (*)(void*, unsigned short, unsigned short)>(g_hmi->fn[fn])(method, h, id);
}
static void conn_job(void*, int, void*) {       /* on the HMI's thread, from its queue */
    char* cm = reinterpret_cast<void* (*)()>(g_hmi->fn[FN_PU])() == g_pu ? static_cast<char*>(reinterpret_cast<void* (*)(int)>(g_hmi->fn[FN_CM])(0)) : 0;
    unsigned want = g_conn_do, have = g_conn;
    if (!cm || word(cm, CM_BUILD) != g_hmi->at[VT_BUILD] || word(cm, CM_REMOVE) != g_hmi->at[VT_REMOVE]) { g_pu_bad = 1; slog("connections: no connection master"); g_job = 0; return; }
    if (want != have) {
        if (have) slog("connection given back", have, "rc", conn_call(FN_REMOVE, cm + CM_REMOVE, have));
        int rc = want ? conn_call(FN_BUILD, cm + CM_BUILD, want) : 0;
        if (want) slog("connection asked for", want, "rc", rc);
        g_conn = rc ? want : 0;                 /* not sent (the car's sound master is not there yet): the next tick tries again */
    }
    CicApp* a = g_conn_app;
    int on = g_conn ? conn_listed(cm, g_conn) : 0;
    if (a) { unsigned v = on == 1 ? g_conn : 0; if (a->conn_have != v) { a->conn_have = v; slog("connection granted", v); } }
    g_job = 0;
}
enum { MIC_KEEP = 3000 };
static void mic_now() {                         /* at a press, on the HMI's thread: no way round through the queue */
    if (!g_exec || g_pu_bad || g_job) return;
    g_mic_until = now_ms() + MIC_KEEP;
    if (g_conn_app && g_conn_app != slot(g_shm, g_shm->active)) g_conn_app->conn_have = 0;
    g_conn_app = slot(g_shm, g_shm->active);
    g_conn_do = CONN_MIC; g_job = 1;
    conn_job(0, 0, 0);
}
static void nothing(void*) {}
static void conn_tick() {
    static unsigned long run[16], vt[12];       /* the queue's job object: all its virtual functions do nothing */
    if (g_mic_until && now_ms() - g_mic_until >= 0) g_mic_until = 0;
    g_learn = !g_exec && !g_pu_bad && sound_soon();
    CicApp* a = sound_app();
    unsigned ask = a ? a->conn_want : 0, want = ask == CONN_MIC || ask == CONN_VOICE ? ask : a && g_mic_until ? CONN_MIC : 0;
    if (!want) g_mic_until = 0;
    if (!g_exec || g_pu_bad || g_job || (want == g_conn && (!want || a->conn_have == want))) return;
    for (unsigned i = 0; i < 16; ++i) { run[i] = 0; if (i < 12) vt[i] = reinterpret_cast<unsigned long>(&nothing); }
    run[0] = reinterpret_cast<unsigned long>(vt);
    if (a) { if (g_conn_app && g_conn_app != a) g_conn_app->conn_have = 0; g_conn_app = a; }
    g_conn_do = want; g_job = 1;
    typedef int (*Add)(void*, void*, void (*)(void*, int, void*), int, void*);        /* queue, owner (not 0), function, its number, job */
    if (reinterpret_cast<Add>(g_hmi->fn[FN_ADD])(g_exec, run, &conn_job, 0, run) == -1) { g_job = 0; g_pu_bad = 1; slog("connections: the queue refused the job"); }
}

/* ---- calls ----
 * (Addresses here: B1107-501-1123S.)  When a call rings or is answered, HmiMain (CPhoneCallController 0x0850c624) opens its popup or its page with the active calls over
 * whatever is shown.  An app on screen can ask for that to be held back (HMI_CALLS).  A call state message goes through the handler in
 * slot 6 of CPxyTelephone::CCallState's vtable: ours notes which app is on screen and calls the car's.  The next popup or page change
 * then gets another answer to a question it asks: the popup's id (CHmiContainer slot 7: an invalid id = the popup manager opens nothing)
 * and the application a page change goes to (CHmiApplicationManager slot 8 = none, slot 5 = nothing done).  The HMI knows of the call
 * all the same: the wheel's telephone button, the cluster and the sound stay the car's.  Put in place like the button: from the tick,
 * once, and only if all of it is the analysed code. */
static volatile int g_calls = 0, g_calls_bad = 0;
/* the app that was on screen, and asked for this, when a call state message came, and when that was (ms).  Decided there: the app's page
 * loses the focus just before the HMI asks for its popup */
static CicApp* volatile g_call_app = 0;
static volatile long g_call_end = 0;            /* until when (ms) its page or popup is waited for */
enum { CALL_WAIT = 10000,                       /* the first popup is built when it is needed: 2.6 s in the emulator */
       CALL_MORE = 500 };                       /* after the first thing held back: a page change is asked for twice */
static CicApp* call_now() { CicApp* a = g_call_app; return a && now_ms() - g_call_end < 0 ? a : 0; }
static void held(const char* what) { CicApp* a = call_now(); if (a) { a->calls_n++; g_call_end = now_ms() + CALL_MORE; } slog(what); }
static int on_call(void* self, void* msg, void* x);
static int on_popup_id(void* self, void* a, void* b);
static int on_page_app(void* self, void* a, void* b);
static int on_page_go(void* self, void* a, void* b);
enum { NHOOK = 7 };
static const Hook CALL_HOOKS[NHOOK] = {
    {SLOT_CALL, FN_CALL, &on_call}, {SLOT_POPUP_ID, FN_POPUP_ID, &on_popup_id}, {SLOT_PAGE_APP, FN_PAGE_APP, &on_page_app}, {SLOT_PAGE_GO, FN_PAGE_GO, &on_page_go},
    {NO_SLOT, FN_PAGE_CHANGE, 0}, {NO_SLOT, FN_ID_CHECK, 0}, {NO_SLOT, FN_POPUP_MGR, 0} };
/* the places that ask, all of which know the answer "no": the page change 0x0896d09c (application; two ways to go there) and the
 * check of an id 0x0838ffe4; here as distances into FN_PAGE_CHANGE, FN_ID_CHECK and FN_POPUP_MGR.  Others ask the same things during a call and must get the car's answer (without this HmiMain died). */
enum { AT_PAGE_APP = 0x9e, AT_PAGE_GO1 = 0xda, AT_PAGE_GO2 = 0xfc, AT_ID_CHECK = 0x0c, AT_POPUP = 0x36 };
enum { ID_RINGING = 19155 };                    /* the popup of a ringing call */
static unsigned long from(int fn, unsigned long ra) { return ra - g_hmi->fn[fn]; }       /* the return address as a distance into this function */
static unsigned long asker(int fn, void* ra) { return from(fn, reinterpret_cast<unsigned long>(ra)); }
static int car(unsigned i, void* self, void* a, void* b) { return reinterpret_cast<HmiFn3>(g_hmi->fn[CALL_HOOKS[i].fn])(self, a, b); }
static int on_call(void* self, void* msg, void* x) { g_call_app = 0; g_call_end = now_ms() + CALL_WAIT; g_call_app = hmi_app(HMI_CALLS); return car(0, self, msg, x); }
static int on_popup_id(void* self, void* a, void* b) {
    int id = car(1, self, a, b);
    unit_note();
    if (id != ID_RINGING || asker(FN_ID_CHECK, __builtin_return_address(0)) != AT_ID_CHECK || !call_now()) return id;
    /* who had the id checked: only the popup manager 0x089622bc gets the other answer.  (Those who walk up from the popup's parts ask in a
     * loop until the id is valid.)  Frames of this compiler: [0] the return address, [1] the caller's frame, which is above ours */
    unsigned long* me = static_cast<unsigned long*>(__builtin_frame_address(0));
    unsigned long* up = reinterpret_cast<unsigned long*>(me[1]);
    if (up <= me || up - me > 64 || from(FN_POPUP_MGR, up[0]) != AT_POPUP) return id;
    held("call popup held back"); return -1;
}
static int on_page_app(void* self, void* a, void* b) {
    if (asker(FN_PAGE_CHANGE, __builtin_return_address(0)) != AT_PAGE_APP || !call_now()) return car(2, self, a, b);
    held("call page held back"); return 0;
}
static int on_page_go(void* self, void* a, void* b) {
    unsigned long at = asker(FN_PAGE_CHANGE, __builtin_return_address(0));
    if ((at != AT_PAGE_GO1 && at != AT_PAGE_GO2) || !call_now()) return car(3, self, a, b);
    held("call page change held back"); return 0;
}
static void hooks_set(const Hook* h, unsigned n, bool ours) {
    for (unsigned i = 0; i < n; ++i) if (h[i].slot != NO_SLOT) *slot_at(h[i].slot) = ours ? reinterpret_cast<unsigned long>(h[i].mine) : g_hmi->fn[h[i].fn];
}
static void calls_hook() {
    if (g_calls || g_calls_bad || (!hmi_app(HMI_CALLS) && !sound_soon())) return;
    unsigned k = hooks_known(CALL_HOOKS, NHOOK);
    if (k != NHOOK) { g_calls_bad = 1; slog("calls: not the known HMI, part", k); return; }
    g_calls = 1;
    hooks_set(CALL_HOOKS, NHOOK, true);
    slog("calls: hooked");
}
static void calls_unhook() {
    if (g_calls) hooks_set(CALL_HOOKS, NHOOK, false);
    g_calls = 0;
}

/* ---- boot hook: a posted closure, run on the HMI's dispatcher thread ---- */
static Pmf pmf_of(void (*fn)(bmw::PluginApp*)) {
    struct { void (*f)(bmw::PluginApp*); long delta; } raw = {fn, 0};
    typedef char pmf_is_two_words[sizeof(Pmf) == sizeof(raw) ? 1 : -1];
    Pmf m; memcpy(&m, &raw, sizeof m); return m;
}
static void post(bmw::PluginApp* app, void (*fn)(bmw::PluginApp*), unsigned ms) {
    bmw::Runnable* rn = bmw::newRunnable<bmw::PluginApp>(*app, pmf_of(fn));
    if (rn) app->post(rn, ms);
}
static void tick(bmw::PluginApp* app);
static void boot_hook(bmw::PluginApp* app) {
    if (g_boot_done) return;
    g_boot_done = 1;
#ifdef SHIM_CRASH_HOOK
    *(volatile int*)0 = 1;                          /* FAULT INJECTION build only (CicAppsCrashHook.so): never installed on a car */
#endif
    CicAppsShm* s = shm();
    static char sh[] = "/bin/ksh", dc[] = "-c";
    static char path[] = "PATH=/bin:/usr/bin:/sbin:/usr/sbin:/mnt/EFS_RO/bin:/mnt/EFS_RO/opt/bin";
    static char ldp[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/lib/dll:/usr/lib";
    char* argv[4] = {sh, dc, const_cast<char*>(LAUNCH), 0};
    char* envp[3] = {path, ldp, 0};
    int map[3] = {SPAWN_FDCLOSED, SPAWN_FDCLOSED, SPAWN_FDCLOSED};   /* nothing of HmiMain's leaks into the child */
    struct inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = SPAWN_NOZOMBIE | SPAWN_SETSID | SPAWN_EXPLICIT_SCHED;
    inh.policy = SCHED_RR; inh.param.sched_priority = BOOT_PRIO;
    pid_t p = spawn("/bin/ksh", 3, map, &inh, argv, envp);
    if (s) { s->boot_pid = p > 0 ? (unsigned)p : 0; s->n_boot = 1; }
    slog("boot hook: launcher pid", p > 0 ? (unsigned)p : 0);
    post(app, &tick, TICK_MS);
}
/* the post is made right after the framework's start() returns, through a copy of THIS object's vtable whose start slot calls the
 * original start first.  Primary vtable of bmw::PluginApp (_ZTVN3bmw9PluginAppE 0x1059c): offset-to-top, typeinfo, then 26 slots
 * (0 D1, 1 D0, 2 start, 3 stop, ... 25 invokeCDSUpdate).  Only our own instance is affected. */
enum { VT_SLOTS = 26, VT_START = 2 };
typedef int (*StartFn)(bmw::PluginApp*);
static void* g_vt[2 + VT_SLOTS];
static StartFn g_start = 0;
static int g_posted = 0;
static int start_then_post(bmw::PluginApp* app) {
    int r = g_start(app);
    if (!g_posted) { g_posted = 1; post(app, &boot_hook, BOOT_DELAY_MS); }
    return r;
}
static void hook_start(bmw::PluginApp* app) {
    void** vp = *reinterpret_cast<void***>(app);
    memcpy(g_vt, vp - 2, sizeof g_vt);
    StartFn mine = &start_then_post;                     /* function <-> data pointer: same 32-bit word on SH-4 */
    memcpy(&g_start, &vp[VT_START], sizeof g_start);
    memcpy(&g_vt[2 + VT_START], &mine, sizeof mine);
    *reinterpret_cast<void***>(app) = g_vt + 2;
}

/* ---- handlers ---- */
static void jump(bmw::PluginApp* app, unsigned page) {
    app->triggerEvent(page == PAGE_TUI ? (g_self ? EV_FOPEN : EV_OPEN) : page == PAGE_APP ? (g_self ? EV_FAPP : EV_APP) : (g_self ? EV_FMAIN : EV_MAIN));
}
static void leave(bmw::PluginApp* app, const char* why) {
    slog(why); g_back_t = -1; jump(app, g_from);   /* the page's own focus event (0) then takes screen + iDrive back */
}
/* slot k gets page 210, which the caller opens by its event; from = the page to return to */
static void open_slot(CicAppsShm* s, unsigned k, unsigned from) {
    CicApp* a = &s->app[k];
    g_keys_since_open = 0; g_back_t = -1; g_from = from;
    s->active = k;
    a->n_opens++; slog("open", k, "alive", app_alive(a));   /* the supervisor starts the app (if it is not running) */
}
static void open_app(bmw::PluginApp* app, const PageIds& p) {
    CicAppsShm* s = shm(); unsigned k = page_app(p.page); CicApp* a = slot(s, k); char b[64];
    if (!s) { app->updateModel(p.model_status, "no shared memory"); return; }
    if (!a) { app->updateModel(p.model_hint, "Not installed"); return; }
    open_slot(s, k, p.page);
    status_text(s, a, b, sizeof b); app->updateModel(p.model_status, b);
    jump(app, PAGE_TUI);                                    /* HMI opens page 210; its focus event (field 4 = 1) hands screen + iDrive over */
}
/* slot k on screen from any page of the HMI (a favourite button, an app that opens itself): its page is where BACK leads */
static void open_direct(bmw::PluginApp* app, CicAppsShm* s, unsigned k) {
    CicApp *a = &s->app[k], *o = slot(s, s->active); unsigned only = 0; int swap = o && o->focus;
    if (swap && o == a) return;                             /* it is on screen */
    g_sel = k;
    if (swap) { o->focus = 0; o->focus_seq++; o->n_leaves++; }      /* page 210 stays, the apps change places: no focus event comes */
    open_slot(s, k, count(s, &only) == 1 ? PAGE_MAIN : PAGE_APP);
    g_self = 1;
    if (swap) { a->focus = 1; a->focus_seq++; } else jump(app, PAGE_TUI);
}
/* the supervisor's permission for an app to open itself (cicapps.h open_until), still valid, no app on screen */
static void tick(bmw::PluginApp* app) {
    CicAppsShm* s = shm(); unsigned busy = 0;
    for (unsigned i = 0; i < CICAPPS_MAX; ++i) { CicApp* a = slot(s, i); if (a && a->focus) busy = 1; }
    for (unsigned i = 0; i < CICAPPS_MAX; ++i) {
        CicApp* a = slot(s, i); unsigned until = a ? a->open_until : 0;
        if (!a || until == a->open_seen) continue;
        a->open_seen = until;
        if (busy || !app_alive(a) || (long)(until - (unsigned)now_ms()) <= 0) continue;
        busy = 1; slog("opens itself", i);
        open_direct(app, s, i);
    }
    CicApp* a = slot(s, s ? s->active : CICAPPS_NONE);      /* the app on screen wants to leave: not while a key is held (its release
                                                               must not reach the page we return to) */
    if (a && a->focus && (a->app_want & WANT_LEAVE) && !g_held) { g_self = 1; leave(app, "app asked to leave (tick)"); }
    button_hook(); calls_hook(); conn_tick();
    post(app, &tick, TICK_MS);
}
/* the list button of slot k: on our list page 30 shows that app; pressed from anywhere else (a favourite button) the app opens */
static void choose(bmw::PluginApp* app, unsigned k) {
    CicAppsShm* s = shm();
    if (!listed(s, k)) return;
    slog("row", k, "on the list page", g_main);
    if (!g_main) { open_direct(app, s, k); return; }
    g_sel = k;
    render_sel(app, "render app page");
    jump(app, PAGE_APP);
}
static bool onOpenMain(void* obj, const bmw::Parcel&) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj); unsigned only = 0;
    if (g_main && count(shm(), &only) == 1) open_app(app, P10); else choose(app, first(shm()));
    return true;
}
static bool onOpenApp(void* obj, const bmw::Parcel&) { open_app(static_cast<bmw::PluginApp*>(obj), P30); return true; }
template <unsigned R> static bool onRow(void* obj, const bmw::Parcel&) { choose(static_cast<bmw::PluginApp*>(obj), R); return true; }
template <unsigned PAGE, unsigned I> static bool onSlot(void* obj, const bmw::Parcel&) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj); CicApp* a = slot(shm(), page_app(PAGE)); AppSettings* st = settings(a);
    if (st && I < st->n && I < APPSET_MAX && (app_alive(a) || sup_alive(shm()))) {   /* not running: the supervisor stores it */
        AppSet* e = &st->s[I]; unsigned nv = e->nval;
        if (nv && nv <= APPSET_NVAL) {
            unsigned base = e->want_seq != e->ack_seq ? e->want : e->cur;
            unsigned v = base + 1 < nv ? base + 1 : 0;
            e->want = v; __asm__ __volatile__("" ::: "memory"); e->want_seq = e->want_seq + 1;
            slog("setting", I, "->", v);
        }
    }
    if (PAGE == PAGE_APP) render_sel(app, "render after press"); else render_main(app, "render after press");
    return true;
}
/* terminalUI event map (as the car's static TerminalUIApp / A4A code receives it): field 11 = key | detents << 16, field 12 = down,
   page focus events: field 4 */
static unsigned decode(const KeyMap& map, unsigned* v) {
    unsigned valid = 0;
    if (reinterpret_cast<const unsigned*>(&map)[1] == 0) return 0;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned hash = 0; v[i] = 0;
        const unsigned char* node = static_cast<const unsigned char*>(map.getAssocAt(i, hash));
        if (!node) continue;
        const bmw::Variant* val = reinterpret_cast<const bmw::Variant*>(node + 12);
        const unsigned* c = *reinterpret_cast<const unsigned* const*>(val);
        if (!c) continue;
        unsigned t = val->type();
        if (t == 16) { v[i] = c[1]; valid |= 1u << i; }
        else if (t == 19) { v[i] = reinterpret_cast<const unsigned char*>(c)[4]; valid |= 1u << i; }
    }
    return valid;
}
static void put_ev(CicApp* a, unsigned key, unsigned steps, unsigned down) {
    CicEv* e = &a->ev[a->widx % CICAPPS_NEV];
    e->code = key; e->steps = steps ? steps : 1; e->down = down; e->seq = ++g_seq;
    a->widx++;
}
static bool onKeys(void* obj, const KeyMap& map) {
    bmw::PluginApp* app = static_cast<bmw::PluginApp*>(obj); CicAppsShm* s = shm(); CicApp* a = s ? slot(s, s->active) : 0;
    unsigned v[16]; unsigned valid = decode(map, v);
    if (!s || !(valid & (1u << 11))) return false;
    unsigned key = v[11] & 0xffff, steps = v[11] >> 16, down = (valid & (1u << 12)) ? v[12] : 1;
    g_keys_since_open++; g_held = down != 0;
    if (a) a->n_keys++;
    slog("key", key, "down", down);
    /* leave only on a release edge (rotary events are releases): the release of a press must not reach the page we return to */
    if (!app_alive(a) || !a->focus) {                       /* no focus word: it died here and was started again in the background */
        if (!(app_starting(s, a) && g_keys_since_open < 16) && !down) leave(app, "key with the app not running -> leave page");
        return false;
    }
    if (a->app_want & WANT_LEAVE) { if (!down) leave(app, "app asked to leave"); return false; }
    if (key == 2) {
        if (down) { if (g_back_t < 0) g_back_t = now_ms(); return false; }
        long held = g_back_t < 0 ? 0 : now_ms() - g_back_t; g_back_t = -1;
        slog("BACK held ms", (unsigned)held, "want", a->app_want);
        if (!(a->app_want & WANT_BACK) || held >= BACK_LEAVE_MS) { leave(app, "BACK -> leave page"); return false; }
        put_ev(a, 2, 1, 1); put_ev(a, 2, 1, 0);          /* short BACK: one press + release for the app */
        return false;
    }
    put_ev(a, key, steps, down);
    return false;
}
/* page 210 focus event: field 4 (bool) = 1 focus gained, 0 focus lost (BACK, MENU, hard keys, popups all end here) */
static bool onFocus(void*, const KeyMap& map) {
    CicAppsShm* s = shm(); CicApp* a = s ? slot(s, s->active) : 0; unsigned v[16]; unsigned valid = decode(map, v);
    if (!a || !(valid & (1u << 4))) { slog("page-210 focus event without an app or field 4"); return false; }
    if (!v[4] && a->focus) a->n_leaves++;
    if (!v[4]) g_back_t = -1;
    g_held = 0;
    if (a->focus != (v[4] ? 1u : 0u)) { a->focus = v[4] ? 1 : 0; a->focus_seq++; slog("focus", a->focus, "app", s->active); }
    return false;
}
/* page 10 / 11 focus events: field 4 = 1 when the page is shown -> fresh status + settings from the app's current state */
static bool onMainFocus(void* obj, const KeyMap& map) {
    unsigned v[16]; unsigned valid = decode(map, v);
    g_main = !((valid & (1u << 4)) && !v[4]);
    if (!g_main) return false;                                /* focus lost: nothing to draw */
    render_main(static_cast<bmw::PluginApp*>(obj), "render page");
    return false;
}
static bool onAppFocus(void* obj, const KeyMap& map) {
    unsigned v[16]; unsigned valid = decode(map, v);
    if ((valid & (1u << 4)) && !v[4]) return false;
    render_sel(static_cast<bmw::PluginApp*>(obj), "render app page");
    return false;
}

extern "C" void* shim_create(bmw::IDispatcher& d, const char* name, const bmw::Bundle& dep, const bmw::Bundle& par) {
#ifdef SHIM_CRASH
    *(volatile int*)0 = 1;                          /* FAULT INJECTION build only (CicAppsCrash.so): never installed on a car */
#endif
    if (!name || !*name) return 0;
    bmw::PluginApp* app = new bmw::PluginApp(d, bmw::BasicString<char>(name), dep, par);
    if (!app) return 0;
    g_app = app;
    for (unsigned i = 0; i < NCMP; ++i) g_vis[i] = g_en[i] = -1;
    Handler h10 = {app, &onOpenMain}, h11 = {app, &onOpenApp};
    app->addHandler(P10.act_open, h10); app->addHandler(P30.act_open, h11);
    KeyHandler keys = {app, &onKeys}, focus = {app, &onFocus}, main_f = {app, &onMainFocus}, app_f = {app, &onAppFocus};
    app->addHandlerWithMap(ACT_KEYS, keys);
    app->addHandlerWithMap(PAGE_TUI, 1, focus);
    app->addHandlerWithMap(PAGE_MAIN, 1, main_f);
    app->addHandlerWithMap(PAGE_APP, 1, app_f);
    static bool (* const row[CICAPPS_MAX - 1])(void*, const bmw::Parcel&) = { &onRow<1>, &onRow<2>, &onRow<3>, &onRow<4>, &onRow<5>, &onRow<6>, &onRow<7>, &onRow<8>, &onRow<9>, &onRow<10>, &onRow<11>, &onRow<12>, &onRow<13>, &onRow<14>, &onRow<15> };
    static bool (* const s10[APPSET_MAX])(void*, const bmw::Parcel&) = { &onSlot<PAGE_MAIN, 0>, &onSlot<PAGE_MAIN, 1>, &onSlot<PAGE_MAIN, 2>, &onSlot<PAGE_MAIN, 3>, &onSlot<PAGE_MAIN, 4>, &onSlot<PAGE_MAIN, 5>, &onSlot<PAGE_MAIN, 6>, &onSlot<PAGE_MAIN, 7>, &onSlot<PAGE_MAIN, 8>, &onSlot<PAGE_MAIN, 9>, &onSlot<PAGE_MAIN, 10>, &onSlot<PAGE_MAIN, 11>, &onSlot<PAGE_MAIN, 12>, &onSlot<PAGE_MAIN, 13>, &onSlot<PAGE_MAIN, 14>, &onSlot<PAGE_MAIN, 15>, &onSlot<PAGE_MAIN, 16>, &onSlot<PAGE_MAIN, 17> };
    static bool (* const s11[APPSET_MAX])(void*, const bmw::Parcel&) = { &onSlot<PAGE_APP, 0>, &onSlot<PAGE_APP, 1>, &onSlot<PAGE_APP, 2>, &onSlot<PAGE_APP, 3>, &onSlot<PAGE_APP, 4>, &onSlot<PAGE_APP, 5>, &onSlot<PAGE_APP, 6>, &onSlot<PAGE_APP, 7>, &onSlot<PAGE_APP, 8>, &onSlot<PAGE_APP, 9>, &onSlot<PAGE_APP, 10>, &onSlot<PAGE_APP, 11>, &onSlot<PAGE_APP, 12>, &onSlot<PAGE_APP, 13>, &onSlot<PAGE_APP, 14>, &onSlot<PAGE_APP, 15>, &onSlot<PAGE_APP, 16>, &onSlot<PAGE_APP, 17> };
    typedef char rows_must_match[CICAPPS_MAX == 16 && APPSET_MAX == 18 ? 1 : -1];
    for (unsigned i = 0; i + 1 < CICAPPS_MAX; ++i) { Handler h = {app, row[i]}; app->addHandler(ACT_ROW1 + i, h); }
    for (unsigned i = 0; i < APPSET_MAX; ++i) {
        Handler a10 = {app, s10[i]}, a11 = {app, s11[i]};
        app->addHandler(P10.act_slot0 + i, a10); app->addHandler(P30.act_slot0 + i, a11);
    }
    hook_start(app);                                 /* the boot hook is posted when the framework starts the app */
    return app;
}
extern "C" void shim_destroy(void* app) {
    if (!app) return;
    if (g_btn) { hooks_set(BTN_CODE, 1, false); g_btn = 0; }
    calls_unhook();
    if (g_shm && g_shm->active < CICAPPS_MAX) g_shm->app[g_shm->active].focus = 0;
    g_app = 0;
    typedef void (*DeletingDestructor)(void*);
    DeletingDestructor* vt = *reinterpret_cast<DeletingDestructor**>(app);
    vt[1](app);
}
extern "C" {
struct PluginAppInfo { unsigned int opaque[3]; void* (*create)(bmw::IDispatcher&, const char*, const bmw::Bundle&, const bmw::Bundle&); void (*destroy)(void*); };
typedef char info_must_be_20_bytes[sizeof(PluginAppInfo) == 20 ? 1 : -1];
PluginAppInfo pluginAppInfo = {{0, 0, 0}, &shim_create, &shim_destroy};
}
