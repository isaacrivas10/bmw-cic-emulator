/* sdp.c -- "what can you do?" (Bluetooth: SDP): the list of our services, and the answers a phone gets.
 * The list is fixed at build time: rows of { number of the property, its value as the standard writes it }. */
#include <stdio.h>
#include <string.h>
#include "bt.h"

struct attr { uint16_t id; uint8_t len; const char *v; };
#define A(id, bytes) { id, sizeof(bytes) - 1, bytes }
static const char BASE[] = "\x00\x00\x10\x00\x80\x00\x00\x80\x5f\x9b\x34\xfb";         /* what a short UUID stands for: its number, then this */

static const struct attr DEVICE[] = {                   /* which device this is: the stick's own USB numbers */
    A(0x0000, "\x0a\x00\x01\x00\x01"), A(0x0001, "\x35\x03\x19\x12\x00"), A(0x0005, "\x35\x03\x19\x10\x02"), A(0x0200, "\x09\x01\x03"), A(0x0201, "\x09\x0b\xda"),
    A(0x0202, "\x09\xc8\x20"), A(0x0203, "\x09\x01\x00"), A(0x0204, "\x28\x01"), A(0x0205, "\x09\x00\x02") };
static const struct attr AAWIRELESS[] = {               /* the start of wireless Android Auto: serial channel 8 (wireless.c) */
    A(0x0000, "\x0a\x00\x01\x00\x02"), A(0x0001, "\x35\x14\x1c\x4d\xe1\x7a\x00\x52\xcb\x11\xe6\xbd\xf4\x08\x00\x20\x0c\x9a\x66\x19\x11\x01"),
    A(0x0004, "\x35\x0c\x35\x03\x19\x01\x00\x35\x05\x19\x00\x03\x08\x08"), A(0x0005, "\x35\x03\x19\x10\x02"), A(0x0100, "\x25\x15" "Android Auto Wireless") };
static const struct attr HEADSET[] = {                  /* in name only (chan.c): serial channel 9 */
    A(0x0000, "\x0a\x00\x01\x00\x03"), A(0x0001, "\x35\x09\x19\x11\x08\x19\x11\x31\x19\x12\x03"), A(0x0004, "\x35\x0c\x35\x03\x19\x01\x00\x35\x05\x19\x00\x03\x08\x09"),
    A(0x0005, "\x35\x03\x19\x10\x02"), A(0x0009, "\x35\x08\x35\x06\x19\x11\x08\x09\x01\x02"), A(0x0100, "\x25\x07" "Headset"), A(0x0302, "\x28\x00") };
#define N(a) (sizeof(a) / sizeof(a[0]))
/* Always the whole list: a phone asks when it is paired and remembers the answer.  What is off just now is refused when it is called (chan.c). */
static const struct { const struct attr *a; unsigned n; } RECORDS[] = { { DEVICE, N(DEVICE) }, { AAWIRELESS, N(AAWIRELESS) }, { HEADSET, N(HEADSET) } };

/* one value: its kind (upper 5 bits), where its content is; returns its whole length, 0 = does not fit */
static unsigned value(const uint8_t *p, unsigned len, unsigned *kind, const uint8_t **d, unsigned *n)
{
    static const uint8_t size[5] = { 1, 2, 4, 8, 16 };
    unsigned h = 1;
    if (len < 1) return 0;
    *kind = p[0] >> 3;
    switch (p[0] & 7) {
    case 5: if (len < 2) return 0; *n = p[1]; h = 2; break;
    case 6: if (len < 3) return 0; *n = p[1] << 8 | p[2]; h = 3; break;
    case 7: return 0;                                   /* more than 64 KB */
    default: *n = *kind == 0 ? 0 : size[p[0] & 7];
    }
    if (h + *n > len) return 0;
    *d = p + h;
    return h + *n;
}

