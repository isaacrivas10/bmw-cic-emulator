/* gate.c -- what may pass between a device and the CIC.  Everything else is dropped, in both directions.
 *
 *   device -> CIC   ARP for 192.168.50.1                   answered here, never reaches the CIC
 *                   DHCP                                   answered here: the device's address is 192.168.50.(2 + its place),
 *                                                          no router, no DNS (a phone keeps its own internet)
 *                   IPv4 from the device's own address to 192.168.50.1 only, whole packets without options:
 *                     ping, ping answers, "unreachable"
 *                     TCP and UDP to a port of wifi.conf (and ssh); never telnet or FTP
 *                     TCP and UDP that answer a connection the CIC opened
 *                     ssh goes to the cable address, where the CIC's sshd listens, and its answers come back from
 *                     192.168.50.1: sshd's own settings and start stay as they are
 *   CIC -> device   ARP for a joined device's address      answered here, nothing goes on the air
 *                   IPv4 from 192.168.50.1 to a joined device's address: ICMP, TCP, UDP; it goes to the device
 *                   that holds this address now
 *
 * So no device reaches the cable address (but for ssh), another of the car's networks, another device, or a port nobody listed,
 * and nothing the CIC forwards from elsewhere goes on the air.  IPv6 is another matter: gate6.c.
 */
#include <string.h>
#include "wl.h"

static unsigned get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void put16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

uint32_t gate_ip(const struct wl *w, const struct wl_sta *s) { return WL_CIC_IP + 1 + wl_sta_idx(w, s); }

int wl_port_ok(unsigned port) { return port >= 1 && port <= 65535 && port != 20 && port != 21 && port != 23; }

/* one app's network.conf: "port=N" lines, each a port of the CIC that a device may reach.  Added to PORTS (each once); returns the number of
 * the first line that is wrong, 0 = none: such a line is left out, the others count */
unsigned wl_ports_read(const char *t, uint16_t *ports, unsigned *n)
{
    unsigned line = 0, wrong = 0, i, v, k;
    while (*t) {
        line++; v = 0;
        if (!strncmp(t, "port=", 5) && t[5] >= '0' && t[5] <= '9') {
            for (k = 5; t[k] >= '0' && t[k] <= '9' && v < 100000; k++) v = v * 10 + t[k] - '0';
            while (t[k] == ' ' || t[k] == '\r') k++;
            if (t[k] && t[k] != '\n') v = 0;
            for (i = 0; i < *n && ports[i] != v; i++) ;
            if (!wl_port_ok(v) || (i == *n && *n == WL_NPORT)) { if (!wrong) wrong = line; } else if (i == *n) ports[(*n)++] = v;
        } else if (*t != '#' && *t != '\n' && *t != '\r' && !wrong) wrong = line;
        while (*t && *t++ != '\n') ;
    }
    return wrong;
}
void wl_ports(struct wl *w, const uint16_t *ports, unsigned n) { if (n > WL_NPORT) n = WL_NPORT; memcpy(w->ports, ports, n * sizeof *ports); w->nports = n; }      /* from the next packet on */

static int port_open(const struct wl *w, unsigned port)
{
    unsigned i;
    if (!wl_port_ok(port)) return 0;
    for (i = 0; i < w->nports; i++) if (w->ports[i] == port) return 1;
    return 0;
}

/* T: w->flow, or w->flow6: what was opened with one of the two counts for that one only */
struct wl_flow *flow_find(struct wl_flow *t, unsigned sta, unsigned proto, unsigned cic_port, unsigned sta_port)
{
    unsigned i;
    for (i = 0; i < WL_NFLOW; i++) {
        struct wl_flow *f = &t[i];
        if (f->used && f->sta == sta && f->proto == proto && f->cic_port == cic_port && f->sta_port == sta_port) return f;
    }
    return NULL;
}

