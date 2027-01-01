/* gate6.c -- IPv6: what may pass between a device and the one program of the CIC that has asked for IPv6.  As strict as gate.c.
 * Everything else is dropped, in both directions.
 *
 * The CIC's own network knows no IPv6 and gets none of it: these frames go to that program and come from it (main.c, "frames ipv6"), never
 * through /dev/cicnet.  No such program: every IPv6 frame is dropped.
 *
 *   device -> program   "who has the CIC's address?"           answered here, never reaches the program; no other question is
 *                       what a device says about its address   noted here, goes no further
 *                       from the device's own address to the CIC's only, whole packets without extension headers:
 *                         ping, ping answers, "unreachable"
 *                         TCP and UDP to a port the program has opened; never ssh, telnet or FTP
 *                         TCP and UDP that answer a connection the program opened
 *                       to the group ff02::fb: UDP from port 5353 to 5353 (mDNS), if the program has opened 5353
 *   program -> device   "who has this device's address?"       answered here, nothing goes on the air
 *                       from the CIC's address to a joined device's address: ping, its answers, "unreachable", TCP, UDP
 *                       to the group ff02::fb: mDNS as above; each joined device gets its own copy, with its own key
 *
 * Addresses: only fe80::/64.  The CIC's is made from its hardware address.  A device picks its own, so it cannot be known before; it is the
 * device's from the first time the device uses it, and no other device gets it while that one is here.  The key that opened the
 * frame says which device it was.
 *
 * So no device reaches another device, a port nobody opened or anything but that program, and routers, redirects, groups, pieces
 * of packets and addresses from elsewhere do not exist here.
 */
#include <string.h>
#include "wl.h"

#define MDNS 5353
enum { UNREACHABLE = 1, PING = 128, PONG = 129, WHO_HAS = 135, I_HAVE = 136 };
static const uint8_t NOBODY[16], LINK[8] = { 0xfe, 0x80 }, G_MDNS[16] = { 0xff, 0x02, [15] = 0xfb }, G_ALL[16] = { 0xff, 0x02, [15] = 1 },
                     G_WHO[13] = { 0xff, 0x02, [11] = 1, [12] = 0xff };     /* and the last three bytes of the address in question */

static unsigned get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void put16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }

void wl_six_addr(const uint8_t m[6], uint8_t ip[16])
{
    memcpy(ip, LINK, 8);
    ip[8] = m[0] ^ 2; ip[9] = m[1]; ip[10] = m[2]; ip[11] = 0xff; ip[12] = 0xfe; memcpy(ip + 13, m + 3, 3);
}
static int is_cic(const struct wl *w, const uint8_t *ip) { uint8_t c[16]; wl_six_addr(w->bssid, c); return !memcmp(ip, c, 16); }

/* ---- the program's ports ---- */
int wl_six_port_ok(unsigned port) { return wl_port_ok(port) && port != 22; }
static int port_open(const struct wl *w, unsigned port)
{
    unsigned i;
    for (i = 0; i < w->nports6; i++) if (w->ports6[i] == port) return 1;
    return 0;
}
void wl_six(struct wl *w, int on) { w->six = on && w->ops.up6; w->nports6 = 0; memset(w->flow6, 0, sizeof w->flow6); }
int wl_six_open(struct wl *w, unsigned port)
{
    if (!wl_six_port_ok(port)) return -1;
    if (port_open(w, port)) return 0;
    if (w->nports6 == WL_NPORT6) return -1;
    w->ports6[w->nports6++] = port;
    return 0;
}
void wl_six_close(struct wl *w, unsigned port)
{
    unsigned i, n = 0;
    for (i = 0; i < w->nports6; i++) if (w->ports6[i] != port) w->ports6[n++] = w->ports6[i];
    w->nports6 = n;
    for (i = 0; i < WL_NFLOW; i++) if (w->flow6[i].cic_port == port) w->flow6[i].used = 0;     /* closed: also for who was talking to it */
}
void gate6_left(struct wl *w, unsigned sta) { unsigned i; for (i = 0; i < WL_NFLOW; i++) if (w->flow6[i].sta == sta) w->flow6[i].used = 0; }

