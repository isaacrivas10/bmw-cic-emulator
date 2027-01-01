/* services.c -- what programs offer over Bluetooth: the list that a phone gets when it asks what we can do (sdp.c).  Two ways into it, both
 * optional (README.md, "For apps"): a running program says it at the entrance (clients.c: "serve NAME uuid=... type=..."), and it is in the
 * list while the program is there; or its app brings a file bluetooth.conf, and it is always in the list.  The same properties in both:
 *
 *   service=NAME                 (in the file) begins one; the app asks for its connections with this name ("serve NAME", clients.c)
 *   title=TEXT                   the name a phone may show
 *   uuid=UUID                    what it is: 4 or 32 hex digits (- allowed); several lines: the most exact first
 *   search=UUID                  32 hex digits, two at most: only for a phone that searches, not in the list (CarPlay has one of these)
 *   type=serial | channel        a serial connection (RFCOMM), or a channel with packets (L2CAP)
 *   number=N                     serial 1 to 30: without this line the next free one from 10; channel: the PSM, an odd number from 0x1001 or one
 *                                the standard gives to this service
 *   profile=UUID VERSION         4 hex digits each
 *   attr=ID VALUE                any other property, hex: the number (4 digits), then its value as the standard writes it */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bt.h"

struct draft { char name[24], title[40]; uint8_t uuid[4][16], ulen[4], search[2][16]; unsigned nu, ns; int kind; unsigned nr, puuid, pver; struct { unsigned id, n; uint8_t v[80]; } at[6]; unsigned na; int on; };

static int hexits(const char *s, uint8_t *o, unsigned max)      /* how many bytes; -1: no hex */
{
    unsigned n = 0; int half = -1;
    for (; *s; s++) {
        int v = *s >= '0' && *s <= '9' ? *s - '0' : (*s | 32) >= 'a' && (*s | 32) <= 'f' ? (*s | 32) - 'a' + 10 : -1;
        if (*s == '-' || *s == ' ') continue;
        if (v < 0) return -1;
        if (half < 0) half = v; else { if (n == max) return -1; o[n++] = half << 4 | v; half = -1; }
    }
    return half < 0 ? (int)n : -1;
}

static int plain(const char *s, unsigned max) { unsigned n = strlen(s); if (!n || n > max) return 0; for (; *s; s++) if (*s <= ' ' || *s > '~') return 0; return 1; }

static unsigned uuid_put(uint8_t *o, const uint8_t *u, unsigned n) { o[0] = n == 2 ? 0x19 : 0x1c; memcpy(o + 1, u, n); return 1 + n; }
static unsigned head(uint8_t *o, unsigned id) { o[0] = 0x09; o[1] = id >> 8; o[2] = id; return 3; }