void flow_note(struct wl_flow *t, unsigned sta, unsigned proto, unsigned cic_port, unsigned sta_port, uint32_t now)
{
    struct wl_flow *f = flow_find(t, sta, proto, cic_port, sta_port), *old = &t[0];
    unsigned i;

    if (!f) {
        for (i = 0; i < WL_NFLOW && !f; i++) {
            if (!t[i].used) f = &t[i];
            else if ((uint32_t)(now - t[i].t) > (uint32_t)(now - old->t)) old = &t[i];
        }
        if (!f) f = old;                                /* full: the one unused for the longest time goes */
        f->used = 1; f->sta = sta; f->proto = proto; f->cic_port = cic_port; f->sta_port = sta_port;
    }
    f->t = now;
}

static unsigned ip_sum(const uint8_t *p, unsigned n)
{
    uint32_t s = 0;
    for (; n > 1; p += 2, n -= 2) s += get16(p);
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return ~s & 0xffff;
}

/* another address in an IPv4 packet (at = 12: from, 16: to), with both of its check sums (RFC 1624); TCP only */
static void readdress(uint8_t *ip, unsigned at, uint32_t addr)
{
    unsigned i, k;
    uint8_t *sums[2];
    uint32_t s;

    sums[0] = ip + 10; sums[1] = ip + 20 + 16;
    for (k = 0; k < 2; k++) {
        s = ~get16(sums[k]) & 0xffff;
        for (i = 0; i < 2; i++) s += (~get16(ip + at + 2 * i) & 0xffff) + (addr >> (16 - 16 * i) & 0xffff);
        while (s >> 16) s = (s & 0xffff) + (s >> 16);
        put16(sums[k], ~s);
    }
    put32(ip + at, addr);
}

static void arp_reply(uint8_t *o, const uint8_t *to_mac, uint32_t to_ip, const uint8_t *is_mac, uint32_t is_ip)
{
    memcpy(o, to_mac, 6); memcpy(o + 6, is_mac, 6);
    memcpy(o + 12, "\x08\x06\x00\x01\x08\x00\x06\x04\x00\x02", 10);
    memcpy(o + 22, is_mac, 6); put32(o + 28, is_ip);
    memcpy(o + 32, to_mac, 6); put32(o + 38, to_ip);
    memset(o + 42, 0, 18);
}

/* DHCP from a device: p = the UDP data, n its length */
static void dhcp(struct wl *w, struct wl_sta *s, const uint8_t *p, unsigned n)
{
    uint8_t o[14 + 20 + 8 + 300], *b = o + 42, *q;
    unsigned i, type = 0, bcast, reply;
    uint32_t want = 0, server = 0, mine = gate_ip(w, s), to;

    if (n < 240 || p[0] != 1 || p[1] != 1 || p[2] != 6 || memcmp(p + 28, s->mac, 6) || get32(p + 236) != 0x63825363) return;
    for (i = 240; i < n; ) {
        unsigned opt = p[i], l;
        if (opt == 255) break;
        if (opt == 0) { i++; continue; }
        if (i + 2 > n) return;
        l = p[i + 1];
        if (i + 2 + l > n) return;
        if (opt == 53 && l == 1) type = p[i + 2];
        if (opt == 50 && l == 4) want = get32(p + i + 2);
        if (opt == 54 && l == 4) server = get32(p + i + 2);
        i += 2 + l;
    }
    if (type != 1 && type != 3 && type != 8) return;
    if (server && server != WL_CIC_IP) return;          /* it talks to another server */
    if (!want) want = get32(p + 12);
    bcast = (p[10] & 0x80) != 0;

    memset(o, 0, sizeof o);
    memcpy(o, s->mac, 6); memcpy(o + 6, w->bssid, 6); o[12] = 8; o[13] = 0;
    b[0] = 2; b[1] = 1; b[2] = 6;
    memcpy(b + 4, p + 4, 4);                            /* its number for this exchange */
    memcpy(b + 10, p + 10, 2);
    memcpy(b + 28, s->mac, 6);
    put32(b + 236, 0x63825363);
    reply = type == 1 ? 2 : type == 3 && want && want != mine ? 6 : 5;     /* offer; "no": not its own address; yes */
    q = b + 240;
    *q++ = 53; *q++ = 1; *q++ = reply;
    *q++ = 54; *q++ = 4; put32(q, WL_CIC_IP); q += 4;
    if (reply != 6) {
        if (type != 8) {                                /* not for one that only asks for the settings */
            put32(b + 16, mine);
            *q++ = 51; *q++ = 4; put32(q, 86400); q += 4;
            if (type == 3) s->has_ip = 1;
        }
        *q++ = 1; *q++ = 4; put32(q, 0xffffff00u); q += 4;
    }
    *q++ = 255;                                         /* no router, no DNS */
    to = type == 8 ? get32(p + 12) : reply == 6 || bcast ? 0xffffffffu : mine;
    if (type == 8 && to != mine) return;
    o[14] = 0x45; put16(o + 16, 20 + 8 + 300); o[22] = 64; o[23] = 17;
    put32(o + 26, WL_CIC_IP); put32(o + 30, to);
    put16(o + 24, ip_sum(o + 14, 20));
    put16(o + 34, 67); put16(o + 36, 68); put16(o + 38, 8 + 300);
    w->st.dhcp++;
    data_send(w, s, o, sizeof o);
}

