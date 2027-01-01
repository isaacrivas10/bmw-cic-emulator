/* cicsup.c -- the platform supervisor (car/platform/README.md).  `cicsup /mnt/hbuser/cicapps`
 * Started once per boot by the shim's boot hook (via /bin/ksh -> boot.sh), never by anything on the boot path.  Runs entirely
 * outside HmiMain; nothing HmiMain does waits for it.  It is the ONE supervisor of every app:
 *   1. kill switch: BASE/DISABLE present -> do nothing (at start) / stop every child and exit (while running), checked every second.
 *   2. entropy: one-use pool files BASE/entropy/pool.* (written by your computer, never reused): the lowest-named one is handed to the
 *      car-proven entropy-pool helper (which unlinks it at start); when that helper exits (pool exhausted) the next one is used.
 *   3. sshd: once entropy is served and the listen address exists (en0 comes up late on the car): `sshd -t` before the first start
 *      (a missing binary or a failing test is retried with the backoff), then `sshd -D -e -f CONFIG`, respawned with exponential
 *      backoff (2 s .. 300 s; reset after 60 s healthy).  ssh=off in cicsup.conf: neither entropy-pool nor sshd.
 *   4. apps: every directory BASE/apps/NAME with an app.conf is declared in a slot of the shared memory (cicapps.h): the shim shows
 *      its title (not with page=no).  An app keeps its slot (BASE/etc/slots).  The list is rescanned every 2 s (install/uninstall/update need no restart).  When the shim counts an "Open" and
 *      the app is not running, the app is started (its program, priority <= 10, CICAPP_* environment, output to log/NAME.log).
 *      Its heartbeat is watched (hang_ms); when it dies other than by exit(0), or hangs (SIGKILL), the app's own restore hooks
 *      (on_death= lines, run in the app directory, 10 s each) run, then the HMI's displayable is shown again if the app had replaced
 *      the visible set (screen_owned; a hook that settled the screen itself clears it).  An app's own kill switch:
 *      BASE/apps/NAME/DISABLE (stopped, not started).
 *      start=boot in app.conf: the app MAY start at boot; it does when the user switched that on in the status app (the marker file
 *      BASE/apps/NAME/BOOT; absent = off, as after an install).  Started in the background after the first scan; after a death or a
 *      hang again after 2, 4, 8 s, then given up until the next boot; an Open starts the count again.  Switching it on starts nothing now.
 *      can_open_itself=yes: a request of the running app to come on screen (open_req) is passed to the shim, unless an app is on
 *      screen or the HMI uses the video capture (rear-view camera; capstate.h).  Every refusal is logged.
 *      Settings (settings=PROGRAM in app.conf): when the app is declared and not running, `PROGRAM --settings` publishes its settings
 *      (declarations + current values from its own file) into the slot and exits, so the page shows them before the first Open; a
 *      choice made on the page while the app is not running is stored by `PROGRAM --set KEY=INDEX` (the app validates and writes its
 *      file, then republishes; the supervisor then acknowledges the choice).  Both run in the app directory, 10 s cap each.
 *      refresh=apps in app.conf (opt-in; the status app): `PROGRAM --settings` runs again, while the app is not running, after
 *      every scan that changed the app list or an app's DISABLE file, so settings that describe the other apps stay current.
 *      A switch that changed (DISABLE, BOOT, the kill switch), whoever changed it, is put on the disk at once (/bin/sync).
 *   5. extra daemons: svc=NAME:CMD lines, respawned like sshd.
 *   6. heartbeat in the shared memory (sup_beat, sup_pid) and logs with a size cap (BASE/log/cicsup.log, one rotation; the service
 *      and app logs the same).  console=DEVICE in cicsup.conf: the supervisor's lines and the apps' output also/instead go there.
 *   7. state for readers (the status app, verify.sh): /dev/shmem/cicsup.state (RAM), rewritten when it changes (checked every
 *      second): pid, start_ms (CLOCK_MONOTONIC at START), ssh, sshd (running, or why not), pools (one-use pool files left).
 * Single instance per boot: /dev/shmem/cicsup.pid.  No file outside BASE and /dev/shmem is written by the supervisor itself. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <dlfcn.h>
#include <spawn.h>
#include <sched.h>
#include <stddef.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "cicapps.h"
#include "caplook.h"
extern char **environ;

#define MAXSVC 8
#define MAXHOOK 4
#define LOOP_MS 200
#define HOOK_MS 10000
#define BOOT_TRIES 4                    /* start=boot: starts in a row that may fail before it is given up until the next boot */
#define OPEN_MS 3000                    /* can_open_itself: how long the shim may act on a permission */
typedef struct {
    char name[24]; char cmd[384];
    pid_t pid; int fails; long started, next_try; int kind;   /* kind: 0 svc, 1 sshd, 2 egd */
} Svc;
typedef struct {                       /* an installed app (supervisor-private part of a slot) */
    int used, disabled, boot, nhooks;                         /* boot: its BOOT file exists */
    long prio, refresh, hang_ms, start, can_open_itself, no_page;   /* app.conf (PROPS); words: 0 = the default */
    int keep_up, fails; long next_try;                        /* start=boot: 1 = to be running; failed starts; not before */
    unsigned open_req; long asked;                            /* can_open_itself: last request seen; when permission was given (0 = none) */
    char name[CICAPPS_NAME], dir[256], title[CICAPPS_TITLE], exec[256], args[256], hooks[MAXHOOK][256], settings[256];
    time_t mtime; off_t size;
    pid_t pid; long started, beat_t; unsigned beat; int beating;
} App;
static char BASE[200], LOGP[260], SSHD[200] = "/mnt/hbuser/openssh/sbin/sshd", SSHDCONF[200] = "/mnt/hbuser/openssh/etc/sshd_config";
static char EGD[200] = "/mnt/hbuser/openssh/bin/entropy-pool", POOLDIR[200], LISTEN[64] = "169.254.199.99", APPSDIR[200], CONSOLE[64];
static long LOG_MAX = 262144;
static int SSH_ON = 1;
static Svc svc[MAXSVC]; static int nsvc;
static Svc *s_egd, *s_sshd;
static App apps[CICAPPS_MAX];
static int at_boot(const App *a) { return a->start && a->boot && !a->disabled; }     /* may start at boot, and the user wants it */
static CicAppsShm *shm;
static int sshd_ok = -1;        /* -1 not tested (or failed: tested again after the backoff), 1 ok */
static int sshd_tfail;          /* the last `sshd -t` failed (state file) */
static int egd_ready, pools_used, pools_left = -1;
static long start_ms;
#define STATEP "/dev/shmem/cicsup.state"

