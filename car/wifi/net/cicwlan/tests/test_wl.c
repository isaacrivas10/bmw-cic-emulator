/* test_wl.c -- the access point's logic on the Mac, under the address and undefined-behaviour sanitizers (tests/host.sh).
 * A "phone" here is a second, separate writing of the device's side of the handshake; the frames between the two are
 * the real ones, byte for byte.  Each block of main() is one case; a failed check prints its line. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mbedtls/md.h>
#include <mbedtls/nist_kw.h>
#include "../wl.h"

static int fails, checks;
#define OK(c) do { checks++; if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define CASE(s) printf("  %s\n", s)

static struct wl W;
static uint8_t air[256][WL_AIR_MAX], up[256][WL_ETH_MAX], bcn[128];
static unsigned airlen[256], nair, uplen[256], nup, bcnlen, nbcn;
static uint32_t rngstate = 12345, T = 1000;

static void op_air(struct wl *w, const uint8_t *f, unsigned len) { (void)w; OK(len <= WL_AIR_MAX); if (nair < 256 && len <= WL_AIR_MAX) { memcpy(air[nair], f, len); airlen[nair++] = len; } }
static void op_up(struct wl *w, const uint8_t *f, unsigned len) { (void)w; OK(len >= 14 && len <= WL_ETH_MAX); if (nup < 256 && len <= WL_ETH_MAX) { memcpy(up[nup], f, len); uplen[nup++] = len; } }
static void op_bcn(struct wl *w, const uint8_t *f, unsigned len) { (void)w; OK(len <= sizeof bcn); memcpy(bcn, f, len); bcnlen = len; nbcn++; }
static void op_rng(struct wl *w, uint8_t *o, unsigned len) { (void)w; while (len--) { rngstate = rngstate * 1664525u + 1013904223u; *o++ = rngstate >> 24; } }
/* everything runs twice: we encrypt; and a pretend chip does it (HW), as the real one: it finds the key by the other side's address, adds the check
 * value, drops what is forged, and hands over what it has opened with packet number and check value still in it */
static int HW, keys; static struct { uint8_t mac[6], tk[16]; int on; } CAM[WL_NSTA];
static int op_key(struct wl *w, unsigned nr, const uint8_t *mac, const uint8_t *tk) { (void)w; if (!HW) return -1; OK(nr < WL_NSTA && tk); memcpy(CAM[nr].mac, mac, 6); memcpy(CAM[nr].tk, tk, 16); CAM[nr].on = 1; keys++; return 0; }
static int cam(const uint8_t *mac) { int i; for (i = 0; i < WL_NSTA; i++) if (CAM[i].on && !memcmp(CAM[i].mac, mac, 6)) return i; return -1; }
static void op_air2(struct wl *w, const uint8_t *f, unsigned len, int seal)
{
    uint8_t b[WL_AIR_MAX]; const uint8_t *q = f + 24; int k, r;
    if (!seal) { op_air(w, f, len); return; }
    OK(HW && f[0] == 0x08 && (f[1] & 0x40) && len > 32 && q[2] == 0 && q[3] == 0x20 && (k = cam(f + 4)) >= 0); if ((k = cam(f + 4)) < 0) return;
    memcpy(b, f, 24); memcpy(b + 24, f + 32, len - 32);
    r = ccmp_encrypt(CAM[k].tk, q[0] | (uint64_t)q[1] << 8 | (uint64_t)q[4] << 16 | (uint64_t)q[5] << 24 | (uint64_t)q[6] << 32 | (uint64_t)q[7] << 40, b, 24, len - 8, sizeof b);
    OK(r == (int)len + 8 && !memcmp(b, f, 32)); op_air(w, b, r);
}
static uint8_t up6[256][WL_ETH_MAX]; static unsigned up6len[256], nup6;
static void op_up6(struct wl *w, const uint8_t *f, unsigned len) { (void)w; OK(len >= 14 && len <= WL_ETH_MAX); if (nup6 < 256 && len <= WL_ETH_MAX) { memcpy(up6[nup6], f, len); up6len[nup6++] = len; } }
static const struct wl_ops OPS = { op_air2, op_up, op_up6, op_bcn, op_rng, op_key };
static void sim_rx(struct wl *w, const uint8_t *f, unsigned len, uint32_t now)
{
    uint8_t b[WL_AIR_MAX]; unsigned hdr = 24; int k, r; uint64_t pn;
    if (len <= WL_AIR_MAX && len >= 24 && (f[0] & 0x0c) == 0x08 && !(f[0] & 0x43) && (f[1] & 0x40) && !(f[1] & 0x04) && (k = cam(f + 10)) >= 0) {
        if (f[0] & 0x80) hdr += f[1] & 0x80 ? 6 : 2;
        if (len >= hdr + 16) {
            memcpy(b, f, len);
            if ((r = ccmp_decrypt(CAM[k].tk, b, hdr, len, &pn)) < 0) { struct wl_sta *s = sta_find(w, f + 10); if (s) s->t_heard = now; w->st.rx_mic_bad++; return; }
            memmove(b + hdr + 8, b + hdr, r - hdr); memcpy(b, f, hdr + 8); memset(b + len - 8, 0xee, 8);
            wl_rx_opened(w, b, len, now); return;
        }
    }
    wl_rx(w, f, len, now);
}
#define wl_rx sim_rx
static void clr(void) { nair = nup = nup6 = 0; }
static void tick_to(uint32_t t) { while (T < t) { T += 100; wl_tick(&W, T); } }

static const uint8_t BSSID[6] = { 0x02, 0x43, 0x49, 0x43, 0x00, 0x01 }, BC[6] = { 255, 255, 255, 255, 255, 255 };
static uint8_t PMK[32], PMK_WRONG[32];
static const uint16_t PORTS[] = { 22, 20080 };
static void fresh(void) { memset(CAM, 0, sizeof CAM); OK(wl_init(&W, &OPS, "test net", PMK, BSSID, 36, PORTS, 2) == 0); clr(); T = 1000; }

static void hex(uint8_t *o, const char *s) { unsigned v; while (*s && sscanf(s, "%2x", &v) == 1) { *o++ = v; s += 2; } }

/* ---- a phone ---------------------------------------------------------------------------------------------------- */
struct phone {
    uint8_t mac[6], snonce[32], anonce[32], kck[16], kek[16], tk[16], gtk[16], pmk[32];
    uint64_t pn, rpn, replay;
    unsigned seq, idx;
};
static const uint8_t RSN[] = { 48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 2, 0, 0 };

static void ph_init(struct phone *p, unsigned n) { memset(p, 0, sizeof *p); p->mac[0] = 0x02; p->mac[1] = 0xaa; p->mac[5] = n; memset(p->snonce, 0x50 + n, 32); memcpy(p->pmk, PMK, 32); }

static void ph_mgmt(struct phone *p, unsigned sub, const uint8_t *body, unsigned n)
{
    uint8_t f[300];
    f[0] = sub; f[1] = 0; f[2] = f[3] = 0;
    memcpy(f + 4, BSSID, 6); memcpy(f + 10, p->mac, 6); memcpy(f + 16, BSSID, 6); f[22] = f[23] = 0;
    memcpy(f + 24, body, n);
    wl_rx(&W, f, 24 + n, T);
}
static unsigned assoc_body(uint8_t *b, const uint8_t *rsn, unsigned rsnlen)
{
    unsigned n = 0;
    b[n++] = 0x11; b[n++] = 0; b[n++] = 10; b[n++] = 0;
    b[n++] = 0; b[n++] = 8; memcpy(b + n, "test net", 8); n += 8;
    b[n++] = 1; b[n++] = 1; b[n++] = 0x8c;
    memcpy(b + n, rsn, rsnlen); n += rsnlen;
    return n;
}
static void ph_auth(struct phone *p) { static const uint8_t b[6] = { 0, 0, 1, 0, 0, 0 }; ph_mgmt(p, 0xb0, b, 6); }
static void ph_assoc(struct phone *p) { uint8_t b[80]; ph_mgmt(p, 0x00, b, assoc_body(b, RSN, sizeof RSN)); }

/* the last frame on the air for this phone of the given kind (first byte), or NULL */
static const uint8_t *ph_last(struct phone *p, unsigned fc0, unsigned *len)
{
    int i;
    for (i = (int)nair - 1; i >= 0; i--)
        if (air[i][0] == fc0 && !memcmp(air[i] + 4, p->mac, 6)) { *len = airlen[i]; return air[i]; }
    return NULL;
}
static unsigned ph_status(struct phone *p, unsigned fc0, unsigned off) { unsigned n; const uint8_t *f = ph_last(p, fc0, &n); return f && n >= 24 + off + 2 ? f[24 + off] : 999; }

/* a data frame from the phone: payload = what follows the LLC header's type */
static unsigned ph_frame(struct phone *p, uint8_t *f, const uint8_t *dst, unsigned type, const uint8_t *pay, unsigned n, int prot, unsigned fc1, int qos)
{
    unsigned h = 24;
    int r;
    f[0] = qos >= 0 ? 0x88 : 0x08; f[1] = 0x01 | fc1; f[2] = f[3] = 0;
    memcpy(f + 4, BSSID, 6); memcpy(f + 10, p->mac, 6); memcpy(f + 16, dst, 6);
    p->seq = (p->seq + 1) & 0xfff; f[22] = p->seq << 4; f[23] = p->seq >> 4;
    if (qos >= 0) { f[24] = qos; f[25] = 0; h = 26; }
    memcpy(f + h, "\xaa\xaa\x03\x00\x00\x00", 6); f[h + 6] = type >> 8; f[h + 7] = type;
    memcpy(f + h + 8, pay, n);
    n += h + 8;
    if (prot) { r = ccmp_encrypt(p->tk, ++p->pn, f, h, n, WL_AIR_MAX); OK(r > 0); n = r; }
    return n;
}
static void ph_data(struct phone *p, const uint8_t *dst, unsigned type, const uint8_t *pay, unsigned n, int prot)
{
    uint8_t f[WL_AIR_MAX];
    wl_rx(&W, f, ph_frame(p, f, dst, type, pay, n, prot, 0, -1), T);
}
static void ph_eth(struct phone *p, const uint8_t *eth, unsigned n) { ph_data(p, eth, eth[12] << 8 | eth[13], eth + 14, n - 14, 1); }

static void hmac1(const uint8_t *k, const uint8_t *d, unsigned n, uint8_t *o) { mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), k, 16, d, n, o); }

/* our handshake message for this phone: 1 or 3; fills anonce/replay, for 3 checks and opens it.  0 = none there */
static int ph_take(struct phone *p, int which)
{
    unsigned n, info, kd;
    const uint8_t *f = ph_last(p, 0x08, &n), *e;
    uint8_t copy[300], mic[20], plain[64];
    size_t out = 0;
    mbedtls_nist_kw_context kw;

    if (!f || n < 32 + 99 || (f[1] & 0x40) || f[30] != 0x88 || f[31] != 0x8e) return 0;
    e = f + 32; n -= 32;
    info = e[5] << 8 | e[6]; kd = e[97] << 8 | e[98];
    if (which == 1) {
        if (info != 0x008a) return 0;
        memcpy(p->anonce, e + 17, 32);
        p->replay = 0; for (n = 0; n < 8; n++) p->replay = p->replay << 8 | e[9 + n];
        return 1;
    }
    if (info != 0x13ca || 99 + kd != n || kd > 64) return 0;
    OK(!memcmp(e + 17, p->anonce, 32));
    memcpy(copy, e, n); memset(copy + 81, 0, 16);
    hmac1(p->kck, copy, n, mic);
    OK(!memcmp(mic, e + 81, 16));
    mbedtls_nist_kw_init(&kw);
    OK(!mbedtls_nist_kw_setkey(&kw, MBEDTLS_CIPHER_ID_AES, p->kek, 128, 0));
    OK(!mbedtls_nist_kw_unwrap(&kw, MBEDTLS_KW_MODE_KW, e + 99, kd, plain, &out, sizeof plain));
    mbedtls_nist_kw_free(&kw);
    OK(out == 48 && !memcmp(plain, RSN, 22) && !memcmp(plain + 22, "\xdd\x16\x00\x0f\xac\x01\x01\x00", 8) && plain[46] == 0xdd);
    memcpy(p->gtk, plain + 30, 16);
    p->replay = 0; for (n = 0; n < 8; n++) p->replay = p->replay << 8 | e[9 + n];
    return 1;
}
static unsigned ph_msg(struct phone *p, uint8_t *e, int m4, const uint8_t *kdata, unsigned kd)
{
    uint8_t mic[20];
    unsigned info = m4 ? 0x030a : 0x010a, i;
    memset(e, 0, 99 + kd);
    e[0] = 1; e[1] = 3; e[2] = 0; e[3] = 95 + kd; e[4] = 2; e[5] = info >> 8; e[6] = info; e[8] = m4 ? 0 : 16;
    for (i = 0; i < 8; i++) e[9 + i] = p->replay >> (8 * (7 - i));
    if (!m4) memcpy(e + 17, p->snonce, 32);
    e[98] = kd; memcpy(e + 99, kdata, kd);
    hmac1(p->kck, e, 99 + kd, mic); memcpy(e + 81, mic, 16);
    return 99 + kd;
}
static void ph_keys(struct phone *p) { uint8_t ptk[48]; wpa_prf384(p->pmk, BSSID, p->mac, p->anonce, p->snonce, ptk); memcpy(p->kck, ptk, 16); memcpy(p->kek, ptk + 16, 16); memcpy(p->tk, ptk + 32, 16); }
static void ph_m2(struct phone *p, int prot) { uint8_t e[200]; ph_keys(p); ph_data(p, BSSID, 0x888e, e, ph_msg(p, e, 0, RSN, sizeof RSN), prot); }
static void ph_m4(struct phone *p, int prot) { uint8_t e[200]; ph_data(p, BSSID, 0x888e, e, ph_msg(p, e, 1, NULL, 0), prot); if (!prot) { p->pn = 0; p->rpn = 0; } }

