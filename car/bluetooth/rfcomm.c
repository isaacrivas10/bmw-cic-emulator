/* rfcomm.c -- serial connections on a channel (Bluetooth: RFCOMM, with credits).  One session per connection, opened by the phone or
 * by us.  Each serial connection in it has a number: 2 x the service's channel, + 1 if the service is on the side that opened the session. */
#include <string.h>
#include "bt.h"

enum { SABM = 0x3f, UA = 0x73, DM = 0x1f, DISC = 0x53, UIH = 0xef, UIH_CREDITS = 0xff };
#define GIVE 7                          /* frames the phone may send before we give it more: BT_IN has room for that many */

static uint8_t fcs(const uint8_t *p, unsigned n)        /* the check value: CRC-8 of the standard, low bit first */
{
    uint8_t c = 0xff; unsigned i;
    while (n--) for (c ^= *p++, i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0xe0 : c >> 1;
    return 0xff - c;
}

static struct rf_dlc *dlc_find(struct bt_link *l, unsigned nr) { unsigned i; for (i = 0; i < RF_N; i++) if (l->rf[i].state && l->rf[i].nr == nr) return &l->rf[i]; return NULL; }
static struct rf_dlc *dlc_of(struct bt_link *l, unsigned client) { unsigned i; for (i = 0; i < RF_N; i++) if (l->rf[i].state && l->rf[i].cl == client) return &l->rf[i]; return NULL; }

static int frame(struct bt *b, struct bt_link *l, unsigned addr, unsigned kind, int credits, const uint8_t *d, unsigned n)
{
    uint8_t f[BT_MTU + 8]; unsigned k = 0;
    if (n > BT_MTU - 6 || !l->rf_cid) return -1;
    f[k++] = addr; f[k++] = kind;
    if (n < 128) f[k++] = n << 1 | 1; else { f[k++] = n << 1; f[k++] = n >> 7; }
    if (kind == UIH_CREDITS) f[k++] = credits;
    if (n) memcpy(f + k, d, n);
    f[k + n] = fcs(f, kind == UIH || kind == UIH_CREDITS ? 2 : k);
    return l2_send(b, l, l->rf_cid, f, k + n + 1);
}
static unsigned addr_of(struct bt_link *l, unsigned nr, int cmd) { return nr << 2 | (!cmd == !l->rf_ours ? 2 : 0) | 1; }     /* bit 1: commands of the side that opened the session, answers of the other */

static void control(struct bt *b, struct bt_link *l, unsigned type, int cmd, const uint8_t *d, unsigned n)     /* a message on number 0 */
{
    uint8_t m[2 + 32];
    if (n > 32) return;
    m[0] = type << 2 | (cmd ? 2 : 0) | 1; m[1] = n << 1 | 1; memcpy(m + 2, d, n);
    frame(b, l, addr_of(l, 0, 1), UIH, 0, m, 2 + n);
}

int rf_send(struct bt *b, struct bt_link *l, unsigned client, const uint8_t *p, unsigned len)
{
    struct rf_dlc *d = dlc_of(l, client);
    if (!d || d->state != RF_OPEN || !d->may_send || len > d->mtu) return -1;
    if (frame(b, l, addr_of(l, d->nr, 1), UIH, 0, p, len)) return -1;
    d->may_send--;
    return 0;
}
unsigned rf_room(struct bt_link *l, unsigned client)    /* bytes the phone takes in one go now, 0 = none */
{
    struct rf_dlc *d = dlc_of(l, client);
    return d && d->state == RF_OPEN && d->may_send ? d->mtu : 0;
}
static void give(struct bt *b, struct bt_link *l, struct rf_dlc *d)     /* the phone may send more, unless the program does not read */
{
    if (d->state == RF_OPEN && d->credits && d->given < GIVE / 2 && !client_waiting(b, d->cl) && !frame(b, l, addr_of(l, d->nr, 1), UIH_CREDITS, GIVE - d->given, NULL, 0)) d->given = GIVE;
}
void rf_took(struct bt *b, struct bt_link *l, unsigned client) { struct rf_dlc *d = dlc_of(l, client); if (d) give(b, l, d); }
void rf_close(struct bt *b, struct bt_link *l, unsigned client)
{
    struct rf_dlc *d = dlc_of(l, client);
    if (l->rf_want && l->rf_want_cl == client) l->rf_want = 0;          /* not called yet */
    if (!d) return;
    if (d->state == RF_SIZE) { memset(d, 0, sizeof *d); return; }
    d->state = RF_CLOSING; d->cl = 0;
    frame(b, l, addr_of(l, d->nr, 1), DISC, 0, NULL, 0);
}

static void end(struct bt *b, struct bt_link *l, struct rf_dlc *d) { unsigned client = d->cl; memset(d, 0, sizeof *d); if (client) client_closed(b, client); }
void rf_reset(struct bt *b, struct bt_link *l)
{
    unsigned i, want = l->rf_want, client = l->rf_want_cl;
    l->rf_cid = 0; l->rf_ours = l->rf_up = l->rf_want = 0;
    for (i = 0; i < RF_N; i++) if (l->rf[i].state) end(b, l, &l->rf[i]);
    if (want) client_closed(b, client);
}

/* ---- we call a service of the phone ---- */
static struct rf_dlc *dlc_place(struct bt_link *l, unsigned nr)
{
    unsigned i;
    for (i = 0; i < RF_N; i++) if (!l->rf[i].state) { memset(&l->rf[i], 0, sizeof l->rf[i]); l->rf[i].nr = nr; l->rf[i].mtu = 127; return &l->rf[i]; }
    return NULL;
}
static void call(struct bt *b, struct bt_link *l)       /* the session stands: how large, how many */
{
    unsigned client = l->rf_want_cl, nr = l->rf_want << 1 | !l->rf_ours, m = l->rf_mtu > 6 + BT_MTU ? BT_MTU - 6 : l->rf_mtu - 6; struct rf_dlc *d = dlc_find(l, nr) ? NULL : dlc_place(l, nr);
    uint8_t v[8] = { nr, 0xf0, 7, 0, m, m >> 8, 0, 7 };
    l->rf_want = 0;
    if (!d) { client_closed(b, client); return; }
    d->state = RF_SIZE; d->cl = client; d->mtu = m; d->given = 7;
    control(b, l, 0x20, 1, v, 8);
}
int rf_open(struct bt *b, struct bt_link *l, unsigned channel, unsigned client)
{
    if (l->rf_want) return 1;
    l->rf_want = channel; l->rf_want_cl = client;
    if (l->rf_cid) { if (l->rf_up) call(b, l); return 0; }              /* the phone has opened a session: in that one */
    if (l2_open(b, l, 3)) return 0;
    l->rf_want = 0; return -1;
}
void rf_started(struct bt *b, struct bt_link *l, struct bt_chan *c)
{
    unsigned want = l->rf_want, client = l->rf_want_cl;
    if (c->ours && l->rf_cid) { l2_close(b, l, c); return; }            /* the phone's came meanwhile */
    l->rf_want = 0; rf_reset(b, l);
    l->rf_cid = c->peer; l->rf_mtu = c->mtu; l->rf_ours = c->ours; l->rf_want = want; l->rf_want_cl = client;
    if (c->ours) frame(b, l, addr_of(l, 0, 1), SABM, 0, NULL, 0);
}

static struct rf_dlc *dlc_new(struct bt *b, struct bt_link *l, unsigned nr)
{
    struct rf_dlc *d; unsigned client = (nr & 1) == l->rf_ours ? client_for(b, BT_SERIAL, nr >> 1) : 0;
    if (!client) { bt_say(b, "a device asks for serial channel %u: nobody serves it now", nr >> 1); return NULL; }
    if ((d = dlc_place(l, nr))) { d->state = RF_ASKED; d->cl = client; client_taken(b, client, l, BT_SERIAL, nr >> 1); }
    return d;
}

static void messages(struct bt *b, struct bt_link *l, const uint8_t *p, unsigned len)
{
    while (len >= 2) {
        unsigned type = p[0] >> 2, cmd = p[0] >> 1 & 1, n = p[1] >> 1; const uint8_t *v = p + 2; struct rf_dlc *d; uint8_t r[8];
        if (!(p[0] & 1) || !(p[1] & 1) || 2 + n > len) return;
        switch (type) {
        case 0x20:                                      /* how large, how many: before a connection is opened */
            if (n == 8 && !cmd && (d = dlc_find(l, v[0] & 0x3f)) && d->state == RF_SIZE) {      /* the answer to ours */
                unsigned m = v[4] | v[5] << 8; if (m < d->mtu) d->mtu = m < 23 ? 23 : m;
                if ((v[1] & 0xf0) == 0xe0) { d->credits = 1; d->may_send = v[7] & 7; }
                d->state = RF_CALLS; frame(b, l, addr_of(l, d->nr, 1), SABM, 0, NULL, 0);
            }
            if (n != 8 || !cmd) break;
            memcpy(r, v, 8);
            if (!(d = dlc_find(l, v[0] & 0x3f)) && !(d = dlc_new(b, l, v[0] & 0x3f))) { frame(b, l, addr_of(l, v[0] & 0x3f, 0), DM, 0, NULL, 0); break; }
            { unsigned m = v[4] | v[5] << 8, most = l->rf_mtu > 6 + BT_MTU ? BT_MTU - 6 : l->rf_mtu - 6; if (m > most) m = most; if (m < 23) m = 23; if (d->state == RF_ASKED) d->mtu = m; r[4] = d->mtu; r[5] = d->mtu >> 8; }
            if ((v[1] & 0xf0) == 0xf0) { d->credits = 1; if (d->state == RF_ASKED) { d->may_send = v[7] & 7; d->given = GIVE; } r[1] = 0xe0; r[7] = GIVE; } else { r[1] = 0; r[7] = 0; }
            control(b, l, 0x20, 0, r, 8);
            break;
        case 0x38: if (cmd && n >= 2 && n <= 3) control(b, l, 0x38, 0, v, n); break;                    /* signals: noted */
        case 0x24:                                      /* speed and so on: what they like */
            if (cmd && n == 1) { memcpy(r, v, 1); memcpy(r + 1, "\x07\x03\x00\x11\x13\x7f\x3f", 7); control(b, l, 0x24, 0, r, 8); } else if (cmd && n == 8) control(b, l, 0x24, 0, v, 8);
            break;
        case 0x14: case 0x08: if (cmd && n <= 32) control(b, l, type, 0, v, n); break;                  /* line state, test: echoed */
        case 0x04: break;
        default: if (cmd) { r[0] = p[0]; control(b, l, 0x04, 0, r, 1); }                                /* not known here */
        }
        p += 2 + n; len -= 2 + n;
    }
}

void rf_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len)
{
    unsigned nr, kind, n, h = 3; struct rf_dlc *d = NULL; const uint8_t *v;

    if (len < 4 || !(p[0] & 1)) return;
    nr = p[0] >> 2; kind = p[1]; n = p[2] >> 1;
    if (!(p[2] & 1)) { if (len < 5) return; n |= p[3] << 7; h = 4; }
    if (kind == UIH_CREDITS && nr) h++;
    if (h + n + 1 != len || p[len - 1] != fcs(p, kind == UIH || kind == UIH_CREDITS ? 2 : h)) return;
    v = p + h;
    l->rf_mtu = c->mtu;
    switch (kind) {
    case SABM:
        if (!nr) l->rf_up = 1;
        if (nr && !(d = dlc_find(l, nr)) && !(d = dlc_new(b, l, nr))) { frame(b, l, p[0], DM, 0, NULL, 0); break; }
        frame(b, l, p[0], UA, 0, NULL, 0);
        if (nr && d->state != RF_OPEN) {
            uint8_t s[2] = { nr << 2 | 3, 0x8d };
            d->state = RF_OPEN; if (!d->credits) { d->may_send = 0xffff; }
            control(b, l, 0x38, 1, s, 2);
            if (!d->given) d->given = GIVE;
            client_opened(b, d->cl, nr >> 1);
        }
        break;
    case DISC:
        if (nr && !dlc_find(l, nr)) { frame(b, l, p[0], DM, 0, NULL, 0); break; }
        frame(b, l, p[0], UA, 0, NULL, 0);
        if (nr) end(b, l, dlc_find(l, nr)); else { unsigned i; l->rf_up = 0; for (i = 0; i < RF_N; i++) if (l->rf[i].state) end(b, l, &l->rf[i]); }
        break;
    case DM:
        if (nr && (d = dlc_find(l, nr))) end(b, l, d);
        if (!nr && l->rf_ours && !l->rf_up) l2_close(b, l, c);          /* no session with this phone */
        break;
    case UA:
        if (!nr) { if (l->rf_ours) l->rf_up = 1; break; }
        if (!(d = dlc_find(l, nr))) break;
        if (d->state == RF_CLOSING) end(b, l, d);
        else if (d->state == RF_CALLS) {
            uint8_t s[2] = { nr << 2 | 3, 0x8d };
            d->state = RF_OPEN; if (!d->credits) d->may_send = 0xffff;
            control(b, l, 0x38, 1, s, 2);
            client_opened(b, d->cl, nr >> 1);
        }
        break;
    case UIH: case UIH_CREDITS:
        if (!nr) { messages(b, l, v, n); break; }
        if ((d = dlc_find(l, nr)) && d->state == RF_CLOSING) break;     /* crossed our goodbye */
        if (!d || d->state != RF_OPEN) { frame(b, l, p[0], DM, 0, NULL, 0); break; }
        if (kind == UIH_CREDITS && d->credits) { d->may_send += p[h - 1]; if (d->may_send > 0xffff) d->may_send = 0xffff; }
        if (n) {
            unsigned client = d->cl;
            if (d->credits && d->given) d->given--;
            if (client_data(b, client, v, n)) { bt_say(b, "a device sends more than it may: closed"); rf_close(b, l, client); client_closed(b, client); break; }
            if (l->state == LK_UP && (d = dlc_of(l, client))) give(b, l, d);
        }
        break;
    }
    if (l->state == LK_UP && l->rf_cid && l->rf_up && l->rf_want) call(b, l);
}