static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }
static void cap(const char *p) { struct stat st; char o[300]; if (stat(p, &st) == 0 && st.st_size > LOG_MAX) { snprintf(o, sizeof o, "%s.1", p); rename(p, o); } }
static void logf_(const char *fmt, ...) {
    static const char tag[] = "CICSUP ";            /* on the console only */
    char line[708], *b = line + sizeof tag - 1; const int max = sizeof line - sizeof tag; va_list ap; int n; long t = now_ms(); int fd;
    memcpy(line, tag, sizeof tag - 1);
    cap(LOGP);
    n = snprintf(b, max, "%ld.%03ld ", t / 1000, t % 1000);
    va_start(ap, fmt); n += vsnprintf(b + n, max - n - 2, fmt, ap); va_end(ap);
    if (n > max - 2) n = max - 2;
    b[n++] = '\n';
    fd = open(LOGP, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) { write(fd, b, n); close(fd); }
    if (CONSOLE[0] && (fd = open(CONSOLE, O_WRONLY | O_NOCTTY)) >= 0) { write(fd, line, sizeof tag - 1 + n); close(fd); }      /* one write: other programs print there too */
}
static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int disabled(void) { char p[260]; snprintf(p, sizeof p, "%s/DISABLE", BASE); return exists(p); }

static void load_conf(void) {
    char p[260], l[512]; FILE *f;
    snprintf(POOLDIR, sizeof POOLDIR, "%s/entropy", BASE);
    snprintf(APPSDIR, sizeof APPSDIR, "%s/apps", BASE);
    snprintf(p, sizeof p, "%s/etc/cicsup.conf", BASE);
    if (!(f = fopen(p, "r"))) { logf_("CONF missing %s: defaults", p); return; }
    while (fgets(l, sizeof l, f)) {
        char *v = strchr(l, '='), *e;
        if (l[0] == '#' || !v) continue;
        *v++ = 0; if ((e = strchr(v, '\n'))) *e = 0;
#define K(name, dst) if (!strcmp(l, name)) { snprintf(dst, sizeof dst, "%s", v); continue; }
        K("sshd", SSHD) K("sshd_config", SSHDCONF) K("egd", EGD) K("pool_dir", POOLDIR) K("listen", LISTEN) K("apps", APPSDIR)
        K("console", CONSOLE)
        if (!strcmp(l, "ssh")) { SSH_ON = strcmp(v, "off") != 0; continue; }
        if (!strcmp(l, "log_max")) { LOG_MAX = atol(v); continue; }
        if (!strcmp(l, "svc") && nsvc < MAXSVC) {
            char *c = strchr(v, ':'); if (!c) continue; *c++ = 0;
            Svc *s = &svc[nsvc++]; memset(s, 0, sizeof *s);
            snprintf(s->name, sizeof s->name, "%s", v); snprintf(s->cmd, sizeof s->cmd, "%s", c); continue;
        }
    }
    fclose(f);
}
/* split cmd into argv (spaces; no quoting) */
static int split(char *cmd, char **av, int max) {
    int n = 0; char *t = strtok(cmd, " \t");
    while (t && n < max - 1) { av[n++] = t; t = strtok(0, " \t"); }
    av[n] = 0; return n;
}
/* the output file of a child: the console device when configured (apps), else BASE/log/NAME (size-capped) */
static int out_fd(const char *logname, int to_console) {
    char lp[300];
    if (to_console && CONSOLE[0]) return open(CONSOLE, O_WRONLY | O_NOCTTY);
    snprintf(lp, sizeof lp, "%s/log/%s", BASE, logname); cap(lp);
    return open(lp, O_WRONLY | O_CREAT | O_APPEND, 0644);
}
static pid_t start(Svc *s, const char *logname) {
    char cmd[384], *av[24]; int fds[3], i; struct inheritance inh; pid_t p;
    snprintf(cmd, sizeof cmd, "%s", s->cmd);
    if (split(cmd, av, 24) < 1) return -1;
    if (!exists(av[0])) { logf_("%s: %s missing", s->name, av[0]); return -1; }
    fds[0] = open("/dev/null", O_RDONLY); fds[1] = out_fd(logname, 0); fds[2] = fds[1];
    memset(&inh, 0, sizeof inh);
    p = spawn(av[0], 3, fds, &inh, av, environ);
    for (i = 0; i < 2; i++) if (fds[i] >= 0) close(fds[i]);
    if (p > 0) { s->pid = p; s->started = now_ms(); logf_("%s: started pid %d: %s", s->name, p, s->cmd); }
    else logf_("%s: spawn failed errno %d", s->name, errno);
    return p;
}
/* a switch of the user goes from the disk's cache onto the disk now, not some seconds later: the car may be switched off at any moment.
 * Not waited for: the main loop collects the child */
