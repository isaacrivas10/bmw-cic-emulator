/* conn.c -- connections, pairing, the phones we remember.
 *
 *   - Only a remembered phone gets a connection, or any phone while the CIC is visible.
 *   - Pairing is the kind with a 6-digit code on both screens.  It is refused unless the CIC is visible, and nothing is
 *     remembered before the user has said yes to the code here.  A key made without the code ("just works") is not taken.
 *   - A remembered phone is forgotten only by the user (bt_forget), never by a timer or because another one came.
 *   - We call the remembered phones ourselves, the one seen last first, with growing pauses. */
#include <string.h>
#include "bt.h"

enum {
    CALL = OP(1, 0x05), HANGUP = OP(1, 0x06), ACCEPT = OP(1, 0x09), REFUSE = OP(1, 0x0a), KEY_YES = OP(1, 0x0b), KEY_NO = OP(1, 0x0c), PIN_NO = OP(1, 0x0e),
    AUTH = OP(1, 0x11), ENCRYPT = OP(1, 0x13), NAME = OP(1, 0x19), IO_YES = OP(1, 0x2b), CODE_YES = OP(1, 0x2c), CODE_NO = OP(1, 0x2d), IO_NO = OP(1, 0x34),
    SOUND_YES = OP(1, 0x29), SOUND_NO = OP(1, 0x2a)
};

static void changed(struct bt *b) { if (b->ops.state) b->ops.state(b); }
static void save(struct bt *b) { if (b->ops.save) b->ops.save(b); }

struct bt_phone *phone_find(struct bt *b, const uint8_t *addr)
{
    unsigned i;
    for (i = 0; i < BT_PHONES; i++) if (b->phone[i].used && !memcmp(b->phone[i].addr, addr, 6)) return &b->phone[i];
    return NULL;
}
static struct bt_link *by_addr(struct bt *b, const uint8_t *a) { unsigned i; for (i = 0; i < BT_LINKS; i++) if (b->link[i].state && !memcmp(b->link[i].addr, a, 6)) return &b->link[i]; return NULL; }
static struct bt_link *by_handle(struct bt *b, unsigned h) { unsigned i; for (i = 0; i < BT_LINKS; i++) if (b->link[i].state == LK_UP && b->link[i].handle == h) return &b->link[i]; return NULL; }
static struct bt_link *place(struct bt *b, const uint8_t *a)
{
    struct bt_link *l = by_addr(b, a); unsigned i;
    for (i = 0; !l && i < BT_LINKS; i++) if (!b->link[i].state) l = &b->link[i];
    if (l && !l->state) { memset(l, 0, sizeof *l); memcpy(l->addr, a, 6); }
    return l;
}

static void pair_end(struct bt *b) { if (b->pair.on) { memset(&b->pair, 0, sizeof b->pair); changed(b); } }

static void gone(struct bt *b, struct bt_link *l)       /* its packets and channels go with it */
{
    unsigned nr = l - b->link, i, k;
    for (i = k = 0; i < b->out_n; i++) if (b->out[i].link != nr) { if (k != i) b->out[k] = b->out[i]; k++; }
    b->out_n = k;
    b->acl_free += l->on_air; if (b->acl_free > b->acl_n) b->acl_free = b->acl_n;
    if (b->pair.on && !memcmp(b->pair.addr, l->addr, 6)) pair_end(b);
    l->state = LK_FREE; rf_reset(b, l);                 /* the programs hear of it */
    for (i = 0; i < BT_CHANS; i++) if (l->ch[i].state && l->ch[i].cl) { unsigned nr1 = l->ch[i].cl; l->ch[i].state = CH_FREE; client_closed(b, nr1); }
    if (l->sco) { l->sco = 0; clients_sound_down(b, l); }
    if (b->sound_due.on && !memcmp(b->sound_due.addr, l->addr, 6)) b->sound_due.on = 0;
    clients_gone(b, l);
    memset(l, 0, sizeof *l);
}