void gate_up(struct wl *w, struct wl_sta *s, uint8_t *e, unsigned len, uint32_t now)
{
    unsigned type, tot, proto, sport, dport;
    const uint8_t *ip, *l4;
    uint8_t o[60];

    if (len < 14 || len > WL_ETH_MAX || s->state != WL_KEYED) goto drop;
    type = get16(e + 12);
    if (type == 0x0806) {
        if (len < 42 || memcmp(e + 14, "\x00\x01\x08\x00\x06\x04\x00\x01", 8)) goto drop;      /* a question only */
        if (memcmp(e + 22, s->mac, 6) || get32(e + 38) != WL_CIC_IP) goto drop;
        if (get32(e + 28) != gate_ip(w, s) && get32(e + 28) != 0) goto drop;
        arp_reply(o, s->mac, get32(e + 28), w->bssid, WL_CIC_IP);
        w->st.arp_answered++;
        data_send(w, s, o, 60);
        return;
    }
    if (type == 0x86dd) { gate6_up(w, s, e, len, now); return; }
    if (type != 0x0800 || len < 34) goto drop;
    ip = e + 14;
    if (ip[0] != 0x45) goto drop;                       /* version 4, no options */
    tot = get16(ip + 2);
    if (tot < 20 || 14 + tot > len) goto drop;
    if (get16(ip + 6) & 0x3fff) goto drop;              /* no pieces of packets */
    proto = ip[9];
    l4 = ip + 20; tot -= 20;
    if (proto == 17 && tot >= 8 && get16(l4) == 68 && get16(l4 + 2) == 67) {
        if (get32(ip + 12) != 0 && get32(ip + 12) != gate_ip(w, s)) goto drop;
        if (get32(ip + 16) != 0xffffffffu && get32(ip + 16) != WL_CIC_IP) goto drop;
        if (get16(l4 + 4) < 8 || get16(l4 + 4) > tot) goto drop;
        dhcp(w, s, l4 + 8, get16(l4 + 4) - 8);
        return;
    }
    if (memcmp(e, w->bssid, 6)) goto drop;
    if (get32(ip + 12) != gate_ip(w, s) || get32(ip + 16) != WL_CIC_IP) goto drop;
    if (proto == 1) {
        if (tot < 8 || (l4[0] != 8 && l4[0] != 0 && l4[0] != 3)) goto drop;
    } else if (proto == 6 || proto == 17) {
        if (tot < (proto == 6 ? 20u : 8u)) goto drop;
        if (proto == 6 && ((l4[12] >> 4) < 5 || (l4[12] >> 4) * 4u > tot)) goto drop;
        if (proto == 17 && (get16(l4 + 4) < 8 || get16(l4 + 4) > tot)) goto drop;
        sport = get16(l4); dport = get16(l4 + 2);
        if (!wl_port_ok(dport)) goto drop;
        if (!port_open(w, dport)) {
            struct wl_flow *f = flow_find(w->flow, wl_sta_idx(w, s), proto, dport, sport);
            if (!f) goto drop;
            f->t = now;
        }
        if (proto == 6 && dport == 22) readdress(e + 14, 16, WL_CABLE_IP);
    } else goto drop;
    w->st.up++; w->st.up_bytes += 20 + tot;
    w->ops.up(w, e, 14 + 20 + tot);                     /* without what came after the packet's own end */
    return;
drop:
    w->st.gate_up_drop++;
}