static int ph_join(struct phone *p)
{
    struct wl_sta *s;
    ph_auth(p); if (ph_status(p, 0xb0, 4) != 0) return 0;
    ph_assoc(p); if (ph_status(p, 0x10, 2) != 0) return 0;
    if (!ph_take(p, 1)) return 0;
    ph_m2(p, 0); if (!ph_take(p, 3)) return 0;
    ph_m4(p, 0);
    s = sta_find(&W, p->mac);
    if (!s || s->state != WL_KEYED) return 0;
    p->idx = wl_sta_idx(&W, s);
    return 1;
}

/* open the i-th frame on the air if it is an encrypted data frame for this phone: Ethernet frame out, 0 = it is not */
static unsigned ph_open(struct phone *p, unsigned i, uint8_t *eth)
{
    uint8_t f[WL_AIR_MAX];
    uint64_t pn;
    int r;
    if (i >= nair || air[i][0] != 0x08 || !(air[i][1] & 0x40) || memcmp(air[i] + 4, p->mac, 6)) return 0;
    memcpy(f, air[i], airlen[i]);
    r = ccmp_decrypt(p->tk, f, 24, airlen[i], &pn);
    OK(r > 0); if (r <= 0) return 0;
    OK(pn > p->rpn); p->rpn = pn;
    OK((f[1] & 3) == 2 && !memcmp(f + 10, BSSID, 6));
    memcpy(eth, f + 4, 6); memcpy(eth + 6, f + 16, 6); memcpy(eth + 12, f + 30, r - 30);
    return 14 + r - 32;
}
static unsigned ph_recv(struct phone *p, uint8_t *eth) { unsigned i, n = 0, k; for (i = 0; i < nair; i++) if ((k = ph_open(p, i, eth))) n = k; return n; }

/* ---- packets ---------------------------------------------------------------------------------------------------- */
static void p32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static unsigned mk_ip(uint8_t *e, const uint8_t *dmac, const uint8_t *smac, uint32_t src, uint32_t dst, unsigned proto, const uint8_t *l4, unsigned n)
{
    memcpy(e, dmac, 6); memcpy(e + 6, smac, 6); e[12] = 8; e[13] = 0;
    memset(e + 14, 0, 20); e[14] = 0x45; e[16] = (20 + n) >> 8; e[17] = 20 + n; e[22] = 64; e[23] = proto;
    p32(e + 26, src); p32(e + 30, dst); memcpy(e + 34, l4, n);
    return 34 + n;
}
static unsigned mk_tcp(uint8_t *t, unsigned sp, unsigned dp) { memset(t, 0, 20); t[0] = sp >> 8; t[1] = sp; t[2] = dp >> 8; t[3] = dp; t[12] = 0x50; t[13] = 2; return 20; }
static unsigned mk_udp(uint8_t *t, unsigned sp, unsigned dp, unsigned n) { memset(t, 0, 8 + n); t[0] = sp >> 8; t[1] = sp; t[2] = dp >> 8; t[3] = dp; t[4] = (8 + n) >> 8; t[5] = 8 + n; return 8 + n; }
#define IP(p) (WL_CIC_IP + 1 + (p)->idx)
static int up_tcp(struct phone *p, uint32_t src, uint32_t dst, unsigned sp, unsigned dp)
{
    uint8_t e[100], t[20]; unsigned before = nup;
    ph_eth(p, e, mk_ip(e, BSSID, p->mac, src, dst, 6, t, mk_tcp(t, sp, dp)));
    return nup > before;
}
/* both check sums of an IPv4 TCP packet in an Ethernet frame: set them (1) or say whether they are right (0) */
static int sum_ok(uint8_t *e, int set)
{
    unsigned tot = e[16] << 8 | e[17], n = tot - 20, i; uint32_t s;
    uint8_t *ip = e + 14, *l = ip + 20;
    if (set) ip[10] = ip[11] = l[16] = l[17] = 0;
    for (s = 0, i = 0; i < 20; i += 2) s += ip[i] << 8 | ip[i + 1];
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    if (set) { ip[10] = ~s >> 8; ip[11] = ~s; } else if (s != 0xffff) return 0;
    for (s = 6 + n, i = 12; i < 20; i += 2) s += ip[i] << 8 | ip[i + 1];
    for (i = 0; i < n; i++) s += i & 1 ? l[i] : l[i] << 8;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    if (set) { l[16] = ~s >> 8; l[17] = ~s; } else if (s != 0xffff) return 0;
    return 1;
}
static unsigned mk_dhcp(struct phone *p, uint8_t *e, unsigned type, uint32_t want)
{
    uint8_t u[8 + 260], *b = u + 8, *q;
    mk_udp(u, 68, 67, 260);
    b[0] = 1; b[1] = 1; b[2] = 6; b[4] = 0xde; b[5] = 0xad; b[6] = 0xbe; b[7] = 0xef; memcpy(b + 28, p->mac, 6);
    p32(b + 236, 0x63825363); q = b + 240; *q++ = 53; *q++ = 1; *q++ = type;
    if (want) { *q++ = 50; *q++ = 4; p32(q, want); q += 4; }
    *q++ = 255;
    return mk_ip(e, BC, p->mac, 0, 0xffffffffu, 17, u, sizeof u);
}

/* ---- IPv6: written here a second time, from the standards ---- */
static const uint8_t CIC6[16] = { 0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0x00, 0x43, 0x49, 0xff, 0xfe, 0x43, 0x00, 0x01 }, ANY6[16], LINK6[8] = { 0xfe, 0x80 }, ALL6[16] = { 0xff, 2, [15] = 1 }, MDNS6[16] = { 0xff, 2, [15] = 0xfb };
static void addr6(struct phone *p, unsigned which, uint8_t *ip) { memset(ip, 0, 16); ip[0] = 0xfe; ip[1] = 0x80; ip[8] = 0x1c; ip[9] = which; ip[13] = 0x77; ip[14] = 0x10 + which; ip[15] = p->mac[5]; }
static void who6(const uint8_t *ip, uint8_t *g) { memset(g, 0, 16); g[0] = 0xff; g[1] = 2; g[11] = 1; g[12] = 0xff; memcpy(g + 13, ip + 13, 3); }
static void sum_set6(uint8_t *e, unsigned at)
{
    unsigned n = e[18] << 8 | e[19], i; uint32_t s = n + e[20];
    e[54 + at] = e[55 + at] = 0;
    for (i = 22; i < 54; i++) s += i & 1 ? e[i] : e[i] << 8;
    for (i = 0; i < n; i++) s += i & 1 ? e[54 + i] : e[54 + i] << 8;
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    e[54 + at] = ~s >> 8; e[55 + at] = ~s;
}
static unsigned mk_ip6(uint8_t *e, const uint8_t *smac, const uint8_t *src, const uint8_t *dst, unsigned next, const uint8_t *l4, unsigned n)   /* to the access point, or to the group's hardware address */
{
    memcpy(e, BSSID, 6); if (dst[0] == 0xff) { e[0] = e[1] = 0x33; memcpy(e + 2, dst + 12, 4); }
    memcpy(e + 6, smac, 6); e[12] = 0x86; e[13] = 0xdd;
    memset(e + 14, 0, 8); e[14] = 0x60; e[18] = n >> 8; e[19] = n; e[20] = next; e[21] = 255;
    memcpy(e + 22, src, 16); memcpy(e + 38, dst, 16); memmove(e + 54, l4, n);
    if (next == 58 && n >= 4) sum_set6(e, 2);
    return 54 + n;
}
static unsigned mk_nd(uint8_t *e, const uint8_t *smac, const uint8_t *src, const uint8_t *dst, unsigned type, const uint8_t *about, const uint8_t *mac)
{
    uint8_t q[32]; memset(q, 0, sizeof q); q[0] = type; if (type == 136) q[4] = 0x20; memcpy(q + 8, about, 16);
    if (mac) { q[24] = type == 135 ? 1 : 2; q[25] = 1; memcpy(q + 26, mac, 6); }
    return mk_ip6(e, smac, src, dst, 58, q, mac ? 32 : 24);
}
static int up6_l4(struct phone *p, const uint8_t *src, const uint8_t *dst, unsigned proto, unsigned sp, unsigned dp)
{
    uint8_t e[120], t[40]; unsigned k = nup6, v4 = nup, n = mk_ip6(e, p->mac, src, dst, proto, t, proto == 6 ? mk_tcp(t, sp, dp) : mk_udp(t, sp, dp, 6));
    ph_eth(p, e, n); OK(nup == v4 && nup6 <= k + 1);    /* never into the CIC's own network */
    return nup6 == k + 1 && up6len[k] == n && !memcmp(up6[k], e, n);
}
static int down6_l4(struct phone *p, const uint8_t *dst, unsigned proto, unsigned sp, unsigned dp)        /* from the program: does this phone, and only this one, get it? */
{
    uint8_t e[120], t[40], g[WL_ETH_MAX]; unsigned n = mk_ip6(e, BSSID, CIC6, dst, proto, t, proto == 6 ? mk_tcp(t, sp, dp) : mk_udp(t, sp, dp, 6));
    nair = 0; memcpy(e, p->mac, 6); wl_six_down(&W, e, n, T);
    if (nair != 1) return 0;
    return ph_open(p, 0, g) == n && !memcmp(g + 6, e + 6, n - 6);
}
static void flip_all(struct phone *p, const uint8_t *e, unsigned n, unsigned from)      /* each bit changed once, each length once: nothing may crash, nothing may pass that is not for the CIC */
{
    uint8_t t[WL_ETH_MAX]; unsigned i, k;
    for (i = from * 8; i < n * 8; i++) {
        memcpy(t, e, n); t[i / 8] ^= 1 << (i % 8); k = nup6 = 0; if (p) ph_eth(p, t, n); else { nair = 0; wl_six_down(&W, t, n, T); }
        for (k = 0; k < nup6; k++) OK(!memcmp(up6[k] + 6, p ? p->mac : up6[k] + 6, 6) && up6[k][12] == 0x86 && up6[k][13] == 0xdd && (!memcmp(up6[k] + 38, CIC6, 16) || !memcmp(up6[k] + 38, MDNS6, 16)));
    }
    for (i = 14; i < n; i++) { nup6 = nair = 0; if (p) ph_eth(p, e, i); else wl_six_down(&W, e, i, T); OK(nup6 == 0 && nair == 0); }
}

