/* status.c -- the platform's status app (car/platform/README.md "The status app").  The first and, at the first car install, the only
 * app: it shows the state of the platform and holds its switches.  An ordinary platform app (car/apps/example/example.c is the contract).
 *
 *   page (the shim's app page, before any Open; settings protocol of appset.h, refresh=apps in app.conf):
 *     one row per other installed app  "<title>: On|Off"          its kill switch apps/NAME/DISABLE (the supervisor stops / allows it)
 *       an app with start=boot in app.conf has a third value "Starts at boot": On, and its marker apps/NAME/BOOT (none after an install)
 *       an app without a page (page=no) has Off and "Starts at boot" only
 *     "Uninstall app: -|<name>..."      chooses an app (nothing happens yet; the choice is kept in status.state)
 *     "Remove chosen app?: No|Yes, remove"   Yes runs  ksh bin/app.sh uninstall <chosen>  in its own process (nothing without a choice)
 *       (both rows only while another app is installed; fixed labels: the shim redraws its page only on page events, so a row or a
 *        label that changed after a choice would show late)
 *     "Kill switch (all): Off|ON: stops all"   the master kill switch /mnt/hbuser/cicapps/DISABLE
 *   status line (while it runs)  supervisor uptime, sshd, number of apps
 *   Open (its own screen, layermanager displayable 301 as Doom, car/apps/doom/lmgr.c + qnx_backend.c): versions (this build, the
 *     installed record etc/version), the plugin file, supervisor pid + uptime, sshd (running, or why not: /dev/shmem/cicsup.state),
 *     entropy pools left, the kill switch, every app with its state and switch, the last supervisor log lines, and the commands that
 *     remove the platform (a G2 flash write: never from here).  Read-only; BACK or MENU leaves.
 *
 * Real effect of the kill switches (cicsup.c, boot.sh):
 *   apps/NAME/DISABLE  the supervisor's next scan (<= 2 s): a running app is stopped (its restore hooks run), it is not started again;
 *                      removing the file makes it startable again (next scan).  The page shows the new value at once.
 *   apps/NAME/BOOT     the supervisor starts the app in the background at every boot, from the next one on; On and Off remove it.
 *   DISABLE            the supervisor checks it every second: it stops every app (this one too) and sshd/entropy-pool and exits;
 *                      boot.sh does nothing at every later boot while the file exists.  This app cannot clear it (it is stopped, and the
 *                      page's rows are greyed without a supervisor): remove it over telnet or FTP; the platform then starts at the next
 *                      boot (the shim's boot hook runs once per HmiMain process).  telnet and FTP are not affected by any of this.
 *
 * WRITES (its own review, CLAUDE.md G2b "an app that writes outside its own directory"): only under /mnt/hbuser/cicapps --
 *   status.state in its own directory (the uninstall choice); apps/NAME/DISABLE and apps/NAME/BOOT (create/remove) of another app; DISABLE (create/remove);
 *   apps/NAME removed by app.sh (the reviewed HDD-only script, started as its own process).  Names are checked ([a-z0-9_-], 1-15,
 *   an existing apps/NAME/app.conf, never this app).  Reads: the shared memory, /dev/shmem/cicsup.state, etc/version,
 *   log/cicsup.log, apps/, the plugin file's size.  Never /dev/fs0*, /mnt/EFS_RO (stat only), /mnt/HBpersistence, no mount, no signal.  The screen code
 *   notes its pid in RAM (/dev/shmem/cicapps-screen.pid, car/apps/doom/qnx_backend.c).
 * Output lines "STATUS ..." go to the supervisor's log/status.log (the console in the emulator). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <spawn.h>
#include <stdint.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include "cicapps.h"
#include "lmgr.h"
#include "qnx_backend.h"
#include "font8x8.h"

#ifndef PLATFORM_VERSION
#define PLATFORM_VERSION "?"
#endif
#ifndef INSTALLER_VERSION
#define INSTALLER_VERSION "?"
#endif
#define BASE      "/mnt/hbuser/cicapps"
#define APPSD     BASE "/apps"
#define KILLF     BASE "/DISABLE"
#define APPSH     BASE "/bin/app.sh"
#define VERF      BASE "/etc/version"
#define SUPLOG    BASE "/log/cicsup.log"
#define SUPSTATE  "/dev/shmem/cicsup.state"
#define PLUGIN    "/mnt/EFS_RO/Hmi/data/ro/Plugins/APP/CicApps.so"
#define SELF_STATE "status.state"                 /* in the app directory (the supervisor starts the app there) */
#define MAXL      40                              /* other apps on the disk */
#define APPROWS   (APPSET_MAX - 3)                /* setting rows for apps: the rest are uninstall, confirm, kill switch */
#define HMI_CID   256
#define REASSERT_MS 500
#define NLINES    28
#define NCOLS     80

