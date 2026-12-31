/* aabt.c -- the start of wireless Android Auto over the CIC's Bluetooth.  naad starts it and keeps it running (setting "Wireless").
 *
 * An ordinary program at the Bluetooth driver's entrance (/dev/shmem/bluetooth, car/bluetooth/README.md "For apps"); its two services are in
 * bluetooth.conf.  While Android Auto waits for a phone on Wi-Fi and the CIC's Wi-Fi is on:
 *
 *   aa-wireless   the phone gets the address where Android Auto listens, then the name and password of the Wi-Fi.  Messages: length, number
 *                 (2 bytes each, high byte first), content in the protobuf way, as open projects describe them; an Android phone understands it
 *                 (2026-12-30).   we: 1 "start: address, port"   phone: 2 "which network?"   we: 3 "name, password, ..."   phone: 6, 7 "how it went"
 *   aa-headset    a headset in name only: a phone looks for the above only at a device it knows as a headset.  When a phone is here and has not
 *                 come by itself, its own headset service is called.  Whoever called: closed as soon as the phone has asked for Android Auto, or
 *                 after 5 s (closed at once is too short: the phone still looks up what we are), so its calls stay with the car's own hands-free.
 *                 At most three times for each phone, then no more until Android Auto waits anew: it is not to happen again and again beside
 *                 a real headset.
 *
 * Several phones: the one that used Android Auto last goes first (the driver keeps that record: "last").  It has TURN_MS; when it is not here,
 * the others have their turn at once.  That only with autoconnect = on (/dev/shmem/aabt.auto, from naad): with off nobody but the last one gets
 * it by itself, another one only when the user chooses it.  Another one that asks meanwhile is let go and called when its turn has come.  Whoever gets it is the last
 * one from then on.  The user can let another phone take over (naad's row "Phone"): naad ends the session that runs and writes the device into
 * /dev/shmem/aabt.pick; /dev/shmem/aabt.phones tells naad which phones there are ("now DEVICE", then "DEVICE NAME" lines). */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#ifdef __QNXNTO__
#include <ioctl.h>
#endif
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>

#define DEVICES   8
#ifndef FIRST_MS
#define FIRST_MS  1500                  /* the phone's own chance to come to us */
#endif
#ifndef AGAIN_MS
#define AGAIN_MS  15000
#endif
#ifndef STANDS_MS
#define STANDS_MS 5000
#endif
#ifndef TURN_MS
#define TURN_MS   20000
#endif
#define TALK_MS   60000                 /* the phone lets go of it by itself long before */
#define TRIES     3

static const char *root = "";           /* tests: a directory in place of / */
static struct { int fd; char line[200]; unsigned n; int dev, up; unsigned t; } S[5];   /* one socket each; up: connected with device dev */
enum { EV, AA, HS, CALL, LAST, NS };    /* who comes and goes; aa-wireless; aa-headset; our call to the phone's headset service; who was the last */
static int first, first_known, automatic; static unsigned turn;                  /* the device that goes first, 0 = none; until when */
static struct { char known, here, asked, tries, once, name[32]; unsigned next; } D[DEVICES + 1];  /* next: call it then, 0 = no; once: it was not here, one try was enough */
static struct { char name[33], password[64], bssid[18]; int port; } W;
static uint8_t rx[600]; static unsigned have;

static unsigned ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned)t.tv_sec * 1000u + (unsigned)(t.tv_nsec / 1000000) + 1; }
static void say(const char *fmt, ...)
{
    char b[200]; va_list a; int n = snprintf(b, sizeof b, "AABT ");
    va_start(a, fmt); n += vsnprintf(b + n, sizeof b - n - 1, fmt, a); va_end(a);
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n'; if (write(1, b, n) < 0) return;
}

/* ---- sockets ---- */
static void drop(int i) { if (S[i].fd >= 0) close(S[i].fd); S[i].fd = -1; S[i].n = 0; S[i].dev = S[i].up = 0; if (i == AA) have = 0; }
static int enter(int i, const char *line)
{
    struct sockaddr_un a; int on = 1, n = strlen(line);
    if (S[i].fd >= 0) return 0;
    memset(&a, 0, sizeof a); a.sun_family = AF_LOCAL; snprintf(a.sun_path, sizeof a.sun_path, "%s/dev/shmem/bluetooth", root); a.sun_len = SUN_LEN(&a);
    if ((S[i].fd = socket(AF_LOCAL, SOCK_STREAM, 0)) < 0) return -1;
    if (connect(S[i].fd, (struct sockaddr *)&a, sizeof a) || send(S[i].fd, line, n, 0) != n || ioctl(S[i].fd, FIONBIO, &on)) { drop(i); return -1; }
    fcntl(S[i].fd, F_SETFD, FD_CLOEXEC); S[i].t = ms();
    return 0;
}