static void save_now(const char *what) {
    char *av[] = { "/bin/sync", 0 }; int fds[3]; struct inheritance inh; pid_t p;
    fds[0] = fds[1] = fds[2] = open("/dev/null", O_RDWR);
    memset(&inh, 0, sizeof inh); p = spawn(av[0], 3, fds, &inh, av, environ);
    if (fds[0] >= 0) close(fds[0]);
    if (p > 0) logf_("%s: saved", what); else logf_("%s: not saved: spawn failed errno %d", what, errno);
}
static void backoff(Svc *s) {
    long ran = now_ms() - s->started, d;
    if (s->started && ran > 60000) s->fails = 0;      /* healthy for a minute: start over (never started: keep counting) */
    s->fails++;
    d = 2000L << (s->fails > 8 ? 8 : s->fails - 1);
    if (d > 300000) d = 300000;
    s->next_try = now_ms() + d;
    logf_("%s: next try in %ld s (failure %d in a row)", s->name, d / 1000, s->fails);
}
static int tcp_probe(const char *ip, int port) {
    struct sockaddr_in a; int fd = socket(AF_INET, SOCK_STREAM, 0), r;
    if (fd < 0) return 0;
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = inet_addr(ip);
    r = connect(fd, (struct sockaddr *)&a, sizeof a) == 0; close(fd); return r;
}
static int addr_present(const char *ip) {
    struct sockaddr_in a; int fd = socket(AF_INET, SOCK_STREAM, 0), r;
    if (fd < 0) return 0;
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = 0; a.sin_addr.s_addr = inet_addr(ip);
    r = bind(fd, (struct sockaddr *)&a, sizeof a) == 0; close(fd); return r;
}
/* lowest-named one-use pool file; count of what is left */
static int next_pool(char *out, int n) {
    DIR *d = opendir(POOLDIR); struct dirent *e; char best[256] = ""; int cnt = 0;
    if (!d) return 0;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, "pool.", 5) || strstr(e->d_name, ".tmp")) continue;
        cnt++;
        if (!best[0] || strcmp(e->d_name, best) < 0) snprintf(best, sizeof best, "%s", e->d_name);
    }
    closedir(d);
    if (best[0]) snprintf(out, n, "%s/%s", POOLDIR, best);
    return cnt;
}
static void sshd_test(void) {
    Svc t; int st = 0; pid_t p;
    memset(&t, 0, sizeof t); snprintf(t.name, sizeof t.name, "sshd-t");
    snprintf(t.cmd, sizeof t.cmd, "%s -t -f %s", SSHD, SSHDCONF);
    p = start(&t, "sshd.log");
    if (p <= 0) { sshd_ok = 0; return; }
    waitpid(p, &st, 0);
    sshd_ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
    sshd_tfail = !sshd_ok;
    logf_("SSHD-TEST %s (status 0x%x)%s", sshd_ok ? "ok" : "FAILED", st, sshd_ok ? "" : ": sshd not started, the test is repeated after the backoff (see log/sshd.log)");
}

/* ---------------- shared memory ---------------- */
static CicAppsShm *map_shm(void) {
    CicAppsShm *s; int f = shm_open(CICAPPS_SHM, O_RDWR | O_CREAT, 0666);
    if (f < 0) return 0;
    ftruncate(f, sizeof(CicAppsShm));
    s = mmap(0, sizeof(CicAppsShm), PROT_READ | PROT_WRITE, MAP_SHARED, f, 0); close(f);
    if (s == MAP_FAILED) return 0;
    if (!CICAPPS_VALID(s)) {
        memset(s, 0, sizeof *s);
        s->active = CICAPPS_NONE; s->size = sizeof *s; s->max_apps = CICAPPS_MAX; s->version = CICAPPS_VERSION; s->magic = CICAPPS_MAGIC;
    }
    return s;
}

/* ---------------- apps ---------------- */
/* the HMI's displayable (cid 256) shown again, through the layermanager client library (loaded only when needed: the supervisor
   itself must start without any HMI library, so sshd never depends on one) */
static int show_hmi(void) {
    static void *h; int (*con)(void), (*dis)(void), (*show)(int *, int, int); int cid = 256, r = -1;
    if (!h) h = dlopen("libproject_qnxapp_collect_srvlayermanager_client.so", RTLD_NOW);
    if (!h) return -2;
    con = (int (*)(void))dlsym(h, "lmgrComponentConnect"); dis = (int (*)(void))dlsym(h, "lmgrComponentDisconnect");
    show = (int (*)(int *, int, int))dlsym(h, "lmgrShowDisplayables");
    if (!con || !dis || !show) return -3;
    if (con() == 0) { r = show(&cid, 1, 0); dis(); }
    return r;
}
static int valid_name(const char *n) {
    int i;
    if (!n[0] || n[0] == '.' || strlen(n) >= CICAPPS_NAME) return 0;
    for (i = 0; n[i]; i++) if (!((n[i] >= 'a' && n[i] <= 'z') || (n[i] >= '0' && n[i] <= '9') || n[i] == '-' || n[i] == '_')) return 0;
    return 1;
}
/* app.conf: key=value lines, '#' comments.  Every property an app inherits, its default and its allowed values: this table is the one
   place.  An unknown key is logged and ignored; a bad value is logged and the default used. */
