/* clients.c -- the entrance for the CIC's programs.  A program opens the socket /dev/shmem/bluetooth, writes one line, and gets lines back:
 *
 *   serve NAME PROPERTIES           this service is there now (uuid=... type=..., services.c)  ->  ok ... connected DEVICE NAME
 *   serve NAME                      the same for one that an app's bluetooth.conf describes
 *   call DEVICE serial UUID|NUMBER  connect me with this service of that device      ->  connected DEVICE NAME  |  failed WHY
 *   call DEVICE channel PSM         the same for a channel with packets
 *   sound DEVICE                    the sound of this device's calls  ->  connected DEVICE NAME when the phone opens it; then 16 bit 8 kHz mono both ways
 *   last NAME                       which device used this service last  ->  last DEVICE NAME, or last 0.  With a DEVICE behind it: this one is it from now on
 *   events                          who comes and goes  ->  known DEVICE NAME, ready, off, here DEVICE NAME, gone DEVICE
 *   address                         our own  ->  address AA:BB:CC:DD:EE:FF
 *
 * DEVICE: 1 to 8, the remembered ones.  After "connected" the socket is the connection: a serial one carries plain bytes, a channel packets,
 * each with its length before it (2 bytes, low one first).  Closing the socket closes the connection, and the other way round.  One socket
 * per connection: a program that wants to serve two phones opens two.
 *
 * Nothing here waits, and nothing is thrown away on a serial connection: a program that does not read stops the phone, not us. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bt.h"

#define CALL_MS   20000                 /* a call that has not come through after this has failed */
#define PSM_ROOM  8                     /* this many places for packets are left for others */

static struct bt_client *cl(struct bt *b, unsigned nr) { return nr && nr <= BT_CLIENTS && b->client[nr - 1].state ? &b->client[nr - 1] : NULL; }
static unsigned nr_of(struct bt *b, struct bt_client *c) { return c - b->client + 1; }

static void end(struct bt *b, struct bt_client *c) { unsigned nr = nr_of(b, c); memset(c, 0, sizeof *c); bt_services_sweep(b); b->ops.app_end(b, nr); }       /* after what is still in the socket the program reads "end" */

static void let_go(struct bt *b, struct bt_client *c)          /* what it has or is opening is closed; it is not told */
{
    if (c->link && c->kind == BT_SOUND) { if (c->link->sco) { uint8_t p[3] = { c->link->sco, c->link->sco >> 8, 0x13 }; bt_cmd(b, OP(1, 0x06), p, 3); } }
    else if (c->link && c->state >= CL_ASKS) { rf_close(b, c->link, nr_of(b, c)); chan_close(b, c->link, nr_of(b, c)); }
    c->link = NULL;
}

/* ---- to the program ---- */
static void drain(struct bt *b, struct bt_client *c)
{
    while (c->n) {
        int k = b->ops.app_send(b, nr_of(b, c), c->in + c->at, c->n);
        if (k <= 0) return;
        c->at += k; c->n -= k; if (!c->n) c->at = 0;
    }
}
static int put(struct bt *b, struct bt_client *c, const uint8_t *p, unsigned n)
{
    drain(b, c);
    if (c->at && c->at + c->n + n > sizeof c->in) { memmove(c->in, c->in + c->at, c->n); c->at = 0; }
    if (c->at + c->n + n > sizeof c->in) return -1;
    memcpy(c->in + c->at + c->n, p, n); c->n += n;
    drain(b, c);
    return 0;
}
static void line(struct bt *b, struct bt_client *c, const char *fmt, ...)
{
    char t[120]; va_list a; int n;
    va_start(a, fmt); n = vsnprintf(t, sizeof t - 1, fmt, a); va_end(a);
    if (n > (int)sizeof t - 2) n = sizeof t - 2;
    t[n++] = '\n';
    put(b, c, (uint8_t *)t, n);
}
static void failed(struct bt *b, struct bt_client *c, const char *why) { line(b, c, "failed %s", why); end(b, c); }