static const char *finish(struct bt *b, struct draft *d, int live, int boot)        /* the draft becomes a service; NULL, or what is wrong */
{
    struct bt_service *s = &b->svc[b->svc_n]; uint8_t *o = s->rec; unsigned i, k = 0, m, last = 0x0100;

    if (!d->on) return NULL;
    d->on = 0;
    if (b->svc_n == BT_SERVICES) return "too many services";
    if (!d->nu) return "no uuid=";
    if (!d->kind) return "no type=";
    for (i = 0; i < b->svc_n; i++) if (!strcmp(b->svc[i].name, d->name)) return "this name is taken";
    if (d->kind == BT_SERIAL && !d->nr) for (d->nr = 10, i = 0; i < b->svc_n; i++) if (b->svc[i].kind == BT_SERIAL && b->svc[i].nr == d->nr) { d->nr++; i = -1u; }
    if (d->kind == BT_SERIAL ? d->nr < 1 || d->nr > 30 : d->nr < 5 || d->nr > 0xffff || !(d->nr & 1) || (d->nr & 0x100)) return "number= is not possible";
    for (i = 0; i < b->svc_n; i++) if (b->svc[i].kind == d->kind && b->svc[i].nr == d->nr) return "this number is taken";
    /* in the order of their numbers, as the standard wants: 0000 (which record: sdp.c), 0001, 0004, 0005, 0008, 0009, 0100, others */
    k += head(o + k, 0x0001); m = k; k += 2; for (i = 0; i < d->nu; i++) k += uuid_put(o + k, d->uuid[i], d->ulen[i]); o[m] = 0x35; o[m + 1] = k - m - 2;
    k += head(o + k, 0x0004);
    if (d->kind == BT_SERIAL) { static const uint8_t p[] = { 0x35, 12, 0x35, 3, 0x19, 1, 0, 0x35, 5, 0x19, 0, 3, 8 }; memcpy(o + k, p, 13); k += 13; o[k++] = d->nr; }
    else { static const uint8_t p[] = { 0x35, 8, 0x35, 6, 0x19, 1, 0, 9 }; memcpy(o + k, p, 8); k += 8; o[k++] = d->nr >> 8; o[k++] = d->nr; }
    k += head(o + k, 0x0005); memcpy(o + k, "\x35\x03\x19\x10\x02", 5); k += 5;
    for (i = 0, m = 0; i < d->na; i++) if (d->at[i].id == 8) {          /* 0008 has its place before the profile */
        if (m++) return "attr=: 0008 once";
        k += head(o + k, 8); memcpy(o + k, d->at[i].v, d->at[i].n); k += d->at[i].n;
    }
    if (d->puuid) { k += head(o + k, 0x0009); memcpy(o + k, "\x35\x08\x35\x06\x19", 5); k += 5; o[k++] = d->puuid >> 8; o[k++] = d->puuid; o[k++] = 9; o[k++] = d->pver >> 8; o[k++] = d->pver; }
    if (*d->title) { m = strlen(d->title); k += head(o + k, 0x0100); o[k++] = 0x25; o[k++] = m; memcpy(o + k, d->title, m); k += m; }
    for (i = 0; i < d->na; i++) {
        if (d->at[i].id == 8) continue;
        if (d->at[i].id <= last) return "attr=: 0008, and numbers from 0101 on in rising order";
        last = d->at[i].id;
        if (k + 3 + d->at[i].n > sizeof s->rec) return "too long";
        k += head(o + k, d->at[i].id); memcpy(o + k, d->at[i].v, d->at[i].n); k += d->at[i].n;
    }
    memcpy(s->search, d->search, sizeof s->search); s->ns = d->ns;
    s->rec_len = k; strcpy(s->name, d->name); s->kind = d->kind; s->nr = d->nr; s->live = live; s->boot = boot; s->served = live;
    b->svc_n++;
    return NULL;
}


/* one property into the draft; NULL, or what is wrong */
static const char *property(struct draft *d, const char *l, const char *v)
{
    if (!strcmp(l, "title")) { if (strlen(v) >= sizeof d->title) return "title= is too long"; strcpy(d->title, v); return NULL; }
    if (!strcmp(l, "uuid")) { int k = d->nu < 4 ? hexits(v, d->uuid[d->nu], 16) : -1; if (k != 2 && k != 16) return "uuid=: 4 or 32 hex digits, four of them at most"; d->ulen[d->nu++] = k; return NULL; }
    if (!strcmp(l, "search")) { if (d->ns == 2 || hexits(v, d->search[d->ns], 16) != 16) return "search=: 32 hex digits, two of them at most"; d->ns++; return NULL; }
    if (!strcmp(l, "type")) { d->kind = !strcmp(v, "serial") ? BT_SERIAL : !strcmp(v, "channel") ? BT_CHANNEL : 0; return d->kind ? NULL : "type=: serial or channel"; }
    if (!strcmp(l, "number")) { char *q; d->nr = strtoul(v, &q, 0); return *q || !d->nr ? "number=: a number" : NULL; }
    if (!strcmp(l, "profile")) { uint8_t p[4]; if (hexits(v, p, 4) != 4) return "profile=: two times 4 hex digits"; d->puuid = p[0] << 8 | p[1]; d->pver = p[2] << 8 | p[3]; return NULL; }
    if (!strcmp(l, "attr")) {
        uint8_t p[82]; int k = d->na < 6 ? hexits(v, p, sizeof p) : -1;
        if (k <= 2 || !sdp_one_value(p + 2, k - 2)) return "attr=: number and value in hex, six of them at most";
        d->at[d->na].id = p[0] << 8 | p[1]; d->at[d->na].n = k - 2; memcpy(d->at[d->na++].v, p + 2, k - 2); return NULL;
    }
    return "not understood";
}
static void drop(struct bt *b, unsigned i) { b->svc_n--; memmove(&b->svc[i], &b->svc[i + 1], (b->svc_n - i) * sizeof b->svc[0]); }