void link_hangup(struct bt *b, struct bt_link *l, unsigned reason)
{
    uint8_t p[3] = { l->handle, l->handle >> 8, reason };
    if (l->state == LK_UP) bt_cmd(b, HANGUP, p, 3);
}

void conn_reset(struct bt *b)
{
    { unsigned i; for (i = 0; i < BT_LINKS; i++) if (b->link[i].state) { b->out_n = 0; gone(b, &b->link[i]); } }
    memset(b->link, 0, sizeof b->link); memset(&b->pair, 0, sizeof b->pair);
    b->sound_due.on = 0;
    b->out_n = 0; b->acl_free = b->acl_n; b->page_nr = 0;
    b->page_wait = BT_PAGE_FIRST; b->page_at = b->now + BT_PAGE_FIRST;
}

static void code_answer(struct bt *b, int yes)
{
    bt_cmd(b, yes ? CODE_YES : CODE_NO, b->pair.addr, 6);
    b->pair.ask = 0; b->pair.yes = yes;
    changed(b);
}
void bt_answer(struct bt *b, int yes)
{
    if (b->state != BT_READY || !b->pair.ask) return;
    bt_say(b, yes ? "code confirmed here" : "code refused here");
    code_answer(b, yes);
}

void bt_forget(struct bt *b, unsigned nr)
{
    struct bt_link *l;
    if (nr >= BT_PHONES || !b->phone[nr].used) return;
    if ((l = by_addr(b, b->phone[nr].addr))) link_hangup(b, l, 0x13);
    clients_forgotten(b, nr + 1);
    memset(&b->phone[nr], 0, sizeof b->phone[nr]);
    bt_say(b, "phone %u forgotten", nr + 1);
    save(b); changed(b);
}

static void remember(struct bt *b, struct bt_link *l, const uint8_t *key, unsigned type)
{
    struct bt_phone *p = phone_find(b, l->addr); unsigned i;
    for (i = 0; !p && i < BT_PHONES; i++) if (!b->phone[i].used) { p = &b->phone[i]; memset(p, 0, sizeof *p); }
    if (!p) { bt_say(b, "no place for another phone"); link_hangup(b, l, 0x13); return; }       /* refused before the code: conn_event 31 */
    p->used = 1; memcpy(p->addr, l->addr, 6); memcpy(p->key, key, 16); p->keytype = type; p->seen = ++b->seen;
    l->paired = 1;
    bt_say(b, "paired: remembered as phone %u", (unsigned)(p - b->phone) + 1);
    save(b);
}

static int room_for(struct bt *b, const uint8_t *a) { unsigned i; if (phone_find(b, a)) return 1; for (i = 0; i < BT_PHONES; i++) if (!b->phone[i].used) return 1; return 0; }

