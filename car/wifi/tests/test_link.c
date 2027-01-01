/* test_link.c -- link.c on the Mac: cc -fsanitize=address,undefined test_link.c ../link.c   SPDX-License-Identifier: GPL-3.0-only */
#include "../link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static struct link L; static uint8_t E[4000], P[9000]; static size_t en, pn, longest; static int fails, checks;
static void tw(void *u, const uint8_t *e, size_t n) { (void)u; memcpy(E, e, n); en = n; }
static void tp(void *u, const uint8_t *b, size_t n) { (void)u; if (n > longest) longest = n; if (pn + n <= sizeof P) { memcpy(P + pn, b, n); pn += n; } }
static void ok(int c, const char *s) { checks++; if (!c) { fails++; printf("FAIL %s\n", s); } }
static uint16_t crc(const uint8_t *p, size_t n) { uint16_t f = 0xffff; while (n--) { f ^= *p++; for (int i = 0; i < 8; i++) f = f & 1 ? f >> 1 ^ 0x8408 : f >> 1; } return ~f; }
static void wrap(unsigned proto, const uint8_t *d, size_t n) {     /* pppd -> link, everything escaped */
    uint8_t r[2000], o[4100]; size_t k = 0; r[0] = 255; r[1] = 3; r[2] = proto >> 8; r[3] = proto; memcpy(r + 4, d, n); n += 4;
    uint16_t f = crc(r, n); r[n++] = f; r[n++] = f >> 8; o[k++] = 0x7e;
    for (size_t i = 0; i < n; i++) { if (r[i] < 32 || r[i] == 0x7d || r[i] == 0x7e) { o[k++] = 0x7d; o[k++] = r[i] ^ 32; } else o[k++] = r[i]; }
    o[k++] = 0x7e; for (size_t i = 0; i < k; i += 7) link_from_ppp(&L, o + i, k - i < 7 ? k - i : 7, 100);
}
static size_t unwrap(uint8_t *out) {                               /* the first frame of P */
    size_t i = 0, n = 0; while (i < pn && P[i] == 0x7e) i++;
    for (; i < pn && P[i] != 0x7e; i++) { if (P[i] == 0x7d) out[n++] = P[++i] ^ 32; else out[n++] = P[i]; }
    return n > 2 && crc(out, n - 2) == (out[n - 2] | out[n - 1] << 8) ? n - 2 : 0;
}
static unsigned s16(const uint8_t *p, size_t n, unsigned long s) { for (size_t i = 0; i < n; i++) s += i & 1 ? p[i] : p[i] << 8; while (s >> 16) s = (s & 65535) + (s >> 16); return s; }
static int good(const uint8_t *ip) { size_t l = ip[2] << 8 | ip[3]; if (s16(ip, 20, 0) != 65535) return 0; return ip[9] != 6 || s16(ip + 20, l - 20, s16(ip + 12, 8, 6 + l - 20)) == 65535; }
static size_t whole(uint8_t *out) {                                /* the IP packet of all the fragments in P */
    size_t i = 0, end = 0, have = 0; int frames = 0; uint8_t f[600];
    while (i < pn) { size_t n = 0; while (i < pn && P[i] == 0x7e) i++; if (i >= pn) break;
        for (; i < pn && P[i] != 0x7e; i++) { if (P[i] == 0x7d) f[n++] = P[++i] ^ 32; else f[n++] = P[i]; }
        if (n < 26 || crc(f, n - 2) != (f[n - 2] | f[n - 1] << 8) || s16(f + 4, 20, 0) != 65535) return 0;
        size_t l = (f[6] << 8 | f[7]) - 20, off = ((f[10] & 31) << 8 | f[11]) * 8; if (l + 26 != n) return 0;
        if (!frames++) memcpy(out, f + 4, 20);
        memcpy(out + 20 + off, f + 24, l); have += l; if (!(f[10] & 0x20)) end = off + l; }
    if (!end || have != end) return 0;
    out[2] = (end + 20) >> 8; out[3] = end + 20; out[6] = out[7] = out[10] = out[11] = 0; unsigned c = ~s16(out, 20, 0) & 65535; out[10] = c >> 8; out[11] = c; return end + 20;
}
static const uint8_t MAC[6] = {2, 1, 1, 1, 1, 1}, AP[6] = {2, 9, 9, 9, 9, 9};
static uint8_t F[1600];
static size_t pkt(uint8_t *p, const char *src, const char *dst, int proto, int sp, int dp, int flags, size_t data) {
    size_t l = 20 + (proto == 6 ? 20 : 8) + data; unsigned a[8]; memset(p, 0, l); p[0] = 0x45; p[2] = l >> 8; p[3] = l; p[8] = 64; p[9] = proto;
    sscanf(src, "%u.%u.%u.%u", a, a + 1, a + 2, a + 3); sscanf(dst, "%u.%u.%u.%u", a + 4, a + 5, a + 6, a + 7); for (int i = 0; i < 8; i++) p[12 + i] = a[i];
    uint8_t *t = p + 20; t[0] = sp >> 8; t[1] = sp; t[2] = dp >> 8; t[3] = dp; if (proto == 1) t[0] = 8, t[1] = 0;
    if (proto == 6) { t[12] = 0x50; t[13] = flags; }
    for (size_t i = 0; i < data; i++) t[(proto == 6 ? 20 : 8) + i] = i * 31;
    unsigned c = ~s16(p, 20, 0) & 65535; p[10] = c >> 8; p[11] = c;
    if (proto == 6) { c = ~s16(t, l - 20, s16(p + 12, 8, 6 + l - 20)) & 65535; t[16] = c >> 8; t[17] = c; }
    return l;
}
static void refix(uint8_t *p) { p[10] = p[11] = 0; unsigned c = ~s16(p, 20, 0) & 65535; p[10] = c >> 8; p[11] = c; }
static void wifi(size_t ipn) { memcpy(F, AP, 6); memcpy(F + 6, MAC, 6); F[12] = 8; F[13] = 0; pn = 0; link_from_wifi(&L, F, 14 + ipn, 100); }
static int passes(const char *s, const char *d, int pr, int sp, int dp, int fl) { wifi(pkt(F + 14, s, d, pr, sp, dp, fl, 11)); return pn != 0; }
#define ME "192.168.50.2"
#define IT "192.168.50.1"
/* ---- pppd's side of the negotiation ---- */
static int S[2], resets, rejected_auth, rejected_vj, vj, auth; static uint8_t ids[2];
static void preq(int k) {
    uint8_t q[40] = {1, ++ids[k], 0, 0}; size_t n = 4;
    if (!k) { memcpy(q + n, "\2\6\0\0\0\0\5\6\1\2\3\4\7\2\x08\2", 16); n += 16; if (auth) { memcpy(q + n, "\3\4\xc0\x23", 4); n += 4; } }
    else { if (vj) { memcpy(q + n, "\2\6\0\x2d\xf\1", 6); n += 6; } memcpy(q + n, "\3\6\xc0\xa8\x32\1", 6); n += 6; }
    q[3] = n; wrap(k ? 0x8021 : 0xc021, q, n);
}
static void pump(void) {                                           /* what the link sent -> pppd's state machine */
    for (int guard = 0; guard < 200; guard++) {
        size_t i = 0, e; while (i < pn && P[i] == 0x7e) i++;
        if (i >= pn) { pn = 0; return; }
        for (e = i; P[e] != 0x7e; e++) ;
        uint8_t f[2000]; size_t n = unwrap(f), rest = pn - e - 1; memmove(P, P + e + 1, rest); pn = rest;
        if (!n) continue;
        int k = f[2] == 0x80; uint8_t *c = f + 4;
        if (k && S[0] != 3) continue;
        if (c[0] == 1) { if (S[k] == 3) { resets++; S[k] = 0; if (!k) S[1] = 0; preq(k); } uint8_t a[64]; memcpy(a, c, c[3]); a[0] = 2; wrap(k ? 0x8021 : 0xc021, a, c[3]); S[k] |= 1; }
        else if (c[0] == 2 && c[1] == ids[k]) S[k] |= 2;
        else if (c[0] == 4) { if (k) { rejected_vj++; vj = 0; } else { rejected_auth++; auth = 0; } preq(k); }
        else continue;
        if (!k && S[0] == 3 && !S[1] && c[0] != 4) preq(1);
    }
}
static int link_up(int how) { S[0] = S[1] = 0; vj = auth = 1; pn = 0; if (how == 2) { link_ppp_tick(&L); pump(); } preq(0); pump(); for (int i = 0; i < 3 && L.ipcp_up != 3; i++) { link_ppp_tick(&L); if (!(S[0] & 2)) preq(0); else if (S[0] == 3 && !(S[1] & 2)) preq(1); pump(); } return L.ipcp_up == 3 && S[1] == 3; }
int main(void) {
    struct link_cfg c = {.nports = 2, .to_wifi = tw, .to_ppp = tp}; uint8_t b[4000]; size_t n;
    memcpy(c.mac, AP, 6); c.ports[0] = (struct link_port){22, 22022, {169, 254, 199, 99}}; c.ports[1] = (struct link_port){20080, 20080, {0}};
    link_init(&L, &c); link_client(&L, MAC);
    ok(!passes(ME, IT, 6, 5, 22, 2), "nothing passes before the PPP link is up");
    /* a pppd that, as the real one, starts over when it is asked again while the link is up */
    ok(link_up(0), "link up"); ok(resets == 0, "without starting over"); int before = resets; for (int i = 0; i < 5; i++) { link_ppp_tick(&L); pump(); } ok(L.ipcp_up == 3 && resets == before, "stays up");
    ok(link_up(1) && L.ipcp_up == 3, "up again when pppd starts over"); link_ppp_reset(&L); ok(link_up(1), "up with a new pppd"); link_ppp_reset(&L); resets = 0; ok(link_up(2) && resets == 0, "up when ours asks first, without starting over");
    const uint8_t ireq2[] = {1, 2, 0, 10, 3, 6, 192, 168, 50, 1};
    { static const uint8_t lq[] = {1, 9, 0, 4}, iq[] = {1, 9, 0, 10, 3, 6, 192, 168, 50, 1}; uint8_t a[20] = {2, 0, 0, 10, 2, 6}, i2[20] = {2, 0, 0, 10, 3, 6, 192, 168, 50, 2};
      link_ppp_reset(&L); link_ppp_tick(&L); a[1] = L.asked; wrap(0xc021, lq, 4); wrap(0xc021, a, 10); i2[1] = L.asked; wrap(0x8021, iq, 10); ok(L.asked == i2[1], "no second request when the requests cross"); wrap(0x8021, i2, 10); ok(L.ipcp_up == 3, "up when the requests cross"); }
    ok(rejected_auth && rejected_vj, "authentication and header compression rejected");
    pn = 0; wrap(0x80fd, ireq2, 10); unwrap(b); ok(b[4] == 8, "compression control protocol rejected");
    /* what may pass */
    ok(passes(ME, IT, 6, 5000, 22, 2), "ssh"); n = unwrap(b); ok(n > 4 && b[4 + 16] == 169 && b[4 + 22] == 22022 >> 8 && good(b + 4), "ssh goes to 169.254.199.99:22022, checksums right");
    ok(passes(ME, IT, 6, 5000, 20080, 2), "an app's port"); n = unwrap(b); ok(b[4 + 16] == 192 && good(b + 4), "and unchanged");
    ok(passes(ME, IT, 1, 0, 0, 0), "ping"); ok(passes(ME, IT, 6, 443, 50000, 0x12), "answer to a connection of the CIC"); ok(passes(ME, IT, 6, 443, 50000, 0x10), "its data");
    /* what must not */
    static const int bad[] = {21, 23, 80, 111, 7331, 10200, 22022, 65535};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) for (int f = 0; f < 256; f++) if ((f & 0x12) == 2 || !(f & 0x14)) ok(!passes(ME, IT, 6, 5000, bad[i], f), "a new connection to a closed port");
    ok(!passes(ME, "169.254.199.99", 6, 5000, 22, 2), "the cable address"); ok(!passes(ME, "169.254.199.99", 6, 5000, 23, 2), "telnet at the cable address"); ok(!passes(ME, "160.48.199.38", 6, 5000, 22, 2), "the car's network");
    ok(!passes(ME, "160.48.199.38", 1, 0, 0, 0), "ping into the car's network"); ok(!passes("192.168.50.9", IT, 6, 5000, 22, 2), "a foreign source"); ok(!passes("127.0.0.1", IT, 6, 5000, 22, 2), "loopback source");
    ok(!passes(ME, IT, 17, 5000, 53, 0), "UDP nobody asked for"); ok(!passes(ME, "255.255.255.255", 17, 5000, 53, 0), "broadcast"); ok(!passes(ME, IT, 47, 0, 0, 0), "another protocol");
    n = pkt(F + 14, ME, IT, 6, 5000, 22, 2, 0); F[14 + 6] = 0x20; refix(F + 14); wifi(n); ok(!pn, "first fragment"); F[14 + 6] = 0; F[14 + 7] = 1; refix(F + 14); wifi(n); ok(!pn, "later fragment");
    n = pkt(F + 14, ME, IT, 6, 5000, 22, 2, 4); F[14] = 0x46; refix(F + 14); wifi(n); ok(!pn, "IP options");
    n = pkt(F + 14, ME, IT, 6, 5000, 22, 2, 0); memcpy(F, AP, 6); memcpy(F + 6, AP, 6); F[12] = 8; pn = 0; link_from_wifi(&L, F, 14 + n, 100); ok(!pn, "another sender");
    n = pkt(F + 14, ME, IT, 6, 5000, 22, 2, 0); F[14 + 3] = 38; refix(F + 14); wifi(n); ok(!pn, "TCP header cut off");
    /* back */
    n = pkt(b, "169.254.199.99", ME, 6, 22022, 5000, 0x12, 9); en = 0; wrap(0x21, b, n); ok(en == n + 14 && !memcmp(E, MAC, 6) && E[14 + 12] == 192 && E[14 + 21] == 22 && good(E + 14), "ssh's answer comes from 192.168.50.1:22");
    n = pkt(b, "169.254.199.99", "192.168.50.9", 6, 22022, 5000, 0x12, 0); en = 0; wrap(0x21, b, n); ok(!en, "only to the client");
    n = pkt(b, IT, ME, 17, 40000, 53, 0, 5); wrap(0x21, b, n); ok(passes(ME, IT, 17, 53, 40000, 0), "UDP answer"); ok(!passes(ME, IT, 17, 54, 40000, 0), "UDP from another port");
    wifi(pkt(F + 14, ME, IT, 17, 53, 40000, 0, 5)); pn = 0; link_from_wifi(&L, F, 14 + 33, 170); ok(!pn, "UDP answer after a minute");
    n = pkt(b, "169.254.199.99", ME, 6, 22022, 5000, 0x18, 1460); en = 0; wrap(0x21, b, n); ok(en == 1514 && good(E + 14), "a full-size packet out");
    wifi(pkt(F + 14, ME, IT, 6, 5000, 22, 0x18, 1460)); n = whole(b); ok(n == 1500 && good(b), "a full-size packet in, in fragments");
    for (int len = 0; len <= 1460; len += 7) { size_t k = pkt(F + 14, ME, IT, 6, 5000, 22, 0x18, len); wifi(k); ok(whole(b) == k && good(b), "every length"); }
    for (int c = 0x7d; c <= 0x7e; c++) { size_t k = pkt(F + 14, ME, IT, 6, 5000, 22, 0x18, 1460); memset(F + 54, c, 1460); F[14 + 36] = F[14 + 37] = 0; unsigned s = ~s16(F + 34, 1480, s16(F + 26, 8, 6 + 1480)) & 65535; F[50] = s >> 8; F[51] = s; wifi(k); ok(whole(b) == k && good(b), "only bytes to escape"); }
    /* ARP, DHCP */
    memset(F, 0, 42); memcpy(F, "\377\377\377\377\377\377", 6); memcpy(F + 6, MAC, 6); memcpy(F + 12, "\x08\x06\0\1\x08\0\6\4\0\1", 10); memcpy(F + 22, MAC, 6); memcpy(F + 28, "\xc0\xa8\x32\2", 4); memcpy(F + 38, "\xc0\xa8\x32\1", 4);
    en = 0; link_from_wifi(&L, F, 42, 100); ok(en == 42 && E[21] == 2 && !memcmp(E + 22, AP, 6) && E[31] == 1 && !memcmp(E + 32, MAC, 6) && E[41] == 2, "ARP answered"); F[41] = 7; en = 0; link_from_wifi(&L, F, 42, 100); ok(!en, "ARP for others is not");
    en = 0; link_keepalive(&L); ok(en == 42 && !memcmp(E, MAC, 6) && E[21] == 1 && E[41] == 2, "asks whether the client is there"); link_client(&L, 0); en = 0; link_keepalive(&L); ok(!en, "nobody to ask"); link_client(&L, MAC);
    n = pkt(F + 14, "0.0.0.0", "255.255.255.255", 17, 68, 67, 0, 260); uint8_t *d = F + 42; memset(d, 0, 260); d[0] = d[1] = 1; d[2] = 6; memcpy(d + 28, MAC, 6); memcpy(d + 236, "\x63\x82\x53\x63\x35\1\1\xff", 8);
    en = 0; wifi(n); ok(en == 342 && E[42 + 19] == 2 && E[42 + 242] == 2 && good(E + 14), "DHCP offer"); d[242] = 3; memcpy(d + 243, "\x32\4\xc0\xa8\x32\2\xff", 7); en = 0; wifi(n); ok(en && E[42 + 242] == 5, "DHCP address given");
    d[248] = 9; en = 0; wifi(n); ok(en && E[42 + 242] == 6, "another address refused"); ok(!pn, "DHCP never reaches the CIC");
    /* noise must not crash it (run with the sanitizers) */
    srand(1); for (int i = 0; i < 400000; i++) { n = rand() % 120; for (size_t k = 0; k < n; k++) b[k] = rand(); if (i & 1) link_from_ppp(&L, b, n, i); else { if (n > 40) { memcpy(b, F, 14 + rand() % 26); } link_from_wifi(&L, b, n, i); } if (i % 5000 == 0) link_client(&L, MAC); pn = 0; }
    for (int i = 0; i < 100000; i++) { n = 4 + rand() % 60; for (size_t k = 0; k < n; k++) b[k] = rand() % 12; wrap(i & 1 ? 0xc021 : 0x8021, b, n); pn = 0; }
    ok(longest <= 256, "no frame longer than the pty takes");
    printf("%d checks, %d failed\n", checks, fails); return fails != 0;
}