/* ---- events ---- */
static void tell(struct bt *b, const char *fmt, unsigned dev)
{
    unsigned i;
    for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == CL_EVENTS) line(b, &b->client[i], fmt, dev, dev ? b->phone[dev - 1].name : "");
}
static struct bt_link *link_of(struct bt *b, unsigned dev)
{
    unsigned i;
    for (i = 0; i < BT_LINKS; i++) if (b->link[i].state == LK_UP && b->link[i].enc && b->link[i].paired && !memcmp(b->link[i].addr, b->phone[dev - 1].addr, 6)) return &b->link[i];
    return NULL;
}
static unsigned dev_of(struct bt *b, struct bt_link *l) { struct bt_phone *p = phone_find(b, l->addr); return p ? p - b->phone + 1 : 0; }
void clients_named(struct bt *b, unsigned dev) { tell(b, "known %u %s", dev); }
void clients_state(struct bt *b, int ready)
{
    unsigned i;
    if (!ready) for (i = 0; i < BT_CLIENTS; i++) if ((b->client[i].state >= CL_CALLS && b->client[i].state <= CL_OPENS) || b->client[i].state == CL_WAITS) failed(b, &b->client[i], "off");
    tell(b, ready ? "ready" : "off", 0);
}
void clients_here(struct bt *b, struct bt_link *l) { if (!l->told && dev_of(b, l)) { l->told = 1; tell(b, "here %u %s", dev_of(b, l)); } }
void clients_gone(struct bt *b, struct bt_link *l)      /* its channels are closed already; what still wants to reach it has failed */
{
    unsigned i, dev = dev_of(b, l);
    for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state >= CL_ASKS && b->client[i].state <= CL_OPENS && b->client[i].link == l) failed(b, &b->client[i], "gone");
    if (l->told && dev) tell(b, "gone %u", dev);
    l->told = 0;
}
void clients_not_reached(struct bt *b, const uint8_t *addr)
{
    unsigned i;
    for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == CL_CALLS && !memcmp(b->phone[b->client[i].dev - 1].addr, addr, 6)) failed(b, &b->client[i], "not here");
}
static unsigned last_of(struct bt *b, const char *name) { unsigned i; for (i = 0; i < BT_SERVICES; i++) if (b->last[i].dev && !strcmp(b->last[i].name, name)) return i; return BT_SERVICES; }
void last_set(struct bt *b, const char *name, unsigned dev)
{
    unsigned i = last_of(b, name);
    if (strlen(name) >= sizeof b->last[0].name) return;
    if (i == BT_SERVICES) i--;                          /* the oldest makes room */
    if (dev) { memmove(&b->last[1], &b->last[0], i * sizeof b->last[0]); strcpy(b->last[0].name, name); b->last[0].dev = dev; }
    else if (last_of(b, name) < BT_SERVICES) { memmove(&b->last[i], &b->last[i + 1], (BT_SERVICES - 1 - i) * sizeof b->last[0]); memset(&b->last[BT_SERVICES - 1], 0, sizeof b->last[0]); }
}
void clients_forgotten(struct bt *b, unsigned dev) { unsigned i; for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == CL_OPEN && b->client[i].kind == BT_SOUND && b->client[i].dev == dev) { let_go(b, &b->client[i]); end(b, &b->client[i]); } for (i = 0; i < BT_SERVICES; ) if (b->last[i].dev == dev) last_set(b, b->last[i].name, 0); else i++; for (i = 0; i < BT_CLIENTS; i++) if ((b->client[i].state == CL_CALLS || b->client[i].state == CL_WAITS) && b->client[i].dev == dev) failed(b, &b->client[i], "not known"); }