void conn_event(struct bt *b, unsigned code, const uint8_t *e, unsigned len)
{
    static const uint8_t need[256] = {                  /* the shortest each may be; 0: not for us */
        [0x03] = 11, [0x04] = 10, [0x05] = 4, [0x06] = 3, [0x07] = 7, [0x08] = 4, [0x13] = 1, [0x16] = 6, [0x17] = 6, [0x18] = 23,
        [0x2c] = 17, [0x31] = 6, [0x33] = 10, [0x36] = 7 };
    struct bt_link *l; struct bt_phone *ph; uint8_t p[25]; unsigned i, n, h;

    if (code > 255 || !need[code] || len < need[code]) return;
    switch (code) {
    case 0x04:                                          /* somebody calls: address, what it is, kind of connection */
        memcpy(p, e, 6);
        if (e[9] != 1) {                                /* the sound of a call: only from a paired phone a program waits for, one at a time */
            for (i = 0, n = 0; i < BT_LINKS; i++) n |= b->link[i].sco;
            if (b->sound_due.on && b->now - b->sound_due.t < BT_CMD_MS) n = 1;     /* one on its way counts too */
            l = by_addr(b, e);
            if (!n && l && l->state == LK_UP && l->enc && l->paired && clients_sound_wanted(b, l)) {
                memset(p + 6, 0, 15);
                p[6] = p[10] = 0x40; p[7] = p[11] = 0x1f;       /* 8000 bytes/s each way */
                p[14] = p[15] = 0xff;                           /* any delay */
                p[16] = 0x60;                                   /* 16 bit here, CVSD on the air */
                p[18] = 0xff; p[19] = 0x3f;                     /* any repeating, every packet kind */
                b->sound_due.on = 1; memcpy(b->sound_due.addr, e, 6); b->sound_due.t = b->now;
                bt_cmd(b, SOUND_YES, p, 21);
            } else { p[6] = 0x0d; bt_cmd(b, SOUND_NO, p, 7); }
        } else if (e[9] == 1 && (phone_find(b, e) || b->visible) && (l = place(b, e)) && l->state != LK_UP) { l->state = LK_CALLING; p[6] = 0; bt_cmd(b, ACCEPT, p, 7); }
        else { p[6] = 0x0f; bt_cmd(b, REFUSE, p, 7); }
        break;
    case 0x03:                                          /* connected, or not: result, handle, address, kind, encrypted */
        if (e[9] != 1 || !(l = by_addr(b, e + 3))) break;
        if (e[0]) { clients_not_reached(b, l->addr); gone(b, l); break; }
        l->state = LK_UP; l->handle = (e[1] | e[2] << 8) & 0xfff; l->enc = 0; l->sig_id = 0;
        ph = phone_find(b, l->addr);
        bt_say(b, ph ? "phone %u connected" : "a phone connected to pair", ph ? (unsigned)(ph - b->phone) + 1 : 0);
        memcpy(p, l->addr, 6); p[6] = 1; p[7] = p[8] = p[9] = 0; bt_cmd(b, NAME, p, 10);
        if (ph) { p[0] = l->handle; p[1] = l->handle >> 8; bt_cmd(b, AUTH, p, 2); }        /* it must prove that it has the key */
        b->page_wait = BT_PAGE_FIRST;
        changed(b);
        break;
    case 0x2c:                                          /* the sound link: result, handle, address */
        if (b->sound_due.on && !memcmp(b->sound_due.addr, e + 3, 6)) b->sound_due.on = 0;
        if (e[0]) break;
        h = (e[1] | e[2] << 8) & 0xfff;
        for (i = 0, n = 0; i < BT_LINKS; i++) n |= b->link[i].sco;
        l = by_addr(b, e + 3);
        if (!h || n || !l || !clients_sound_wanted(b, l)) { p[0] = h; p[1] = h >> 8; p[2] = 0x13; bt_cmd(b, HANGUP, p, 3); break; }     /* nobody's */
        l->sco = h;
        clients_sound_up(b, l);
        break;
    case 0x05:                                          /* disconnected: result, handle, why */
        if (!e[0]) {
            for (i = 0; i < BT_LINKS; i++) if (b->link[i].sco && b->link[i].sco == ((e[1] | e[2] << 8) & 0xfff)) break;
            if (i < BT_LINKS) { b->link[i].sco = 0; clients_sound_down(b, &b->link[i]); break; }
        }
        if (e[0] || !(l = by_handle(b, (e[1] | e[2] << 8) & 0xfff))) break;
        ph = phone_find(b, l->addr);
        bt_say(b, "%s disconnected (%02x)", ph ? "a remembered phone" : "a phone", e[3]);
        gone(b, l);
        /* Out of reach for a moment, or gone: called again soon.  But a phone that hung up itself (13) has no use for us now, it does so
         * after a minute without a service: only after a long pause, or when a program wants something from it. */
        b->page_wait = e[3] == 0x13 ? BT_PAGE_MAX : BT_PAGE_FIRST; b->page_at = b->now + b->page_wait; b->page_nr = 0;
        changed(b);
        break;
    case 0x06:                                          /* proved, or not: result, handle */
        if (!(l = by_handle(b, (e[1] | e[2] << 8) & 0xfff))) break;
        if (e[0]) {
            bt_say(b, "a phone could not prove that it was paired (%02x)", e[0]);
            if (e[0] == 0x06 && b->visible) { bt_say(b, "it has forgotten the CIC: it may pair again now, with the code"); break; }      /* until then it can do nothing but ask what we can do */
            if (e[0] == 0x06) bt_say(b, "it has forgotten the CIC: make the CIC visible and pair again");
            link_hangup(b, l, 0x05); break;
        }
        p[0] = l->handle; p[1] = l->handle >> 8; p[2] = 1; bt_cmd(b, ENCRYPT, p, 3);
        break;
    case 0x08:                                          /* encryption: result, handle, on */
        if (!(l = by_handle(b, (e[1] | e[2] << 8) & 0xfff))) break;
        l->enc = !e[0] && e[3];
        if (!l->enc) { link_hangup(b, l, 0x05); break; }
        if ((ph = phone_find(b, l->addr))) { l->paired = 1; clients_here(b, l); if (ph->seen != b->seen || !b->seen) { ph->seen = ++b->seen; save(b); } }
        changed(b);
        break;
    case 0x07:                                          /* its name */
        if (e[0] || !(ph = phone_find(b, e + 1))) {     /* not remembered yet: asked again when it is */
            break;
        }
        for (i = 0, n = 0; 7 + i < len && e[7 + i] && n < sizeof ph->name - 1; i++) ph->name[n++] = e[7 + i] < 32 ? ' ' : e[7 + i];
        if (ph->name[n]) { ph->name[n] = 0; }
        save(b); changed(b); clients_named(b, ph - b->phone + 1);
        break;
    case 0x13:                                          /* packets the controller has sent: how many handles, then handle and count */
        for (i = 0; i < e[0] && 1 + 4 * (i + 1) <= len; i++) {
            const uint8_t *q = e + 1 + 4 * i;
            if (!(l = by_handle(b, (q[0] | q[1] << 8) & 0xfff))) continue;
            n = q[2] | q[3] << 8; if (n > l->on_air) n = l->on_air;
            l->on_air -= n; b->acl_free += n;
        }
        if (b->acl_free > b->acl_n) b->acl_free = b->acl_n;
        out_pump(b);
        break;
    case 0x17:                                          /* "do you have a key for this one?" */
        memcpy(p, e, 6);
        if ((ph = phone_find(b, e))) { memcpy(p + 6, ph->key, 16); bt_cmd(b, KEY_YES, p, 22); }
        else bt_cmd(b, KEY_NO, p, 6);
        break;
    case 0x16: bt_cmd(b, PIN_NO, e, 6); break;          /* the old kind of pairing: no */
    case 0x31:                                          /* pairing begins: what can we show and ask? */
        memcpy(p, e, 6);
        if (!b->visible || !by_addr(b, e) || (b->pair.on && memcmp(b->pair.addr, e, 6)) || !room_for(b, e)) {
            if (!room_for(b, e)) bt_say(b, "%u phones are remembered: remove one first", BT_PHONES);
            p[6] = 0x18; bt_cmd(b, IO_NO, p, 7); break;
        }
        memset(&b->pair, 0, sizeof b->pair); b->pair.on = 1; memcpy(b->pair.addr, e, 6); b->pair.t = b->now;
        p[6] = 1; p[7] = 0; p[8] = 5; bt_cmd(b, IO_YES, p, 9);      /* a screen and yes/no; the code is required, the phone is to be remembered */
        break;
    case 0x33:                                          /* the code */
        if (!b->pair.on || memcmp(b->pair.addr, e, 6)) { bt_cmd(b, CODE_NO, e, 6); break; }
        b->pair.code = (e[6] | e[7] << 8 | e[8] << 16 | (uint32_t)e[9] << 24) % 1000000; b->pair.ask = 1; b->pair.t = b->now;
        bt_say(b, "a phone wants to pair: the code is on the screen");
        changed(b);
        break;
    case 0x36:                                          /* pairing ended: result, address */
        if (b->pair.on && !memcmp(b->pair.addr, e + 1, 6) && e[0]) { bt_say(b, "pairing did not work (%02x)", e[0]); pair_end(b); }
        break;
    case 0x18:                                          /* the new key: address, key, kind */
        if (!(l = by_addr(b, e))) break;
        n = e[22];
        if (!b->pair.on || memcmp(b->pair.addr, e, 6) || !b->pair.yes || (n != 5 && n != 8)) {      /* 5, 8: made with the code */
            if ((ph = phone_find(b, e)) && n == 6 && l->enc && l->paired) { memcpy(ph->key, e + 6, 16); save(b); break; }   /* a remembered phone renews its key */
            bt_say(b, "a key without the user's yes was not taken"); link_hangup(b, l, 0x05); break;
        }
        remember(b, l, e + 6, n);
        memcpy(p, l->addr, 6); p[6] = 1; p[7] = p[8] = p[9] = 0; bt_cmd(b, NAME, p, 10);
        pair_end(b);
        bt_make_visible(b, 0);
        break;
    }
}

