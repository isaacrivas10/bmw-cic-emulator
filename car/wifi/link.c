/* link.c -- see link.h.  Addresses are fixed: the CIC 192.168.50.1, the client 192.168.50.2.
 * The filter: from the client only ARP and DHCP (answered here), ping, TCP connections to the ports of wifi.conf, and answers to what the
 * CIC itself opened.  Everything else is dropped before it reaches the CIC: telnet, FTP, the car's other networks (the CIC forwards IP),
 * fragments, IP options, IPv6.
 * To the CIC a frame is at most FRAME_MAX bytes on the pty: devc-pty holds 256 there, and BMW's PPP module reads only when a whole frame has
 * come, so a longer one would block the line for good.  Larger packets go as IP fragments.
 * SPDX-License-Identifier: GPL-3.0-only */
#include "link.h"
#include <string.h>

static const uint8_t CIC[4] = {192, 168, 50, 1}, CLIENT[4] = {192, 168, 50, 2}, BCAST[6] = {255, 255, 255, 255, 255, 255};
static unsigned g16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void p16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }

/* ---- checksums ---- */
static uint32_t sum(const uint8_t *p, size_t n, uint32_t s) {
    for (; n > 1; n -= 2, p += 2) s += g16(p);
    return n ? s + (p[0] << 8) : s;
}
static unsigned fold(uint32_t s) { while (s >> 16) s = (s & 0xffff) + (s >> 16); return ~s & 0xffff; }
/* RFC 1624: the checksum at c after n bytes changed from a to b */
static void fix(uint8_t *c, const uint8_t *a, const uint8_t *b, size_t n) {
    uint32_t s = ~g16(c) & 0xffff;
    for (size_t i = 0; i < n; i += 2) s += (~g16(a + i) & 0xffff) + g16(b + i);
    p16(c, fold(s));
}
static void change(uint8_t *at, const uint8_t *to, size_t n, uint8_t *c1, uint8_t *c2) {
    if (c1) fix(c1, at, to, n);
    if (c2) fix(c2, at, to, n);
    memcpy(at, to, n);
}