/* ---- the devices' addresses ---- */
static struct wl_sta *holder(struct wl *w, const uint8_t *ip, unsigned *slot)
{
    unsigned i, k;
    if (memcmp(ip, LINK, 8)) return NULL;
    for (i = 0; i < WL_NSTA; i++) for (k = 0; k < WL_NIP6; k++)
        if (w->sta[i].state == WL_KEYED && w->sta[i].ip6[k].used && !memcmp(w->sta[i].ip6[k].id, ip + 8, 8)) { *slot = k; return &w->sta[i]; }
    return NULL;
}
/* the device uses this address: 1 if it is its own, or becomes it now */
static int own(struct wl *w, struct wl_sta *s, const uint8_t *ip, uint32_t now)
{
    struct wl_sta *h;
    unsigned k, at = 0;

    if (memcmp(ip, LINK, 8) || !memcmp(ip + 8, NOBODY, 8) || is_cic(w, ip)) return 0;
    if ((h = holder(w, ip, &k)) && h != s) {
        if ((uint32_t)(now - h->t_heard) < WL_REUSE_MS) return 0;
        h->ip6[k].used = 0;                             /* the same phone with a new hardware address: the old one has been silent for long */
        h = NULL;
    }
    if (!h) {
        for (k = 0; k < WL_NIP6; k++) {
            if (!s->ip6[k].used) { at = k; break; }
            if ((uint32_t)(now - s->ip6[k].t) > (uint32_t)(now - s->ip6[at].t)) at = k;
        }
        k = at; s->ip6[k].used = 1; memcpy(s->ip6[k].id, ip + 8, 8);
    }
    s->ip6[k].t = now;
    return 1;
}

/* ---- "who has this address?" ---- */
static unsigned sum6(const uint8_t *ip, unsigned plen)  /* of what follows the IPv6 header, with its addresses; 0: the one in the packet is right */
{
    uint32_t s = plen + ip[6];
    unsigned i;
    for (i = 8; i < 40; i += 2) s += get16(ip + i);
    for (i = 0; i < plen; i++) s += i & 1 ? ip[40 + i] : ip[40 + i] << 8;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return ~s & 0xffff;
}
/* such a question or answer that is as it must be; *mac: the hardware address in it, NULL = none */
static int nd_ok(const uint8_t *ip, unsigned plen, unsigned opt, const uint8_t **mac)
{
    const uint8_t *q = ip + 40;
    unsigned i, l;

    *mac = NULL;
    if (ip[7] != 255 || plen < 24 || q[1] || q[8] == 0xff || sum6(ip, plen)) return 0;     /* 255: nobody has passed it on */
    for (i = 24; i < plen; i += l) {
        if (i + 8 > plen || !(l = q[i + 1] * 8u) || i + l > plen) return 0;
        if (q[i] == opt) { if (l != 8) return 0; *mac = q + i + 2; }
    }
    return 1;
}
static unsigned i_have(uint8_t *o, const uint8_t *to_mac, const uint8_t *to_ip, const uint8_t *mac, const uint8_t *ip)
{
    uint8_t *p = o + 14, *q = p + 40;
    memset(o, 0, 86);
    memcpy(o, to_mac, 6); memcpy(o + 6, mac, 6); o[12] = 0x86; o[13] = 0xdd;
    p[0] = 0x60; p[5] = 32; p[6] = 58; p[7] = 255; memcpy(p + 8, ip, 16); memcpy(p + 24, to_ip, 16);
    q[0] = I_HAVE; q[4] = 0x60;                         /* you asked; this is the one that counts */
    memcpy(q + 8, ip, 16); q[24] = 2; q[25] = 1; memcpy(q + 26, mac, 6);
    put16(q + 2, sum6(p, 32));
    return 86;
}
/* from a device; 0: dropped.  Also while no program has IPv6: a device tells its address once, when it joins */
static int nd_up(struct wl *w, struct wl_sta *s, const uint8_t *ip, unsigned plen, uint32_t now)
{
    const uint8_t *q = ip + 40, *about = q + 8, *mac, *to = ip + 24;
    uint8_t o[86];
    int group;

    if (!nd_ok(ip, plen, q[0] == WHO_HAS ? 1 : 2, &mac) || (mac && memcmp(mac, s->mac, 6))) return 0;
    group = !memcmp(to, G_WHO, 13) && !memcmp(to + 13, about + 13, 3);
    if (q[0] == I_HAVE) return !memcmp(ip + 8, about, 16) && (is_cic(w, to) || !memcmp(to, G_ALL, 16)) && own(w, s, about, now);
    if (!memcmp(ip + 8, NOBODY, 16)) return group && !mac && own(w, s, about, now);         /* "does anybody have it?", before it takes it: silence is yes */
    if (!own(w, s, ip + 8, now) || !w->six || !is_cic(w, about) || (!group && !is_cic(w, to))) return 0;
    w->st.nd_answered++;
    data_send(w, s, o, i_have(o, s->mac, ip + 8, w->bssid, about));
    return 1;
}