/* ---- connections: from rfcomm.c, l2cap.c, sdp.c ---- */
unsigned client_for(struct bt *b, unsigned kind, unsigned nr)           /* who serves this one now? 0 = nobody */
{
    unsigned i, s;
    for (s = 0; s < b->svc_n && !(b->svc[s].kind == kind && b->svc[s].nr == nr); s++) ;
    for (i = 0; i < BT_CLIENTS && s < b->svc_n; i++) if (b->client[i].state == CL_SERVES && !strcmp(b->client[i].name, b->svc[s].name)) return i + 1;
    return 0;
}
void client_taken(struct bt *b, unsigned nr, struct bt_link *l, unsigned kind, unsigned id) { struct bt_client *c = cl(b, nr); if (c) { c->state = CL_TAKEN; c->link = l; c->kind = kind; c->id = id; } }
void client_opened(struct bt *b, unsigned nr, unsigned id)
{
    struct bt_client *c = cl(b, nr); unsigned dev;
    if (!c) return;
    dev = dev_of(b, c->link);
    if (c->state == CL_TAKEN && dev && (last_of(b, c->name) || b->last[0].dev != dev)) { last_set(b, c->name, dev); if (b->ops.save) b->ops.save(b); }        /* a device came to a service */
    c->state = CL_OPEN; c->id = id;
    bt_say(b, "%s: connected with device %u", *c->name ? c->name : "a program", dev);
    line(b, c, "connected %u %s", dev, dev ? b->phone[dev - 1].name : "");
}
void client_closed(struct bt *b, unsigned nr)
{
    struct bt_client *c = cl(b, nr);
    if (!c) return;
    if (c->state == CL_TAKEN) { c->state = CL_SERVES; c->link = NULL; }      /* did not come about */
    else if (c->state == CL_OPEN) end(b, c);
    else if (c->state >= CL_ASKS && c->state <= CL_OPENS) failed(b, c, "refused");
}
int client_data(struct bt *b, unsigned nr, const uint8_t *p, unsigned n)        /* 0, or -1: no room */
{
    struct bt_client *c = cl(b, nr); uint8_t h[2] = { n, n >> 8 };
    if (!c || c->state != CL_OPEN) return 0;
    if (c->kind == BT_SERIAL) return put(b, c, p, n);
    if (c->n + 2 + n > sizeof c->in) drain(b, c);
    if (c->n + 2 + n > sizeof c->in) { b->dropped++; return -1; }
    put(b, c, h, 2); return put(b, c, p, n);
}
unsigned client_waiting(struct bt *b, unsigned nr) { struct bt_client *c = cl(b, nr); return c ? c->n : 0; }
void client_asks_opened(struct bt *b, unsigned nr, struct bt_link *l, struct bt_chan *ch)       /* where is that service, phone? */
{
    struct bt_client *c = cl(b, nr); uint8_t q[40] = { 6, 0, 1, 0, 0, 0x35 }; unsigned k = 6;
    if (!c || c->state != CL_ASKS) { l2_close(b, l, ch); return; }
    q[k++] = 1 + c->ulen; q[k++] = c->ulen == 2 ? 0x19 : 0x1c; memcpy(q + k, c->uuid, c->ulen); k += c->ulen;
    memcpy(q + k, "\x02\x00\x35\x05\x0a\x00\x04\x00\x04\x00", 10); k += 10;
    q[4] = k - 5;
    l2_send(b, l, ch->peer, q, k);
}
void client_answer(struct bt *b, unsigned nr, struct bt_link *l, struct bt_chan *ch, const uint8_t *p, unsigned len)
{
    struct bt_client *c = cl(b, nr); unsigned n;
    ch->cl = 0; l2_close(b, l, ch);
    if (!c || c->state != CL_ASKS) return;
    c->id = len >= 7 && p[0] == 7 && (n = p[5] << 8 | p[6]) <= len - 7 ? sdp_serial_channel(p + 7, n) : 0;
    if (!c->id) failed(b, c, "no such service"); else c->state = CL_FOUND;
}

/* ---- the sound of a call: the phone opens it, a program that said "sound DEVICE" gets it ---- */
static struct bt_client *sound_of(struct bt *b, struct bt_link *l, unsigned state)
{
    unsigned i, dev = dev_of(b, l);
    for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == state && b->client[i].kind == BT_SOUND && b->client[i].dev == dev) return &b->client[i];
    return NULL;
}
int clients_sound_wanted(struct bt *b, struct bt_link *l) { struct bt_client *c = sound_of(b, l, CL_WAITS); return c ? nr_of(b, c) : 0; }
void clients_sound_up(struct bt *b, struct bt_link *l)
{
    struct bt_client *c = sound_of(b, l, CL_WAITS);
    if (!c) return;
    c->link = l;
    if (b->ops.sound && b->ops.sound(b, l->sco)) { let_go(b, c); failed(b, c, "no sound from the stick"); return; }        /* hung up: the phone plays the call itself then */
    c->state = CL_OPEN;
    line(b, c, "connected %u %s", c->dev, b->phone[c->dev - 1].name);
}
void clients_sound_down(struct bt *b, struct bt_link *l)
{
    unsigned i;
    if (b->ops.sound) b->ops.sound(b, -1);
    for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == CL_OPEN && b->client[i].kind == BT_SOUND && b->client[i].link == l) end(b, &b->client[i]);     /* by its link: the phone may be forgotten already */
}
void bt_sound_lost(struct bt *b)
{
    unsigned i;
    for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == CL_OPEN && b->client[i].kind == BT_SOUND) { bt_say(b, "call sound: the stick gives no more: hung up"); let_go(b, &b->client[i]); end(b, &b->client[i]); }
}
void bt_sound_in(struct bt *b, const uint8_t *p, unsigned len)
{
    unsigned i;
    for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == CL_OPEN && b->client[i].kind == BT_SOUND && b->client[i].link->sco) put(b, &b->client[i], p, len);     /* no room: that much is lost */
}