static void fresh6(void) { fresh(); wl_tick(&W, T); }      /* the next tick: joining is answered again */
static void six(void)
{
    struct phone ph[3], *a = &ph[0], *b = &ph[1], *c = &ph[2];
    uint8_t A[16], A2[16], A3[16], B[16], g[16], x[16], e[WL_ETH_MAX + 64], t[1600], f[WL_ETH_MAX + 64];
    unsigned i, k, n, d;

    CASE("IPv6: nobody has asked for it: nothing passes, nothing is answered, in both directions");
    fresh6(); for (i = 0; i < 3; i++) ph_init(&ph[i], i + 1);
    OK(ph_join(a) && ph_join(b)); addr6(a, 1, A); addr6(a, 2, A2); addr6(a, 3, A3); addr6(b, 1, B);
    wl_six_addr(BSSID, x); OK(!memcmp(x, CIC6, 16));
    OK(wl_six_open(&W, 7000) == 0);                     /* a port alone is not enough */
    clr(); d = W.st.gate_up_drop;
    OK(!up6_l4(a, A, CIC6, 6, 50000, 7000) && !up6_l4(a, A, CIC6, 17, 50000, 7000) && W.st.gate_up_drop == d + 2);
    who6(CIC6, g); ph_eth(a, e, mk_nd(e, a->mac, A, g, 135, CIC6, a->mac)); OK(nair == 0 && nup == 0 && nup6 == 0);
    OK(!down6_l4(a, A, 6, 7000, 50000) && W.st.down6 == 0);
    { struct wl_ops o = OPS; o.up6 = NULL; OK(wl_init(&W, &o, "test net", PMK, BSSID, 36, PORTS, 2) == 0); wl_six(&W, 1); OK(!W.six); }

    CASE("IPv6: a device says its address when it joins, also before a program is there; who has the CIC's is answered here");
    fresh6(); ph_init(a, 1); ph_init(b, 2); OK(ph_join(a) && ph_join(b)); clr();
    who6(A, g); ph_eth(a, e, mk_nd(e, a->mac, ANY6, g, 135, A, NULL)); OK(nair == 0 && nup == 0 && nup6 == 0 && W.sta[a->idx].ip6[0].used && !W.sta[b->idx].ip6[0].used);
    wl_six(&W, 1); OK(W.six && W.nports6 == 0);
    OK(down6_l4(a, A, 17, 6000, 6001));                 /* known from what it said before */
    clr(); who6(CIC6, g); n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); ph_eth(a, e, n);
    k = ph_recv(a, t); OK(nup == 0 && nup6 == 0 && nair == 1 && k == 86);
    OK(!memcmp(t, a->mac, 6) && !memcmp(t + 6, BSSID, 6) && t[20] == 58 && t[21] == 255 && !memcmp(t + 22, CIC6, 16) && !memcmp(t + 38, A, 16) && t[54] == 136 && t[58] == 0x60 && !memcmp(t + 62, CIC6, 16) && t[78] == 2 && t[79] == 1 && !memcmp(t + 80, BSSID, 6));
    memcpy(f, t, 86); sum_set6(f, 2); OK(!memcmp(f, t, 86));                            /* its check sum is right */
    clr(); ph_eth(a, e, mk_nd(e, a->mac, A, CIC6, 135, CIC6, NULL)); OK(nair == 1 && nup6 == 0);              /* asked directly: "are you still there?" */
    clr(); d = W.st.drop6_up;
    ph_eth(a, e, mk_nd(e, a->mac, A, g, 135, CIC6, b->mac)); OK(nair == 0);             /* with another's hardware address */
    ph_eth(a, e, mk_nd(e, a->mac, A, g, 135, B, a->mac)); OK(nair == 0);                /* who has another device's: no answer, not passed on */
    who6(B, x); ph_eth(a, e, mk_nd(e, a->mac, A, x, 135, B, a->mac)); OK(nair == 0);
    n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); e[21] = 254; ph_eth(a, e, n); OK(nair == 0);               /* passed on by somebody */
    n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); e[56] ^= 1; ph_eth(a, e, n); OK(nair == 0);                /* wrong check sum */
    n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); e[79] = 0; sum_set6(e, 2); ph_eth(a, e, n); OK(nair == 0);                 /* an option of length 0 */
    n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); e[79] = 2; sum_set6(e, 2); ph_eth(a, e, n); OK(nair == 0);                 /* longer than the packet */
    n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); e[78] = 14; e[79] = 2; sum_set6(e, 2); ph_eth(a, e, n); OK(nair == 0);     /* also one we do not use */
    mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); e[19] = 28; e[78] = 14; sum_set6(e, 2); ph_eth(a, e, 82); OK(nair == 0);        /* one cut in the middle */
    n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); e[78] = 14; sum_set6(e, 2); ph_eth(a, e, n); OK(nair == 1); clr();          /* one we do not use, whole: fine */
    ph_eth(a, e, mk_nd(e, a->mac, ANY6, g, 135, CIC6, NULL)); OK(nair == 0 && W.st.drop6_up == d + 10);        /* it wants the CIC's address */
    OK(nup == 0 && nup6 == 0);

    CASE("IPv6, device to program: every row");
    clr(); wl_six_open(&W, 7000);
    OK(up6_l4(a, A, CIC6, 6, 50000, 7000) && up6_l4(a, A, CIC6, 17, 50000, 7000));
    OK(!up6_l4(a, A, CIC6, 6, 50000, 7001) && !up6_l4(a, A, CIC6, 17, 50000, 7001) && !up6_l4(a, A, CIC6, 6, 50000, 0));
    OK(!up6_l4(a, A, CIC6, 6, 50000, 22) && !up6_l4(a, A, CIC6, 6, 50000, 20080));      /* open for IPv4 only */
    OK(!up_tcp(a, IP(a), WL_CIC_IP, 40000, 7000) && up_tcp(a, IP(a), WL_CIC_IP, 40000, 20080));               /* and the other way round */
    OK(wl_six_open(&W, 22) == -1 && wl_six_open(&W, 23) == -1 && wl_six_open(&W, 21) == -1 && wl_six_open(&W, 20) == -1 && wl_six_open(&W, 0) == -1 && wl_six_open(&W, 65536) == -1 && W.nports6 == 1);
    OK(!up6_l4(a, B, CIC6, 6, 50000, 7000) || W.sta[b->idx].ip6[0].used == 0);          /* B is nobody's yet; see the next case */
    memcpy(x, CIC6, 16); x[15] ^= 2; OK(!up6_l4(a, A, x, 6, 50000, 7000));              /* another address */
    OK(!up6_l4(a, A, B, 6, 50000, 7000) && !up6_l4(a, A, ALL6, 17, 50000, 7000) && !up6_l4(a, A, ANY6, 6, 50000, 7000));
    OK(!up6_l4(a, CIC6, CIC6, 6, 50000, 7000) && !up6_l4(a, ANY6, CIC6, 6, 50000, 7000));
    memcpy(x, A, 16); x[1] = 0xc0; OK(!up6_l4(a, x, CIC6, 6, 50000, 7000)); x[1] = 0x80; x[7] = 1; OK(!up6_l4(a, x, CIC6, 6, 50000, 7000)); x[0] = 0x20; x[1] = 1; OK(!up6_l4(a, x, CIC6, 6, 50000, 7000)); x[0] = 0xff; OK(!up6_l4(a, x, CIC6, 6, 50000, 7000));
    OK(!up6_l4(a, A, MDNS6, 17, 5353, 5353)); OK(wl_six_open(&W, 5353) == 0);           /* mDNS: only when it is open */
    OK(up6_l4(a, A, MDNS6, 17, 5353, 5353) && up6_l4(a, A, CIC6, 17, 5353, 5353) && !up6_l4(a, A, MDNS6, 17, 5000, 5353) && !up6_l4(a, A, MDNS6, 17, 5353, 7000) && !up6_l4(a, A, MDNS6, 6, 5353, 5353));
    memcpy(x, MDNS6, 16); x[1] = 5; OK(!up6_l4(a, A, x, 17, 5353, 5353)); x[1] = 2; x[15] = 0xfa; OK(!up6_l4(a, A, x, 17, 5353, 5353));
    clr();
    for (i = 0; i < 256; i++) {                         /* every ICMPv6 type but the two about addresses */
        if (i == 135 || i == 136) continue;
        memset(t, 0, 16); t[0] = i; k = nup6; ph_eth(a, e, mk_ip6(e, a->mac, A, CIC6, 58, t, 16)); OK(nup6 == k + (i == 1 || i == 128 || i == 129));
        k = nup6; ph_eth(a, e, mk_ip6(e, a->mac, A, ALL6, 58, t, 16)); OK(nup6 == k);
    }
    memset(t, 0, 16); t[0] = 128; k = nup6; ph_eth(a, e, mk_ip6(e, a->mac, A, CIC6, 58, t, 7)); OK(nup6 == k);
    for (i = 0; i < 256; i++) { mk_tcp(t, 50000, 7000); t[40] = 0; k = nup6; if (i != 6 && i != 17 && i != 58) { ph_eth(a, e, mk_ip6(e, a->mac, A, CIC6, i, t, 40)); OK(nup6 == k); } }    /* headers in between, pieces of packets, other protocols */
    clr(); n = mk_ip6(e, a->mac, A, CIC6, 6, t, mk_tcp(t, 50000, 7000));
    e[14] = 0x40; ph_eth(a, e, n); e[14] = 0x60; e[19]++; ph_eth(a, e, n); e[18] = 0xff; ph_eth(a, e, n); e[18] = 0; e[19] = 19; ph_eth(a, e, n); e[19] = 0; ph_eth(a, e, n); e[19] = 20; OK(nup6 == 0);
    e[66] = 0x40; ph_eth(a, e, n); e[66] = 0x60; ph_eth(a, e, n); e[66] = 0x50; OK(nup6 == 0);                 /* TCP header length lies */
    e[0] = 0x33; e[1] = 0x33; ph_eth(a, e, n); memcpy(e, BC, 6); ph_eth(a, e, n); memcpy(e, b->mac, 6); ph_eth(a, e, n); memcpy(e, BSSID, 6); OK(nup6 == 0);     /* hardware and IPv6 address do not belong together */
    memset(e + n, 0x77, 40); ph_eth(a, e, n + 40); OK(nup6 == 1 && up6len[0] == n);     /* what follows the packet's end is cut off */
    clr(); n = mk_ip6(e, a->mac, A, CIC6, 17, t, mk_udp(t, 1, 7000, 10)); e[58] = 0; e[59] = 7; ph_eth(a, e, n); e[59] = 19; ph_eth(a, e, n); OK(nup6 == 0);      /* UDP length lies */
    memset(t, 0x5a, sizeof t); mk_udp(t, 1, 7000, 1452); n = mk_ip6(e, a->mac, A, CIC6, 17, t, 1460); OK(n == WL_ETH_MAX); ph_eth(a, e, n); OK(nup6 == 1 && up6len[0] == n && !memcmp(up6[0], e, n));       /* the largest */
    n = mk_ip6(e, a->mac, A, CIC6, 6, t, mk_tcp(t, 50000, 7000)); flip_all(a, e, n, 0);
    who6(CIC6, g); n = mk_nd(e, a->mac, A, g, 135, CIC6, a->mac); flip_all(a, e, n, 0);
    OK(nup == 0);

    CASE("IPv6: a device has its own address and nobody else's");
    fresh6(); ph_init(a, 1); ph_init(b, 2); ph_init(c, 3); OK(ph_join(a) && ph_join(b)); wl_six(&W, 1); wl_six_open(&W, 7000); clr();
    OK(up6_l4(a, A, CIC6, 6, 1, 7000) && up6_l4(b, B, CIC6, 6, 1, 7000));
    OK(!up6_l4(b, A, CIC6, 6, 1, 7000) && !up6_l4(a, B, CIC6, 6, 1, 7000));
    who6(A, g); ph_eth(b, e, mk_nd(e, b->mac, ANY6, g, 135, A, NULL)); ph_eth(b, e, mk_nd(e, b->mac, A, ALL6, 136, A, b->mac));           /* b says it has a's */
    OK(down6_l4(a, A, 6, 7000, 1) && down6_l4(b, B, 6, 7000, 1) && !up6_l4(b, A, CIC6, 6, 1, 7000));
    clr(); ph_eth(b, e, mk_nd(e, b->mac, B, ALL6, 136, A3, b->mac)); OK(W.sta[b->idx].ip6[1].used == 0);        /* says it about another address than its own */
    OK(up6_l4(a, A2, CIC6, 6, 1, 7000) && down6_l4(a, A, 6, 7000, 1) && down6_l4(a, A2, 6, 7000, 1)); T += 10;
    OK(up6_l4(a, A2, CIC6, 6, 1, 7000) && up6_l4(a, A3, CIC6, 6, 1, 7000));             /* a third one: the one unused for the longest time goes, and only its own */
    OK(!down6_l4(a, A, 6, 7000, 1) && down6_l4(a, A2, 6, 7000, 1) && down6_l4(a, A3, 6, 7000, 1) && down6_l4(b, B, 6, 7000, 1));
    for (i = 0; i < 300; i++) { memcpy(x, A, 16); x[10] = 1 + i; x[11] = i >> 8; OK(up6_l4(a, x, CIC6, 6, 1, 7000)); nup6 = nair = 0; }
    OK(down6_l4(b, B, 6, 7000, 1));
    wl_tick(&W, T); OK(ph_join(c)); clr();
    OK(!up6_l4(c, B, CIC6, 6, 1, 7000)); W.sta[b->idx].t_heard = T; T += WL_REUSE_MS - 1; OK(!up6_l4(c, B, CIC6, 6, 1, 7000)); T += 1;
    OK(up6_l4(c, B, CIC6, 6, 1, 7000) && down6_l4(c, B, 6, 7000, 1) && !up6_l4(b, B, CIC6, 6, 1, 7000));       /* the same phone with a new hardware address, the old one silent for 90 s */
    n = mk_ip6(e, a->mac, B, CIC6, 6, t, mk_tcp(t, 1, 7000)); memcpy(e, c->mac, 6); clr(); ph_eth(a, e, n); OK(nair == 0 && nup6 == 0);     /* device to device: no */

    CASE("IPv6, program to device: every row; answers to what it opened");
    fresh6(); ph_init(a, 1); ph_init(b, 2); OK(ph_join(a) && ph_join(b)); wl_six(&W, 1); wl_six_open(&W, 7000); OK(up6_l4(a, A, CIC6, 6, 1, 7000) && up6_l4(b, B, CIC6, 6, 1, 7000)); clr();
    OK(!up6_l4(a, A, CIC6, 6, 5555, 30000) && down6_l4(a, A, 6, 30000, 5555) && up6_l4(a, A, CIC6, 6, 5555, 30000));
    OK(!up6_l4(a, A, CIC6, 17, 5555, 30000) && !up6_l4(a, A, CIC6, 6, 5556, 30000) && !up6_l4(a, A, CIC6, 6, 5555, 30001) && !up6_l4(b, B, CIC6, 6, 5555, 30000));
    OK(!up_tcp(a, IP(a), WL_CIC_IP, 5555, 30000));                                     /* opened with IPv6: not for IPv4 */
    n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 6, t, mk_tcp(t, 30002, 5555)); wl_down(&W, e, n, T); OK(up_tcp(a, IP(a), WL_CIC_IP, 5555, 30002) && !up6_l4(a, A, CIC6, 6, 5555, 30002));      /* nor the other way round */
    for (i = 0; i < 200; i++) down6_l4(a, A, 17, 31000 + i, 53);
    OK(!up6_l4(a, A, CIC6, 6, 5555, 30000) && up6_l4(a, A, CIC6, 17, 53, 31199) && up_tcp(a, IP(a), WL_CIC_IP, 5555, 30002));     /* 200 newer ones pushed it out, and none of IPv4's */
    OK(down6_l4(a, A, 6, 22, 5555) && !up6_l4(a, A, CIC6, 6, 5555, 22) && down6_l4(a, A, 6, 23, 5555) && !up6_l4(a, A, CIC6, 6, 5555, 23));                        /* never, also not as an answer */
    OK(up6_l4(a, A, CIC6, 6, 9, 7000) && down6_l4(a, A, 6, 7000, 9)); wl_six_close(&W, 7000); OK(!up6_l4(a, A, CIC6, 6, 9, 7000) && W.nports6 == 0);              /* closed: also for who was talking to it */
    clr(); d = W.st.down6;
    n = mk_ip6(e, a->mac, CIC6, A, 6, t, mk_tcp(t, 1, 2)); wl_six_down(&W, e, n, T); OK(nair == 0);            /* not with the CIC's hardware address */
    n = mk_ip6(e, BSSID, A, A, 6, t, mk_tcp(t, 1, 2)); wl_six_down(&W, e, n, T); n = mk_ip6(e, BSSID, ANY6, A, 6, t, mk_tcp(t, 1, 2)); wl_six_down(&W, e, n, T); OK(nair == 0);
    OK(!down6_l4(a, A2, 6, 1, 2) && !down6_l4(a, CIC6, 6, 1, 2) && !down6_l4(a, ALL6, 17, 1, 2) && !down6_l4(a, MDNS6, 17, 5353, 5353));
    n = mk_ip6(e, BSSID, CIC6, A, 6, t, mk_tcp(t, 1, 2)); memcpy(e, BC, 6); wl_six_down(&W, e, n, T); OK(nair == 0);
    for (i = 0; i < 256; i++) { memset(t, 0, 40); t[0] = i; nair = 0; if (i != 135) { n = mk_ip6(e, BSSID, CIC6, A, 58, t, 40); wl_six_down(&W, e, n, T); OK(nair == (i == 1 || i == 128 || i == 129)); ph_recv(a, f); } nair = 0;
        if (i != 6 && i != 17 && i != 58) { n = mk_ip6(e, BSSID, CIC6, A, i, t, 40); wl_six_down(&W, e, n, T); OK(nair == 0); } }
    d = W.st.down6; clr(); OK(wl_six_open(&W, 5353) == 0); n = mk_ip6(e, BSSID, CIC6, MDNS6, 17, t, mk_udp(t, 5353, 5353, 50)); wl_six_down(&W, e, n, T);
    OK(nair == 2 && W.st.down6 == d + 1 && !(air[0][4] & 1) && !(air[1][4] & 1));       /* a copy for each, nothing to a group */
    OK(ph_open(a, 0, f) == n && !memcmp(f, a->mac, 6) && !memcmp(f + 6, e + 6, n - 6) && ph_open(b, 1, f) == n && !memcmp(f, b->mac, 6));
    clr(); e[5] ^= 1; wl_six_down(&W, e, n, T); OK(nair == 0);
    clr(); who6(A, g); n = mk_nd(e, BSSID, CIC6, g, 135, A, BSSID); wl_six_down(&W, e, n, T);                  /* who has the device's: answered here */
    OK(nair == 0 && nup == 0 && nup6 == 1 && up6len[0] == 86 && !memcmp(up6[0], BSSID, 6) && !memcmp(up6[0] + 6, a->mac, 6) && !memcmp(up6[0] + 22, A, 16) && !memcmp(up6[0] + 38, CIC6, 16) && up6[0][54] == 136 && !memcmp(up6[0] + 62, A, 16) && !memcmp(up6[0] + 80, a->mac, 6));
    memcpy(f, up6[0], 86); sum_set6(f, 2); OK(!memcmp(f, up6[0], 86));
    clr(); who6(A2, g); n = mk_nd(e, BSSID, CIC6, g, 135, A2, BSSID); wl_six_down(&W, e, n, T); OK(nair == 0 && nup6 == 0);        /* an address nobody has */
    who6(A, g); n = mk_nd(e, BSSID, CIC6, g, 135, A, BSSID); flip_all(NULL, e, n, 0);
    n = mk_ip6(e, BSSID, CIC6, A, 6, t, mk_tcp(t, 1, 2)); flip_all(NULL, e, n, 0);

    CASE("IPv6: a sleeping device, a device that is gone, a program that is gone");
    fresh6(); ph_init(a, 1); ph_init(b, 2); OK(ph_join(a) && ph_join(b)); wl_six(&W, 1); wl_six_open(&W, 5353); wl_six_open(&W, 7000); OK(up6_l4(a, A, CIC6, 6, 1, 7000) && up6_l4(b, B, CIC6, 6, 1, 7000)); clr();
    W.sta[a->idx].ps = 1; n = mk_ip6(e, BSSID, CIC6, MDNS6, 17, t, mk_udp(t, 5353, 5353, 50)); wl_six_down(&W, e, n, T); OK(nair == 1 && ph_open(b, 0, f) == n && W.sta[a->idx].psq_n == 1);
    data_wake(&W, &W.sta[a->idx], 1); W.sta[a->idx].ps = 0; OK(nair == 2 && ph_open(a, 1, f) == n);
    OK(down6_l4(a, A, 6, 30000, 5555)); sta_free(&W, &W.sta[a->idx], 0, 0); nair = 0; OK(!down6_l4(a, A, 6, 30000, 5555));
    wl_tick(&W, T); OK(ph_join(c) && c->idx == a->idx); addr6(c, 1, x); clr(); OK(!up6_l4(c, x, CIC6, 6, 5555, 30000) && up6_l4(c, x, CIC6, 6, 5555, 7000));        /* who gets its place gets none of its connections */
    wl_six(&W, 0); clr(); OK(!up6_l4(c, x, CIC6, 6, 5555, 7000) && !down6_l4(c, x, 6, 7000, 5555));
    wl_six(&W, 1); OK(!up6_l4(c, x, CIC6, 6, 5555, 7000) && W.nports6 == 0 && down6_l4(c, x, 6, 7000, 5555)); /* the next program starts with nothing open */
    for (i = 0; i < 40; i++) OK(wl_six_open(&W, 100 + i) == (i < WL_NPORT6 ? 0 : -1)); OK(wl_six_open(&W, 100) == 0 && W.nports6 == WL_NPORT6);

    CASE("IPv6: 300000 packets of noise shaped like ours, each way");
    fresh6(); ph_init(a, 1); ph_init(b, 2); OK(ph_join(a) && ph_join(b)); wl_six(&W, 1); wl_six_open(&W, 5353); wl_six_open(&W, 7000); OK(up6_l4(a, A, CIC6, 6, 1, 7000) && up6_l4(b, B, CIC6, 6, 1, 7000));
    { uint32_t z = 77; unsigned passed = 0, sent = 0;
      for (i = 0; i < 300000; i++) {
          unsigned m = 14 + (z >> 16) % 110, h = z >> 8 & 7;
          for (k = 0; k < 128; k++) { z = z * 1664525u + 1013904223u; e[k] = z >> 24; }
          memcpy(e, BSSID, 6); memcpy(e + 6, i & 1 ? a->mac : BSSID, 6); e[12] = 0x86; e[13] = 0xdd; e[14] = 0x60 | (e[14] & 15); e[18] = 0; if (h) e[19] = m >= 54 ? m - 54 : 0;
          e[20] = "\x3a\x3a\x11\x06\x3a\x2c\x00\x3a"[z >> 11 & 7]; if (h > 1) e[21] = 255;
          memcpy(e + 22, i & 1 ? (h & 2 ? A : h & 4 ? ANY6 : B) : CIC6, 16); memcpy(e + 38, i & 1 ? (h & 1 ? CIC6 : MDNS6) : h & 1 ? A : MDNS6, 16); if (e[38] == 0xff) { e[0] = e[1] = 0x33; memcpy(e + 2, e + 50, 4); }
          if (h & 1) { e[54] = "\x87\x88\x80\x81\x01\x87\x88\x1b"[z >> 14 & 7]; e[55] = 0; memcpy(e + 62, h & 2 ? CIC6 : A, 16); e[78] = 1 + (h >> 2); e[79] = 1; if (m >= 58 && e[20] == 58) sum_set6(e, 2); }
          nup = nup6 = nair = 0;
          if (i & 1) { gate_up(&W, &W.sta[a->idx], e, m, T); passed += nup6; OK(nup == 0 && nup6 <= 1); if (nup6) OK(!memcmp(up6[0] + 22, LINK6, 8) && memcmp(up6[0] + 22, B, 16) && memcmp(up6[0] + 22, CIC6, 16)); }
          else { wl_six_down(&W, e, m, T); sent += nair; OK(nup == 0 && nair <= 2 && nup6 <= 1); for (k = 0; k < nair; k++) OK(!(air[k][4] & 1)); }
      }
      OK(passed > 100 && sent > 100); printf("    (%u passed to the program, %u went on the air)\n", passed, sent); }
    wl_tick(&W, T);
}