/* ---- the gate ---- */
/* the frame holds one whole IPv6 packet: length of what follows its header, or -1 */
static int packet(const uint8_t *e, unsigned len)
{
    unsigned plen;
    if (len < 54 || len > WL_ETH_MAX || get16(e + 12) != 0x86dd || (e[14] >> 4) != 6) return -1;
    plen = get16(e + 18);
    return 54 + plen > len ? -1 : (int)plen;
}
static int ports_there(const uint8_t *ip, unsigned plen)         /* TCP or UDP whose lengths are true */
{
    const uint8_t *q = ip + 40;
    if (ip[6] == 6) return plen >= 20 && (q[12] >> 4) >= 5 && (q[12] >> 4) * 4u <= plen;
    return ip[6] == 17 && plen >= 8 && get16(q + 4) >= 8 && get16(q + 4) <= plen;
}
static int is_mdns(const struct wl *w, const uint8_t *ip) { return ip[6] == 17 && get16(ip + 40) == MDNS && get16(ip + 42) == MDNS && port_open(w, MDNS); }

void gate6_up(struct wl *w, struct wl_sta *s, uint8_t *e, unsigned len, uint32_t now)
{
    const uint8_t *ip = e + 14, *to = ip + 24, *q = ip + 40;
    int plen = packet(e, len);
    struct wl_flow *f;

    if (plen < 4) goto drop;                            /* nothing that passes is shorter; the rows below ask for more */
    if (to[0] == 0xff ? e[0] != 0x33 || e[1] != 0x33 || memcmp(e + 2, to + 12, 4) : memcmp(e, w->bssid, 6)) goto drop;     /* both addresses say the same */
    if (ip[6] == 58 && (q[0] == WHO_HAS || q[0] == I_HAVE)) { if (!nd_up(w, s, ip, plen, now)) goto drop; return; }
    if (!own(w, s, ip + 8, now) || !w->six) goto drop;
    if (is_cic(w, to)) {
        if (ip[6] == 58) {
            if (plen < 8 || (q[0] != PING && q[0] != PONG && q[0] != UNREACHABLE)) goto drop;
        } else {
            if (!ports_there(ip, plen) || !wl_six_port_ok(get16(q + 2))) goto drop;
            if (!port_open(w, get16(q + 2))) {
                if (!(f = flow_find(w->flow6, wl_sta_idx(w, s), ip[6], get16(q + 2), get16(q)))) goto drop;
                f->t = now;
            }
        }
    } else if (memcmp(to, G_MDNS, 16) || !ports_there(ip, plen) || !is_mdns(w, ip)) goto drop;
    w->st.up6++; w->st.up_bytes += 40 + plen;
    w->ops.up6(w, e, 54 + plen);                        /* without what came after the packet's own end */
    return;
drop:
    if (w->six) w->st.drop6_up++; else w->st.gate_up_drop++;
}

void wl_six_down(struct wl *w, const uint8_t *e, unsigned len, uint32_t now)
{
    const uint8_t *ip = e + 14, *to = ip + 24, *q = ip + 40, *mac;
    int plen = packet(e, len);
    struct wl_sta *s;
    unsigned i;
    uint8_t o[86];

    w->now = now;
    if (!w->six || plen < 4 || memcmp(e + 6, w->bssid, 6) || !is_cic(w, ip + 8)) goto drop;
    if (ip[6] == 58 && q[0] == WHO_HAS) {
        if (!nd_ok(ip, plen, 1, &mac) || !(s = holder(w, q + 8, &i))) goto drop;
        w->st.nd_answered++;
        w->ops.up6(w, o, i_have(o, w->bssid, ip + 8, s->mac, q + 8));
        return;
    }
    if (ip[6] == 58 ? plen < 8 || (q[0] != PING && q[0] != PONG && q[0] != UNREACHABLE) : !ports_there(ip, plen)) goto drop;
    if (!memcmp(to, G_MDNS, 16)) {
        if (!is_mdns(w, ip) || memcmp(e, "\x33\x33\x00\x00\x00\xfb", 6)) goto drop;
        for (i = 0; i < WL_NSTA; i++) data_send(w, &w->sta[i], e, 54 + plen);     /* to those that have joined: data_send looks */
    } else {
        if ((e[0] & 1) || !(s = holder(w, to, &i))) goto drop;    /* to the device that has the address, whatever hardware address the program wrote */
        if (ip[6] != 58) flow_note(w->flow6, wl_sta_idx(w, s), ip[6], get16(q), get16(q + 2), now);
        data_send(w, s, e, 54 + plen);
    }
    w->st.down6++; w->st.down_bytes += 40 + plen;
    return;
drop:
    w->st.drop6_down++;
}