/* ---- is there something to offer? ---- */
static int offered(void)
{
    char p[300], l[256], *q; FILE *f; int pid = 0, ok = 0;
    snprintf(p, sizeof p, "%s/dev/shmem/aabt.auto", root); automatic = 0;
    if ((f = fopen(p, "r"))) { automatic = fgetc(f) == '1'; fclose(f); }
    W.port = 0; W.name[0] = W.password[0] = W.bssid[0] = 0;
    snprintf(p, sizeof p, "%s/dev/shmem/aa-wireless", root);                    /* "PORT PID" while libcicaa waits for a phone (aa_net.c) */
    if (!(f = fopen(p, "r"))) return 0;
    if (fscanf(f, "%d %d", &W.port, &pid) != 2 || W.port < 1 || W.port > 65535 || pid < 2 || (kill(pid, 0) && errno == ESRCH)) W.port = 0;
    fclose(f);
    if (!W.port) return 0;
    snprintf(p, sizeof p, "%s/dev/cicnet", root);                               /* link=1: the Wi-Fi is on */
    if (!(f = fopen(p, "r"))) return 0;
    if (fgets(l, sizeof l, f) && strstr(l, " link=1") && (q = strstr(l, "mac=")) && strlen(q) >= 16) { snprintf(W.bssid, sizeof W.bssid, "%.2s:%.2s:%.2s:%.2s:%.2s:%.2s", q + 4, q + 6, q + 8, q + 10, q + 12, q + 14); ok = 1; }
    fclose(f);
    if (!ok) return 0;
    snprintf(p, sizeof p, "%s/mnt/hbuser/cicapps/apps/wifi/wifi.conf", root);
    if (!(f = fopen(p, "r"))) return 0;
    while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, "name=", 5) && strlen(l + 5) < sizeof W.name) strcpy(W.name, l + 5); if (!strncmp(l, "password=", 9) && strlen(l + 9) < sizeof W.password) strcpy(W.password, l + 9); }
    fclose(f); memset(l, 0, sizeof l);
    return *W.name && strlen(W.password) >= 8;
}

/* ---- the messages ---- */
static unsigned text(uint8_t *o, unsigned field, const char *s) { unsigned n = strlen(s); o[0] = field << 3 | 2; o[1] = n; memcpy(o + 2, s, n); return 2 + n; }      /* n < 128 */
static unsigned number(uint8_t *o, unsigned field, unsigned v) { unsigned k = 0; o[k++] = field << 3; while (v > 127) { o[k++] = v | 0x80; v >>= 7; } o[k++] = v; return k; }
static void message_out(unsigned nr, uint8_t *m, unsigned n) { m[0] = n >> 8; m[1] = n; m[2] = 0; m[3] = nr; if (send(S[AA].fd, m, 4 + n, 0) != (int)(4 + n)) { say("the phone does not take it"); drop(AA); } }
static int status_of(const uint8_t *p, unsigned n, unsigned field)     /* this field as a number; not there = 0, as in protobuf; -1 = nonsense */
{
    while (n) {
        unsigned tag = *p++, i, v = 0; n--;
        if ((tag & 7) == 2) { if (!n || p[0] > 127 || 1u + p[0] > n) return -1; n -= 1 + p[0]; p += 1 + p[0]; continue; }     /* a text: over it */
        if (tag & 7) return -1;
        for (i = 0; ; i++) { if (i == n || i == 5) return -1; v |= i < 4 ? (unsigned)(p[i] & 0x7f) << (7 * i) : 0; if (!(p[i] & 0x80)) break; }
        if (tag >> 3 == field) return v;
        p += i + 1; n -= i + 1;
    }
    return 0;
}
static void message_in(unsigned nr, const uint8_t *p, unsigned n)
{
    uint8_t m[300]; unsigned k;
    switch (nr) {
    case 2:
        say("the phone asks for the network, sending it");
        k = text(m + 4, 1, W.name); k += text(m + 4 + k, 2, W.password); k += text(m + 4 + k, 3, W.bssid); k += number(m + 4 + k, 4, 8); k += number(m + 4 + k, 5, 1);     /* WPA2 with a password; a network made by the car */
        message_out(3, m, k); memset(m, 0, sizeof m);
        break;
    case 6: say("the phone says about the Wi-Fi: %d (0 = joined)", status_of(p, n, 1)); break;
    case 7: say("the phone says about the start: %d (0 = well)", status_of(p, n, 3)); break;
    default: say("message %u with %u bytes", nr, n);
    }
}
static void talk(const uint8_t *p, unsigned len)
{
    unsigned n;
    while (len && S[AA].fd >= 0) {
        unsigned k = sizeof rx - have; if (k > len) k = len;
        memcpy(rx + have, p, k); have += k; p += k; len -= k;
        while (S[AA].fd >= 0 && have >= 4 && have >= (n = 4 + (rx[0] << 8 | rx[1]))) { message_in(rx[2] << 8 | rx[3], rx + 4, n - 4); if (have >= n) { have -= n; memmove(rx, rx + n, have); } }
        if (have == sizeof rx) { say("nonsense from the phone"); drop(AA); }          /* larger than any message we know */
    }
}