/* ---- PPP frames (RFC 1662) ---- */
static uint16_t fcstab[256];
static uint16_t fcs(const uint8_t *p, size_t n) {
    uint16_t f = 0xffff;
    while (n--) f = f >> 8 ^ fcstab[(f ^ *p++) & 255];
    return ~f;
}
#define FRAME_MAX 250
static int ppp_send(struct link *l, unsigned proto, const uint8_t *d, size_t n) {          /* 0: too long */
    uint8_t r[FRAME_MAX + 8], o[2 * FRAME_MAX + 20]; size_t k = 0;
    if (n > FRAME_MAX - 8) return 0;
    uint32_t map = proto == 0xc021 ? 0xffffffffu : l->accm;
    r[0] = 0xff; r[1] = 3; p16(r + 2, proto); memcpy(r + 4, d, n); n += 4;
    uint16_t f = fcs(r, n); r[n++] = f; r[n++] = f >> 8;
    o[k++] = 0x7e;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = r[i];
        if (c == 0x7d || c == 0x7e || (c < 32 && map >> c & 1)) { o[k++] = 0x7d; c ^= 0x20; }
        o[k++] = c;
    }
    o[k++] = 0x7e;
    if (k > FRAME_MAX) return 0;
    l->cfg.to_ppp(l->cfg.user, o, k);
    return 1;
}
static void ip_send(struct link *l, const uint8_t *ip, size_t len) {        /* whole (20-byte header, no fragment), or in fragments */
    uint8_t f[FRAME_MAX]; size_t at = 0, left = len - 20;
    if (ppp_send(l, 0x21, ip, len)) return;
    memcpy(f, ip, 20);
    while (left) {
        size_t k = left < 216 ? left : 216;
        for (;; k = (k - 1) & ~7u) {                   /* shorter while escaping makes it too long; 96 bytes always fit */
            p16(f + 2, k + 20); p16(f + 6, at >> 3 | (k < left ? 0x2000 : 0)); p16(f + 10, 0); p16(f + 10, fold(sum(f, 20, 0)));
            memcpy(f + 20, ip + 20 + at, k);
            if (ppp_send(l, 0x21, f, k + 20)) break;
        }
        at += k; left -= k;
    }
}
static void ask(struct link *l, unsigned proto) {
    uint8_t b[16] = {1, ++l->id, 0, 0}; size_t n = 4;
    l->asked = l->id; l->out = proto;
    if (proto == 0xc021) { static const uint8_t accm0[6] = {2, 6, 0, 0, 0, 0}; memcpy(b + n, accm0, 6); n += 6; }
    else { b[n] = 3; b[n + 1] = 6; memcpy(b + n + 2, CLIENT, 4); n += 6; }
    p16(b + 2, n); ppp_send(l, proto, b, n);
}
static void to_client(struct link *l, uint8_t *ip, size_t n, uint32_t now);
/* Each side's request must be acknowledged by the other; asking again after that would make pppd start over. */
enum { WE = 1, IT = 2, BOTH = 3 };
static void agreed(struct link *l, unsigned proto, int *state, int who) {
    int was = *state; *state |= who;
    if (who == WE && !(was & IT) && l->out != proto) ask(l, proto);     /* not while a request of ours is on its way */
    if (was == BOTH || *state != BOTH) return;
    if (proto == 0xc021) ask(l, 0x8021); else l->st.ppp_up++;
}
static void control(struct link *l, unsigned proto, const uint8_t *r, size_t n) {
    uint8_t j[PPP_MAX]; size_t len, k = 4;
    if (n < 4 || (len = g16(r + 2)) < 4 || len > n) return;
    if (r[0] == 1) {                                   /* its request: take what we know, reject the rest */
        uint32_t map = 0xffffffffu;
        if (proto == 0xc021 && l->lcp_up == BOTH) l->lcp_up = l->ipcp_up = l->out = 0;     /* it starts over */
        else if (proto == 0x8021 && l->lcp_up != BOTH) return;
        else if (proto == 0x8021 && l->ipcp_up == BOTH) l->ipcp_up = l->out = 0;
        for (size_t i = 4; i + 1 < len; i += r[i + 1]) {
            unsigned o = r[i], ol = r[i + 1];
            if (ol < 2 || i + ol > len) return;
            int ok = proto == 0xc021 ? o == 1 || (o == 2 && ol == 6) || o == 5 || o == 7 || o == 8 : o == 3;
            if (!ok) { memcpy(j + k, r + i, ol); k += ol; }
            else if (proto == 0xc021 && o == 2) map = (uint32_t)r[i + 2] << 24 | r[i + 3] << 16 | r[i + 4] << 8 | r[i + 5];
        }
        if (k > 4) { j[0] = 4; j[1] = r[1]; p16(j + 2, k); ppp_send(l, proto, j, k); return; }
        memcpy(j, r, len); j[0] = 2; if (!ppp_send(l, proto, j, len)) return;
        if (proto == 0xc021) { l->accm = map; agreed(l, proto, &l->lcp_up, WE); } else agreed(l, proto, &l->ipcp_up, WE);
    } else if (r[0] == 2 && r[1] == l->asked) {
        if (proto == 0xc021) agreed(l, proto, &l->lcp_up, IT);
        else if (l->lcp_up == BOTH) agreed(l, proto, &l->ipcp_up, IT);
    } else if (r[0] == 5) {                            /* it ends the link */
        memcpy(j, r, 4); j[0] = 6; p16(j + 2, 4); ppp_send(l, proto, j, 4); l->ipcp_up = l->out = 0; if (proto == 0xc021) l->lcp_up = 0;
    } else if (r[0] == 9 && proto == 0xc021 && len >= 8) {
        memcpy(j, r, len); j[0] = 10; memset(j + 4, 0, 4); ppp_send(l, proto, j, len);
    }
}
static void ppp_frame(struct link *l, uint8_t *r, size_t n, uint32_t now) {
    unsigned p;
    if (n < 5 || fcs(r, n - 2) != (r[n - 2] | r[n - 1] << 8)) { l->st.bad_frames++; return; }
    n -= 2;
    if (r[0] == 0xff && r[1] == 3) { r += 2; n -= 2; }
    if (n && r[0] & 1) { p = r[0]; r++; n--; } else if (n >= 2) { p = g16(r); r += 2; n -= 2; } else return;
    if (p == 0xc021 || p == 0x8021) control(l, p, r, n);
    else if (p == 0x21) to_client(l, r, n, now);
    else {                                             /* protocol reject */
        uint8_t j[70]; size_t k = n > 48 ? 48 : n;
        j[0] = 8; j[1] = ++l->id; p16(j + 2, k + 6); p16(j + 4, p); memcpy(j + 6, r, k); ppp_send(l, 0xc021, j, k + 6);
    }
}
void link_from_ppp(struct link *l, const uint8_t *b, size_t n, uint32_t now) {
    for (; n--; b++) {
        if (*b == 0x7e) { if (l->rxn && !l->skip) ppp_frame(l, l->rx, l->rxn, now); l->rxn = l->esc = l->skip = 0; }
        else if (*b == 0x7d) l->esc = 1;
        else if (l->rxn >= sizeof l->rx) l->skip = 1;
        else { l->rx[l->rxn++] = l->esc ? *b ^ 0x20 : *b; l->esc = 0; }
    }
}
void link_ppp_reset(struct link *l) { l->lcp_up = l->ipcp_up = l->out = 0; l->rxn = l->esc = l->skip = 0; l->accm = 0xffffffffu; }
void link_ppp_tick(struct link *l) { if (!(l->lcp_up & IT)) ask(l, 0xc021); else if (l->lcp_up == BOTH && !(l->ipcp_up & IT)) ask(l, 0x8021); }

