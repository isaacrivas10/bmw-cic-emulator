/* l2cap.c -- channels on a connection (Bluetooth: L2CAP, basic mode only), and the packets on their way to the controller. */
#include <string.h>
#include "bt.h"

#define PIECE_BAD 0xffffu               /* rx: the rest of a packet we do not take */

static unsigned u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static void p16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }

/* ---- out ---- */
void out_pump(struct bt *b)
{
    while (b->out_n && b->acl_free) {
        struct bt_link *l = &b->link[b->out[0].link];
        b->acl_free--; l->on_air++;
        b->ops.acl(b, b->out[0].p, b->out[0].len);
        b->out_n--; memmove(b->out, b->out + 1, b->out_n * sizeof b->out[0]);
    }
}

int l2_send(struct bt *b, struct bt_link *l, unsigned cid, const uint8_t *p, unsigned len)
{
    unsigned total = 4 + len, at = 0, n = (total + b->acl_len - 1) / (b->acl_len ? b->acl_len : 1), i;

    if (l->state != LK_UP || !b->acl_len || len > 0xffff - 4 || b->out_n + n > BT_OUT) { b->dropped++; return -1; }
    while (at < total) {
        uint8_t *o = b->out[b->out_n].p;
        unsigned k = total - at < b->acl_len ? total - at : b->acl_len;
        p16(o, l->handle | (at ? 1 : 2) << 12); p16(o + 2, k);
        for (i = 0; i < k; i++, at++) o[4 + i] = at < 2 ? len >> (8 * at) : at < 4 ? cid >> (8 * (at - 2)) : p[at - 4];
        b->out[b->out_n].link = l - b->link; b->out[b->out_n].len = 4 + k; b->out_n++;
    }
    out_pump(b);
    return 0;
}

/* ---- the signalling channel ---- */
static void sig(struct bt *b, struct bt_link *l, unsigned code, unsigned id, const uint8_t *d, unsigned n)
{
    uint8_t p[4 + 64];
    if (n > 64) return;
    p[0] = code; p[1] = id; p16(p + 2, n); if (n) memcpy(p + 4, d, n);
    l2_send(b, l, 1, p, 4 + n);
}
static unsigned next_id(struct bt_link *l) { if (!++l->sig_id) l->sig_id = 1; return l->sig_id; }

static struct bt_chan *by_cid(struct bt_link *l, unsigned cid) { unsigned i = cid - 0x40; return cid >= 0x40 && i < BT_CHANS && l->ch[i].state ? &l->ch[i] : NULL; }
static struct bt_chan *new_chan(struct bt_link *l, unsigned psm)
{
    unsigned i;
    for (i = 0; i < BT_CHANS; i++) if (!l->ch[i].state) {
        struct bt_chan *c = &l->ch[i];
        memset(c, 0, sizeof *c); c->psm = psm; c->cid = 0x40 + i; c->mtu = 672;
        return c;
    }
    return NULL;
}
static void ask_config(struct bt *b, struct bt_link *l, struct bt_chan *c)      /* our one wish: how much we take */
{
    uint8_t d[8];
    if (c->conf_sent) return;
    c->conf_sent = 1; c->state = CH_CONFIG;
    p16(d, c->peer); p16(d + 2, 0); d[4] = 1; d[5] = 2; p16(d + 6, BT_MTU);
    sig(b, l, 0x04, next_id(l), d, 8);
}
static void maybe_open(struct bt *b, struct bt_link *l, struct bt_chan *c)
{
    if (c->state != CH_CONFIG || !c->mine || !c->theirs) return;
    c->state = CH_OPEN;
    chan_open(b, l, c);
}
static void end_chan(struct bt *b, struct bt_link *l, struct bt_chan *c)
{
    struct bt_chan was = *c;
    memset(c, 0, sizeof *c);
    chan_closed(b, l, &was);
}

struct bt_chan *l2_open(struct bt *b, struct bt_link *l, unsigned psm)
{
    struct bt_chan *c = l->state == LK_UP ? new_chan(l, psm) : NULL; uint8_t d[4];
    if (!c) return NULL;
    c->state = CH_ASKED; c->ours = 1;
    p16(d, psm); p16(d + 2, c->cid);
    sig(b, l, 0x02, next_id(l), d, 4);
    return c;
}
void l2_close(struct bt *b, struct bt_link *l, struct bt_chan *c)
{
    uint8_t d[4];
    p16(d, c->peer); p16(d + 2, c->cid);
    if (c->state >= CH_CONFIG) sig(b, l, 0x06, next_id(l), d, 4);
    end_chan(b, l, c);
}