/* ---- who goes first ---- */
static void phones(void)                /* for naad's row */
{
    static char was[420]; char t[420], p[300]; int d, n = snprintf(t, sizeof t, "now %d\n", first), f;
    for (d = 1; d <= DEVICES; d++) if (D[d].known && n < (int)sizeof t - 48) n += snprintf(t + n, sizeof t - n, "%d %.31s\n", d, D[d].name);
    if (!strcmp(t, was)) return;
    n += snprintf(t + n, sizeof t - n, "end\n");         /* no renaming in /dev/shmem on QNX: a reader waits for the end */
    snprintf(p, sizeof p, "%s/dev/shmem/aabt.phones", root);
    if ((f = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600)) < 0) return;
    if (write(f, t, n) == n) strcpy(was, t);
    close(f);
}
static void turns(unsigned now) { int d; turn = now + TURN_MS; for (d = 1; d <= DEVICES; d++) { D[d].tries = D[d].asked = D[d].once = 0; D[d].next = now + 1000; } }
static int must_wait(int d, unsigned now) { return first && d != first && (!automatic || (int)(turn - now) > 0); }
static void picked(unsigned now)        /* the user lets another phone take over */
{
    char p[300], l[40]; FILE *f; int d = 0;
    snprintf(p, sizeof p, "%s/dev/shmem/aabt.pick", root);
    if (!(f = fopen(p, "r"))) return;
    if (fscanf(f, "%d", &d) != 1) d = 0;
    fclose(f); unlink(p);
    if (d < 1 || d > DEVICES || !D[d].known) return;
    say("device %d takes over: chosen by the user", d);
    first = d; first_known = 1; drop(AA); drop(CALL); drop(LAST); turns(now); D[d].next = now;
    snprintf(l, sizeof l, "last aa-wireless %d\n", d); enter(LAST, l);
}

/* ---- what the driver says ---- */
static void told(int i, char *l, unsigned now)
{
    int d = 0; char w[16] = "";
    if (i == EV) {
        if (sscanf(l, "%15s %d", w, &d) != 2 || d < 1 || d > DEVICES) return;
        if (!strcmp(w, "known") || !strcmp(w, "here")) { char *nm = strchr(l + strlen(w) + 1, ' '); D[d].known = 1; if (nm && nm[1]) snprintf(D[d].name, sizeof D[d].name, "%.31s", nm + 1); }
        if (!strcmp(w, "here")) { D[d].here = 1; D[d].asked = 0; if (D[d].tries < TRIES) D[d].next = now + FIRST_MS; }
        if (!strcmp(w, "gone")) { D[d].here = D[d].asked = 0; D[d].next = 0; }
        return;
    }
    if (i == LAST) { if (sscanf(l, "last %d", &d) == 1 && d >= 0 && d <= DEVICES) { first = d; first_known = 1; } drop(LAST); return; }
    if (!strncmp(l, "failed ", 7)) {
        if (i == CALL && (d = S[CALL].dev) > 0) {
            if (!strcmp(l, "failed not here")) { if (d == first && (int)(turn - now) > 0) { turn = now; say(automatic ? "the last phone is not here: another one may have it" : "the last phone is not here (autoconnect is off: another one only when it is chosen)"); } }
            else say("the phone's headset service: %s", l + 7);
            if (!D[d].asked && D[d].here && D[d].tries < TRIES && !strstr(l, "no such")) D[d].next = now + AGAIN_MS;
        } else if (i != CALL) say("%s", l);
        drop(i);
        return;
    }
    if (sscanf(l, "connected %d", &d) != 1 || d < 0 || d > DEVICES) return;
    S[i].dev = d; S[i].up = 1; S[i].t = now;
    if (i == AA && must_wait(d, now)) { say("device %d asks for Android Auto: device %d goes first", d, first); D[d].next = turn; drop(AA); { char l2[40]; snprintf(l2, sizeof l2, "last aa-wireless %d\n", first); enter(LAST, l2); } return; }
    if (i == AA) {
        uint8_t m[60]; unsigned k;
        first = d; first_known = 1; D[d].asked = 1; D[d].tries = 0; D[d].next = 0; drop(CALL); drop(HS); have = 0;
        say("device %d asks for Android Auto, sending the address", d);
        k = text(m + 4, 1, "192.168.50.1"); k += number(m + 4 + k, 2, W.port); message_out(1, m, k);
    } else {
        say("headset connection %s device %d: now it can look for Android Auto", i == HS ? "from" : "to", d);
        if (D[d].asked) drop(i);
    }
}
static void input(int i, unsigned now)
{
    uint8_t b[600]; int n = recv(S[i].fd, b, sizeof b, 0), k = 0;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
    if (n <= 0) { if (i == EV) { memset(D, 0, sizeof D); first_known = 0; } else if (i == CALL && S[i].dev > 0 && D[S[i].dev].here && !D[S[i].dev].asked && D[S[i].dev].tries < TRIES) D[S[i].dev].next = now + AGAIN_MS; drop(i); return; }
    while (k < n && S[i].fd >= 0) {
        if (S[i].up) { if (i == AA) talk(b + k, n - k); return; }          /* connected: the phone's bytes; of a headset they do not matter */
        if (b[k] != '\n') { if (S[i].n < sizeof S[i].line - 1) S[i].line[S[i].n++] = b[k]; k++; continue; }
        k++; { char l[200]; memcpy(l, S[i].line, S[i].n); l[S[i].n] = 0; S[i].n = 0; told(i, l, now); }
    }
}