static void call_next(struct bt *b)                     /* the remembered phones that are not here, seen last first, one per turn */
{
    unsigned order[BT_PHONES], n = 0, i, k;

    for (i = 0; i < BT_PHONES; i++) if (b->phone[i].used && !by_addr(b, b->phone[i].addr)) {
        for (k = n++; k && b->phone[order[k - 1]].seen < b->phone[i].seen; k--) order[k] = order[k - 1];
        order[k] = i;
    }
    if (!n) { b->page_at = b->now + BT_PAGE_MAX; return; }
    if (b->page_nr >= n) {                              /* all were called: a longer pause */
        b->page_nr = 0; b->page_wait = b->page_wait * 2 > BT_PAGE_MAX ? BT_PAGE_MAX : b->page_wait * 2; b->page_at = b->now + b->page_wait;
        return;
    }
    i = order[b->page_nr++];
    b->page_at = b->now + BT_PAGE_FIRST * 2;            /* a call without an answer ends after 5 s */
    conn_call(b, i);
}
int conn_call(struct bt *b, unsigned i)
{
    struct bt_link *l; uint8_t p[13]; unsigned k;

    for (k = 0; k < BT_LINKS; k++) if (b->link[k].state == LK_CALLING) return 0;             /* one at a time; that may be the one */
    if (b->pair.on || !b->phone[i].used || by_addr(b, b->phone[i].addr) || !(l = place(b, b->phone[i].addr))) return 0;
    l->state = LK_CALLING;
    memcpy(p, l->addr, 6); p[6] = 0x18; p[7] = 0xcc; p[8] = 1; p[9] = 0; p[10] = p[11] = 0; p[12] = 1;      /* any packet kind, may change who leads */
    bt_cmd(b, CALL, p, 13);
    return 1;
}

void conn_tick(struct bt *b)
{
    clients_tick(b);
    if (b->pair.ask && b->now - b->pair.t >= BT_ANSWER_MS) { bt_say(b, "nobody confirmed the code"); code_answer(b, 0); }
    if (b->pair.on && !b->pair.ask && b->now - b->pair.t >= 2 * BT_ANSWER_MS) pair_end(b);
    if (!b->hold && !b->pair.on && !b->visible && (int32_t)(b->now - b->page_at) >= 0) call_next(b);
}

void bt_acl(struct bt *b, const uint8_t *p, unsigned len, uint32_t now)
{
    struct bt_link *l; unsigned h, n;

    b->now = now;
    if (len < 4 || b->state != BT_READY) return;
    h = p[0] | p[1] << 8; n = p[2] | p[3] << 8;
    if (4 + n > len || !(l = by_handle(b, h & 0xfff)) || (h >> 14)) return;
    l2_receive(b, l, (h >> 12 & 3) != 1, p + 4, n);
}
