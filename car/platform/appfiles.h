/* appfiles.h -- one small file of every installed app, for a driver that serves them all (Bluetooth: bluetooth.conf, Wi-Fi: network.conf).
 *
 * Read by a thread of its own, every 5 s: the hard disk may be slow, and a driver's loop must never wait for it.  When something has changed
 * (an app came or went, its file, its switch in the Status app), the new list is put in place and CHANGED is called, in that thread: the driver
 * sends itself a pulse there and looks at the list with appfiles_lock.  Include it once per program; POSIX only. */
#ifndef APPFILES_H
#define APPFILES_H
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define APPFILES_MAX   24
#define APPFILES_TEXT  2048             /* a longer file is taken up to here */
#ifndef APPFILES_S
#define APPFILES_S     5
#endif
struct appfile { char app[41]; unsigned char off, boot; char text[APPFILES_TEXT]; };                /* off: switched Off by the user; boot: "Starts at boot" */
static struct { char dir[200]; const char *name; void (*changed)(void); pthread_mutex_t mu; unsigned n; int there; } AF_ = { .mu = PTHREAD_MUTEX_INITIALIZER };

static struct appfile appfiles_now[APPFILES_MAX], appfiles_next[APPFILES_MAX];          /* the list; the one being read */

static int appfiles_has(const char *app, const char *file) { char p[320]; snprintf(p, sizeof p, "%s/%s/%s", AF_.dir, app, file); return access(p, F_OK) == 0; }
static unsigned appfiles_read(void)     /* into next, in the order of the names */
{
    DIR *d = opendir(AF_.dir); struct dirent *e; unsigned n = 0, i; char p[320]; int fd, k;
    if (!d) return 0;
    while (n < APPFILES_MAX && (e = readdir(d))) {
        struct appfile f;
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof f.app) continue;
        snprintf(p, sizeof p, "%s/%s/%s", AF_.dir, e->d_name, AF_.name);
        if ((fd = open(p, O_RDONLY)) < 0) continue;
        memset(&f, 0, sizeof f); strcpy(f.app, e->d_name);
        k = read(fd, f.text, sizeof f.text - 1); close(fd);
        if (k < 0) f.text[0] = 0;
        f.off = appfiles_has(f.app, "DISABLE"); f.boot = appfiles_has(f.app, "BOOT");
        for (i = n++; i && strcmp(appfiles_next[i - 1].app, f.app) > 0; i--) appfiles_next[i] = appfiles_next[i - 1];
        appfiles_next[i] = f;
    }
    closedir(d);
    return n;
}
static void *appfiles_thread(void *x)
{
    (void)x;
    for (;;) {
        unsigned n = appfiles_read(); int news;
        pthread_mutex_lock(&AF_.mu);
        news = !AF_.there || n != AF_.n || memcmp(appfiles_now, appfiles_next, n * sizeof appfiles_now[0]);
        if (news) { memcpy(appfiles_now, appfiles_next, n * sizeof appfiles_now[0]); AF_.n = n; AF_.there = 1; }
        pthread_mutex_unlock(&AF_.mu);
        if (news) AF_.changed();
        sleep(APPFILES_S);
    }
    return NULL;
}
static int appfiles_start(const char *dir, const char *name, void (*changed)(void))        /* 0, or the thread could not be started */
{
    pthread_attr_t a; pthread_t t; int e;
    snprintf(AF_.dir, sizeof AF_.dir, "%s", dir); AF_.name = name; AF_.changed = changed;
    pthread_attr_init(&a); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED); pthread_attr_setstacksize(&a, 32 * 1024);
    e = pthread_create(&t, &a, appfiles_thread, NULL); pthread_attr_destroy(&a);
    return e;
}
static const struct appfile *appfiles_lock(unsigned *n) { pthread_mutex_lock(&AF_.mu); *n = AF_.n; return appfiles_now; }          /* only for a moment */
static void appfiles_unlock(void) { pthread_mutex_unlock(&AF_.mu); }
#endif