static void tick(unsigned now)
{
    static int was, look; static unsigned slow; int is = was, d, k; char l[60];
    if (!look || now - slow >= 1000) { look = 1; slow = now; is = offered(); if (is && enter(EV, "events\n")) is = 0; }
    if (is != was) {
        was = is;
        say(is ? "wireless Android Auto is offered" : "wireless Android Auto is not offered now (it needs Wi-Fi on, Bluetooth, and Android Auto waiting for a phone)");
        turns(now); first_known = 0;
        if (is) drop(AA);                               /* what is left of the talk before the last session */
        else { drop(HS); drop(CALL); drop(LAST); if (!S[AA].up) drop(AA); }
    }
    if (S[AA].up && now - S[AA].t >= TALK_MS) drop(AA);
    if (S[HS].up && now - S[HS].t >= STANDS_MS) { d = S[HS].dev; drop(HS); if (!D[d].asked && D[d].here && D[d].tries < TRIES) D[d].next = now + AGAIN_MS; }
    if (S[CALL].up && now - S[CALL].t >= STANDS_MS) { d = S[CALL].dev; drop(CALL); if (!D[d].asked && D[d].here && D[d].tries < TRIES) D[d].next = now + AGAIN_MS; }
    if (S[EV].fd >= 0) { phones(); picked(now); }
    if (!was) return;
    if (!first_known) { enter(LAST, "last aa-wireless\n"); if ((int)(turn - now) > (int)TURN_MS - 3000) { enter(AA, "serve aa-wireless\n"); return; } }       /* nobody is called before we know who goes first */
    enter(AA, "serve aa-wireless\n"); if (!S[AA].up) enter(HS, "serve aa-headset\n");
    for (d = first ? first : 1, k = 0; k <= DEVICES; d = ++k) if (d <= DEVICES && d && D[d].next && (int)(now - D[d].next) >= 0 && S[CALL].fd < 0 && !S[HS].up && !S[AA].up) {
        if (must_wait(d, now)) continue;
        D[d].next = 0;
        if (!D[d].known || D[d].asked || D[d].tries >= TRIES || (!D[d].here && D[d].once)) continue;
        if (D[d].here) D[d].tries++; else D[d].once = 1;                        /* not here: the driver calls it over the air */
        snprintf(l, sizeof l, "call %d serial 1112\n", d);
        if (!enter(CALL, l)) S[CALL].dev = d;
        break;
    }
}

int main(void)
{
    int i; pid_t parent = getppid();
    if (getenv("AABT_ROOT")) root = getenv("AABT_ROOT");
    signal(SIGPIPE, SIG_IGN);
    for (i = 0; i < NS; i++) S[i].fd = -1;
    while (getppid() == parent) {               /* naad is gone: we go too */
        fd_set f; struct timeval t = { 0, 200000 }; int max = -1; unsigned now;
        tick(ms());
        FD_ZERO(&f); for (i = 0; i < NS; i++) if (S[i].fd >= 0) { FD_SET(S[i].fd, &f); if (S[i].fd > max) max = S[i].fd; }
        if (select(max + 1, &f, NULL, NULL, &t) <= 0) continue;
        for (now = ms(), i = 0; i < NS; i++) if (S[i].fd >= 0 && FD_ISSET(S[i].fd, &f)) input(i, now);
    }
    return 0;
}