void gate_down(struct wl *w, const uint8_t *e, unsigned len, uint32_t now)
{
    unsigned type, tot, proto, idx;
    const uint8_t *ip;
    struct wl_sta *s;
    uint8_t o[60], c[WL_ETH_MAX];
    uint32_t dst;

    if (len < 14 || len > WL_ETH_MAX || memcmp(e + 6, w->bssid, 6)) goto drop;
    type = get16(e + 12);
    if (type == 0x0806) {
        if (len < 42 || memcmp(e + 14, "\x00\x01\x08\x00\x06\x04\x00\x01", 8) || get32(e + 28) != WL_CIC_IP) goto drop;
        idx = get32(e + 38) - (WL_CIC_IP + 1);
        if (idx >= WL_NSTA || w->sta[idx].state != WL_KEYED) goto drop;
        arp_reply(o, w->bssid, WL_CIC_IP, w->sta[idx].mac, get32(e + 38));
        w->st.arp_answered++;
        w->ops.up(w, o, 60);
        return;
    }
    if (type != 0x0800 || len < 34) goto drop;
    ip = e + 14;
    if ((ip[0] >> 4) != 4 || (ip[0] & 15) < 5) goto drop;
    tot = get16(ip + 2);
    if (tot < (ip[0] & 15) * 4u || 14 + tot > len) goto drop;
    if (get32(ip + 12) == WL_CABLE_IP && ip[0] == 0x45 && ip[9] == 6 && tot >= 40 && !(get16(ip + 6) & 0x3fff) && get16(ip + 20) == 22) {
        memcpy(c, e, 14 + tot);                         /* sshd's answer */
        readdress(c + 14, 12, WL_CIC_IP);
        e = c; ip = c + 14;
    }
    if (get32(ip + 12) != WL_CIC_IP) goto drop;         /* only the CIC's own packets, nothing it passes on for others */
    dst = get32(ip + 16);
    idx = dst - (WL_CIC_IP + 1);
    if (idx >= WL_NSTA) goto drop;
    s = &w->sta[idx];
    /* The device is the one that has this IP address, whatever hardware address the CIC wrote: its table can be out of
     * date when a place has a new holder.  data.c sends to the holder's address, with the holder's key. */
    if (s->state != WL_KEYED || (e[0] & 1)) goto drop;
    proto = ip[9];
    if (proto != 1 && proto != 6 && proto != 17) goto drop;
    if (proto != 1 && !(get16(ip + 6) & 0x1fff) && tot >= (ip[0] & 15) * 4u + 4)       /* the first piece has the ports */
        flow_note(w->flow, idx, proto, get16(ip + (ip[0] & 15) * 4), get16(ip + (ip[0] & 15) * 4 + 2), now);
    w->st.down++; w->st.down_bytes += tot;
    data_send(w, s, e, 14 + tot);
    return;
drop:
    w->st.gate_down_drop++;
}