static void their_config(struct bt *b, struct bt_link *l, unsigned id, const uint8_t *d, unsigned n)
{
    struct bt_chan *c; uint8_t r[64]; unsigned i, k = 6, result = 0;

    if (n < 4) return;
    if (!(c = by_cid(l, u16(d)))) { uint8_t no[6] = { 2, 0, d[0], d[1], 0, 0 }; sig(b, l, 0x01, id, no, 6); return; }
    if (c->state == CH_ASKED) return;
    for (i = 4; i + 2 <= n && i + 2 + d[i + 1] <= n; i += 2 + d[i + 1]) {
        unsigned type = d[i] & 0x7f, len = d[i + 1]; const uint8_t *v = d + i + 2;
        if (type == 1 && len == 2) { unsigned m = u16(v); if (m >= 48) c->mtu = m; else result = 1; }
        else if (type == 4 && len == 9) {               /* another mode than the basic one: no, that one */
            if (v[0]) { if (k + 11 <= sizeof r) { r[k] = 4; r[k + 1] = 9; memset(r + k + 2, 0, 9); k += 11; } result = 1; }
        } else if (type == 2 || type == 3 || type == 5 || type == 6) ;          /* times and quality: as they like */
        else if (!(d[i] & 0x80)) { if (result != 3) { result = 3; k = 6; } if (k + 2 + len <= sizeof r) { memcpy(r + k, d + i, 2 + len); k += 2 + len; } }
    }
    p16(r, c->peer); p16(r + 2, d[2] & 1); p16(r + 4, result);
    if (!result) k = 6;
    sig(b, l, 0x05, id, r, k);
    if (!result && !(d[2] & 1)) c->theirs = 1;
    ask_config(b, l, c);
    maybe_open(b, l, c);
}

static void signal_in(struct bt *b, struct bt_link *l, const uint8_t *p, unsigned len)
{
    while (len >= 4) {
        unsigned code = p[0], id = p[1], n = u16(p + 2); const uint8_t *d = p + 4; struct bt_chan *c; uint8_t r[12];
        if (4 + n > len) return;
        switch (code) {
        case 0x02: {                                    /* open a channel to a service: which, their number */
            unsigned psm, peer, result = 0, i;
            if (n < 4) break;
            psm = u16(d); peer = u16(d + 2); c = NULL;
            for (i = 0; i < BT_CHANS; i++) if (l->ch[i].state && l->ch[i].peer == peer) result = 4;
            if (!chan_wanted(b, psm)) { result = 2; bt_say(b, "a device asks for channel %u: nobody serves it now", psm); }
            else if (psm != 1 && !(l->enc && l->paired)) result = 3;    /* everything but the question what we can do: paired phones only */
            else if (peer < 0x40) result = 4;
            else if (!result && !(c = new_chan(l, psm))) result = 4;
            p16(r, c ? c->cid : 0); p16(r + 2, peer); p16(r + 4, result); p16(r + 6, 0);
            sig(b, l, 0x03, id, r, 8);
            if (c) { c->peer = peer; c->state = CH_CONFIG; chan_taken(b, l, c); ask_config(b, l, c); }
            break; }
        case 0x03:                                      /* the answer to ours: their number, ours, result */
            if (n < 8 || !(c = by_cid(l, u16(d + 2))) || c->state != CH_ASKED) break;
            if (u16(d + 4) == 1) break;                 /* "wait" */
            if (u16(d + 4) || u16(d) < 0x40) { end_chan(b, l, c); break; }
            c->peer = u16(d); ask_config(b, l, c);
            break;
        case 0x04: their_config(b, l, id, d, n); break;
        case 0x05:                                      /* ours was looked at: our number, flags, result */
            if (n < 6 || !(c = by_cid(l, u16(d))) || c->state != CH_CONFIG) break;
            if (u16(d + 4) == 0) { c->mine = 1; maybe_open(b, l, c); }
            else if (u16(d + 4) != 4) l2_close(b, l, c);                /* 4: "wait" */
            break;
        case 0x06:                                      /* close: our number, theirs */
            if (n < 4) break;
            if (!(c = by_cid(l, u16(d))) || c->peer != u16(d + 2)) { r[0] = 2; r[1] = 0; memcpy(r + 2, d, 4); sig(b, l, 0x01, id, r, 6); break; }
            sig(b, l, 0x07, id, d, 4);
            end_chan(b, l, c);
            break;
        case 0x08: sig(b, l, 0x09, id, d, n > 64 ? 64 : n); break;      /* are you there? */
        case 0x0a:                                      /* what do you support? nothing special; the signalling channel */
            if (n < 2) break;
            memcpy(r, d, 2); memset(r + 2, 0, 10);
            if (u16(d) == 2) sig(b, l, 0x0b, id, r, 8);
            else if (u16(d) == 3) { r[4] = 2; sig(b, l, 0x0b, id, r, 12); }
            else { r[2] = 1; sig(b, l, 0x0b, id, r, 4); }
            break;
        case 0x01: case 0x07: case 0x09: case 0x0b: break;
        default: r[0] = r[1] = 0; sig(b, l, 0x01, id, r, 2); break;     /* unknown */
        }
        if (l->state != LK_UP) return;
        p += 4 + n; len -= 4 + n;
    }
}

/* ---- in ---- */
void l2_receive(struct bt *b, struct bt_link *l, unsigned start, const uint8_t *p, unsigned len)
{
    unsigned total, cid; struct bt_chan *c;

    if (start) l->have = 0;
    else if (!l->have) return;                          /* the rest of something whose begin we never had */
    if (l->have == PIECE_BAD) return;
    if (l->have + len > sizeof l->rx) { l->have = PIECE_BAD; return; }
    memcpy(l->rx + l->have, p, len); l->have += len;
    if (l->have < 4) return;
    total = 4 + u16(l->rx);
    if (total > sizeof l->rx || l->have > total) { l->have = PIECE_BAD; return; }
    if (l->have < total) return;
    l->have = 0; cid = u16(l->rx + 2);
    if (cid == 1) signal_in(b, l, l->rx + 4, total - 4);
    else if ((c = by_cid(l, cid)) && c->state == CH_OPEN) chan_receive(b, l, c, l->rx + 4, total - 4);
}