void bt_services_begin(struct bt *b) { unsigned i = 0; while (i < b->svc_n) if (b->svc[i].live) i++; else drop(b, i); }
void bt_services_sweep(struct bt *b)
{
    unsigned i = 0, k;
    while (i < b->svc_n) {
        for (k = 0; k < BT_CLIENTS && !(b->client[k].state && !strcmp(b->client[k].name, b->svc[i].name)); k++) ;
        if (b->svc[i].live && k == BT_CLIENTS) drop(b, i); else i++;
    }
}
const char *bt_service_live(struct bt *b, const char *name, char *props)        /* "uuid=... type=... title=..."; title= last: it takes the rest of the line */
{
    static struct draft d; const char *e; char *v, *next; unsigned i;
    for (i = 0; i < b->svc_n; i++) if (!strcmp(b->svc[i].name, name)) return b->svc[i].live ? NULL : "an app's bluetooth.conf has a service of this name";       /* live: another connection for the same */
    memset(&d, 0, sizeof d);
    if (!plain(name, sizeof d.name - 1)) return "a name of 23 letters at most";
    strcpy(d.name, name); d.on = 1;
    for (; *props; props = next) {
        while (*props == ' ') props++;
        if (!*props) break;
        if (!strncmp(props, "title=", 6)) next = props + strlen(props); else { next = props + strcspn(props, " "); if (*next) *next++ = 0; }
        if (!(v = strchr(props, '='))) return "not understood";
        *v++ = 0;
        if ((e = property(&d, props, v))) return e;
    }
    return finish(b, &d, 1, 0);
}

/* one app's file.  What is wrong is said, and only that service left out */
void bt_services_add(struct bt *b, const char *app, const char *text, int boot)
{
    static struct draft d; char l[260]; unsigned n, line = 0, any = 0; const char *e, *why = NULL; char *v;

    memset(&d, 0, sizeof d);
    while (*text) {
        for (n = 0; text[n] && text[n] != '\n'; n++) ;
        line++;
        if (n < sizeof l) { memcpy(l, text, n); l[n] = 0; } else strcpy(l, "?");
        text += n + (text[n] == '\n');
        while (n && n < sizeof l && (l[n - 1] == '\r' || l[n - 1] == ' ')) l[--n] = 0;
        if (!*l || *l == '#') continue;
        if (!(v = strchr(l, '='))) { why = "not understood"; goto bad; }
        *v++ = 0; why = NULL;
        if (!strcmp(l, "service")) {
            if ((e = finish(b, &d, 0, boot))) bt_say(b, "%s: service %s left out: %s", app, d.name, e);
            memset(&d, 0, sizeof d);
            any = 1;
            if (!plain(v, sizeof d.name - 1)) { why = "a name without spaces, 23 letters at most"; goto bad; }
            strcpy(d.name, v); d.on = any = 1;
            continue;
        }
        if (!d.on) { if (any) continue; why = "no service= before it"; any = 1; goto bad; }                 /* else: belongs to one that was left out */
        why = property(&d, l, v);
    bad:
        if (why) { bt_say(b, "%s: bluetooth.conf line %u: %s", app, line, why); d.on = 0; }
    }
    if ((e = finish(b, &d, 0, boot))) bt_say(b, "%s: service %s left out: %s", app, d.name, e);
}
