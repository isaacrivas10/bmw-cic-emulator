/* wireless.c -- the start of wireless Android Auto, on serial channel 8: the phone gets the name and password of the CIC's
 * Wi-Fi and the address where Android Auto listens.  Messages: length, number (2 bytes each, high byte first), content in
 * the protobuf way.  As open projects for wireless Android Auto describe it; not yet seen with a phone of ours.
 *
 *   we: 1 "start: address, port"     phone: 2 "which network?"     we: 3 "name, password, ..."     phone: 6, 7 "how it went" */
#include <string.h>
#include "bt.h"

static unsigned text(uint8_t *o, unsigned field, const char *s) { unsigned n = strlen(s); o[0] = field << 3 | 2; o[1] = n; memcpy(o + 2, s, n); return 2 + n; }      /* n < 128 */
static unsigned number(uint8_t *o, unsigned field, unsigned v) { unsigned k = 0; o[k++] = field << 3; while (v > 127) { o[k++] = v | 0x80; v >>= 7; } o[k++] = v; return k; }

static void send(struct bt *b, struct bt_link *l, unsigned nr, unsigned n)      /* n bytes of content are in b->aa.tx + 4 */
{
    uint8_t *m = b->aa.tx;
    m[0] = n >> 8; m[1] = n; m[2] = 0; m[3] = nr;
    b->aa.txlen = 4 + n; b->aa.txat = 0;
    wireless_room(b, l);
}

void wireless_room(struct bt *b, struct bt_link *l)     /* what the phone gives credit for */
{
    while (b->aa.link == l && b->aa.txat < b->aa.txlen) {
        unsigned k = b->aa.txlen - b->aa.txat, room = rf_room(l, BT_CH_WIRELESS);
        if (k > room) k = room;
        if (!k || rf_send(b, l, BT_CH_WIRELESS, b->aa.tx + b->aa.txat, k)) return;
        b->aa.txat += k;
    }
}

void wireless_opened(struct bt *b, struct bt_link *l)
{
    uint8_t *o = b->aa.tx + 4; unsigned n;
    if (b->aa.link) { bt_say(b, "wireless Android Auto: another phone is at it"); return; }
    b->aa.link = l; b->aa.have = 0;
    bt_say(b, "wireless Android Auto: the phone asks, sending the address");
    n = text(o, 1, b->aa.ip); n += number(o + n, 2, b->aa.port);
    send(b, l, 1, n);
}
void wireless_closed(struct bt *b, struct bt_link *l) { if (b->aa.link == l) { b->aa.link = NULL; b->aa.have = b->aa.txlen = b->aa.txat = 0; } }

static int status_of(const uint8_t *p, unsigned n)      /* field 1 as a number, -1 = none */
{
    unsigned i, v = 0;
    if (n < 2 || p[0] != 0x08) return -1;
    for (i = 1; i < n && i < 5; i++) { v |= (unsigned)(p[i] & 0x7f) << (7 * (i - 1)); if (!(p[i] & 0x80)) break; }
    return v;
}

static void message(struct bt *b, struct bt_link *l, unsigned nr, const uint8_t *p, unsigned n)
{
    uint8_t *o = b->aa.tx + 4; unsigned k;
    switch (nr) {
    case 2:
        bt_say(b, "wireless Android Auto: the phone asks for the network, sending it");
        k = text(o, 1, b->aa.name); k += text(o + k, 2, b->aa.password); k += text(o + k, 3, b->aa.bssid); k += number(o + k, 4, 8); k += number(o + k, 5, 1);     /* WPA2 with a password; a network made by the car */
        send(b, l, 3, k);
        break;
    case 6: bt_say(b, "wireless Android Auto: the phone says about the Wi-Fi: %d (0 = joined)", status_of(p, n)); break;
    case 7: bt_say(b, "wireless Android Auto: the phone says about the start: %d (0 = well)", status_of(p, n)); break;
    default: bt_say(b, "wireless Android Auto: message %u with %u bytes", nr, n);
    }
}

void wireless_data(struct bt *b, struct bt_link *l, const uint8_t *p, unsigned len)
{
    unsigned k, n;
    if (b->aa.link != l) return;
    while (len) {
        k = sizeof b->aa.rx - b->aa.have; if (k > len) k = len;
        memcpy(b->aa.rx + b->aa.have, p, k); b->aa.have += k; p += k; len -= k;
        while (b->aa.have >= 4 && b->aa.have >= (n = 4 + (b->aa.rx[0] << 8 | b->aa.rx[1]))) {
            message(b, l, b->aa.rx[2] << 8 | b->aa.rx[3], b->aa.rx + 4, n - 4);
            if (b->aa.link != l) return;
            b->aa.have -= n; memmove(b->aa.rx, b->aa.rx + n, b->aa.have);
        }
        if (b->aa.have == sizeof b->aa.rx) { bt_say(b, "wireless Android Auto: nonsense from the phone"); b->aa.have = 0; return; }     /* larger than any message we know */
    }
}

/* what to offer: a name of 1 to 32, a password of 8 to 63 characters.  NULL: nothing is offered */
void bt_wireless(struct bt *b, const char *name, const char *password, const char *bssid, const char *ip, unsigned port)
{
    int was = b->wireless;
    b->wireless = 0;
    if (!name || !*name || strlen(name) > 32 || strlen(password) < 8 || strlen(password) > 63 || strlen(bssid) != 17 || strlen(ip) > 15) return;
    strcpy(b->aa.name, name); strcpy(b->aa.password, password); strcpy(b->aa.bssid, bssid); strcpy(b->aa.ip, ip); b->aa.port = port;
    b->wireless = 1;
    if (!was && b->state == BT_READY) conn_news(b);
}