static void all(void)
{
    struct phone ph[6], *a = &ph[0], *b = &ph[1];
    uint8_t f[WL_AIR_MAX + 64], e[WL_ETH_MAX + 64], t[1600], x[64], x2[WL_ETH_MAX + 64];
    unsigned i, j, n, k;
    uint64_t pn;
    int r;

    CASE("published values: password to key, key expansion, frame encryption");
    OK(wl_psk("ThisIsAPassword", "ThisIsASSID", PMK) == 0);
    hex(x, "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af"); OK(!memcmp(PMK, x, 32));
    wpa_prf((const uint8_t *)"\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b\x0b", 20, "prefix", (const uint8_t *)"Hi There", 8, t, 64);
    hex(x, "bcd4c650b30b9684951829e0d75f9d54b862175ed9f00606e17d8da35402ffee75df78c3d31e0f889f012120c0862beb67753e7439ae242edb8373698356cf5a"); OK(!memcmp(t, x, 64));
    wpa_prf((const uint8_t *)"Jefe", 4, "prefix", (const uint8_t *)"what do ya want for nothing?", 28, t, 64);
    hex(x, "51f4de5b33f249adf81aeb713a3c20f4fe631446fabdfa58244759ae58ef9009a99abf4eac2ca5fa87e692c440eb40023e7babb206d61de7b92f41529092b8fc"); OK(!memcmp(t, x, 64));
    hex(f, "0848c32c0fd2e128a57c5030f1844408abaea5b8fcba8033f8ba1a55d02f85ae967bb62fb6cda8eb7e78a050");
    hex(x, "c97c1f67ce371185514a8a19f2bdd52f");
    r = ccmp_encrypt(x, 0xb5039776e70cull, f, 24, 44, sizeof f); OK(r == 60);
    hex(t, "0848c32c0fd2e128a57c5030f1844408abaea5b8fcba80330ce70020769703b5f3d0a2fe9a3dbf2342a643e43246e80c3c04d0197845ce0b16f97623");
    OK(!memcmp(f, t, 60));
    memcpy(t, f, 60); OK(ccmp_decrypt(x, t, 24, 60, &pn) == 44 && pn == 0xb5039776e70cull && !memcmp(t + 24, "\xf8\xba\x1a\x55", 4));
    for (i = 0; i < 60; i++) { memcpy(t, f, 60); t[i] ^= 1; if (i == 1) continue; r = ccmp_decrypt(x, t, 24, 60, &pn); OK(r < 0 || i == 2 || i == 3 || i == 23 || i == 27); if (r >= 0 && !(i == 2 || i == 3 || i == 23 || i == 27)) printf("byte %u\n", i); }   /* duration, sequence number, reserved bits: not protected, by the standard */
    memcpy(t, f, 60); t[1] ^= 0x08; OK(ccmp_decrypt(x, t, 24, 60, &pn) == 44);      /* "sent again" is not protected, by the standard */
    for (i = 0; i < 60; i++) { memcpy(t, f, 60); OK(ccmp_decrypt(x, t, 24, i, &pn) < 0); }
    OK(wl_psk("elevenchars", "x", t) == -1 && wl_psk("twelve chars", "", t) == -1 && wl_psk("twelve chars", "123456789012345678901234567890123", t) == -1);
    OK(wl_psk("another password", "test net", PMK_WRONG) == 0);
    OK(wl_psk("ThisIsAPassword", "test net", PMK) == 0);

    CASE("settings we refuse: radar channels, telnet and FTP in the port list");
    for (i = 0; i < 200; i++) OK(wl_channel_ok(i) == (i == 36 || i == 40 || i == 44 || i == 48 || i == 149 || i == 153 || i == 157 || i == 161));
    { uint16_t bad[] = { 22, 23 }, bad2[] = { 21 }, bad3[] = { 0 };
      OK(wl_init(&W, &OPS, "test net", PMK, BSSID, 36, bad, 2) == -1 && wl_init(&W, &OPS, "test net", PMK, BSSID, 36, bad2, 1) == -1 && wl_init(&W, &OPS, "test net", PMK, BSSID, 36, bad3, 1) == -1);
      OK(wl_init(&W, &OPS, "test net", PMK, BSSID, 52, PORTS, 2) == -1 && wl_init(&W, &OPS, "test net", PMK, BSSID, 100, PORTS, 2) == -1 && wl_init(&W, &OPS, "", PMK, BSSID, 36, PORTS, 2) == -1);
      OK(wl_init(&W, &OPS, "test net", PMK, BC, 36, PORTS, 2) == -1); }

    CASE("the apps' ports: each once, telnet and FTP never, nonsense left out and said, 16 at most; a change counts at once");
    { static const struct { const char *t; unsigned n, wrong, last; } F[] = { { "port=5288\n", 2, 0, 5288 }, { "# x\n\nport=5288\r\nport=80 \nport=5288\nport=22", 3, 0, 80 }, { "port=23\nport=21\nport=20\nport=81\n", 2, 1, 81 }, { "port=0\n", 1, 1, 22 }, { "port=65535\nport=65536\n", 2, 2, 65535 },
        { "port=99999999999999999999\n", 1, 1, 22 }, { "port=80x\nport=-1\nport=\nport\nhello\nport=82\n", 2, 1, 82 }, { "", 1, 0, 22 }, { "Port=80\n", 1, 1, 22 } }; uint16_t p[WL_NPORT]; unsigned k, m; char many[400] = "";
      for (k = 0; k < sizeof F / sizeof *F; k++) { m = 1; p[0] = 22; OK(wl_ports_read(F[k].t, p, &m) == F[k].wrong && m == F[k].n && p[m - 1] == F[k].last); }
      for (k = 0; k < 20; k++) snprintf(many + strlen(many), sizeof many - strlen(many), "port=%u\n", 100 + k);
      m = 1; OK(wl_ports_read(many, p, &m) == 16 && m == WL_NPORT && p[15] == 114); }

    CASE("beacon and probe");
    nbcn = 0; fresh();
    OK(nbcn == 1 && bcnlen > 60 && bcn[0] == 0x80 && !memcmp(bcn + 4, BC, 6) && !memcmp(bcn + 10, BSSID, 6) && bcn[34] == 0x11 && bcn[36] == 0 && bcn[37] == 8 && !memcmp(bcn + 38, "test net", 8));
    OK(!memcmp(bcn + bcnlen - 22, RSN, 22) && bcn[bcnlen - 28] == 5 && bcn[bcnlen - 23] == 0);
    for (i = 0; i < 6; i++) ph_init(&ph[i], i + 1);
    memcpy(f, "\x40\x00\x00\x00", 4); memcpy(f + 4, BC, 6); memcpy(f + 10, a->mac, 6); memcpy(f + 16, BC, 6); f[22] = f[23] = 0; f[24] = 0; f[25] = 0;
    wl_rx(&W, f, 26, T); OK(nair == 1 && air[0][0] == 0x50 && !memcmp(air[0] + 4, a->mac, 6) && !memcmp(air[0] + airlen[0] - 22, RSN, 22));
    f[25] = 5; memcpy(f + 26, "other", 5); clr(); wl_rx(&W, f, 31, T); OK(nair == 0);
    f[25] = 8; memcpy(f + 26, "test net", 8); wl_rx(&W, f, 34, T); OK(nair == 1);
    f[25] = 200; clr(); wl_rx(&W, f, 34, T); OK(nair == 0);                           /* an element longer than the frame */
    for (i = 0; i < 100; i++) wl_rx(&W, f, 26 - 2 + 2, T);
    f[25] = 0; clr(); for (i = 0; i < 100; i++) wl_rx(&W, f, 26, T); OK(nair <= 12);  /* a flood of questions gets a few answers */
    tick_to(T + 100);

    CASE("a phone joins: authentication, association, four messages, address, ARP, ping");
    fresh();
    OK(ph_join(a) && W.st.joined == 1 && wl_keyed(&W) == 1 && a->idx == 0);
    OK(!memcmp(W.sta[0].tk, a->tk, 16) && W.sta[0].tx_pn == 0 && !memcmp(a->gtk, W.gtk, 16));
    for (i = 0; i < 16; i++) OK(W.sta[0].kck[i] == 0 && W.sta[0].kek[i] == 0 && W.sta[0].ntk[i] == 0);   /* handshake secrets wiped */
    clr(); ph_eth(a, e, mk_dhcp(a, e, 1, 0));
    n = ph_recv(a, e); OK(n == 342 && nup == 0 && e[23] == 17 && e[42] == 2 && e[42 + 242] == 2 && !memcmp(e + 42 + 4, "\xde\xad\xbe\xef", 4));
    OK(!memcmp(e + 42 + 16, "\xc0\xa8\x32\x02", 4) && !memcmp(e + 26, "\xc0\xa8\x32\x01", 4));
    for (i = 42 + 240, k = 0; i < n && e[i] != 255; i += 2 + e[i + 1]) k |= e[i] == 3 || e[i] == 6;
    OK(!k);                                                                            /* no router, no DNS */
    clr(); ph_eth(a, e, mk_dhcp(a, e, 3, IP(a))); n = ph_recv(a, e); OK(n == 342 && e[42 + 242] == 5 && W.sta[0].has_ip);
    clr(); ph_eth(a, e, mk_dhcp(a, e, 3, IP(a) + 1)); n = ph_recv(a, e); OK(n == 342 && e[42 + 242] == 6);     /* another's address: no */
    clr(); n = mk_dhcp(a, e, 1, 0); e[42 + 28] ^= 1; ph_eth(a, e, n); OK(nair == 0 && nup == 0);                /* for another hardware address */
    for (i = 0; i < 342; i++) { n = mk_dhcp(a, e, 1, 0); e[16] = (i - 14) >> 8; e[17] = i - 14; if (i >= 14) ph_eth(a, e, i); }   /* cut anywhere */
    n = mk_dhcp(a, e, 1, 0); e[42 + 243] = 53; e[42 + 244] = 200; ph_eth(a, e, n);     /* an option longer than the packet */
    OK(nup == 0);
    clr();
    memcpy(e, BC, 6); memcpy(e + 6, a->mac, 6); memcpy(e + 12, "\x08\x06\x00\x01\x08\x00\x06\x04\x00\x01", 10); memcpy(e + 22, a->mac, 6); p32(e + 28, IP(a)); memset(e + 32, 0, 6); p32(e + 38, WL_CIC_IP);
    ph_eth(a, e, 42); n = ph_recv(a, t); OK(n == 60 && nup == 0 && t[21] == 2 && !memcmp(t + 22, BSSID, 6) && !memcmp(t + 28, "\xc0\xa8\x32\x01", 4));
    clr(); p32(e + 38, WL_CIC_IP + 2); ph_eth(a, e, 42); OK(nair == 0 && nup == 0);    /* ARP for another device: no answer, not passed on */
    p32(e + 38, WL_CIC_IP); p32(e + 28, IP(a) + 1); ph_eth(a, e, 42); OK(nair == 0 && nup == 0);        /* claiming another's address */
    e[21] = 2; p32(e + 28, IP(a)); ph_eth(a, e, 42); OK(nair == 0 && nup == 0);        /* an ARP answer nobody asked for */
    memcpy(t, "\x08\x00\x00\x00\x00\x01\x00\x01pingping", 16);
    ph_eth(a, e, mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 1, t, 16));
    OK(nup == 1 && uplen[0] == 50 && !memcmp(up[0], BSSID, 6) && !memcmp(up[0] + 6, a->mac, 6) && W.st.up == 1);

    CASE("the gate, device to CIC: every row");
    clr();
    OK(up_tcp(a, IP(a), WL_CIC_IP, 40000, 22) && up_tcp(a, IP(a), WL_CIC_IP, 40000, 20080));          /* listed ports */
    OK(!up_tcp(a, IP(a), WL_CIC_IP, 40000, 23) && !up_tcp(a, IP(a), WL_CIC_IP, 40000, 21) && !up_tcp(a, IP(a), WL_CIC_IP, 40000, 20));
    OK(!up_tcp(a, IP(a), WL_CIC_IP, 40000, 7331) && !up_tcp(a, IP(a), WL_CIC_IP, 40000, 80) && !up_tcp(a, IP(a), WL_CIC_IP, 40000, 0));
    OK(!up_tcp(a, IP(a), 0xa9fec763u, 40000, 22));                                     /* the cable address 169.254.199.99 */
    OK(!up_tcp(a, IP(a), 0xa9fec701u, 40000, 22) && !up_tcp(a, IP(a), 0x08080808u, 40000, 22) && !up_tcp(a, IP(a), 0xc0a832ffu, 40000, 22) && !up_tcp(a, IP(a), IP(a) + 1, 40000, 22));
    OK(!up_tcp(a, IP(a) + 1, WL_CIC_IP, 40000, 22) && !up_tcp(a, WL_CIC_IP, WL_CIC_IP, 40000, 22) && !up_tcp(a, 0, WL_CIC_IP, 40000, 22));   /* not its own address */
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 17, t, mk_udp(t, 5000, 20080, 10)); k = nup; ph_eth(a, e, n); OK(nup == k + 1);
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 17, t, mk_udp(t, 5000, 69, 10)); ph_eth(a, e, n); OK(nup == k + 1);
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 17, t, mk_udp(t, 5000, 20080, 10)); e[38] = 0; e[39] = 7; ph_eth(a, e, n); OK(nup == k + 1);     /* UDP length lies */
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 17, t, mk_udp(t, 5000, 20080, 10)); e[38] = 0xff; ph_eth(a, e, n); OK(nup == k + 1);
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 6, t, mk_tcp(t, 1, 22)); e[14] = 0x46; ph_eth(a, e, n); OK(nup == k + 1);          /* IP options */
    e[14] = 0x45; e[20] = 0x20; ph_eth(a, e, n); OK(nup == k + 1);                     /* a piece of a packet */
    e[20] = 0; e[21] = 9; ph_eth(a, e, n); OK(nup == k + 1);
    e[21] = 0; e[14] = 0x65; ph_eth(a, e, n); OK(nup == k + 1);
    e[14] = 0x45; e[16] = 0xff; ph_eth(a, e, n); OK(nup == k + 1);                     /* total length beyond the frame */
    e[16] = 0; e[17] = 19; ph_eth(a, e, n); OK(nup == k + 1);
    e[17] = 39; ph_eth(a, e, n); OK(nup == k + 1);                                     /* TCP header cut */
    e[17] = 40; e[46] = 0x40; ph_eth(a, e, n); OK(nup == k + 1);                       /* TCP header length lies */
    e[46] = 0xf0; ph_eth(a, e, n); OK(nup == k + 1);
    e[46] = 0x50; e[23] = 47; ph_eth(a, e, n); OK(nup == k + 1);                       /* another protocol */
    e[23] = 6; e[12] = 0x86; e[13] = 0xdd; ph_eth(a, e, n); OK(nup == k + 1 && nup6 == 0);          /* IPv6 */
    e[12] = 8; e[13] = 0; memcpy(e, BC, 6); ph_eth(a, e, n); OK(nup == k + 1);         /* to everybody */
    memcpy(e, BSSID, 6); memcpy(t, e, n); memset(t + n, 0x77, 40); ph_eth(a, t, n + 40);
    OK(nup == k + 2 && uplen[k + 1] == n);                                             /* what follows the packet's end is cut off */
    for (i = 0; i < n; i++) ph_eth(a, e, i < 14 ? 14 : i);                             /* cut anywhere */
    OK(nup == k + 2);
    memcpy(t, "\x05\x00\x00\x00\x00\x00\x00\x00", 8); ph_eth(a, e, mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 1, t, 8)); OK(nup == k + 2);    /* ICMP redirect */

    CASE("ssh goes to the cable address and its answers come back from 192.168.50.1, check sums right at every length and value");
    for (i = 0; i < 3000; i++) {
        unsigned len = 20 + i % 1441, z;                /* 20 to 1460 bytes behind the IP header */
        clr(); mk_tcp(t, 1024 + i * 7 % 60000, 22); for (z = 20; z < len; z++) t[z] = z * 31 + i;
        t[4] = i * 77; t[5] = i >> 3;
        n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 6, t, len); sum_ok(e, 1); OK(sum_ok(e, 0));
        ph_eth(a, e, n);
        OK(nup == 1 && uplen[0] == n && up[0][30] == 169 && up[0][31] == 254 && up[0][32] == 199 && up[0][33] == 99 && !memcmp(up[0] + 26, e + 26, 4) && sum_ok(up[0], 0) && !memcmp(up[0] + 52, e + 52, n - 52));
        mk_tcp(t, 22, 1024 + i * 7 % 60000); for (z = 20; z < len; z++) t[z] = z * 13 + i;
        n = mk_ip(e, a->mac, BSSID, WL_CABLE_IP, IP(a), 6, t, len); sum_ok(e, 1); wl_down(&W, e, n, T);
        k = ph_recv(a, x2); OK(k == n && !memcmp(x2 + 26, "\xc0\xa8\x32\x01", 4) && sum_ok(x2, 0) && !memcmp(x2 + 30, e + 30, 4) && !memcmp(x2 + 52, e + 52, n - 52));
    }
    clr(); n = mk_ip(e, a->mac, BSSID, WL_CABLE_IP, IP(a), 6, t, mk_tcp(t, 23, 5555)); wl_down(&W, e, n, T); OK(nair == 0);       /* telnet's answers: no */
    n = mk_ip(e, a->mac, BSSID, WL_CABLE_IP, IP(a), 17, t, mk_udp(t, 22, 5555, 20)); wl_down(&W, e, n, T); OK(nair == 0);
    n = mk_ip(e, a->mac, BSSID, WL_CABLE_IP, IP(a), 6, t, mk_tcp(t, 22, 5555)); e[20] = 0x20; wl_down(&W, e, n, T); OK(nair == 0);  /* a piece of a packet */
    n = mk_ip(e, a->mac, BSSID, WL_CABLE_IP, IP(a), 6, t, 12); wl_down(&W, e, n, T); OK(nair == 0);
    clr();

    CASE("the gate, CIC to device: every row; answers to what the CIC opened");
    W.st.down = 0;
    clr();
    OK(!up_tcp(a, IP(a), WL_CIC_IP, 5555, 30000));
    n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 6, t, mk_tcp(t, 30000, 5555)); wl_down(&W, e, n, T);
    k = ph_recv(a, t); OK(k == n && !memcmp(t, e, n) && W.st.down == 1);               /* arrives, encrypted for this phone, unchanged */
    OK(up_tcp(a, IP(a), WL_CIC_IP, 5555, 30000) && !up_tcp(a, IP(a), WL_CIC_IP, 5556, 30000) && !up_tcp(a, IP(a), WL_CIC_IP, 5555, 30001));
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 17, t, mk_udp(t, 5555, 30000, 4)); k = nup; ph_eth(a, e, n); OK(nup == k);     /* TCP was opened, not UDP */
    for (i = 0; i < 200; i++) { n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 17, t, mk_udp(t, 31000 + i, 53, 4)); wl_down(&W, e, n, T + i); }
    OK(!up_tcp(a, IP(a), WL_CIC_IP, 5555, 30000));                                     /* 200 newer ones pushed the old one out */
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 17, t, mk_udp(t, 53, 31199, 4)); k = nup; ph_eth(a, e, n); OK(nup == k + 1);
    clr(); k = W.st.down;
    n = mk_ip(e, a->mac, BSSID, 0xa9fec763u, IP(a), 6, t, mk_tcp(t, 1, 2)); wl_down(&W, e, n, T); OK(nair == 0);       /* passed on from the cable side */
    n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a) + 1, 6, t, mk_tcp(t, 1, 2)); wl_down(&W, e, n, T); OK(nair == 0);     /* a place nobody has */
    n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, 0xc0a832ffu, 17, t, mk_udp(t, 1, 2, 4)); wl_down(&W, e, n, T); OK(nair == 0);
    n = mk_ip(e, BC, BSSID, WL_CIC_IP, 0xffffffffu, 17, t, mk_udp(t, 1, 2, 4)); wl_down(&W, e, n, T); OK(nair == 0);
    n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 47, t, 8); wl_down(&W, e, n, T); OK(nair == 0);
    n = mk_ip(e, a->mac, a->mac, WL_CIC_IP, IP(a), 6, t, mk_tcp(t, 1, 2)); wl_down(&W, e, n, T); OK(nair == 0);       /* not from the CIC's interface */
    n = mk_ip(e, b->mac, BSSID, WL_CIC_IP, IP(a), 6, t, mk_tcp(t, 1, 2)); wl_down(&W, e, n, T);     /* the CIC's table names another device for this IP address: */
    OK(nair == 1 && !memcmp(air[0] + 4, a->mac, 6) && ph_open(a, 0, f) == n && !memcmp(f, a->mac, 6));   /* it goes to the address's holder, with its key */
    clr(); k = W.st.down;
    n = mk_ip(e, BC, BSSID, WL_CIC_IP, IP(a), 17, t, mk_udp(t, 1, 2, 4)); wl_down(&W, e, n, T); OK(nair == 0);
    n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 6, t, mk_tcp(t, 1, 2)); for (i = 0; i < n; i++) wl_down(&W, e, i, T);
    e[16] = 0xff; wl_down(&W, e, n, T); OK(nair == 0 && W.st.down == k);
    memcpy(e, BC, 6); memcpy(e + 6, BSSID, 6); memcpy(e + 12, "\x08\x06\x00\x01\x08\x00\x06\x04\x00\x01", 10); memcpy(e + 22, BSSID, 6); p32(e + 28, WL_CIC_IP); memset(e + 32, 0, 6); p32(e + 38, IP(a));
    wl_down(&W, e, 42, T); OK(nair == 0 && nup == 1 && up[0][21] == 2 && !memcmp(up[0] + 22, a->mac, 6) && !memcmp(up[0], BSSID, 6));   /* answered here */
    p32(e + 38, IP(a) + 1); wl_down(&W, e, 42, T); OK(nup == 1 && nair == 0);
    p32(e + 38, 0xa9fec763u); wl_down(&W, e, 42, T); OK(nup == 1 && nair == 0);

    CASE("hostile frames: cut anywhere, a bit changed, replayed, without encryption");
    fresh(); OK(ph_join(a));
    memcpy(t, "\x08\x00\x00\x00\x00\x01\x00\x01pingping", 16); n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 1, t, 16);
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, -1);
    for (i = 0; i < k; i++) wl_rx(&W, f, i, T);
    OK(nup == 0);
    for (i = 0; i < k * 8; i++) { memcpy(t, f, k); t[i / 8] ^= 1 << (i % 8); wl_rx(&W, t, k, T); }
    OK(nup <= 1);                             /* at most once: the bits the standard leaves unprotected ("sent again", sleep, numbering) */
    W.sta[0].ps = 0;                          /* the sleep bit is one of them */
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, -1);
    j = nup; wl_rx(&W, f, k, T); OK(nup == j + 1);                                     /* a true frame, once */
    wl_rx(&W, f, k, T); wl_rx(&W, f, k, T); OK(nup == j + 1 && W.st.rx_replay >= 2);   /* and never again */
    for (i = 0; i < 10; i++) { k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, -1); wl_rx(&W, f, k, T); }
    j = nup;
    a->pn -= 5; k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, -1); wl_rx(&W, f, k, T); OK(nup == j);        /* a packet number from the past */
    a->pn += 10;
    i = W.st.rx_plain_dropped; k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 0, 0, -1); wl_rx(&W, f, k, T); OK(nup == j && W.st.rx_plain_dropped == i + 1);    /* not encrypted */
    i = W.st.rx_frag; k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0x04, -1); wl_rx(&W, f, k, T); OK(nup == j && W.st.rx_frag == i + 1);                 /* a piece */
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, 0x80); wl_rx(&W, f, k, T); OK(nup == j && W.st.rx_frag == i + 2);                                    /* a bundle */
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, 5); wl_rx(&W, f, k, T); OK(nup == j + 1);                                /* with a traffic class: fine */
    wl_rx(&W, f, k, T); OK(nup == j + 1);
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, -1); f[1] |= 0x02; wl_rx(&W, f, k, T); OK(nup == j + 1);                 /* claims to come from an access point */
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, -1); f[4] ^= 2; wl_rx(&W, f, k, T); OK(nup == j + 1);                    /* for another network */
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, 1500, 1, 0, -1); wl_rx(&W, f, k, T); OK(nup == j + 2 && uplen[nup - 1] == 50);   /* the largest: taken (and cut to the packet inside) */
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, 1501, 1, 0, -1); wl_rx(&W, f, k, T); OK(nup == j + 2);
    memset(f, 0xff, sizeof f); for (i = 0; i < sizeof f; i++) wl_rx(&W, f, i, T);
    { uint32_t z = 99; unsigned before = W.st.up;                                      /* 300000 frames of noise shaped like ours */
      for (i = 0; i < 300000; i++) {
          n = 0; for (j = 0; j < 80; j++) { z = z * 1664525u + 1013904223u; t[j] = z >> 24; }
          z = z * 1664525u + 1013904223u; n = 10 + (z >> 24) % 70;
          t[0] &= 0xfc; if (i & 1) memcpy(t + 4, BSSID, 6); if (i & 2) memcpy(t + 10, a->mac, 6); if (i & 4) memcpy(t + 16, BSSID, 6);
          if (i & 8) { t[0] = "\x00\x20\x40\xa0\xb0\xc0\x08\x88\xa4\x48"[(z >> 8) % 10]; }
          if ((i & 48) == 48 && (t[0] & 0x0c) == 8) { memcpy(t + ((t[0] & 0x80) ? 26 : 24), "\xaa\xaa\x03\x00\x00\x00\x88\x8e\x02\x03\x00\x5f\x02\x01\x0a", 15); }
          wl_rx(&W, t, n, T + i / 100); if (i % 100 == 0) wl_tick(&W, T + i / 100);
      }
      T += 3000;
      OK(W.st.up == before && W.sta[0].state == WL_KEYED && !memcmp(W.sta[0].tk, a->tk, 16)); }
    clr(); n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 1, t, 8); t[0] = 0; W.sta[0].ps = 0; W.sta[0].psq_n = 0; wl_down(&W, e, n, T); OK(ph_recv(a, t) == n);   /* and it still works */

    CASE("one device never passes for another");
    fresh(); OK(ph_join(a) && ph_join(b) && b->idx == 1);
    memcpy(t, "\x08\x00\x00\x00\x00\x01\x00\x01pingping", 16);
    n = mk_ip(e, BSSID, b->mac, IP(b), WL_CIC_IP, 1, t, 16);
    k = ph_frame(a, f, BSSID, 0x0800, e + 14, n - 14, 1, 0, -1); memcpy(f + 10, b->mac, 6); wl_rx(&W, f, k, T);
    OK(nup == 0 && W.st.rx_mic_bad == 1);                                              /* a's key, b's address: does not open */
    { struct phone c = *a; memcpy(c.mac, b->mac, 6); c.pn = 100; ph_eth(&c, e, n); OK(nup == 0 && W.st.rx_mic_bad == 2); }
    n = mk_ip(e, BSSID, a->mac, IP(b), WL_CIC_IP, 1, t, 16); ph_eth(a, e, n); OK(nup == 0);     /* a's key and address, b's IP address */
    n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 1, t, 16); ph_eth(a, e, n); OK(nup == 1 && !memcmp(up[0] + 6, a->mac, 6));
    n = mk_ip(e, BSSID, b->mac, IP(b), WL_CIC_IP, 1, t, 16); ph_eth(b, e, n); OK(nup == 2 && !memcmp(up[1] + 6, b->mac, 6));
    n = mk_ip(e, b->mac, a->mac, IP(a), IP(b), 1, t, 16); ph_eth(a, e, n); OK(nup == 2 && nair == 4 + 4 + 0 + 0 + 0);   /* device to device: not passed on */
    clr(); n = mk_ip(e, b->mac, BSSID, WL_CIC_IP, IP(b), 1, t, 16); wl_down(&W, e, n, T);
    OK(nair == 1 && ph_open(b, 0, t) == n);                                            /* b's frame opens with b's key ... */
    memcpy(f, air[0], airlen[0]); OK(ccmp_decrypt(a->tk, f, 24, airlen[0], &pn) < 0);  /* ... and not with a's */

    CASE("wrong password: no key, the place is given back after the four tries");
    fresh(); ph_init(&ph[2], 3); memcpy(ph[2].pmk, PMK_WRONG, 32);
    ph_auth(&ph[2]); ph_assoc(&ph[2]); OK(ph_take(&ph[2], 1)); ph_m2(&ph[2], 0);
    OK(W.st.mic_wrong == 1 && W.sta[0].state == WL_ASSOC && W.sta[0].wpa == WPA_M1);
    ph_m4(&ph[2], 0); OK(W.sta[0].state == WL_ASSOC);
    n = mk_ip(e, BSSID, ph[2].mac, WL_CIC_IP + 1, WL_CIC_IP, 1, t, 16); ph[2].idx = 0; ph_eth(&ph[2], e, n); OK(nup == 0);
    tick_to(T + 4100); OK(W.sta[0].state == WL_FREE && W.st.join_timeout == 1);        /* 4 tries, 1 s apart */
    n = 0; OK(ph_last(&ph[2], 0xc0, &n) != NULL);                                      /* and told so */
    memcpy(ph[2].pmk, PMK, 32); OK(ph_join(&ph[2]));                                   /* with the right one it gets in */

    CASE("messages lost: sent again with the next counter, an answer to an earlier one counts");
    fresh();
    ph_auth(a); ph_assoc(a); OK(ph_take(a, 1) && a->replay == 1);
    { uint8_t an[32]; memcpy(an, a->anonce, 32);
      clr(); tick_to(T + 1000); OK(nair == 1 && ph_take(a, 1) && a->replay == 2 && !memcmp(an, a->anonce, 32));
      tick_to(T + 1000); OK(ph_take(a, 1) && a->replay == 3);
      a->replay = 2; ph_m2(a, 0); OK(W.sta[0].wpa == WPA_M3);                          /* answers the second M1 */
      OK(ph_take(a, 3) && a->replay == 4); }
    clr(); tick_to(T + 1000); OK(nair == 1 && ph_take(a, 3) && a->replay == 5);        /* M4 lost: M3 again */
    a->replay = 3; ph_m4(a, 0); OK(W.sta[0].state != WL_KEYED);                        /* a counter from before M3 */
    a->replay = 9; ph_m4(a, 0); OK(W.sta[0].state != WL_KEYED);                        /* one we never used */
    a->replay = 5; a->kck[0] ^= 1; ph_m4(a, 0); OK(W.sta[0].state != WL_KEYED && W.st.mic_wrong == 1); a->kck[0] ^= 1;
    ph_m4(a, 0); OK(W.sta[0].state == WL_KEYED);
    fresh(); ph_auth(a); ph_assoc(a); tick_to(T + 4000); OK(W.sta[0].state == WL_FREE);       /* nobody answers M1: 4 tries */
    fresh(); ph_auth(a); tick_to(T + 9900); OK(W.sta[0].state == WL_AUTH); tick_to(T + 200); OK(W.sta[0].state == WL_FREE);
    fresh(); ph_auth(a); ph_assoc(a); OK(ph_take(a, 1)); a->replay = 7; ph_m2(a, 0); OK(W.sta[0].wpa == WPA_M1);    /* M2 with a counter from the future */
    a->replay = 1; { uint8_t bad[30]; uint8_t m[200]; memcpy(bad, RSN, 22); bad[13] = 2; ph_keys(a); ph_data(a, BSSID, 0x888e, m, ph_msg(a, m, 0, bad, 22), 0); }
    OK(W.sta[0].state == WL_FREE);                                                     /* M2 names another cipher than the association did */
    fresh(); ph_auth(a); ph_assoc(a); OK(ph_take(a, 1)); ph_keys(a);
    { uint8_t m[400]; k = ph_msg(a, m, 0, RSN, 22);
      for (i = 0; i < k; i++) ph_data(a, BSSID, 0x888e, m, i, 0);                      /* M2 cut anywhere */
      OK(W.sta[0].wpa == WPA_M1);
      m[2] = 0xff; ph_data(a, BSSID, 0x888e, m, k, 0); m[2] = 0; m[98] = 200; ph_data(a, BSSID, 0x888e, m, k, 0); m[98] = 22;
      m[99 + 1] = 200; { uint8_t mic[20]; memset(m + 81, 0, 16); hmac1(a->kck, m, k, mic); memcpy(m + 81, mic, 16); } ph_data(a, BSSID, 0x888e, m, k, 0);   /* right check value, element too long */
      OK(W.sta[0].state != WL_KEYED && W.sta[0].wpa != WPA_M3); }

    CASE("a repeated message 4 (KRACK), a repeated message 2: keys and packet numbers stay");
    fresh(); OK(ph_join(a));
    memcpy(t, "\x00\x00\x00\x00\x00\x01\x00\x01pingping", 16);
    for (i = 0; i < 7; i++) { n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 1, t, 16); wl_down(&W, e, n, T); }
    t[0] = 8; for (i = 0; i < 5; i++) { n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 1, t, 16); ph_eth(a, e, n); }
    OK(W.sta[0].tx_pn == 7 && W.sta[0].rx_pn[16] == 5 && nup == 5);
    { struct phone old = *a; uint8_t tk[16]; memcpy(tk, W.sta[0].tk, 16);
      a->replay = 2; ph_m4(a, 0); *a = old; ph_m4(a, 1); a->replay = 1; ph_m2(a, 1); *a = old; a->pn += 2;
      a->replay = 1; ph_m2(a, 0); a->replay = 2; ph_m4(a, 0); *a = old; a->pn += 2;
      OK(W.sta[0].tx_pn == 7 && W.sta[0].rx_pn[16] >= 5 && !memcmp(tk, W.sta[0].tk, 16) && W.sta[0].state == WL_KEYED && W.st.rekeyed == 0);
      OK(W.st.handshake_ignored >= 2);
      clr(); t[0] = 0; n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 1, t, 16); wl_down(&W, e, n, T);
      OK(nair == 1 && air[0][24] == 8 && air[0][25] == 0 && air[0][28] == 0);          /* the next packet number is 8, not 1 */
      wl_rx(&W, f, 0, T); }

    CASE("a keyed device and frames anybody can send: goodbye, authentication, association in its name");
    fresh(); OK(ph_join(a) && W.sta[0].nth == 1);
    ph_mgmt(a, 0xc0, (const uint8_t *)"\x03\x00", 2); ph_mgmt(a, 0xa0, (const uint8_t *)"\x08\x00", 2);
    OK(W.sta[0].state == WL_KEYED && W.st.bye_ignored == 2);
    ph_auth(a); OK(W.sta[0].state == WL_KEYED && ph_status(a, 0xb0, 4) == 0);
    { uint8_t tk[16]; memcpy(tk, W.sta[0].tk, 16);
      ph_assoc(a); OK(W.sta[0].state == WL_KEYED && W.sta[0].wpa == WPA_M1 && !memcmp(tk, W.sta[0].tk, 16));
      memcpy(t, "\x08\x00\x00\x00\x00\x01\x00\x01pingping", 16); n = mk_ip(e, BSSID, a->mac, IP(a), WL_CIC_IP, 1, t, 16);
      ph_eth(a, e, n); OK(nup == 1);                                                   /* its traffic goes on meanwhile */
      tick_to(T + 5000); OK(W.sta[0].state == WL_KEYED && W.sta[0].wpa == WPA_DONE && !memcmp(tk, W.sta[0].tk, 16));
      ph_eth(a, e, n); OK(nup == 2);                                                   /* and after the pretended handshake ran out */
      { struct phone liar = *a; memcpy(liar.pmk, PMK_WRONG, 32); ph_assoc(&liar); OK(ph_take(&liar, 1)); ph_m2(&liar, 0); OK(W.st.mic_wrong == 1 && !memcmp(tk, W.sta[0].tk, 16)); }
      tick_to(T + 5000); ph_eth(a, e, n); OK(nup == 3 && W.sta[0].nth == 1);           /* none of this is a new join */
      /* the phone itself lost its keys and joins again: new keys, counters from the start */
      { struct phone again; ph_init(&again, 1); memset(again.snonce, 0x99, 32);
        OK(ph_join(&again) && W.st.rekeyed == 1 && W.st.joined == 1 && memcmp(tk, W.sta[0].tk, 16));
        k = nup; ph_eth(a, e, n); OK(nup == k);                                        /* the old key is dead */
        again.idx = 0; ph_eth(&again, e, n); OK(nup == k + 1);
        OK(W.sta[0].nth == 2); ph_m4(&again, 1); OK(W.sta[0].nth == 2);                /* main.c tells the program with IPv6 by this number; message 4 again is no join */
        sta_free(&W, &W.sta[0], 0, 0); ph_init(&again, 1); OK(ph_join(&again) && again.idx == 0 && W.sta[0].nth == 3); } }      /* a new place does not begin at 1 again */
    { struct phone s5; ph_init(&s5, 9); n = mk_ip(e, BSSID, s5.mac, IP(a), WL_CIC_IP, 1, t, 16); clr(); ph_eth(&s5, e, n);
      OK(nup == 0 && nair == 1 && air[0][0] == 0xc0 && air[0][24] == 7); }            /* data from a stranger: told to join */
    ph_init(&ph[4], 8); ph_assoc(&ph[4]); OK(ph_status(&ph[4], 0xc0, 0) == 6);        /* association without authentication */

    CASE("association requests we refuse");
    fresh(); ph_auth(a);
    { uint8_t body[120], r2[40];
      ph_mgmt(a, 0x00, body, assoc_body(body, RSN, 0)); OK(ph_status(a, 0x10, 2) == 40 && W.sta[0].state == WL_FREE);          /* no RSN element */
      memcpy(r2, RSN, 22); r2[7] = 2; tick_to(T + 100); ph_auth(a); ph_mgmt(a, 0x00, body, assoc_body(body, r2, 22)); OK(ph_status(a, 0x10, 2) == 41);   /* TKIP for all */
      memcpy(r2, RSN, 22); r2[13] = 2; tick_to(T + 100); ph_auth(a); ph_mgmt(a, 0x00, body, assoc_body(body, r2, 22)); OK(ph_status(a, 0x10, 2) == 42);
      memcpy(r2, RSN, 22); r2[19] = 1; tick_to(T + 100); ph_auth(a); ph_mgmt(a, 0x00, body, assoc_body(body, r2, 22)); OK(ph_status(a, 0x10, 2) == 43); /* 802.1X */
      memcpy(r2, RSN, 22); r2[20] = 0x40; tick_to(T + 100); ph_auth(a); ph_mgmt(a, 0x00, body, assoc_body(body, r2, 22)); OK(ph_status(a, 0x10, 2) == 31);
      memcpy(r2, RSN, 22); r2[2] = 2; tick_to(T + 100); ph_auth(a); ph_mgmt(a, 0x00, body, assoc_body(body, r2, 22)); OK(ph_status(a, 0x10, 2) == 44);
      memcpy(r2, RSN, 22); r2[1] = 6; tick_to(T + 100); ph_auth(a); ph_mgmt(a, 0x00, body, assoc_body(body, r2, 8)); OK(ph_status(a, 0x10, 2) == 40);
      tick_to(T + 100); ph_auth(a); n = assoc_body(body, RSN, 22); body[6] = 'X'; ph_mgmt(a, 0x00, body, n); OK(ph_status(a, 0x10, 2) == 1);     /* another name */
      ph_auth(a); n = assoc_body(body, RSN, 22); for (i = 0; i < n; i++) { tick_to(T + 100); ph_mgmt(a, 0x00, body, i); if (W.sta[0].state == WL_FREE) ph_auth(a); }
      OK(W.sta[0].state != WL_KEYED && W.sta[0].state != WL_ASSOC);
      tick_to(T + 100); ph_mgmt(a, 0xb0, (const uint8_t *)"\x01\x00\x01\x00\x00\x00", 6); OK(ph_status(a, 0xb0, 4) == 13);                       /* shared-key authentication */
      ph_mgmt(a, 0xb0, (const uint8_t *)"\x00\x00\x03\x00\x00\x00", 6); OK(ph_status(a, 0xb0, 4) == 14);
      for (i = 0; i < 6; i++) ph_mgmt(a, 0xb0, (const uint8_t *)"\x00\x00\x01\x00\x00\x00", i);
      tick_to(T + 100);
      n = assoc_body(body, RSN, 22); f[0] = 0x00; f[1] = 0x40; memcpy(f + 4, BSSID, 6); memcpy(f + 10, a->mac, 6); memcpy(f + 16, BSSID, 6); memcpy(f + 24, body, n);
      clr(); wl_rx(&W, f, 24 + n, T); OK(nair == 0);                                   /* "encrypted" management frame */
      memcpy(f + 10, BSSID, 6); f[1] = 0; wl_rx(&W, f, 24 + n, T); memcpy(f + 10, BC, 6); wl_rx(&W, f, 24 + n, T); OK(nair == 0); }   /* from our own address, from "everybody" */

    CASE("four devices; the fifth is refused and nobody is pushed out while all answer");
    fresh();
    for (i = 0; i < 4; i++) { OK(ph_join(&ph[i]) && ph[i].idx == i); tick_to(T + 100); }
    OK(wl_keyed(&W) == 4);
    ph_auth(&ph[4]); OK(ph_status(&ph[4], 0xb0, 4) == 17 && W.st.refused_full == 1 && wl_keyed(&W) == 4);
    for (j = 0; j < 30; j++) {                                                         /* 300 s: every device answers when asked */
        clr(); tick_to(T + 10000);
        for (i = 0; i < 4; i++) {
            const uint8_t *q = ph_last(&ph[i], 0x48, &n);
            OK(q != NULL);                                                             /* it was asked */
            memcpy(f, "\x48\x01\x00\x00", 4); memcpy(f + 4, BSSID, 6); memcpy(f + 10, ph[i].mac, 6); memcpy(f + 16, BSSID, 6); f[22] = f[23] = 0;
            wl_rx(&W, f, 24, T);
        }
        tick_to(T + 100);
        ph_auth(&ph[4]); OK(ph_status(&ph[4], 0xb0, 4) == 17);
    }
    OK(wl_keyed(&W) == 4 && W.st.reused == 0);
    for (i = 0; i < 4; i++) OK(!memcmp(W.sta[i].mac, ph[i].mac, 6) && !memcmp(W.sta[i].tk, ph[i].tk, 16));

    CASE("the 90 s rule: a place is reused only for a fifth device, and only one that stayed silent");
    /* from here phone 2 (place 1) is gone without a word; the others answer */
    for (j = 0; j < 8; j++) {
        tick_to(T + 10000);
        for (i = 0; i < 4; i++) if (i != 1) { memcpy(f, "\x48\x01\x00\x00", 4); memcpy(f + 4, BSSID, 6); memcpy(f + 10, ph[i].mac, 6); memcpy(f + 16, BSSID, 6); wl_rx(&W, f, 24, T); }
        ph_auth(&ph[4]); OK(ph_status(&ph[4], 0xb0, 4) == 17 && wl_keyed(&W) == 4);    /* 10 s ... 80 s: still its place */
        tick_to(T + 100);
    }
    OK(W.sta[1].state == WL_KEYED);
    tick_to(T + 30000); OK(W.sta[1].state == WL_KEYED && wl_keyed(&W) == 4);           /* silent for 110 s, and nobody wants in: it stays */
    for (i = 0; i < 4; i++) if (i != 1) { memcpy(f, "\x48\x01\x00\x00", 4); memcpy(f + 4, BSSID, 6); memcpy(f + 10, ph[i].mac, 6); memcpy(f + 16, BSSID, 6); wl_rx(&W, f, 24, T); }
    clr(); OK(ph_join(&ph[4]) && ph[4].idx == 1 && W.st.reused == 1 && wl_keyed(&W) == 4);
    OK(ph_last(&ph[1], 0xc0, &n) != NULL);                                             /* the old holder is told, should it still listen */
    for (i = 0; i < 4; i++) if (i != 1) OK(!memcmp(W.sta[i].mac, ph[i].mac, 6) && !memcmp(W.sta[i].tk, ph[i].tk, 16) && W.sta[i].state == WL_KEYED);
    ph_auth(&ph[5]); OK(ph_status(&ph[5], 0xb0, 4) == 17);                             /* a sixth: all four answer, refused */
    { struct phone back; ph_init(&back, 2); memset(back.snonce, 0x77, 32); ph_auth(&back); OK(ph_status(&back, 0xb0, 4) == 17); }   /* the one that lost its place comes back: full */

    CASE("sleeping devices: frames kept, announced in the beacon, handed out on request, in order");
    fresh(); OK(ph_join(a) && ph_join(b)); nbcn = 0;
    memcpy(f, "\x48\x11\x00\x00", 4); memcpy(f + 4, BSSID, 6); memcpy(f + 10, a->mac, 6); memcpy(f + 16, BSSID, 6); f[22] = f[23] = 0;
    wl_rx(&W, f, 24, T); OK(W.sta[0].ps == 1 && nbcn == 0);
    clr(); memcpy(t, "\x00\x00\x00\x00\x00\x01\x00\x00", 8);
    for (i = 0; i < WL_PSQ + 2; i++) { t[7] = i; n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 1, t, 8); wl_down(&W, e, n, T); }
    OK(nair == 0 && W.sta[0].psq_n == WL_PSQ && W.st.psq_drop == 2 && nbcn == 1); wl_tick(&W, T += 100); OK(nbcn == 1 && W.st.wait_n == 0 && bcn[32] == WL_BEACON && bcn[bcnlen - 23] == 0x02);
    n = mk_ip(e, b->mac, BSSID, WL_CIC_IP, IP(b), 1, t, 8); wl_down(&W, e, n, T); OK(nair == 1);     /* the one that is awake is served at once */
    clr(); memcpy(x, "\xa4\x10\x01\xc0", 4); memcpy(x + 4, BSSID, 6); memcpy(x + 10, a->mac, 6);
    wl_rx(&W, x, 16, T); OK(nair == 1 && (air[0][1] & 0x20) && ph_open(a, 0, t) == 42 && t[41] == 0);   /* one, "more are waiting" */
    for (i = 0; i < 16; i++) wl_rx(&W, x, i, T);
    OK(nair == 1);
    f[1] = 0x01; wl_rx(&W, f, 24, T);                                                  /* awake: the rest, in order */
    OK(W.st.wait_n == 2 && W.st.wait_max == 100 && W.st.wait_ms == 100);
    OK(nair == WL_PSQ && W.sta[0].ps == 0 && W.sta[0].psq_n == 0 && nbcn == 1);
    for (i = 1; i < WL_PSQ; i++) OK(ph_open(a, i, t) == 42 && t[41] == i && ((air[i][1] & 0x20) != 0) == (i < WL_PSQ - 1));
    for (i = 0; i < 48; i++) wl_tick(&W, T += 100);
    OK(nbcn == 1); for (i = 0; i < 4; i++) wl_tick(&W, T += 100); OK(nbcn == 2 && bcn[bcnlen - 23] == 0);         /* "waiting" goes out 5 s later, once */
    nbcn = 0; for (i = 0; i < 200; i++) {                                              /* 200 short naps in 20 s with a frame in each: announced once */
        f[1] = 0x11; wl_rx(&W, f, 24, T); t[7] = i; n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 1, t, 8); clr(); wl_down(&W, e, n, T); OK(nair == 0);
        f[1] = 0x01; wl_rx(&W, f, 24, T); OK(nair == 1); wl_tick(&W, T += 100); OK(bcn[bcnlen - 23] == 0x02);
    } OK(nbcn == 1 && W.st.naps == 201);
    for (i = 0; i < 100; i++) {                                                        /* naps over a tick: the phone is told, and "waiting" stays as long as it naps like this */
        f[1] = 0x11; wl_rx(&W, f, 24, T); n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 1, t, 8); wl_down(&W, e, n, T); wl_tick(&W, T += 100); OK(bcn[bcnlen - 23] == 0x02);
        f[1] = 0x01; wl_rx(&W, f, 24, T); wl_tick(&W, T += 100);
    } OK(nbcn == 1); for (i = 0; i < 52; i++) wl_tick(&W, T += 100); OK(nbcn == 2 && bcn[bcnlen - 23] == 0);
    f[1] = 0x11; wl_rx(&W, f, 24, T); clr(); wl_rx(&W, x, 16, T); OK(nair == 1 && air[0][0] == 0x48 && !(air[0][1] & 0x20)); f[1] = 0x01; wl_rx(&W, f, 24, T);   /* it asks and nothing is there: said so */
    f[1] = 0x11; wl_rx(&W, f, 24, T); clr(); nbcn = 0;                                 /* asleep and quiet: asked through the beacon */
    tick_to(T + 10100); OK(!ph_last(a, 0x48, &n) && nbcn == 1 && bcn[bcnlen - 23] == 0x02 && W.sta[0].probe_pending);
    clr();
    { uint32_t heard = W.sta[0].t_heard; wl_rx(&W, x, 16, T); OK(nair == 1 && air[0][0] == 0x48 && W.sta[0].t_heard != heard); for (i = 0; i < 52; i++) wl_tick(&W, T += 100); OK(nbcn == 2 && bcn[bcnlen - 23] == 0); }

}