typedef struct { char name[CICAPPS_NAME], title[CICAPPS_TITLE]; int disabled, may_boot, boot, no_page; } AppI;
static AppI L[MAXL]; static int nl;
static char self[CICAPPS_NAME] = "status", sel[CICAPPS_NAME];
static int g_kill_decl = -1;                      /* the kill switch value last declared */
static CicAppsShm *P; static CicApp *S;
static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }

static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }
static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int valid_name(const char *n) {
    int i;
    if (!n[0] || strlen(n) >= CICAPPS_NAME) return 0;
    for (i = 0; n[i]; i++) if (!((n[i] >= 'a' && n[i] <= 'z') || (n[i] >= '0' && n[i] <= '9') || n[i] == '-' || n[i] == '_')) return 0;
    return 1;
}
/* an app of the disk this app may switch or remove: valid name, apps/NAME/app.conf exists, not this app */
static int other_app(const char *n) {
    char p[300];
    if (!valid_name(n) || !strcmp(n, self)) return 0;
    snprintf(p, sizeof p, "%s/%s/app.conf", APPSD, n); return exists(p);
}
static int touch(const char *p) { int fd = open(p, O_WRONLY | O_CREAT, 0644); if (fd < 0) return errno; close(fd); return 0; }
static int rm(const char *p) { return unlink(p) == 0 || errno == ENOENT ? 0 : errno; }
/* KEY=VALUE from a small file (etc/version, etc/cicsup.conf, the state file) */
static int kv(const char *path, const char *key, char *out, int n) {
    char l[256]; FILE *f = fopen(path, "r"); int k = strlen(key), r = 0;
    out[0] = 0;
    if (!f) return 0;
    while (fgets(l, sizeof l, f)) {
        if (strncmp(l, key, k) || l[k] != '=') continue;
        l[strcspn(l, "\r\n")] = 0; snprintf(out, n, "%s", l + k + 1); r = 1;
    }
    fclose(f); return r;
}