/* ---- Ethernet of the client ---- */
static void eth_send(struct link *l, const uint8_t *dst, unsigned type, const uint8_t *d, size_t n) {
    uint8_t f[14 + PPP_MAX];
    if (n > PPP_MAX) return;
    memcpy(f, dst, 6); memcpy(f + 6, l->cfg.mac, 6); p16(f + 12, type); memcpy(f + 14, d, n);
    l->cfg.to_wifi(l->cfg.user, f, n + 14);
}
static void to_client(struct link *l, uint8_t *ip, size_t n, uint32_t now) {
    size_t len;
    if (!l->have_client || n < 20 || ip[0] != 0x45 || (len = g16(ip + 2)) > n || len < 20 || memcmp(ip + 16, CLIENT, 4)) return;
    uint8_t *t = ip + 20; int first = !(g16(ip + 6) & 0x1fff);
    if (ip[9] == 6 && first && len >= 40) {            /* the answers of a passed-on port come from 192.168.50.1 again */
        for (int i = 0; i < l->cfg.nports; i++) {
            const struct link_port *p = &l->cfg.ports[i]; uint8_t q[2];
            if (g16(t) != p->to || memcmp(ip + 12, p->ip, 4)) continue;
            p16(q, p->port); change(t, q, 2, t + 16, 0); change(ip + 12, CIC, 4, ip + 10, t + 16); break;
        }
    } else if (ip[9] == 17 && first && len >= 28) {    /* remembered, so that the answer may come back */
        int at = 0;
        for (int i = 0; i < LINK_FLOWS; i++) {
            if (!memcmp(l->udp[i].ip, ip + 16, 4) && l->udp[i].lport == g16(t) && l->udp[i].rport == g16(t + 2)) { at = i; break; }
            if (l->udp[i].at < l->udp[at].at) at = i;
        }
        memcpy(l->udp[at].ip, ip + 16, 4); l->udp[at].lport = g16(t); l->udp[at].rport = g16(t + 2); l->udp[at].at = now + 1;
    }
    l->st.to_client++; eth_send(l, l->client, 0x0800, ip, len);
}
static void arp(struct link *l, const uint8_t *a, size_t n) {
    uint8_t r[28];
    if (n < 28 || g16(a) != 1 || g16(a + 2) != 0x0800 || g16(a + 6) != 1 || memcmp(a + 24, CIC, 4)) return;
    memcpy(r, a, 8); r[7] = 2; memcpy(r + 8, l->cfg.mac, 6); memcpy(r + 14, CIC, 4); memcpy(r + 18, a + 8, 10);
    eth_send(l, l->client, 0x0806, r, 28);
}
void link_keepalive(struct link *l) {                  /* an ARP request: every device answers it, also asleep */
    uint8_t r[28] = {0, 1, 8, 0, 6, 4, 0, 1};
    if (!l->have_client) return;
    memcpy(r + 8, l->cfg.mac, 6); memcpy(r + 14, CIC, 4); memcpy(r + 24, CLIENT, 4);
    eth_send(l, l->client, 0x0806, r, 28);
}
static void dhcp(struct link *l, const uint8_t *q, size_t n) {      /* the one address; no router and no DNS: the client keeps its internet */
    static const uint8_t magic[4] = {99, 130, 83, 99};
    uint8_t p[28 + 300], *r = p + 28, *o; unsigned type = 0, rep; const uint8_t *want = 0;
    if (n < 240 || q[0] != 1 || q[1] != 1 || q[2] != 6 || memcmp(q + 236, magic, 4) || memcmp(q + 28, l->client, 6)) return;
    for (size_t i = 240; i < n && q[i] != 255;) {
        if (!q[i]) { i++; continue; }
        if (i + 1 >= n || i + 2 + q[i + 1] > n) break;
        if (q[i] == 53 && q[i + 1] == 1) type = q[i + 2];
        if (q[i] == 50 && q[i + 1] == 4) want = q + i + 2;
        if (q[i] == 54 && q[i + 1] == 4 && memcmp(q + i + 2, CIC, 4)) return;
        i += 2 + q[i + 1];
    }
    if (type == 3 && !want && g16(q + 12) + g16(q + 14)) want = q + 12;
    if (type == 1) rep = 2; else if (type == 3) rep = want && memcmp(want, CLIENT, 4) ? 6 : 5; else if (type == 8) rep = 5; else return;
    memset(p, 0, sizeof p);
    r[0] = 2; r[1] = 1; r[2] = 6; memcpy(r + 4, q + 4, 4); memcpy(r + 10, q + 10, 2);
    if (rep != 6) memcpy(r + (type == 8 ? 12 : 16), type == 8 ? q + 12 : CLIENT, 4);
    memcpy(r + 20, CIC, 4); memcpy(r + 28, q + 28, 16); memcpy(r + 236, magic, 4);
    o = r + 240; *o++ = 53; *o++ = 1; *o++ = rep; *o++ = 54; *o++ = 4; memcpy(o, CIC, 4); o += 4;
    if (rep != 6) {
        static const uint8_t mask[6] = {1, 4, 255, 255, 255, 0}, lease[6] = {51, 4, 0, 1, 0x51, 0x80};
        memcpy(o, mask, 6); o += 6;
        if (type != 8) { memcpy(o, lease, 6); o += 6; }
    }
    *o = 255;
    p[0] = 0x45; p16(p + 2, sizeof p); p[8] = 64; p[9] = 17; memcpy(p + 12, CIC, 4); memset(p + 16, 255, 4);
    p16(p + 10, fold(sum(p, 20, 0)));
    p16(p + 20, 67); p16(p + 22, 68); p16(p + 24, sizeof p - 20);   /* no UDP checksum */
    if (rep == 5 && type == 3) l->st.leases++;
    eth_send(l, BCAST, 0x0800, p, sizeof p);
}
static int allowed(struct link *l, uint8_t *ip, size_t len, uint32_t now) {
    uint8_t *t = ip + 20;
    if (memcmp(ip + 12, CLIENT, 4) || memcmp(ip + 16, CIC, 4) || g16(ip + 6) & 0x3fff) return 0;
    if (ip[9] == 1) return len >= 28 && (t[0] == 8 || t[0] == 0 || t[0] == 3);
    if (ip[9] == 6) {
        if (len < 40) return 0;
        for (int i = 0; i < l->cfg.nports; i++) {
            const struct link_port *p = &l->cfg.ports[i]; uint8_t q[2];
            if (g16(t + 2) != p->port) continue;
            p16(q, p->to); change(t + 2, q, 2, t + 16, 0); change(ip + 16, p->ip, 4, ip + 10, t + 16);
            return 1;
        }
        return (t[13] & 0x12) != 0x02 && t[13] & 0x14;  /* no new connection; ACK or RST: an answer to one the CIC opened */
    }
    if (ip[9] == 17 && len >= 28)
        for (int i = 0; i < LINK_FLOWS; i++)
            if (l->udp[i].at && now < l->udp[i].at + 60 && l->udp[i].lport == g16(t + 2) && l->udp[i].rport == g16(t)) return 1;
    return 0;
}
void link_from_wifi(struct link *l, const uint8_t *f, size_t n, uint32_t now) {
    uint8_t ip[PPP_MAX]; size_t len;
    if (!l->have_client || n < 14 || memcmp(f + 6, l->client, 6)) return;
    unsigned type = g16(f + 12); f += 14; n -= 14;
    if (type == 0x0806) { arp(l, f, n); return; }
    if (type != 0x0800 || n < 20 || f[0] != 0x45 || (len = g16(f + 2)) > n || len < 20 || len > 1500 || fold(sum(f, 20, 0))) return;
    if (f[9] == 17 && !(g16(f + 6) & 0x3fff) && len >= 28 && g16(f + 22) == 67) { dhcp(l, f + 28, len - 28); return; }
    memcpy(ip, f, len);
    if (!allowed(l, ip, len, now)) { l->st.blocked++; l->st.last_proto = ip[9]; l->st.last_blocked = len >= 24 ? g16(ip + 22) : 0; return; }
    if (l->ipcp_up != BOTH) return;
    l->st.to_cic++; ip_send(l, ip, len);
}
void link_client(struct link *l, const uint8_t *mac) {
    l->have_client = mac != 0;
    if (mac) memcpy(l->client, mac, 6);
    memset(l->udp, 0, sizeof l->udp);
}
void link_init(struct link *l, const struct link_cfg *cfg) {
    memset(l, 0, sizeof *l); l->cfg = *cfg; l->accm = 0xffffffffu;
    for (int i = 0; i < 256; i++) { uint16_t f = i; for (int b = 0; b < 8; b++) f = f & 1 ? f >> 1 ^ 0x8408 : f >> 1; fcstab[i] = f; }
    for (int i = 0; i < l->cfg.nports; i++) if (!memcmp(l->cfg.ports[i].ip, "\0\0\0", 4)) memcpy(l->cfg.ports[i].ip, CIC, 4);
}