static int uuid(const uint8_t *d, unsigned n, uint8_t o[16])       /* 2, 4 or 16 bytes to the long form */
{
    if (n != 2 && n != 4 && n != 16) return -1;
    memset(o, 0, 4); memcpy(o + 4, BASE, 12);
    if (n == 16) memcpy(o, d, 16); else memcpy(o + 4 - n, d, n);
    return 0;
}
static int holds(const uint8_t *p, unsigned len, const uint8_t want[16], int depth)     /* the UUID somewhere in this value */
{
    unsigned k, n, l; const uint8_t *d; uint8_t u[16];
    while ((l = value(p, len, &k, &d, &n))) {
        if (k == 3 && !uuid(d, n, u) && !memcmp(u, want, 16)) return 1;
        if ((k == 6 || k == 7) && depth < 4 && holds(d, n, want, depth + 1)) return 1;
        p += l; len -= l;
    }
    return 0;
}
static int match(unsigned r, const uint8_t *list, unsigned len)     /* every UUID asked for is in the record */
{
    unsigned k, n, l, i, any = 0; const uint8_t *d; uint8_t u[16];
    while ((l = value(list, len, &k, &d, &n))) {
        int found = 0;
        if (k != 3 || uuid(d, n, u)) return 0;
        for (i = 0; i < RECORDS[r].n && !found; i++) found = holds((const uint8_t *)RECORDS[r].a[i].v, RECORDS[r].a[i].len, u, 0);
        if (!found) return 0;
        any = 1; list += l; len -= l;
    }
    return any;
}
static int asked(const uint8_t *list, unsigned len, unsigned id)    /* numbers, or ranges of numbers */
{
    unsigned k, n, l; const uint8_t *d;
    while ((l = value(list, len, &k, &d, &n))) {
        if (k == 1 && n == 2 && id == (unsigned)(d[0] << 8 | d[1])) return 1;
        if (k == 1 && n == 4 && id >= (unsigned)(d[0] << 8 | d[1]) && id <= (unsigned)(d[2] << 8 | d[3])) return 1;
        list += l; len -= l;
    }
    return 0;
}

unsigned sdp_serial_channel(const uint8_t *p, unsigned len)      /* a list whose first part is the UUID 0003 and whose second is a small number */
{
    unsigned k, n, l, l2, k2, n2, ch; const uint8_t *d, *d2; uint8_t u[16], serial[16];
    static int depth;
    uuid((const uint8_t *)"\x00\x03", 2, serial);
    while ((l = value(p, len, &k, &d, &n))) {
        if (k == 6) {
            if ((l2 = value(d, n, &k2, &d2, &n2)) && k2 == 3 && !uuid(d2, n2, u) && !memcmp(u, serial, 16) && value(d + l2, n - l2, &k2, &d2, &n2) && k2 == 1 && n2 == 1 && d2[0] >= 1 && d2[0] <= 30) return d2[0];
            if (depth < 6) { depth++; ch = sdp_serial_channel(d, n); depth--; if (ch) return ch; }
        }
        p += l; len -= l;
    }
    return 0;
}

static unsigned properties(unsigned r, const uint8_t *ids, unsigned idn, uint8_t *o)       /* one record as a list of (number, value) */
{
    unsigned i, k = 3;
    for (i = 0; i < RECORDS[r].n; i++) {
        const struct attr *a = &RECORDS[r].a[i];
        if (!asked(ids, idn, a->id)) continue;
        o[k++] = 0x09; o[k++] = a->id >> 8; o[k++] = a->id; memcpy(o + k, a->v, a->len); k += a->len;
    }
    o[0] = 0x36; o[1] = (k - 3) >> 8; o[2] = k - 3;
    return k;
}

/* what a phone looks for, into the log: it shows why a phone does or does not start something */
static void say_asked(struct bt *b, const uint8_t *list, unsigned len)
{
    unsigned k, n, l, i, at, hits = 0; const uint8_t *d; char t[80] = "";
    for (i = 0; i < N(RECORDS); i++) hits += match(i, list, len);
    while ((l = value(list, len, &k, &d, &n)) && (at = strlen(t)) < 60) {
        if (k == 3) snprintf(t + at, sizeof t - at, n == 2 ? " %02x%02x" : " %02x%02x%02x%02x", d[0], d[1], n > 2 ? d[2] : 0, n > 2 ? d[3] : 0);
        list += l; len -= l;
    }
    bt_say(b, "the phone looks for service%s: %u here", t, hits);
}