/* ---- the disk: other apps (sorted by name), their titles and kill switches; the uninstall choice ---- */
static int cmp_app(const void *a, const void *b) { return strcmp(((const AppI *)a)->name, ((const AppI *)b)->name); }
static void scan(void) {
    DIR *d = opendir(APPSD); struct dirent *e; char p[300], w[16];
    nl = 0; memset(L, 0, sizeof L);
    while (d && (e = readdir(d)) && nl < MAXL) {
        AppI *a = &L[nl];
        if (!other_app(e->d_name)) continue;
        snprintf(a->name, sizeof a->name, "%s", e->d_name);
        snprintf(p, sizeof p, "%s/%s/app.conf", APPSD, a->name);
        if (!kv(p, "title", a->title, sizeof a->title) || !a->title[0]) snprintf(a->title, sizeof a->title, "%s", a->name);
        a->no_page = kv(p, "page", w, sizeof w) && !strcmp(w, "no");
        a->may_boot = a->no_page || (kv(p, "start", w, sizeof w) && !strcmp(w, "boot"));
        snprintf(p, sizeof p, "%s/%s/DISABLE", APPSD, a->name); a->disabled = exists(p);
        snprintf(p, sizeof p, "%s/%s/BOOT", APPSD, a->name); a->boot = a->may_boot && exists(p);
        nl++;
    }
    if (d) closedir(d);
    qsort(L, nl, sizeof L[0], cmp_app);
}
static void sel_load(void) {
    char b[64]; int fd = open(SELF_STATE, O_RDONLY), n;
    sel[0] = 0;
    if (fd < 0) return;
    n = read(fd, b, sizeof b - 1); close(fd); b[n > 0 ? n : 0] = 0; b[strcspn(b, "\r\n")] = 0;
    if (!strncmp(b, "uninstall=", 10) && other_app(b + 10)) snprintf(sel, sizeof sel, "%s", b + 10);
}
static int sel_save(void) {                        /* temp + rename; in place where rename is missing (the emulator's stand-ins) */
    char b[64]; int n = snprintf(b, sizeof b, "uninstall=%s\n", sel), fd = open(SELF_STATE ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644), e = 0;
    if (fd < 0) return errno;
    if (write(fd, b, n) != n) e = EIO;
    close(fd);
    if (!e && rename(SELF_STATE ".tmp", SELF_STATE)) {
        if ((fd = open(SELF_STATE, O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) { e = write(fd, b, n) == n ? 0 : EIO; close(fd); } else e = errno;
    }
    unlink(SELF_STATE ".tmp");
    return e;
}

/* ---- the settings rows (appset.h): declared from the disk; keys of the fixed rows start with '!' (never an app name) ---- */
static void row(AppSettings *st, int k, const char *key, const char *label, const char *const *v, int nv, unsigned cur) {
    AppSet *e = &st->s[k]; int i;
    snprintf(e->key, sizeof e->key, "%s", key); snprintf(e->label, sizeof e->label, "%s", label);
    e->type = APPSET_CHOICE; e->nval = nv;
    for (i = 0; i < APPSET_NVAL; i++) snprintf(e->vtext[i], sizeof e->vtext[i], "%s", i < nv ? v[i] : "");
    e->cur = e->live = cur; e->now_mask = 0xff; e->ack_seq = e->want_seq;
}
static void declare(unsigned err) {
    static const char *const onoff[] = { "On", "Off", "Starts at boot" }, *const bg[] = { "Off", "Starts at boot" }, *const kill[] = { "Off", "ON: stops all" }, *const yes[] = { "No", "Yes, remove" };
    AppSettings *st = &S->set; const char *names[APPSET_NVAL]; int k = 0, i, nr = nl < APPROWS ? nl : APPROWS;
    unsigned cur = 0;
    st->version = 0; __asm__ __volatile__("" ::: "memory");
    for (i = 0; i < nr; i++, k++) if (L[i].no_page) row(st, k, L[i].name, L[i].title, bg, 2, L[i].boot && !L[i].disabled);
        else row(st, k, L[i].name, L[i].title, onoff, L[i].may_boot ? 3 : 2, L[i].disabled ? 1 : L[i].boot ? 2 : 0);
    names[0] = "-";
    for (i = 0; i < nl && i + 1 < APPSET_NVAL; i++) { names[i + 1] = L[i].name; if (!strcmp(sel, L[i].name)) cur = i + 1; }
    if (!cur) sel[0] = 0;
    if (nl) { row(st, k++, "!rm", "Uninstall app", names, i + 1, cur); row(st, k++, "!rmgo", "Remove chosen app?", yes, 2, 0); }
    g_kill_decl = exists(KILLF);
    row(st, k++, "!kill", "Kill switch (all)", kill, 2, (unsigned)g_kill_decl);
    st->err = err; st->note[0] = 0; st->n = k; st->gen++;
    __asm__ __volatile__("" ::: "memory"); st->version = APPSET_VERSION;
}
/* ksh app.sh uninstall NAME in its own process (own session, no zombie): it uses the app's kill switch, waits until the supervisor
   stopped it, removes apps/NAME (car/platform/app.sh).  This process does not wait: the supervisor may be waiting for it (--set). */
static int uninstall(const char *name) {
    char *av[5]; int fds[3], k; struct inheritance inh; pid_t p; extern char **environ;
    if (!exists(APPSH)) return ENOENT;
    av[0] = "/bin/ksh"; av[1] = APPSH; av[2] = "uninstall"; av[3] = (char *)name; av[4] = 0;
    fds[0] = open("/dev/null", O_RDONLY); fds[1] = open("/dev/null", O_WRONLY); fds[2] = fds[1];   /* app.sh logs to log/app.log */
    memset(&inh, 0, sizeof inh); inh.flags = SPAWN_SETSID | SPAWN_NOZOMBIE;
    p = spawn("/bin/ksh", 3, fds, &inh, av, environ);
    for (k = 0; k < 2; k++) if (fds[k] >= 0) close(fds[k]);
    if (p <= 0) return errno ? errno : EIO;
    printf("STATUS uninstall %s: ksh %s uninstall %s started (pid %d)\n", name, APPSH, name, (int)p);
    return 0;
}
/* one choice: KEY = value index; returns 0 or an errno */
static int choose(const char *key, unsigned v) {
    char p[300], b[300]; int e = 0, i;
    if (!strcmp(key, "!kill")) {
        e = v == 1 ? touch(KILLF) : rm(KILLF);
        printf("STATUS SET kill switch %s: %s\n", v == 1 ? "ON" : "off", e ? strerror(e) : v == 1
               ? KILLF " created: the supervisor stops every app and sshd within ~1 s and exits; no boot starts anything until it is removed (telnet/FTP)"
               : KILLF " removed");
    } else if (!strcmp(key, "!rm")) {
        if (v == 0 || v > (unsigned)nl) sel[0] = 0; else snprintf(sel, sizeof sel, "%s", L[v - 1].name);
        e = sel_save();
        printf("STATUS SET uninstall choice: %s%s%s\n", sel[0] ? sel : "-", e ? ": " : "", e ? strerror(e) : "");
    } else if (!strcmp(key, "!rmgo")) {
        if (v == 1 && sel[0] && other_app(sel)) { e = uninstall(sel); printf("STATUS SET remove %s: %s\n", sel, e ? strerror(e) : "app.sh uninstall running"); }
        else printf("STATUS SET remove %s: %s\n", sel[0] ? sel : "-", v == 1 ? "no app chosen (Uninstall app)" : "no");
        if (v == 1) { sel[0] = 0; if (!e) e = sel_save(); }
    } else if (other_app(key)) {
        snprintf(p, sizeof p, "%s/%s/DISABLE", APPSD, key);
        snprintf(b, sizeof b, "%s/%s/BOOT", APPSD, key);
        for (i = 0; i < nl && strcmp(L[i].name, key); i++) ;
        if (i < nl && L[i].no_page) v = v == 1 ? 2 : v == 0 ? 1 : 3;       /* its row: Off, Starts at boot */
        if (v > 2 || (v == 2 && (i == nl || !L[i].may_boot))) { printf("STATUS SET %s=%u: not a value of this app: ignored\n", key, v); return EINVAL; }
        e = v == 2 ? touch(b) : rm(b);
        if (!e || v == 1) e = v == 1 ? touch(p) : rm(p);
        printf("STATUS SET %s %s: %s\n", key, v == 1 ? "off" : v == 2 ? "starts at boot" : "on", e ? strerror(e) : v == 1 ? "DISABLE created (the supervisor stops it within ~2 s)"
               : v == 2 ? "BOOT created (from the next boot on)" : "DISABLE removed (startable within ~2 s)");
    } else { printf("STATUS SET %s=%u: unknown key or not an installed app: ignored\n", key, v); return EINVAL; }
    return e;
}

/* ---- the platform's state ---- */
static void dur(long ms, char *b, int n) {
    long s = ms / 1000;
    if (s >= 3600) snprintf(b, n, "%ldh %02ldm %02lds", s / 3600, s / 60 % 60, s % 60);
    else snprintf(b, n, "%ldm %02lds", s / 60, s % 60);
}
static int sup_alive(void) { return P->sup_pid && kill((pid_t)P->sup_pid, 0) == 0; }
static const char *state_name(unsigned s) {
    return s == APP_IDLE ? "idle" : s == APP_RUNNING ? "running" : s == APP_EXITED ? "exited" : s == APP_DIED ? "died" : s == APP_UNAVAILABLE ? "not available" : "?";
}
static const CicApp *slot_of(const char *name, int *k) {
    int i;
    for (i = 0; i < CICAPPS_MAX; i++) if (P->app[i].present && !strncmp(P->app[i].name, name, CICAPPS_NAME)) { if (k) *k = i; return &P->app[i]; }
    return 0;
}
static void status_line(void) {
    char t[CICAPPS_STATUS], st[64], up[24], ss[16]; long s0;
    kv(SUPSTATE, "sshd", st, sizeof st);
    snprintf(ss, sizeof ss, "%s", !strncmp(st, "running", 7) ? "on" : !strncmp(st, "off", 3) ? "off" : strstr(st, "entropy pool left") ? "no pool"
             : strstr(st, "network") ? "no net" : strstr(st, "entropy") ? "no entropy" : st[0] ? "down" : "?");
    if (sup_alive() && kv(SUPSTATE, "start_ms", up, sizeof up) && (s0 = atol(up)) > 0) {
        long m = (now_ms() - s0) / 60000; snprintf(up, sizeof up, "%ldh%02ld", m / 60, m % 60);
    } else snprintf(up, sizeof up, "no sup");
    snprintf(t, sizeof t, "up %s, ssh %s, %d apps", up, ss, nl);
    if (strncmp(t, (const char *)S->status, sizeof t)) { snprintf((char *)S->status, sizeof S->status, "%s", t); S->status_seq++; }
}

/* ---- the screen: text lines with a colour each ---- */
enum { C_TXT, C_OK, C_WARN, C_BAD, C_HEAD, C_DIM };
static const uint32_t COL[] = { 0xE6E6E6FFu, 0x5CD65CFFu, 0xF0C040FFu, 0xFF5050FFu, 0x60C8FFFFu, 0x9090A0FFu };   /* 0xRRGGBBAA */
static char T[NLINES][NCOLS + 1]; static int TC[NLINES], NT;
static void line(int c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void line(int c, const char *fmt, ...) {
    va_list ap;
    if (NT >= NLINES) return;
    va_start(ap, fmt); vsnprintf(T[NT], sizeof T[NT], fmt, ap); va_end(ap);
    TC[NT++] = c;
}
static void log_tail(int want) {
    static char b[4096]; char *l[32]; int fd = open(SUPLOG, O_RDONLY), n, k = 0, i; off_t sz;
    if (fd < 0) { line(C_DIM, "  (no %s)", SUPLOG); return; }
    sz = lseek(fd, 0, SEEK_END); lseek(fd, sz > (off_t)sizeof b - 1 ? sz - (off_t)(sizeof b - 1) : 0, SEEK_SET);
    n = read(fd, b, sizeof b - 1); close(fd); b[n > 0 ? n : 0] = 0;
    for (i = n - 1; i >= 0 && k < 32; i--) if (b[i] == '\n') { b[i] = 0; if (b[i + 1]) l[k++] = b + i + 1; }
    if (k > want) k = want;
    while (k-- > 0) {
        char *s = l[k]; int j;
        for (j = 0; s[j]; j++) if (s[j] < 32 || s[j] > 126) s[j] = '?';
        line(strstr(s, "DIED") || strstr(s, "HUNG") || strstr(s, "FAILED") || strstr(s, "EMPTY") ? C_WARN : C_DIM, "  %.76s", s);
    }
}
static void build(void) {
    char a[96], b[96], c[96], up[32]; long s0; int i, k; const CicApp *x; struct stat st; long z;
    NT = 0;
    line(C_HEAD, "CIC app platform: status                                  BACK or MENU: back");
    kv(VERF, "platform", a, 24); kv(VERF, "installer", b, 24);
    line(C_TXT, "Versions: this app %s/%s; installed: platform %s, installer %s", PLATFORM_VERSION, INSTALLER_VERSION, a[0] ? a : "?", b[0] ? b : "?");
    kv(VERF, "installer_id", c, 16); kv(VERF, "shim_sha256", a, 16); kv(VERF, "installed_by", b, 16);
    z = stat(PLUGIN, &st) == 0 ? (long)st.st_size : -1;
    if (z > 0) line(C_TXT, "By %s, installer id %s, shim %.12s; plugin %ld B", b[0] ? b : "?", c[0] ? c : "?", a[0] ? a : "?", z);
    else line(C_BAD, "By %s, installer id %s, shim %.12s; plugin MISSING", b[0] ? b : "?", c[0] ? c : "?", a[0] ? a : "?");
    kv(SUPSTATE, "pools", b, 16);
    if (sup_alive()) {
        kv(SUPSTATE, "start_ms", a, sizeof a); s0 = atol(a);
        if (s0 > 0) dur(now_ms() - s0, up, sizeof up); else snprintf(up, sizeof up, "?");
        line(C_OK, "Supervisor: running, pid %u, up %s; entropy pools left %s%s", P->sup_pid, up, b[0] && atoi(b) >= 0 ? b : "?",
             b[0] && atoi(b) >= 0 && atoi(b) < 5 ? " (LOW)" : "");
    } else line(C_BAD, "Supervisor: NOT running (kill switch, or it ended: log/cicsup.log)");
    kv(SUPSTATE, "sshd", a, 72);
    line(!strncmp(a, "running", 7) ? C_OK : C_WARN, "sshd: %s", a[0] ? a : "unknown (no /dev/shmem/cicsup.state)");
    if (exists(KILLF)) line(C_BAD, "Kill switch (all): ON (%s): nothing starts at boot", KILLF);
    else line(C_TXT, "Kill switch (all): off.  ON: all apps + sshd stop in ~1 s and at every boot");
    line(C_TXT, "%s", "");
    line(C_HEAD, "Apps (%d slots)  name            title                   state         switch", CICAPPS_MAX);
    if ((x = slot_of(self, &k))) { snprintf(a, sizeof a, "slot %d", k);
        line(C_TXT, "  %-7s %-15s %-23s %-13s %s", a, self, x->title, state_name(x->app_state), "(this app)"); }
    for (i = 0; i < nl; i++) {
        x = slot_of(L[i].name, &k);
        if (x) snprintf(a, sizeof a, "slot %d", k); else snprintf(a, sizeof a, "-");
        line(L[i].disabled || (x && x->app_state == APP_DIED) ? C_WARN : C_TXT, "  %-7s %-15s %-23s %-13s %s", a, L[i].name, L[i].title,
             x ? state_name(x->app_state) : "no slot", L[i].disabled ? "OFF" : L[i].boot ? "on, at boot" : "on");
    }
    if (!nl) line(C_DIM, "  no other app (add one from the Mac: cic car install NAME, no flash write)");
    line(C_TXT, "%s", "");
    line(C_HEAD, "Supervisor log (log/cicsup.log)");
    log_tail(NLINES - NT - 4 > 8 ? 8 : NLINES - NT - 4);
    line(C_HEAD, "Remove the platform (it writes to the flash; not from here), from the Mac:");
    line(C_TXT, "  cic car uninstall --dry-run       (shows what it would do)");
    line(C_TXT, "  cic car uninstall                 (type REMOVE, POWER); you reboot after");
}
static void text(uint32_t *c, unsigned stride, int x, int y, const char *s, uint32_t fg, int sc) {
    for (; *s; s++, x += 8 * sc) {
        const unsigned char *g = FONT8X8[(*s >= 32 && *s < 127 ? *s : '?') - 32]; int r, q, i, j;
        for (r = 0; r < 8; r++) for (q = 0; q < 8; q++) if (g[r] >> q & 1)
            for (j = 0; j < sc; j++) for (i = 0; i < sc; i++) c[(size_t)(y + r * sc + j) * stride + (size_t)(x + q * sc + i)] = fg;
    }
}
static CfQnxGfx G; static CfLmgr LM; static int g_open, g_inited, g_failed, g_dw, g_dh;
static void disp_close(void) {
    if (g_open) { int rc = cf_lmgr_close(&LM); g_open = 0; printf("STATUS screen given back (show %d: rc %d)\n", HMI_CID, rc); }
    if (g_inited) { cf_qnx_gfx_finish(&G); g_inited = 0; }
    S->screen_owned = 0;
}
static int disp_open(void) {
    int w = 0, h = 0;
    memset(&G, 0, sizeof G); memset(&LM, 0, sizeof LM);
    if (cf_qnx_gfx_init(&G, &w, &h) != 0) { printf("STATUS screen: gfx init failed\n"); return -1; }
    g_inited = 1;
    if (cf_lmgr_open(&LM, &cf_qnx_lmgr_ops, &G, w, h) != 0) {
        printf("STATUS screen: displayable %d not available (another app holds it?)\n", CF_GFX_CID); disp_close(); return -1;
    }
    g_open = 1; g_dw = w; g_dh = h;
    return 0;
}
static void render(void) {
    unsigned stride = 0; uint32_t *c = (uint32_t *)cf_lmgr_canvas(&LM, &stride); int i, sc = g_dw >= 1000 ? 2 : 1, lh = g_dh / NLINES, y0;
    size_t n, k;
    if (!c) return;
    stride /= 4; n = (size_t)stride * (size_t)g_dh;
    for (k = 0; k < n; k++) c[k] = 0x101828FFu;
    if (lh > 8 * sc + 4) lh = 8 * sc + 4;
    if (lh < 8 * sc) sc = 1;
    y0 = (g_dh - NT * lh) / 2; if (y0 < 0) y0 = 0;
    for (i = 0; i < NT; i++) {
        char s[NCOLS + 1]; int maxc = (g_dw - 16) / (8 * sc);
        snprintf(s, sizeof s, "%.*s", maxc < NCOLS ? maxc : NCOLS, T[i]);
        if (y0 + i * lh + 8 * sc <= g_dh) text(c, stride, 8, y0 + i * lh, s, COL[TC[i]], sc);
    }
    if (cf_lmgr_commit(&LM, 0, 0, g_dw, g_dh) == 0) S->screen_owned = 1;
    else printf("STATUS screen: commit failed\n");
}

static int map(void) {
    const char *e = getenv("CICAPP_SLOT"), *nm = getenv("CICAPP_NAME"); int fd, slot = e ? atoi(e) : -1;
    if (nm && valid_name(nm)) snprintf(self, sizeof self, "%s", nm);
    if (slot < 0 || slot >= CICAPPS_MAX || (fd = shm_open(CICAPPS_SHM, O_RDWR, 0)) < 0) { printf("STATUS no slot / shared memory: started by the supervisor only\n"); return -1; }
    P = mmap(0, sizeof *P, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); close(fd);
    if (P == MAP_FAILED || !CICAPPS_VALID(P)) { printf("STATUS shared memory layout is not platform version %d\n", CICAPPS_VERSION); return -1; }
    S = &P->app[slot];
    return 0;
}
int main(int argc, char **argv) {
    int mode = argc > 1 ? (!strcmp(argv[1], "--settings") ? 1 : !strcmp(argv[1], "--set") ? 2 : 0) : 0, k;
    long t_scan = 0, t_draw = 0, t_re = 0; unsigned err = 0, was = 0;
    static char last[NLINES][NCOLS + 1]; static int lastn = -1;
    { static char b[1024]; setvbuf(stdout, b, _IOLBF, sizeof b); }       /* whole lines: size 0 means unbuffered on QNX */
    signal(SIGTERM, on_sig); signal(SIGHUP, SIG_IGN); signal(SIGPIPE, SIG_IGN);
    if (map()) return 2;
    scan(); sel_load();
    if (mode == 2) {                                /* --set KEY=INDEX (the supervisor, while this app does not run) */
        const char *a = argc > 2 ? argv[2] : "", *x = strrchr(a, '='); char key[APPSET_KEY];
        if (!x || x == a || x - a >= (int)sizeof key) { printf("STATUS --set %s: expected KEY=INDEX\n", a); return 2; }
        snprintf(key, sizeof key, "%.*s", (int)(x - a), a);
        err = (unsigned)choose(key, (unsigned)atoi(x + 1));
        scan(); sel_load();
    }
    if (mode) {
        declare(err);
        printf("STATUS SETTINGS published: %u rows (%d other apps, kill switch %s, uninstall choice %s)\n", S->set.n, nl, exists(KILLF) ? "ON" : "off", sel[0] ? sel : "-");
        return 0;
    }
    S->ridx = S->widx; S->app_want = 0; S->screen_owned = 0;
    declare(0); status_line();
    printf("STATUS UP pid=%d platform %s installer %s, %d other apps\n", getpid(), PLATFORM_VERSION, INSTALLER_VERSION, nl);
    while (!g_stop) {
        long t = now_ms(); AppSettings *st = &S->set; int changed = 0;
        S->app_beat++;
        for (k = 0; k < (int)st->n && k < APPSET_MAX; k++) {           /* a choice on the page */
            AppSet *e = &st->s[k]; char key[APPSET_KEY];
            if (e->want_seq == e->ack_seq) continue;
            snprintf(key, sizeof key, "%s", e->key);
            err = (unsigned)choose(key, e->want); e->ack_seq = e->want_seq; changed = 1;
        }
        if (changed || t - t_scan >= 1000) {
            AppI old[MAXL]; int on = nl; char os[CICAPPS_NAME];
            memcpy(old, L, sizeof old); snprintf(os, sizeof os, "%s", sel);
            t_scan = t; scan(); sel_load();
            if (changed || on != nl || memcmp(old, L, sizeof L[0] * nl) || strcmp(os, sel) || g_kill_decl != exists(KILLF)) declare(err);
            status_line();
        }
        if (S->focus != was) { was = S->focus; printf("STATUS focus %u\n", was); lastn = -1; g_failed = 0; }
        if (S->focus) {
            S->ridx = S->widx;                                         /* keys: none used (BACK and MENU are the shim's) */
            if (!g_open && !g_failed && disp_open()) { g_failed = 1; S->app_want = WANT_LEAVE; }
            if (g_open && t - t_draw >= 1000) {
                t_draw = t; build();
                if (lastn != NT || memcmp(last, T, sizeof last)) {
                    int first = lastn < 0;
                    memcpy(last, T, sizeof last); lastn = NT; render();
                    if (first) { int i; printf("STATUS SCREEN %dx%d\n", g_dw, g_dh); for (i = 0; i < NT; i++) printf("STATUS | %s\n", T[i]); printf("STATUS SCREEN END\n"); }
                }
            }
            if (g_open && t - t_re >= REASSERT_MS) { t_re = t; cf_lmgr_reassert(&LM); }   /* the HMI takes the screen on hard keys */
        } else {
            if (g_open || g_inited) disp_close();
            S->app_want = 0; S->ridx = S->widx;
        }
        usleep(100000);
    }
    disp_close();
    printf("STATUS EXIT clean\n");
    return 0;
}