enum { TEXT, NUMBER, WORD, HOOK, NOTOURS };
#define F(m) offsetof(App, m), sizeof(((App *)0)->m)
static const struct { const char *key; int kind; const char *def; size_t off, size; long lo, hi; const char *word[2]; } PROPS[] = {
    { "title", TEXT, 0, F(title) },                       /* default: the app's name */
    { "exec", TEXT, "", F(exec) },                        /* relative to the app directory, or absolute */
    { "args", TEXT, "", F(args) },
    { "priority", NUMBER, "10", F(prio), 1, 10 },         /* HmiMain runs at 11 */
    { "hang_ms", NUMBER, "3000", F(hang_ms), 0, 3600000 },    /* 0 = no hang check */
    { "start", WORD, "open", F(start), 0, 0, { "open", "boot" } },
    { "can_open_itself", WORD, "no", F(can_open_itself), 0, 0, { "no", "yes" } },
    { "page", WORD, "yes", F(no_page), 0, 0, { "yes", "no" } },   /* no: not in the HMI's app list, never opened; runs from boot when switched on */
    { "settings", TEXT, "", F(settings) },                /* the program of the settings protocol */
    { "refresh", WORD, "no", F(refresh), 0, 0, { "no", "apps" } },   /* apps: --settings again after app-list changes */
    { "on_death", HOOK, 0, F(hooks) },                    /* repeatable, up to MAXHOOK */
    { "keep", NOTOURS, 0, 0, 0 },                         /* read by app.sh */
};
#define NPROPS ((int)(sizeof PROPS / sizeof PROPS[0]))
static int set_prop(App *a, int k, const char *v) {       /* 0 = stored, -1 = not an allowed value */
    void *d = (char *)a + PROPS[k].off; char *e; long n;
    switch (PROPS[k].kind) {
    case TEXT: snprintf(d, PROPS[k].size, "%s", v); return 0;
    case NUMBER: n = strtol(v, &e, 10); if (e == v || *e || n < PROPS[k].lo || n > PROPS[k].hi) return -1; *(long *)d = n; return 0;
    case WORD: for (n = 0; n < 2; n++) if (!strcmp(v, PROPS[k].word[n])) { *(long *)d = n; return 0; } return -1;
    case HOOK: if (a->nhooks == MAXHOOK) return -1; snprintf(a->hooks[a->nhooks++], sizeof a->hooks[0], "%s", v); return 0;
    }
    return 0;
}
static void default_prop(App *a, int k) { if (PROPS[k].off && PROPS[k].kind != HOOK) set_prop(a, k, PROPS[k].def ? PROPS[k].def : a->name); }
static void parse_app(App *a) {
    char p[300], l[512]; FILE *f; int k, n;
    a->nhooks = 0;
    for (k = 0; k < NPROPS; k++) default_prop(a, k);
    snprintf(p, sizeof p, "%s/app.conf", a->dir);
    if (!(f = fopen(p, "r"))) return;
    while (fgets(l, sizeof l, f)) {
        char *v = strchr(l, '=');
        if (l[0] == '#' || !v) continue;
        *v++ = 0;
        for (n = strlen(v); n && strchr(" \t\r\n", v[n - 1]); ) v[--n] = 0;
        for (k = 0; k < NPROPS && strcmp(l, PROPS[k].key); k++) ;
        if (k == NPROPS) logf_("app %s: app.conf: unknown key '%s' ignored", a->name, l);
        else if (set_prop(a, k, v)) {
            logf_("app %s: app.conf: bad value '%s=%s': %s%s", a->name, l, v, PROPS[k].def ? "the default is used: " : "ignored", PROPS[k].def ? PROPS[k].def : "");
            default_prop(a, k);
        }
    }
    fclose(f);
    if (a->no_page) a->start = 1;              /* there is no Open: starting at boot is the only way to run it */
}
static void declare(int i) {                   /* slot i of the shared memory = apps[i]'s declaration */
    App *a = &apps[i]; CicApp *c;
    if (!shm) return;
    c = &shm->app[i];
    c->present = 0; __asm__ __volatile__("" ::: "memory");
    if (a->used) {
        if (strncmp(c->name, a->name, sizeof c->name)) {   /* a new app in this slot: nothing of the previous one is kept */
            c->app_pid = 0; c->app_want = 0; c->hmi_want = 0; c->conn_want = 0; c->screen_owned = 0; c->status[0] = 0; c->set.version = 0; c->set.n = 0; c->focus = 0;
            c->opens_seen = c->n_opens; c->app_state = APP_IDLE;
        }
        snprintf(c->name, sizeof c->name, "%s", a->name); snprintf(c->title, sizeof c->title, "%s", a->title);
        if (a->pid <= 0) c->app_state = a->disabled ? APP_UNAVAILABLE : (c->app_state == APP_UNAVAILABLE ? APP_IDLE : c->app_state);
        c->hidden = a->no_page != 0;
        c->decl_gen++;
        __asm__ __volatile__("" ::: "memory"); c->present = 1;
    } else { c->name[0] = c->title[0] = 0; c->set.version = 0; c->app_state = APP_IDLE; c->app_pid = 0; }
    shm->apps_gen++;
}
/* the environment of an app's processes: CICAPP_SLOT/NAME/DIR/SHM + the supervisor's own (without CICAPP_*) */
static char g_env[4][300], *g_envp[64];
static char **app_env(int i) {
    App *a = &apps[i]; int n, k;
    snprintf(g_env[0], sizeof g_env[0], "CICAPP_SLOT=%d", i); snprintf(g_env[1], sizeof g_env[1], "CICAPP_NAME=%s", a->name);
    snprintf(g_env[2], sizeof g_env[2], "CICAPP_DIR=%s", a->dir); snprintf(g_env[3], sizeof g_env[3], "CICAPP_SHM=%s", CICAPPS_SHM);
    for (k = 0; k < 4; k++) g_envp[k] = g_env[k];
    for (n = 0; environ[n] && k < 63; n++) if (strncmp(environ[n], "CICAPP_", 7)) g_envp[k++] = environ[n];
    g_envp[k] = 0;
    return g_envp;
}
/* the app's settings program with one or two arguments (--settings | --set KEY=INDEX), in the app directory, HOOK_MS cap */
static int run_settings(int i, const char *a1, const char *a2) {
    App *a = &apps[i]; char path[300], *av[4], ln[CICAPPS_NAME + 8]; int fds[3], st = 0, k; pid_t p; long t0 = now_ms(); struct inheritance inh;
    if (a->settings[0] == '/') snprintf(path, sizeof path, "%s", a->settings); else snprintf(path, sizeof path, "%s/%s", a->dir, a->settings);
    if (!exists(path)) { logf_("app %s: settings program %s missing", a->name, path); return -1; }
    av[0] = path; av[1] = (char *)a1; av[2] = (char *)a2; av[3] = 0;
    snprintf(ln, sizeof ln, "%s.log", a->name);
    fds[0] = open("/dev/null", O_RDONLY); fds[1] = out_fd(ln, 1); fds[2] = fds[1];
    memset(&inh, 0, sizeof inh);
    inh.flags = SPAWN_EXPLICIT_SCHED; inh.policy = SCHED_RR; inh.param.sched_priority = a->prio;
    chdir(a->dir); p = spawn(path, 3, fds, &inh, av, app_env(i)); chdir("/");
    for (k = 0; k < 2; k++) if (fds[k] >= 0) close(fds[k]);
    if (p <= 0) { logf_("app %s: settings: spawn failed errno %d", a->name, errno); return -1; }
    while (waitpid(p, &st, WNOHANG) != p) {
        if (now_ms() - t0 > HOOK_MS) { kill(p, SIGKILL); waitpid(p, &st, 0); logf_("app %s: settings %s killed after %d ms", a->name, a1, HOOK_MS); return -1; }
        usleep(20000);
    }
    st = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    logf_("app %s: settings '%s %s%s%s' -> %d (%ld ms)", a->name, a->settings, a1, a2 ? " " : "", a2 ? a2 : "", st, now_ms() - t0);
    return st;
}
/* choices made on the page while the app does not run: stored through its settings program, then acknowledged */
static void settings_pending(int i) {
    App *a = &apps[i]; CicApp *c = &shm->app[i]; AppSettings *st = &c->set; unsigned k, n;
    if (!a->settings[0] || a->pid > 0 || st->version != APPSET_VERSION) return;
    n = st->n < APPSET_MAX ? st->n : APPSET_MAX;
    for (k = 0; k < n; k++) {
        AppSet *e = &st->s[k]; unsigned seq = e->want_seq, v = e->want; char kv[APPSET_KEY + 16];
        if (seq == e->ack_seq) continue;
        __asm__ __volatile__("" ::: "memory");
        snprintf(kv, sizeof kv, "%.*s=%u", APPSET_KEY - 1, e->key, v);
        run_settings(i, "--set", kv);
        e->ack_seq = seq;
    }
}
static int run_hook(int n, const char *hook) {
    App *a = &apps[n]; char cmd[256], *av[16], path[300]; int fds[3], st = 0, i; pid_t p; long t0 = now_ms(); struct inheritance inh;
    snprintf(cmd, sizeof cmd, "%s", hook);
    if (split(cmd, av, 16) < 1) return -1;
    if (av[0][0] == '/') snprintf(path, sizeof path, "%s", av[0]); else snprintf(path, sizeof path, "%s/%s", a->dir, av[0]);
    if (!exists(path)) { logf_("app %s: hook '%s': %s missing", a->name, hook, path); return -1; }
    fds[0] = open("/dev/null", O_RDONLY); { char ln[CICAPPS_NAME + 8]; snprintf(ln, sizeof ln, "%s.log", a->name); fds[1] = out_fd(ln, 1); } fds[2] = fds[1];
    memset(&inh, 0, sizeof inh);
    chdir(a->dir); p = spawn(path, 3, fds, &inh, av, app_env(n)); chdir("/");
    for (i = 0; i < 2; i++) if (fds[i] >= 0) close(fds[i]);
    if (p <= 0) { logf_("app %s: hook '%s': spawn failed errno %d", a->name, hook, errno); return -1; }
    while (waitpid(p, &st, WNOHANG) != p) {
        if (now_ms() - t0 > HOOK_MS) { kill(p, SIGKILL); waitpid(p, &st, 0); logf_("app %s: hook '%s' killed after %d ms", a->name, hook, HOOK_MS); return -1; }
        usleep(50000);
    }
    st = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
    logf_("app %s: hook '%s' -> %d (%ld ms)", a->name, hook, st, now_ms() - t0);
    return st;
}
/* the app's process is gone (status st from waitpid): clean exit, or restore hooks + the HMI's screen */
static void boot_failed(App *a) {             /* a start=boot app died, hung or did not start: again after 2, 4, 8 s, then no more */
    if (!a->keep_up || a->disabled) return;
    if (++a->fails >= BOOT_TRIES) { a->keep_up = 0; logf_("app %s: start=boot: given up until the next boot (failed %d times); Open starts it", a->name, a->fails); return; }
    a->next_try = now_ms() + (1000L << a->fails);
    logf_("app %s: start=boot: again in %d s (failure %d)", a->name, 1 << a->fails, a->fails);
}
static void app_ended(int i, int st) {
    App *a = &apps[i]; CicApp *c = shm ? &shm->app[i] : 0; int k, ok = 0, r = 1;
    long ran = (now_ms() - a->started) / 1000;
    a->pid = 0;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
        if (c) { c->app_state = APP_EXITED; c->app_pid = 0; }
        a->keep_up = 0;
        logf_("app %s: exited clean after %ld s", a->name, ran);
        return;
    }
    for (k = 0; k < a->nhooks; k++) if (run_hook(i, a->hooks[k]) == 0) ok++;
    /* a hook that has settled the screen itself clears screen_owned (naad --restore: the rear-view camera may be up) */
    if (c && c->screen_owned) { r = cap_hmi_may_show() ? show_hmi() : 2; c->screen_owned = 0; }
    if (c) { c->app_state = APP_DIED; c->app_pid = 0; c->focus = 0; }
    logf_("app %s: DIED status=0x%x after %ld s -> HMI restored (%d/%d restore hooks ok, %s)", a->name, st, ran, ok, a->nhooks,
          r == 1 ? "the screen is the HMI's" : r == 2 ? "rear-view camera on: the screen is the HMI's" : r == 0 ? "HMI displayable shown again" : "HMI displayable NOT shown again");
    boot_failed(a);
}
static void app_stop(int i, const char *why) {
    App *a = &apps[i]; int st = 0, k;
    if (a->pid <= 0) return;
    logf_("app %s: stop (%s): SIGTERM pid %d", a->name, why, a->pid);
    kill(a->pid, SIGTERM);
    for (k = 0; k < 30 && waitpid(a->pid, &st, WNOHANG) != a->pid; k++) usleep(100000);
    if (k == 30) { kill(a->pid, SIGKILL); waitpid(a->pid, &st, 0); logf_("app %s: SIGKILL after 3 s", a->name); }
    app_ended(i, st);
}
static void app_start(int i) {
    App *a = &apps[i]; CicApp *c = &shm->app[i];
    char exe[300], cmd[300], *av[24], **envp, ln[CICAPPS_NAME + 8]; int n = 0, k, fds[3]; struct inheritance inh; pid_t p;
    if (a->exec[0] == '/') snprintf(exe, sizeof exe, "%s", a->exec); else snprintf(exe, sizeof exe, "%s/%s", a->dir, a->exec);
    if (!a->exec[0] || !exists(exe)) { c->app_state = APP_UNAVAILABLE; logf_("app %s: program %s missing", a->name, a->exec[0] ? exe : "(no exec= in app.conf)"); return; }
    snprintf(cmd, sizeof cmd, "%s", a->args);
    av[0] = exe; n = 1 + split(cmd, av + 1, 23);
    envp = app_env(i);
    snprintf(ln, sizeof ln, "%s.log", a->name);
    fds[0] = open("/dev/null", O_RDONLY); fds[1] = out_fd(ln, 1); fds[2] = fds[1];
    memset(&inh, 0, sizeof inh);
    inh.flags = SPAWN_EXPLICIT_SCHED; inh.policy = SCHED_RR; inh.param.sched_priority = a->prio;   /* below HmiMain's 11 */
    c->app_state = APP_IDLE; c->screen_owned = 0;
    chdir(a->dir); p = spawn(exe, 3, fds, &inh, av, envp); chdir("/");
    for (k = 0; k < 2; k++) if (fds[k] >= 0) close(fds[k]);
    if (p <= 0) { c->app_state = APP_UNAVAILABLE; logf_("app %s: spawn failed errno %d", a->name, errno); return; }
    a->pid = p; a->started = now_ms(); a->beating = 0; a->beat = c->app_beat; a->beat_t = a->started; a->open_req = c->open_req; a->asked = 0;
    c->app_pid = p; c->app_state = APP_RUNNING;
    logf_("app %s: started pid %d (slot %d, priority %ld): %s %s", a->name, p, i, a->prio, exe, a->args);
}
/* Which slot an app has, kept over restarts, updates and an uninstall (BASE/etc/slots, line k = the app of slot k): a favourite button
   of the car stores the list button of a slot, so it must stay the same app's.  A slot of an app that is not installed is given away
   only when no other is free. */