static void refuse(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *q, unsigned why)
{
    uint8_t r[7] = { 0x01, q[1], q[2], 0, 2, 0, why };
    l2_send(b, l, c->peer, r, 7);
}

void sdp_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *q, unsigned len)
{
    uint8_t all[1024], r[1024 + 16]; const uint8_t *p, *end, *what, *ids = NULL; unsigned kind, whatn = 0, idn = 0, total = 0, max = 0xffff, from = 0, n, k, h, i, rec = 0, room;

    if (len < 5 || 5u + (q[3] << 8 | q[4]) != len) return;
    if (q[0] != 2 && q[0] != 4 && q[0] != 6) { if (q[0] != 1 && !(q[0] & 1)) refuse(b, l, c, q, 3); return; }
    p = q + 5; end = q + len;
    if (q[0] == 4) {                                    /* the properties of one record: its number */
        if (end - p < 4) { refuse(b, l, c, q, 3); return; }
        rec = (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; p += 4;
    } else {
        if (!(n = value(p, end - p, &kind, &what, &whatn)) || kind != 6) { refuse(b, l, c, q, 3); return; }
        p += n;
        if (!end[-1]) say_asked(b, what, whatn);       /* not again for the rest of a long answer */
    }
    if (end - p < 2) { refuse(b, l, c, q, 3); return; }
    max = p[0] << 8 | p[1]; p += 2;
    if (q[0] != 2) {
        if (max < 7 || !(n = value(p, end - p, &kind, &ids, &idn)) || kind != 6) { refuse(b, l, c, q, 3); return; }
        p += n;
    }
    if (end - p < 1 || end - p != 1 + p[0] || (p[0] && p[0] != 2)) { refuse(b, l, c, q, 5); return; }
    if (p[0]) from = p[1] << 8 | p[2];                  /* the rest of an answer that did not fit: we make it again and go on there */

    /* the whole answer */
    if (q[0] == 4) {
        for (i = 0; i < N(RECORDS); i++) if (0x10001 + i == rec) { total = properties(i, ids, idn, all); break; }
        if (i == N(RECORDS)) { refuse(b, l, c, q, 2); return; }
    } else if (q[0] == 6) {
        for (total = 3, i = 0; i < N(RECORDS); i++) if (match(i, what, whatn)) total += properties(i, ids, idn, all + total);
        all[0] = 0x36; all[1] = (total - 3) >> 8; all[2] = total - 3;
    } else {
        for (n = 0, i = 0; i < N(RECORDS) && n < max; i++) if (match(i, what, whatn)) { all[4 * n] = 0; all[4 * n + 1] = 1; all[4 * n + 2] = 0; all[4 * n + 3] = 1 + i; n++; }
        r[0] = 3; r[1] = q[1]; r[2] = q[2]; r[5] = 0; r[6] = n; r[7] = 0; r[8] = n; memcpy(r + 9, all, 4 * n); r[9 + 4 * n] = 0;
        r[3] = 0; r[4] = 5 + 4 * n;
        l2_send(b, l, c->peer, r, 10 + 4 * n);
        return;
    }
    if (from > total || (from && from == total)) { refuse(b, l, c, q, 5); return; }
    h = 7; room = c->mtu < sizeof r ? c->mtu : sizeof r;
    k = total - from;
    if (k > max) k = max;
    if (k + h + 3 > room) k = room - h - 3;
    r[0] = q[0] + 1; r[1] = q[1]; r[2] = q[2]; r[5] = k >> 8; r[6] = k;
    memcpy(r + h, all + from, k); n = h + k;
    if (from + k < total) { r[n++] = 2; r[n++] = (from + k) >> 8; r[n++] = from + k; } else r[n++] = 0;
    r[3] = (n - 5) >> 8; r[4] = n - 5;
    l2_send(b, l, c->peer, r, n);
}