/* ---- from the program ---- */
unsigned client_new(struct bt *b) { unsigned i; for (i = 0; i < BT_CLIENTS; i++) if (!b->client[i].state) { memset(&b->client[i], 0, sizeof b->client[i]); b->client[i].state = CL_LINE; return i + 1; } return 0; }
void client_left(struct bt *b, unsigned nr)             /* it closed its socket, or ended */
{
    struct bt_client *c = cl(b, nr);
    if (!c) return;
    let_go(b, c);
    memset(c, 0, sizeof *c);
    bt_services_sweep(b);
}
static void command(struct bt *b, struct bt_client *c, char *t)
{
    char *w[4] = { 0 }, *q; unsigned n = 0, i; const char *e;
    if (!strncmp(t, "serve ", 6)) {
        char *name = t + 6, *props;
        if ((q = strchr(name, '\r'))) *q = 0;
        props = name + strcspn(name, " "); if (*props) *props++ = 0;
        if (*props && (e = bt_service_live(b, name, props))) { failed(b, c, e); return; }
        for (i = 0; i < b->svc_n && strcmp(b->svc[i].name, name); i++) ;
        if (i == b->svc_n) { failed(b, c, "not known: say what it is (uuid= and type=), here or in a bluetooth.conf"); return; }
        strcpy(c->name, name); c->state = CL_SERVES; b->svc[i].served = 1; line(b, c, "ok");
        return;
    }
    for (q = strtok(t, " \r"); q && n < 4; q = strtok(NULL, " \r")) w[n++] = q;
    if ((n == 2 || n == 3) && !strcmp(w[0], "last")) {
        unsigned nr = nr_of(b, c), dev;
        if (n == 3) {
            dev = strtoul(w[2], &q, 10);
            if (*q || strlen(w[1]) >= sizeof b->last[0].name || dev < 1 || dev > BT_PHONES || !b->phone[dev - 1].used) { failed(b, c, "not known"); return; }
            last_set(b, w[1], dev); if (b->ops.save) b->ops.save(b);
        }
        i = last_of(b, w[1]); dev = i < BT_SERVICES ? b->last[i].dev : 0;
        line(b, c, dev ? "last %u %s" : "last 0", dev, dev ? b->phone[dev - 1].name : ""); if (cl(b, nr)) end(b, c);
    } else if (n == 1 && !strcmp(w[0], "address")) {
        unsigned nr = nr_of(b, c);
        if (b->state != BT_READY) { failed(b, c, "off"); return; }
        line(b, c, "address %02X:%02X:%02X:%02X:%02X:%02X", b->addr[5], b->addr[4], b->addr[3], b->addr[2], b->addr[1], b->addr[0]); if (cl(b, nr)) end(b, c);
    } else if (n == 1 && !strcmp(w[0], "events")) {
        c->state = CL_EVENTS;
        for (i = 0; i < BT_PHONES; i++) if (b->phone[i].used) line(b, c, "known %u %s", i + 1, b->phone[i].name);
        line(b, c, b->state == BT_READY ? "ready" : "off");
        for (i = 0; i < BT_PHONES; i++) if (b->phone[i].used && link_of(b, i + 1)) line(b, c, "here %u %s", i + 1, b->phone[i].name);
    } else if (n == 2 && !strcmp(w[0], "sound")) {
        unsigned dev = strtoul(w[1], &q, 10);
        if (*q || dev < 1 || dev > BT_PHONES || !b->phone[dev - 1].used) { failed(b, c, "not known"); return; }
        if (b->state != BT_READY) { failed(b, c, "off"); return; }
        for (i = 0; i < BT_CLIENTS; i++) if (b->client[i].state == CL_WAITS && b->client[i].dev == dev) { failed(b, c, "busy"); return; }      /* one may wait beside the one that is open: for the next */
        c->dev = dev; c->kind = BT_SOUND; c->state = CL_WAITS;
    } else if (n == 4 && !strcmp(w[0], "call")) {
        int k; unsigned dev = strtoul(w[1], &q, 10);
        if (*q || dev < 1 || dev > BT_PHONES || !b->phone[dev - 1].used) { failed(b, c, "not known"); return; }
        c->dev = dev; c->kind = !strcmp(w[2], "serial") ? BT_SERIAL : !strcmp(w[2], "channel") ? BT_CHANNEL : 0;
        k = strtoul(w[3], &q, 0);
        if (c->kind && !*q && k >= 1 && (c->kind == BT_SERIAL ? k <= 30 && strlen(w[3]) <= 2 : k <= 0xffff && (k & 1))) c->id = k;
        else if (c->kind != BT_SERIAL || !(c->ulen = sdp_uuid_text(w[3], c->uuid))) { failed(b, c, "not understood"); return; }
        if (b->state != BT_READY) { failed(b, c, "off"); return; }
        c->state = CL_CALLS; c->t = b->now;
        clients_tick(b);
    } else failed(b, c, "not understood");
}
unsigned client_wants(struct bt *b, unsigned nr)        /* so many bytes from the program can be taken now */
{
    struct bt_client *c = cl(b, nr); unsigned r;
    if (!c) return 0;
    if (c->state != CL_OPEN) return c->state == CL_LINE ? sizeof c->out - c->out_n : 1;        /* 1: only to notice that it is gone */
    if (c->kind == BT_SOUND) return sizeof c->out - c->out_n;
    if (c->kind == BT_SERIAL) return rf_room(c->link, nr);
    r = chan_mtu(c->link, nr); if (r > sizeof c->out - 2) r = sizeof c->out - 2;
    if (b->out_n + 2 + r / (b->acl_len ? b->acl_len : 1) + PSM_ROOM > BT_OUT) return 0;
    return c->out_n < 2 ? 2 - c->out_n : 2 + (c->out[0] | c->out[1] << 8) - c->out_n;
}
int client_from(struct bt *b, unsigned nr, const uint8_t *p, unsigned n)        /* n: at most what it wants.  -1: nonsense, or it is over */
{
    struct bt_client *c = cl(b, nr); unsigned len; char *e;
    if (!c || !n || n > client_wants(b, nr)) return -1;
    if (c->state == CL_LINE) {
        memcpy(c->out + c->out_n, p, n); c->out_n += n;
        if (!(e = memchr(c->out, '\n', c->out_n))) { if (c->out_n < sizeof c->out) return 0; failed(b, c, "not understood"); return -1; }
        if (e + 1 != (char *)c->out + c->out_n) { failed(b, c, "one line, then wait for the answer"); return -1; }
        *e = 0; c->out_n = 0; command(b, c, (char *)c->out);
        return cl(b, nr) ? 0 : -1;
    }
    if (c->state != CL_OPEN) { failed(b, c, "nobody is connected yet"); return -1; }
    if (c->kind == BT_SERIAL) return rf_send(b, c->link, nr, p, n);
    if (c->kind == BT_SOUND) {                          /* whole samples only; the first half of one waits for the other */
        memcpy(c->out + c->out_n, p, n); n += c->out_n; c->out_n = n & 1; n -= c->out_n;
        if (n && c->link->sco && b->ops.sound_out) b->ops.sound_out(b, c->out, n);
        c->out[0] = c->out[n]; return 0;
    }
    memcpy(c->out + c->out_n, p, n); c->out_n += n;
    if (c->out_n < 2) return 0;
    len = c->out[0] | c->out[1] << 8;
    if (!len || len > chan_mtu(c->link, nr) || len > sizeof c->out - 2) { bt_say(b, "%s: a packet of %u bytes: too long for the device", c->name, len); client_left(b, nr); b->ops.app_end(b, nr); return -1; }
    if (c->out_n < 2 + len) return 0;
    c->out_n = 0;
    return chan_send(b, c->link, nr, c->out + 2, len);
}
void client_room(struct bt *b, unsigned nr)             /* its socket takes something again */
{
    struct bt_client *c = cl(b, nr);
    if (!c) return;
    drain(b, c);
    if (c->state == CL_OPEN && c->kind == BT_SERIAL) rf_took(b, c->link, nr);
}

void clients_tick(struct bt *b)
{
    unsigned i; struct bt_link *l;
    for (i = 0; i < BT_CLIENTS; i++) {
        struct bt_client *c = &b->client[i];
        if (c->state < CL_CALLS || c->state > CL_OPENS) continue;
        if (b->now - c->t >= CALL_MS) { let_go(b, c); failed(b, c, "no answer"); continue; }
        if (c->state == CL_CALLS) {
            if (!(l = link_of(b, c->dev))) { if (!c->rang) c->rang = conn_call(b, c->dev - 1); continue; }
            c->link = l;
            if (c->kind == BT_CHANNEL) { c->state = CL_OPENS; if (!chan_call(b, l, c->id, i + 1)) failed(b, c, "no place"); }
            else if (c->id) c->state = CL_FOUND;
            else { c->state = CL_ASKS; if (!chan_call(b, l, 1, i + 1)) failed(b, c, "no place"); }
        }
        if (c->state == CL_FOUND) { int r; c->state = CL_OPENS; r = rf_open(b, c->link, c->id, i + 1); if (r > 0) c->state = CL_FOUND; else if (r < 0 && c->state == CL_OPENS) failed(b, c, "no place"); }     /* > 0: another call is on its way */
    }
}