int main(void)
{
    all(); six(); HW = 1; printf("\nthe same with a chip that encrypts:\n"); all(); six(); OK(keys > 10);
#undef wl_rx
    CASE("the chip's word counts only for a device whose key it has; a device that leaves: its key is overwritten, not left out; a new key: the numbers go on");
    { struct phone p, *a = &p; uint8_t f[200], e[200], t[60] = { 0 }; unsigned n, bad; uint64_t pn; int k = keys;
      fresh(); ph_init(a, 1); OK(ph_join(a) && W.sta[0].hw && keys == k + 1 && !memcmp(CAM[0].tk, W.sta[0].tk, 16));
      memset(f, 0, sizeof f); f[0] = 0x08; f[1] = 0x41; memcpy(f + 4, BSSID, 6); memcpy(f + 10, a->mac, 6); memcpy(f + 16, BSSID, 6); f[24] = 200; f[27] = 0x20; memcpy(f + 32, "\xaa\xaa\x03\0\0\0\x08\x06", 8);
      bad = W.st.rx_mic_bad; pn = W.sta[0].rx_pn[16]; wl_rx_opened(&W, f, 100, T); OK(W.st.rx_mic_bad == bad && W.sta[0].rx_pn[16] == 200 && pn < 200); wl_rx_opened(&W, f, 100, T); OK(W.st.rx_replay > 0 && W.sta[0].rx_pn[16] == 200);
      for (n = 0; n < 60; n++) wl_rx_opened(&W, f, n, T);
      f[24] = 201; W.sta[0].hw = 0; bad = W.st.rx_mic_bad; wl_rx_opened(&W, f, 100, T); OK(W.st.rx_mic_bad == bad + 1 && W.sta[0].rx_pn[16] == 200); W.sta[0].hw = 1;
      wl_rx(&W, f, 100, T); OK(W.st.rx_mic_bad == bad + 2);              /* not opened by the chip: checked by us, and it is not genuine */
      n = mk_ip(e, a->mac, BSSID, WL_CIC_IP, IP(a), 1, t, 8); wl_down(&W, e, n, T); wl_down(&W, e, n, T); pn = W.sta[0].tx_pn; OK(pn >= 2);
      { struct phone again; uint8_t was[16]; memcpy(was, CAM[0].tk, 16); ph_init(&again, 1); memset(again.snonce, 0x99, 32); OK(ph_join(&again) && W.st.rekeyed == 1 && memcmp(was, CAM[0].tk, 16) && !memcmp(CAM[0].tk, W.sta[0].tk, 16) && W.sta[0].tx_pn >= pn); clr(); wl_down(&W, e, n, T); OK(nair == 1 && W.sta[0].tx_pn > pn); }
      { uint8_t was[16]; memcpy(was, CAM[0].tk, 16); k = keys; sta_free(&W, &W.sta[0], 0, 0); OK(keys == k + 1 && CAM[0].on && memcmp(CAM[0].tk, was, 16)); }
    }

    printf(fails ? "FAILED: %d of %d checks\n" : "access point logic: all %d checks ok\n", fails ? fails : checks, checks);
    return fails != 0;
}