static char owner[CICAPPS_MAX][CICAPPS_NAME];
static void slots_load(void) {
    char p[260], l[64]; FILE *f; int i;
    snprintf(p, sizeof p, "%s/etc/slots", BASE);
    if (!(f = fopen(p, "r"))) return;
    for (i = 0; i < CICAPPS_MAX && fgets(l, sizeof l, f); i++) { l[strcspn(l, "\r\n")] = 0; if (valid_name(l)) snprintf(owner[i], sizeof owner[i], "%s", l); }
    fclose(f);
}
static void slots_save(void) {
    char p[260], t[270]; FILE *f; int i, bad;
    snprintf(p, sizeof p, "%s/etc/slots", BASE); snprintf(t, sizeof t, "%s.tmp", p);
    if (!(f = fopen(t, "w"))) { logf_("SLOTS %s not written: %s", p, strerror(errno)); return; }
    for (i = 0; i < CICAPPS_MAX; i++) fprintf(f, "%s\n", owner[i][0] ? owner[i] : "-");
    bad = ferror(f); if (fclose(f)) bad = 1;
    if (bad || rename(t, p)) { logf_("SLOTS %s not written: %s", p, strerror(errno)); unlink(t); }
}
static int slot_for(const char *name) {
    int i;
    for (i = 0; i < CICAPPS_MAX; i++) if (!strcmp(owner[i], name) && !apps[i].used) return i;
    for (i = 0; i < CICAPPS_MAX && (apps[i].used || owner[i][0]); i++) ;
    if (i == CICAPPS_MAX) for (i = 0; i < CICAPPS_MAX && apps[i].used; i++) ;
    if (i == CICAPPS_MAX) return -1;
    snprintf(owner[i], sizeof owner[i], "%s", name); slots_save();
    return i;
}
/* BASE/apps/NAME/app.conf -> slots */
static void boot_start(int i) {
    logf_("app %s: start=boot: start in the background", apps[i].name);
    app_start(i);
    if (apps[i].pid <= 0) boot_failed(&apps[i]);
}
static void scan_apps(void) {
    static int scanned;                    /* the first scan is the boot: only then start=boot apps are started */
    DIR *d = opendir(APPSDIR); struct dirent *e; int seen[CICAPPS_MAX] = { 0 }, ran[CICAPPS_MAX] = { 0 }, todo[CICAPPS_MAX] = { 0 }, i, changed = 0, n = 0, switched = 0;
    while (d && (e = readdir(d))) {
        char dir[256], conf[300], dis[300]; struct stat st; int f = -1, dz, bt;
        if (!valid_name(e->d_name)) continue;
        snprintf(dir, sizeof dir, "%s/%s", APPSDIR, e->d_name); snprintf(conf, sizeof conf, "%s/app.conf", dir);
        if (stat(conf, &st)) continue;
        for (i = 0; i < CICAPPS_MAX; i++) if (apps[i].used && !strcmp(apps[i].name, e->d_name)) f = i;
        if (f < 0) f = slot_for(e->d_name);
        if (f < 0) { logf_("app %s: no free slot (%d apps max): not shown", e->d_name, CICAPPS_MAX); continue; }
        seen[f] = 1;
        snprintf(dis, sizeof dis, "%s/DISABLE", dir); dz = exists(dis);
        snprintf(dis, sizeof dis, "%s/BOOT", dir); bt = exists(dis);
        if (apps[f].used && apps[f].mtime == st.st_mtime && apps[f].size == st.st_size && apps[f].disabled == dz && apps[f].boot == bt) continue;
        if (apps[f].used && (apps[f].disabled != dz || apps[f].boot != bt)) switched = 1;
        if (!apps[f].used) { memset(&apps[f], 0, sizeof apps[f]); apps[f].used = 1; snprintf(apps[f].name, sizeof apps[f].name, "%s", e->d_name); }
        snprintf(apps[f].dir, sizeof apps[f].dir, "%s", dir);
        apps[f].mtime = st.st_mtime; apps[f].size = st.st_size; apps[f].disabled = dz; apps[f].boot = bt;
        parse_app(&apps[f]);
        if (!at_boot(&apps[f])) apps[f].keep_up = 0;
        else if (!scanned) apps[f].keep_up = 1;
        if (dz && apps[f].pid > 0) app_stop(f, "its DISABLE file appeared");
        declare(f); changed = 1;
        logf_("app %s: declared in slot %d: title '%s', exec %s%s%s", apps[f].name, f, apps[f].title, apps[f].exec, dz ? " (DISABLE present: not started)" : "",
              !apps[f].start ? "" : bt ? ", start at boot: on" : ", start at boot: off");
        todo[f] = 1;
    }
    if (d) closedir(d);
    if (switched) save_now("switch of an app");
    /* the boot: the apps that start by themselves come first (the disk is slow while the CIC starts); they declare their own settings */
    if (!scanned && shm) for (i = 0; i < CICAPPS_MAX; i++) if (todo[i] && apps[i].keep_up && apps[i].pid <= 0) boot_start(i);
    scanned = 1;
    /* the page shows the settings before any Open */
    for (i = 0; i < CICAPPS_MAX; i++) if (todo[i] && shm && apps[i].settings[0] && apps[i].pid <= 0) { run_settings(i, "--settings", 0); ran[i] = 1; }
    for (i = 0; i < CICAPPS_MAX; i++) if (apps[i].used && !seen[i]) {
        if (apps[i].pid > 0) app_stop(i, "its directory was removed");
        logf_("app %s: removed from slot %d", apps[i].name, i);
        apps[i].used = 0; declare(i); changed = 1;
    }
    /* refresh=apps: settings that describe the other apps (the status app) are published again after the list changed */
    if (changed && shm) for (i = 0; i < CICAPPS_MAX; i++)
        if (apps[i].used && apps[i].refresh && apps[i].settings[0] && apps[i].pid <= 0 && !ran[i]) run_settings(i, "--settings", 0);
    /* one line per scan that changed the slots, after every declaration and --settings run of it: readers (the tests) know the
       list is complete */
    for (i = 0; i < CICAPPS_MAX; i++) n += apps[i].used;
    if (changed) logf_("apps: scan complete: %d declared", n);
}
/* why the video capture does not allow an app to come up by itself, 0 = it does */
static const char *camera(void) {
    const char *why; int st = cap_look(&why);
    return st == CAP_ERR ? why : st == CAP_HMI ? "the HMI uses the video capture (rear-view camera)" : 0;
}
/* the running app asked to come on screen (open_req): one permission for the shim, or a logged refusal */
static void self_open(int i) {
    App *a = &apps[i]; CicApp *c = &shm->app[i]; const char *why = 0; int k; long t = now_ms();
    if (a->asked) {                               /* permitted: did the HMI open the page? */
        if (c->focus) logf_("app %s: opened itself", a->name);
        else if (t - a->asked < OPEN_MS && c->open_until != c->open_seen && (why = camera())) {   /* the shim has not acted yet: withdrawn */
            c->open_until = 0; logf_("app %s: asked to open itself: refused: %s", a->name, why);
        }
        else if (t - a->asked < 2 * OPEN_MS) return;
        else logf_("app %s: asked to open itself: the HMI did not open the page", a->name);
        a->asked = 0; a->open_req = c->open_req;
        return;
    }
    if (c->open_req == a->open_req) return;
    a->open_req = c->open_req;
    if (!a->can_open_itself) why = "can_open_itself=no";
    else if (a->no_page) why = "page=no";
    for (k = 0; k < CICAPPS_MAX && !why; k++) if (apps[k].used && shm->app[k].focus) why = k == i ? "it is on screen" : "another app is on screen";
    if (!why) why = camera();
    if (why) { logf_("app %s: asked to open itself: refused: %s", a->name, why); return; }
    a->asked = t; c->open_until = (unsigned)(t + OPEN_MS);
}
static void apps_tick(void) {
    int i; long t = now_ms();
    for (i = 0; i < CICAPPS_MAX; i++) {
        App *a = &apps[i]; CicApp *c = &shm->app[i];
        if (a->used) settings_pending(i);             /* before an Open: the app then starts with the stored choice */
        if (a->used && c->n_opens != c->opens_seen) {
            unsigned n = c->n_opens;
            if (a->pid > 0) logf_("open %s: already runs (pid %d)", a->name, a->pid);
            else if (a->disabled) { c->app_state = APP_UNAVAILABLE; logf_("open %s: DISABLE present: not started", a->name); }
            else { a->fails = 0; a->keep_up = at_boot(a); app_start(i); }
            c->opens_seen = n;
        }
        if (a->used && a->keep_up && a->pid <= 0 && now_ms() >= a->next_try) boot_start(i);
        if (a->pid > 0) self_open(i);
        if (a->pid > 0 && a->hang_ms > 0) {           /* hang: the heartbeat stopped after it had started */
            if (c->app_beat != a->beat) { a->beat = c->app_beat; a->beat_t = t; a->beating = 1; }
            else if (a->beating && t - a->beat_t >= a->hang_ms) {
                logf_("app %s: HUNG (no heartbeat for %ld ms) -> SIGKILL pid %d", a->name, t - a->beat_t, a->pid);
                kill(a->pid, SIGKILL); a->beating = 0;
            }
        }
    }
}
static void stop_all(const char *why) {
    int i, k;
    logf_("STOP all children: %s", why);
    for (i = 0; i < CICAPPS_MAX; i++) app_stop(i, why);
    for (i = 0; i < nsvc; i++) if (svc[i].pid > 0) kill(svc[i].pid, SIGTERM);
    for (k = 0; k < 30; k++) {
        int left = 0;
        for (i = 0; i < nsvc; i++) if (svc[i].pid > 0) { if (waitpid(svc[i].pid, 0, WNOHANG) == svc[i].pid) svc[i].pid = 0; else left++; }
        if (!left) break;
        usleep(100000);
    }
    for (i = 0; i < nsvc; i++) if (svc[i].pid > 0) { kill(svc[i].pid, SIGKILL); waitpid(svc[i].pid, 0, 0); svc[i].pid = 0; }
}
static int single_instance(void) {
    char b[32]; int fd = open("/dev/shmem/cicsup.pid", O_RDONLY), n;
    if (fd >= 0) {
        n = read(fd, b, sizeof b - 1); close(fd);
        if (n > 0) { b[n] = 0; pid_t o = atoi(b); if (o > 0 && o != getpid() && kill(o, 0) == 0) return 0; }
    }
    fd = open("/dev/shmem/cicsup.pid", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { n = snprintf(b, sizeof b, "%d\n", getpid()); write(fd, b, n); close(fd); }
    return 1;
}
/* /dev/shmem/cicsup.state: what the status app and verify.sh show; written only when the text changed */
static void state_write(void) {
    static char last[512]; char b[512], sd[200]; int n, fd; long t = now_ms();
    if (!SSH_ON) snprintf(sd, sizeof sd, "off (ssh=off in cicsup.conf)");
    else if (s_sshd->pid > 0) snprintf(sd, sizeof sd, "running pid %d", (int)s_sshd->pid);
    else if (!egd_ready && s_egd->pid <= 0 && pools_left == 0) snprintf(sd, sizeof sd, "not running: no entropy pool left (refill from your computer)");
    else if (!egd_ready) snprintf(sd, sizeof sd, "not running: waiting for entropy (entropy-pool)");
    else if (s_sshd->fails & 0x40) snprintf(sd, sizeof sd, "not running: waiting for the network (%s)", LISTEN);
    else if (sshd_tfail) snprintf(sd, sizeof sd, "not running: sshd -t failed (log/sshd.log), retry in %ld s", s_sshd->next_try > t ? (s_sshd->next_try - t) / 1000 : 0);
    else if (s_sshd->fails) snprintf(sd, sizeof sd, "not running: restarting (failure %d), retry in %ld s", s_sshd->fails & 0x3f, s_sshd->next_try > t ? (s_sshd->next_try - t) / 1000 : 0);
    else snprintf(sd, sizeof sd, "starting");
    n = snprintf(b, sizeof b, "pid=%d\nstart_ms=%ld\nssh=%s\nsshd=%s\npools=%d\n", (int)getpid(), start_ms, SSH_ON ? "on" : "off", sd, pools_left);
    if (n <= 0 || n >= (int)sizeof b || !strcmp(b, last)) return;
    fd = open(STATEP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { if (write(fd, b, n) == n) memcpy(last, b, n + 1); close(fd); }
}
static volatile sig_atomic_t g_term;
static void on_term(int s) { (void)s; g_term = 1; }

int main(int argc, char **argv) {
    int i; long t, t_sec = 0, t_scan = 0, t_pool = 0; char pool[300];
    if (argc < 2) { fprintf(stderr, "usage: cicsup BASEDIR\n"); return 2; }
    snprintf(BASE, sizeof BASE, "%s", argv[1]);
    snprintf(LOGP, sizeof LOGP, "%s/log/cicsup.log", BASE);
    signal(SIGHUP, SIG_IGN); signal(SIGPIPE, SIG_IGN); signal(SIGTERM, on_term);
    if (disabled()) { logf_("DISABLE present: supervisor does nothing this boot"); return 0; }
    if (!single_instance()) { logf_("another cicsup runs: exit"); return 0; }
    load_conf();
    slots_load();
    start_ms = now_ms();
    logf_("START pid %d ppid %d uptime %ld ms base %s", getpid(), getppid(), start_ms, BASE);
    shm = map_shm();
    if (!shm) { logf_("no shared memory %s: apps cannot be shown; services only", CICAPPS_SHM); }
    else { shm->sup_pid = getpid(); logf_("shm ok: shim boot hook ran=%u launcher pid %u", shm->n_boot, shm->boot_pid); }
    /* fixed services: egd, sshd, then svc= lines (already in svc[0..nsvc)) */
    s_egd = &svc[nsvc++]; memset(s_egd, 0, sizeof *s_egd); strcpy(s_egd->name, "egd"); s_egd->kind = 2;
    s_sshd = &svc[nsvc++]; memset(s_sshd, 0, sizeof *s_sshd); strcpy(s_sshd->name, "sshd"); s_sshd->kind = 1;
    snprintf(s_sshd->cmd, sizeof s_sshd->cmd, "%s -D -e -f %s", SSHD, SSHDCONF);
    if (SSH_ON) { int n = next_pool(pool, sizeof pool); logf_("ENTROPY %d one-use pool file(s) in %s%s", n, POOLDIR, n < 5 ? " POOL-LOW: refill from your computer" : ""); }
    else logf_("ssh=off: no entropy-pool, no sshd");
    if (shm) {
        scan_apps(); t_scan = now_ms();
        for (i = 0; i < CICAPPS_MAX; i++) shm->app[i].opens_seen = shm->app[i].n_opens;   /* an Open from before this start is not acted on */
        if (!shm->apps_gen) shm->apps_gen = 1;
    }
    while (!g_term) {
        pid_t p; int st;
        t = now_ms();
        if (shm) { shm->sup_beat++; shm->sup_pid = getpid(); }
        if (t - t_sec >= 1000) {
            t_sec = t;
            if (disabled()) { save_now("kill switch"); stop_all("DISABLE appeared"); logf_("EXIT (kill switch)"); break; }
            if (SSH_ON && t - t_pool >= 10000) { t_pool = t; pools_left = next_pool(pool, sizeof pool); }
            state_write();
        }
        while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
            for (i = 0; i < CICAPPS_MAX; i++) if (apps[i].used && apps[i].pid == p) app_ended(i, st);
            for (i = 0; i < nsvc; i++) if (svc[i].pid == p) {
                Svc *s = &svc[i]; s->pid = 0;
                logf_("%s: pid %d ended status 0x%x after %ld s", s->name, p, st, (now_ms() - s->started) / 1000);
                if (s == s_egd) { egd_ready = 0; s->next_try = now_ms() + 1000; }   /* pool exhausted or refused: next pool */
                else backoff(s);
            }
        }
        if (shm) {
            if (t - t_scan >= 2000) { t_scan = t; scan_apps(); }
            apps_tick();
        }
        if (SSH_ON) {
            /* entropy first */
            if (s_egd->pid <= 0 && t >= s_egd->next_try) {
                int n = next_pool(pool, sizeof pool);
                if (n > 0) {
                    snprintf(s_egd->cmd, sizeof s_egd->cmd, "%s %s", EGD, pool);
                    if (start(s_egd, "egd.log") > 0) pools_used++; else s_egd->next_try = t + 30000;
                    logf_("ENTROPY pool %s handed over (one-use, the helper unlinks it); %d left after it", pool, n - 1);
                } else { logf_("ENTROPY-EMPTY no pool file left: sshd cannot serve. Refill %s from your computer (telnet/FTP still work)", POOLDIR); s_egd->next_try = t + 600000; }
            }
            if (s_egd->pid > 0 && !egd_ready && tcp_probe("127.0.0.1", 708)) { egd_ready = 1; logf_("EGD ready (127.0.0.1:708)"); }
            /* sshd: needs entropy and the listen address */
            if (s_sshd->pid <= 0 && sshd_ok != 0 && egd_ready && t >= s_sshd->next_try) {
                if (!addr_present(LISTEN)) {
                    if (!(s_sshd->fails & 0x40)) { logf_("sshd: waiting for %s (network not up yet)", LISTEN); s_sshd->fails |= 0x40; }
                    s_sshd->next_try = t + 3000;
                } else {
                    s_sshd->fails &= ~0x40;
                    if (sshd_ok < 0) {
                        sshd_test();
                        if (sshd_ok != 1) { backoff(s_sshd); sshd_ok = -1; }   /* missing binary / bad config: test again later */
                    }
                    if (sshd_ok == 1 && start(s_sshd, "sshd.log") <= 0) backoff(s_sshd);
                }
            }
        }
        /* extra daemons */
        for (i = 0; i < nsvc; i++) if (svc[i].kind == 0 && svc[i].pid <= 0 && t >= svc[i].next_try) { if (start(&svc[i], "svc.log") <= 0) backoff(&svc[i]); }
        usleep(LOOP_MS * 1000);
    }
    if (g_term) { stop_all("SIGTERM"); logf_("EXIT (SIGTERM)"); }
    if (shm) shm->sup_pid = 0;
    unlink(STATEP);
    unlink("/dev/shmem/cicsup.pid");
    return 0;
}
