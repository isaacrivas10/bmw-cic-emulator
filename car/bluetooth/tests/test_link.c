/* test_link.c -- connections, pairing, channels and the service answers, against a pretend controller with pretend phones. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../bt.h"

static unsigned checks, bad;
#define OK(c) do { checks++; if (!(c)) { bad++; if (bad < 25) printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define CASE(t) printf("  %s\n", t)

static struct bt B; static uint32_t T;
static uint8_t evq[64][300]; static unsigned evl[64], evn;             /* events the controller has ready */
static uint8_t air[256][1100]; static unsigned airl[256], nair;         /* ACL packets we sent */
static unsigned last_op, count[0x10000], saves, states; static uint8_t last[260]; static char logs[60000];

static void ev(unsigned code, const void *d, unsigned n) { if (evn < 64) { evq[evn][0] = code; evq[evn][1] = n; memcpy(evq[evn] + 2, d, n); evl[evn++] = 2 + n; } }
static void c_cmd(struct bt *b, const uint8_t *p, unsigned len)
{
    unsigned op = p[0] | p[1] << 8, st = op >> 10 == 1 && (op & 0x3ff) != 0x0b && (op & 0x3ff) != 0x0c && (op & 0x3ff) != 0x0e && (op & 0x3ff) < 0x2b;
    uint8_t r[20] = { 1, op, op >> 8 }; unsigned n = 4;
    (void)b;
    OK(len == 3u + p[2]); last_op = op; memcpy(last, p + 3, p[2]); count[op]++;
    if (st) { uint8_t s[4] = { 0, 1, op, op >> 8 }; ev(0x0f, s, 4); return; }
    if (op == 0x1001) { r[4] = 8; r[10] = 0x99; r[11] = 0x99; n = 12; }
    if (op == 0x1005) { r[4] = 0xfd; r[5] = 0x03; r[7] = 8; n = 11; }   /* 1021 bytes, 8 packets */
    if (op == 0x1009) n = 10;
    ev(0x0e, r, n);
}
static void c_acl(struct bt *b, const uint8_t *p, unsigned n) { OK(n >= 4 && n == 4u + (p[2] | p[3] << 8) && n <= 1025); if (nair < 256) { memcpy(air[nair], p, n); airl[nair++] = n; } (void)b; }
static void c_log(struct bt *b, const char *t) { (void)b; if (strlen(logs) + strlen(t) + 2 < sizeof logs) { strcat(logs, t); strcat(logs, "\n"); } }
static void c_state(struct bt *b) { (void)b; states++; }
static void c_save(struct bt *b) { (void)b; saves++; }
static const struct bt_ops OPS = { c_cmd, c_acl, c_log, c_state, c_save };
static void pump(void) { while (evn) { uint8_t *e = malloc(evl[0]); unsigned n = evl[0]; memcpy(e, evq[0], n); evn--; memmove(evq, evq + 1, evn * sizeof evq[0]); memmove(evl, evl + 1, evn * sizeof evl[0]); bt_event(&B, e, n, T); free(e); } }
static void run(unsigned ms) { unsigned i; for (i = 0; i < ms; i += 100) { T += 100; bt_tick(&B, T); pump(); } }
static void ready(void) { struct bt_phone keep[BT_PHONES]; memcpy(keep, B.phone, sizeof keep); bt_init(&B, &OPS, NULL, 0, NULL, 0, "BMW CIC"); memcpy(B.phone, keep, sizeof keep); evn = nair = 0; memset(count, 0, sizeof count); logs[0] = 0; saves = 0; bt_start(&B, T); pump(); }

/* a phone */
static uint8_t adr[16][6]; static void who(unsigned i) { memset(adr[i], i, 6); adr[i][5] = 0xa0; }
static void calls(unsigned i) { uint8_t d[10] = { 0 }; who(i); memcpy(d, adr[i], 6); d[9] = 1; ev(0x04, d, 10); pump(); }
static void connected(unsigned i, unsigned handle) { uint8_t d[11] = { 0 }; d[1] = handle; memcpy(d + 3, adr[i], 6); d[9] = 1; ev(0x03, d, 11); pump(); }
static void ev_a(unsigned code, unsigned i, const void *more, unsigned n) { uint8_t d[40]; memcpy(d, adr[i], 6); if (n) memcpy(d + 6, more, n); ev(code, d, 6 + n); pump(); }
static void key(unsigned i, unsigned type) { uint8_t k[17]; memset(k, 0x40 + i, 16); k[16] = type; ev_a(0x18, i, k, 17); }
static void encrypted(unsigned handle) { uint8_t d[4] = { 0, handle, 0, 1 }; ev(0x08, d, 4); pump(); }
static void left(unsigned handle) { uint8_t d[4] = { 0, handle, 0, 0x08 }; ev(0x05, d, 4); pump(); }
static void sent(unsigned handle, unsigned n) { uint8_t d[5] = { 1, handle, 0, n, 0 }; ev(0x13, d, 5); pump(); }
static unsigned phones(void) { unsigned i, n = 0; for (i = 0; i < BT_PHONES; i++) n += B.phone[i].used; return n; }
static void pairs(unsigned i, unsigned handle)          /* the whole of it, code confirmed */
{
    bt_make_visible(&B, 180); pump(); calls(i); connected(i, handle); ev_a(0x31, i, NULL, 0); ev_a(0x33, i, "\x40\xe2\x01\x00", 4); bt_answer(&B, 1); pump(); { uint8_t d[7] = { 0 }; memcpy(d + 1, adr[i], 6); ev(0x36, d, 7); pump(); }
    key(i, 5); encrypted(handle);
}

/* channels: what the phone sends, in pieces of the size asked */
static void tx(unsigned handle, unsigned cid, const uint8_t *p, unsigned n, unsigned piece)
{
    uint8_t f[4 + 1100]; unsigned at = 0, tot = 4 + n;
    f[0] = n; f[1] = n >> 8; f[2] = cid; f[3] = cid >> 8; memcpy(f + 4, p, n);
    while (at < tot) { unsigned k = tot - at < piece ? tot - at : piece; uint8_t *a = malloc(4 + k); a[0] = handle; a[1] = (at ? 1 : 2) << 4; a[2] = k; a[3] = k >> 8; memcpy(a + 4, f + at, k); bt_acl(&B, a, 4 + k, T); free(a); at += k; }
    pump();
}
static const uint8_t *sigrsp(unsigned code) { unsigned i; for (i = nair; i--; ) if (airl[i] >= 12 && air[i][6] == 1 && air[i][7] == 0 && air[i][8] == code) return air[i] + 12; return NULL; }
static unsigned open_chan(unsigned handle, unsigned psm, unsigned mine, unsigned mtu, unsigned piece)      /* returns their (our) channel number, 0 = refused */
{
    uint8_t s[16] = { 2, 9, 4, 0, psm, psm >> 8, mine, mine >> 8 }; const uint8_t *r; unsigned cid;
    nair = 0; tx(handle, 1, s, 8, piece); r = sigrsp(3); OK(r != NULL); if (!r || r[4]) return 0;
    cid = r[0] | r[1] << 8; OK((r[2] | r[3] << 8) == (int)mine && sigrsp(4) != NULL);
    { uint8_t c[12] = { 4, 10, 8, 0, cid, cid >> 8, 0, 0, 1, 2, mtu, mtu >> 8 }; tx(handle, 1, c, 12, piece); r = sigrsp(5); OK(r && !r[4]); }
    { uint8_t c[10] = { 5, 1, 6, 0, cid, cid >> 8, 0, 0, 0, 0 }; tx(handle, 1, c, 10, piece); }
    sent(handle, 200);
    return cid;
}
static unsigned ask(unsigned handle, unsigned cid, const uint8_t *q, unsigned n, uint8_t *o, unsigned piece)       /* one question, one answer */
{
    nair = 0; tx(handle, cid, q, n, piece); sent(handle, 200);
    if (nair != 1) return 0;
    memcpy(o, air[0] + 8, airl[0] - 8); return airl[0] - 8;
}

/* serial: the phone's side, with its own way to the check value (the published polynomial x8+x2+x+1, high bit first on turned bytes) */
static unsigned turn(unsigned v) { unsigned i, o = 0; for (i = 0; i < 8; i++) if (v & 1u << i) o |= 0x80u >> i; return o; }
static uint8_t chk(const uint8_t *p, unsigned n) { unsigned c = 0xff, i; while (n--) { c ^= turn(*p++); for (i = 0; i < 8; i++) c = c & 0x80 ? (c << 1 ^ 0x07) & 0xff : c << 1; } return 0xff - turn(c); }
static void sf(unsigned h, unsigned cid, unsigned addr, unsigned kind, int cr, const void *d, unsigned n)
{
    uint8_t f[1100]; unsigned k = 0; f[k++] = addr; f[k++] = kind; if (n < 128) f[k++] = n << 1 | 1; else { f[k++] = n << 1; f[k++] = n >> 7; }
    if (kind == 0xff) f[k++] = cr;
    if (n) memcpy(f + k, d, n); f[k + n] = chk(f, (kind | 0x10) == 0xff ? 2 : k); tx(h, cid, f, k + n + 1, 1000); sent(h, 200);
}
static const uint8_t *rfr(unsigned addr, unsigned kind) { unsigned i; for (i = 0; i < nair; i++) if (airl[i] >= 12 && air[i][8] == addr && (air[i][9] & (kind == 0xef ? 0xef : 0xff)) == kind) return air[i] + 8; return NULL; }
/* what the phone gets on serial channel 8, put together, while it gives CREDITS frames at a time */
static uint8_t in8[2000]; static unsigned in8n, in8f;
static void take8(void) { unsigned i; for (i = 0; i < nair; i++) if (airl[i] > 12 && air[i][8] == 0x41 && (air[i][9] & 0xef) == 0xef) { const uint8_t *q = air[i] + 8; unsigned n = q[2] >> 1, k = 3; if (!(q[2] & 1)) n |= q[3] << 7, k = 4; if (q[1] == 0xff) k++; OK(12 + k - 4 + n + 1 == airl[i] && chk(q, 2) == q[k + n]); memcpy(in8 + in8n, q + k, n); in8n += n; in8f += n != 0; } nair = 0; }
static unsigned serial_up(unsigned credits, unsigned mtu)      /* returns the L2CAP channel; serial channel 8 open */
{
    unsigned cid; uint8_t pn[10] = { 0x83, 0x11, 16, 0xf0, 7, 0, mtu, mtu >> 8, 0, credits }, ms[4] = { 0xe3, 0x05, 0x43, 0x8d }; const uint8_t *q;
    ready(); bt_wireless(&B, "CIC-test", "secret words", "02:43:49:43:00:01", "192.168.50.1", 5288); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200);
    cid = open_chan(0x0b, 3, 0x70, 672, 1000); OK(cid != 0); nair = 0; in8n = in8f = 0;
    sf(0x0b, cid, 0x03, 0x3f, 0, NULL, 0); q = rfr(0x03, 0x73); OK(q && !memcmp(q, "\x03\x73\x01\xd7", 4));                    /* the standard's bytes for "yes" */
    nair = 0; sf(0x0b, cid, 0x03, 0xef, 0, pn, 10); q = rfr(0x01, 0xef); OK(q && q[3] == 0x81 && q[5] == 16 && q[6] == 0xe0 && (q[9] | q[10] << 8) <= (int)mtu && q[12] == 7);
    nair = 0; sf(0x0b, cid, 0x43, 0x3f, 0, NULL, 0); OK(rfr(0x43, 0x73) != NULL && rfr(0x01, 0xef) != NULL); take8();
    sf(0x0b, cid, 0x03, 0xef, 0, ms, 4); take8();
    return cid;
}

/* the phone's side when we call: takes our channel to PSM, its number there is MINE; returns our number */
static unsigned take_chan(unsigned handle, unsigned psm, unsigned mine)
{
    const uint8_t *r = sigrsp(2); unsigned cid; OK(r && (r[0] | r[1] << 8) == (int)psm); if (!r) return 0;
    cid = r[2] | r[3] << 8;
    { uint8_t s[12] = { 3, r[-3], 8, 0, mine, mine >> 8, cid, cid >> 8, 0, 0, 0, 0 }; nair = 0; tx(handle, 1, s, 12, 1000); OK(sigrsp(4) != NULL); }
    { uint8_t c[10] = { 5, 1, 6, 0, cid, cid >> 8, 0, 0, 0, 0 }; tx(handle, 1, c, 10, 1000); }
    { uint8_t c[12] = { 4, 10, 8, 0, cid, cid >> 8, 0, 0, 1, 2, 0xa0, 2 }; tx(handle, 1, c, 12, 1000); }
    sent(handle, 200); return cid;
}
static const uint8_t *data_to(unsigned cid) { unsigned i; for (i = nair; i--; ) if (airl[i] > 8 && (air[i][6] | air[i][7] << 8) == (int)cid) return air[i] + 8; return NULL; }
/* our question where the headset service is, answered: serial channel CH (0: there is none) */
static void say_where(unsigned ch)
{
    uint8_t none[] = { 7, 0, 1, 0, 5, 0, 2, 0x35, 0, 0 }, one[] = { 7, 0, 1, 0, 24, 0, 21, 0x35, 19, 0x35, 17, 0x09, 0, 4, 0x35, 12, 0x35, 3, 0x19, 1, 0, 0x35, 5, 0x19, 0, 3, 0x08, ch, 0 };
    const uint8_t *q; unsigned cid;
    cid = take_chan(0x0b, 1, 0x55); q = data_to(0x55); OK(q && q[0] == 6 && !memcmp(q + 5, "\x35\x03\x19\x11\x12", 5));
    nair = 0; if (ch) tx(0x0b, cid, one, sizeof one, 1000); else tx(0x0b, cid, none, sizeof none, 1000); sent(0x0b, 200);
    OK(sigrsp(6) != NULL);
}

int main(void)
{
    unsigned i, j, n, cid; uint8_t o[1100], q[80]; uint32_t z = 7;

    CASE("a phone nobody knows while the CIC is hidden: refused; visible: may connect");
    ready(); OK(B.state == BT_READY && B.acl_len == 1021 && B.acl_free == 8);
    calls(1); OK(last_op == 0x040a && last[6] == 0x0f);
    bt_make_visible(&B, 180); pump(); calls(1); OK(last_op == 0x0409);
    connected(1, 0x0b); OK(B.link[0].state == LK_UP && count[0x0411] == 0 && !B.link[0].paired);

    CASE("pairing: the code reaches the screen, only the user's yes remembers the phone, then hidden again");
    ev_a(0x31, 1, NULL, 0); OK(last_op == 0x042b && last[6] == 1 && last[8] == 5);
    ev_a(0x33, 1, "\x40\xe2\x01\x00", 4); OK(B.pair.ask && B.pair.code == 123456 && !phones() && count[0x042c] == 0);
    bt_answer(&B, 1); pump(); OK(count[0x042c] == 1 && !phones());
    key(1, 5); OK(phones() == 1 && saves == 1 && B.phone[0].key[0] == 0x41 && B.link[0].paired && !B.visible && !B.pair.on);
    { uint8_t d[20] = { 0 }; memcpy(d + 1, adr[1], 6); memcpy(d + 7, "Pixel \x01 9", 10); ev(0x07, d, 20); pump(); OK(!strcmp(B.phone[0].name, "Pixel   9")); }
    left(0x0b); OK(!B.link[0].state);

    CASE("the user says no; nobody answers for 30 s; a key without the code; a key out of the blue: nothing is remembered");
    for (i = 0; i < 4; i++) {
        bt_make_visible(&B, 180); pump(); calls(2); connected(2, 0x0c);
        n = count[0x042d]; j = count[0x0406];
        if (i < 3) { ev_a(0x31, 2, NULL, 0); ev_a(0x33, 2, "\x01\x00\x00\x00", 4); }
        if (i == 0) { bt_answer(&B, 0); pump(); OK(count[0x042d] == n + 1); key(2, 5); }
        if (i == 1) { run(29000); OK(count[0x042d] == n && B.pair.ask); run(1500); OK(count[0x042d] == n + 1 && !B.pair.ask); key(2, 5); }
        if (i == 2) { bt_answer(&B, 1); pump(); key(2, 4); }
        if (i == 3) key(2, 8);
        OK(phones() == 1 && count[0x0406] == j + 1 && last_op == 0x0406);
        left(0x0c); bt_make_visible(&B, 0); pump();
    }
    CASE("hidden: pairing refused, also for a phone that is connected; the old kind with a PIN: refused");
    calls(1); connected(1, 0x0b); n = count[0x0434]; ev_a(0x31, 1, NULL, 0); OK(count[0x0434] == n + 1 && !B.pair.on);
    ev_a(0x16, 1, NULL, 0); OK(last_op == 0x040e);

    CASE("a remembered phone: must prove its key, then encrypted; one that lost its key is let go, but not forgotten");
    OK(count[0x0411] >= 1); ev_a(0x17, 1, NULL, 0); OK(last_op == 0x040b && !memcmp(last + 6, B.phone[0].key, 16));
    { uint8_t d[3] = { 0, 0x0b, 0 }; ev(0x06, d, 3); pump(); OK(last_op == 0x0413 && last[2] == 1); } encrypted(0x0b); OK(B.link[0].enc && B.link[0].paired);
    left(0x0b); calls(1); connected(1, 0x0b); { uint8_t d[3] = { 6, 0x0b, 0 }; ev(0x06, d, 3); pump(); } OK(last_op == 0x0406 && phones() == 1); left(0x0b);
    who(3); ev_a(0x17, 3, NULL, 0); OK(last_op == 0x040c);

    CASE("a phone that has forgotten us pairs again while we are visible: same place, new key, only with the code; a renewed key only when encrypted");
    bt_make_visible(&B, 180); pump(); calls(1); connected(1, 0x0b); n = count[0x0406]; { uint8_t d[3] = { 6, 0x0b, 0 }; ev(0x06, d, 3); pump(); } OK(count[0x0406] == n && B.link[0].state == LK_UP && !B.link[0].enc);
    sent(0x0b, 200); OK(open_chan(0x0b, 3, 0x71, 672, 1000) == 0);
    ev_a(0x31, 1, NULL, 0); ev_a(0x33, 1, "\x05\x00\x00\x00", 4); { uint8_t k[17]; memset(k, 0x77, 16); k[16] = 5; ev_a(0x18, 1, k, 17); OK(B.phone[0].key[0] == 0x41 && last_op == 0x0406); } left(0x0b);
    bt_make_visible(&B, 180); pump(); calls(1); connected(1, 0x0b); ev_a(0x31, 1, NULL, 0); ev_a(0x33, 1, "\x05\x00\x00\x00", 4); bt_answer(&B, 1); pump(); { uint8_t k[17]; memset(k, 0x77, 16); k[16] = 8; ev_a(0x18, 1, k, 17); } OK(phones() == 1 && B.phone[0].key[0] == 0x77 && B.phone[0].keytype == 8);
    { uint8_t k[17]; memset(k, 0x55, 16); k[16] = 6; ev_a(0x18, 1, k, 17); OK(B.phone[0].key[0] == 0x77); left(0x0b); calls(1); connected(1, 0x0b); encrypted(0x0b); ev_a(0x18, 1, k, 17); OK(B.phone[0].key[0] == 0x55 && B.phone[0].keytype == 8); left(0x0b); }

    CASE("eight phones; the ninth is refused and none is thrown out; one removed by the user makes room; all are there after a restart");
    for (i = 2; i <= 8; i++) { pairs(i, 0x10 + i); left(0x10 + i); } OK(phones() == 8);
    bt_make_visible(&B, 180); pump(); calls(9); connected(9, 0x20); n = count[0x0434]; ev_a(0x31, 9, NULL, 0); OK(count[0x0434] == n + 1 && phones() == 8); left(0x20);
    bt_forget(&B, 3); pump(); OK(phones() == 7); bt_make_visible(&B, 0); pump(); pairs(9, 0x20); OK(phones() == 8); left(0x20);
    ready(); OK(phones() == 8);

    CASE("the CIC calls: the phone seen last first, each once per round, longer and longer pauses, one at a time");
    { unsigned order[40], at[40], k = 0, before = count[0x0405]; uint32_t t0 = T;
      while (k < 24 && T - t0 < 900000) { run(100); if (count[0x0405] != before) { before = count[0x0405]; order[k] = last[0]; at[k++] = T - t0; if (last[5] == 0xa0) { uint8_t d[11] = { 4, 0, 0 }; memcpy(d + 3, last, 6); d[9] = 1; ev(0x03, d, 11); pump(); } } }
      OK(k == 24 && order[0] == 9 && order[1] == 8); for (i = 0; i < 8; i++) for (j = 0; j < i; j++) OK(order[i] != order[j]);
      OK(at[8] - at[7] >= 15000 && at[16] - at[15] >= at[8] - at[7]);
      printf("    rounds of 8 begin after %u, %u and %u s\n", at[0] / 1000, at[8] / 1000, at[16] / 1000); }
    n = count[0x0405]; bt_make_visible(&B, 180); pump(); run(60000); OK(count[0x0405] == n); bt_make_visible(&B, 0); pump();      /* not while somebody pairs */

    CASE("channels: the questions what we can do are open to all, everything else to paired and encrypted phones only");
    ready(); bt_make_visible(&B, 180); pump(); calls(11); connected(11, 0x2a); sent(0x2a, 200);
    OK(open_chan(0x2a, 1, 0x50, 672, 1000) == 0x40); OK(open_chan(0x2a, 3, 0x51, 672, 1000) == 0 && sigrsp(3)[4] != 0); OK(open_chan(0x2a, 0x17, 0x52, 672, 1000) == 0);
    for (i = 0; i < 12; i++) n = open_chan(0x2a, 1, 0x60 + i, 672, 1000); OK(n == 0);                /* no more places: refused, not crashed */
    { uint8_t s[8] = { 6, 7, 4, 0, 0x40, 0, 0x50, 0 }; tx(0x2a, 1, s, 8, 1000); OK(sigrsp(7) && !B.link[0].ch[0].state); }
    { uint8_t s[6] = { 0x0a, 8, 2, 0, 2, 0 }; nair = 0; sent(0x2a, 200); tx(0x2a, 1, s, 6, 1000); OK(sigrsp(0x0b) && !sigrsp(0x0b)[2]); }
    { uint8_t s[7] = { 8, 9, 3, 0, 'a', 'b', 'c' }; nair = 0; sent(0x2a, 200); tx(0x2a, 1, s, 7, 1000); OK(sigrsp(9) && !memcmp(sigrsp(9), "abc", 3)); }
    left(0x2a);

    CASE("what we can do: the device record, wireless Android Auto and the headset; long answers in parts, equal to the whole");
    for (j = 0; j < 2; j++) {
        static const unsigned mtus[] = { 1017, 672, 48, 60, 129 }; uint8_t whole[1100]; unsigned wn = 0, m;
        for (m = 0; m < 5; m++) for (i = 1; i < 1100; i = i * 3 + 1) {
            uint8_t ans[1100], cont[3] = { 0 }; unsigned an = 0, turns = 0, cn = 1;
            ready(); B.wireless = j; bt_make_visible(&B, 180); pump(); calls(11); connected(11, 0x2a); cid = open_chan(0x2a, 1, 0x50, mtus[m], i < 5 ? 5 : i); OK(cid == 0x40);
            do {
                memcpy(q, "\x06\x00\x01\x00\x00\x35\x03\x19\x01\x00\xff\xff\x35\x05\x0a\x00\x00\xff\xff", 19); q[4] = 14 + cn; memcpy(q + 19, cont, cn);       /* everything on L2CAP */
                if (!j) q[8] = 0x12, q[9] = 0;
                n = ask(0x2a, cid, q, 19 + cn, o, i < 5 ? 5 : i); OK(n >= 8 && n <= mtus[m] && o[0] == 7); if (n < 8) break;
                { unsigned c = o[5] << 8 | o[6]; memcpy(ans + an, o + 7, c); an += c; cn = 1 + o[7 + c]; memcpy(cont, o + 7 + c, cn); }
            } while (cn > 1 && ++turns < 100);
            OK(turns < 100); if (!wn) { wn = an; memcpy(whole, ans, an); } OK(an == wn && !memcmp(ans, whole, an));
        }
        printf("    %s: %u bytes\n", j ? "wireless Android Auto" : "the device", wn); OK(wn > 40);
        if (j) { for (i = 0, n = 0; i + 16 <= wn; i++) n += !memcmp(whole + i, "\x4d\xe1\x7a\x00\x52\xcb\x11\xe6\xbd\xf4\x08\x00\x20\x0c\x9a\x66", 16); OK(n == 1); }
    }
    memcpy(q, "\x02\x00\x07\x00\x18\x35\x11\x1c\x4d\xe1\x7a\x00\x52\xcb\x11\xe6\xbd\xf4\x08\x00\x20\x0c\x9a\x66\x00\x10\x00", 27); q[4] = 22;
    n = ask(0x2a, cid, q, 27, o, 1000); OK(n == 14 && o[0] == 3 && o[6] == 1 && o[12] == 2);
    B.wireless = 0; n = ask(0x2a, cid, q, 27, o, 1000); OK(n == 14 && o[6] == 1);          /* a phone asks only when it is paired: it hears of all, on or off */
    memcpy(q, "\x04\x00\x08\x00\x0c\x00\x01\x00\x01\x00\xff\x35\x03\x09\x02\x01\x00", 17); n = ask(0x2a, cid, q, 17, o, 1000); OK(n == 17 && o[0] == 5 && !memcmp(o + 10, "\x09\x02\x01\x09\x0b", 5));
    q[8] = 9; n = ask(0x2a, cid, q, 17, o, 1000); OK(n == 7 && o[0] == 1 && o[6] == 2);              /* no such record */

    CASE("the controller's buffers: never more packets than it has, in order, and given back when a phone leaves");
    ready(); bt_make_visible(&B, 180); pump(); calls(11); connected(11, 0x2a); nair = 0;
    for (i = 0; i < 40; i++) { uint8_t s[6] = { 0x0a, 1 + i, 2, 0, 2, 0 }; tx(0x2a, 1, s, 6, 100); } OK(nair == 8 && B.acl_free == 0 && B.out_n <= BT_OUT);
    sent(0x2a, 3); OK(nair == 11); for (i = 0; i < 11; i++) OK(air[i][9] == 1 + i || air[i][8] != 0x0b);
    left(0x2a); OK(B.acl_free == 8 && B.out_n == 0);

    CASE("serial connections: the standard's own bytes; a service we do not have: no; another size of frame; wrong check value: not taken");
    { uint8_t s[] = { 0x03, 0x3f, 0x01 }; OK(chk(s, 3) == 0x1c); }
    memset(B.phone, 0, sizeof B.phone); ready(); pairs(1, 0x0b); left(0x0b);
    cid = serial_up(7, 127); nair = 0; sf(0x0b, cid, 5 << 3 | 3, 0x3f, 0, NULL, 0); OK(rfr(5 << 3 | 3, 0x1f) != NULL);        /* channel 5: nobody there */
    { uint8_t w[] = { 0x43, 0x53, 0x01, 0x00 }; nair = 0; tx(0x0b, cid, w, 4, 100); OK(nair == 0 && B.aa.link); }
    B.wireless = 0; { unsigned c2; ready(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); c2 = open_chan(0x0b, 3, 0x70, 672, 1000); sf(0x0b, c2, 0x03, 0x3f, 0, NULL, 0); nair = 0; sf(0x0b, c2, 0x43, 0x3f, 0, NULL, 0); OK(rfr(0x43, 0x1f) != NULL && !B.aa.link); }

    CASE("the headset in name only: taken, closed again by us at once, the rest of the session stays; may come again");
    for (i = 0; i < 3; i++) {
        if (!i) cid = serial_up(7, 127);
        nair = 0; sf(0x0b, cid, 0x4b, 0x3f, 0, NULL, 0); OK(rfr(0x4b, 0x73) != NULL); OK(rfr(0x49, 0x53) != NULL);
        nair = 0; sf(0x0b, cid, 0x4b, 0xef, 0, "AT\r", 3); OK(nair == 0);                /* crossed our goodbye */
        if (i < 2) sf(0x0b, cid, 0x49, 0x73, 0, NULL, 0);
        OK(B.link[0].rf[0].state == RF_OPEN && B.link[0].rf[1].state == (i < 2 ? RF_FREE : RF_CLOSING));
    }
    CASE("we call the phone's headset service: asked where it is, called, closed after 5 s or when it asks for Android Auto; three times at most; not once the phone asks for Android Auto");
    for (j = 0; j < 3; j++) {                           /* 0: nobody has a session yet; 1: the phone has opened one; 2: it asks for Android Auto after the first */
        unsigned r, pc = 0, mb = j == 1 ? 0 : 2, nr = 5 << 1 | (j == 1); const uint8_t *q;
        ready(); bt_wireless(&B, "CIC-test", "secret words", "02:43:49:43:00:01", "192.168.50.1", 5288); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200);
        if (j == 1) { cid = open_chan(0x0b, 3, 0x70, 672, 1000); sf(0x0b, cid, 0x03, 0x3f, 0, NULL, 0); }
        nair = 0; run(1300); OK(!sigrsp(2));
        for (r = 0; r < 3; r++) {
            nair = 0; run(r ? 15300 : 400); if (j == 2 && r) { OK(!sigrsp(2)); break; }
            say_where(5);
            if (!r && j != 1) { cid = take_chan(0x0b, 3, 0x70); q = data_to(0x70); OK(q && q[0] == 0x03 && q[1] == 0x3f); nair = 0; sf(0x0b, cid, 0x03, 0x73, 0, NULL, 0); }
            q = data_to(0x70); OK(q && q[0] == (1 | mb) && q[1] == 0xef && q[3] == 0x83 && q[5] == nr && q[6] == 0xf0);
            { uint8_t pn[10] = { 0x81, 0x11, nr, 0xe0, 7, 0, 0x7f, 0, 0, 7 }; nair = 0; sf(0x0b, cid, 1 | (mb ^ 2), 0xef, 0, pn, 10); OK(rfr(nr << 2 | mb | 1, 0x3f) != NULL); }
            nair = 0; sf(0x0b, cid, nr << 2 | mb | 1, 0x73, 0, NULL, 0); OK(!rfr(nr << 2 | mb | 1, 0x53)); if (j != 2) { run(4800); OK(!rfr(nr << 2 | mb | 1, 0x53)); run(400); OK(rfr(nr << 2 | mb | 1, 0x53) != NULL); }
            if (j != 2) sf(0x0b, cid, nr << 2 | mb | 1, 0x73, 0, NULL, 0); for (pc = i = 0; i < RF_N; i++) pc += B.link[0].rf[i].state != RF_FREE; OK(pc == (j == 2));
            if (j == 2) {                               /* in the session we opened: our service 8 has the number 17 */
                uint8_t pn[10] = { 0x83, 0x11, 17, 0xf0, 7, 0, 0x7f, 0, 0, 7 };
                sf(0x0b, cid, 0x01, 0xef, 0, pn, 10); nair = 0; sf(0x0b, cid, 17 << 2 | 1, 0x3f, 0, NULL, 0); OK(rfr(17 << 2 | 1, 0x73) != NULL && rfr(17 << 2 | 3, 0xef) != NULL && B.aa.link == &B.link[0] && rfr(nr << 2 | mb | 1, 0x53) != NULL);
            }
        }
        nair = 0; run(60000); OK(!sigrsp(2));
    }
    ready(); bt_wireless(&B, "CIC-test", "secret words", "02:43:49:43:00:01", "192.168.50.1", 5288); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); nair = 0; run(1700); say_where(0);
    nair = 0; run(60000); OK(!sigrsp(2));               /* a phone without that service: left alone */
    ready(); bt_wireless(&B, NULL, "", "", "", 0); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); nair = 0; run(60000); OK(!sigrsp(2));     /* nothing offered: nobody called */
    CASE("the start of wireless Android Auto: address, then name and password when asked; also in tiny frames and with one frame of room at a time");
    { static const unsigned cr[] = { 7, 1, 2, 7 }, mt[] = { 127, 127, 30, 600 };
      for (i = 0; i < 4; i++) {
        static const uint8_t want[] = "\x0a\x0c" "192.168.50.1" "\x10\xa8\x29", info[] = "\x0a\x08" "CIC-test" "\x12\x0c" "secret words" "\x1a\x11" "02:43:49:43:00:01" "\x20\x08\x28\x01"; unsigned g, k;
        cid = serial_up(cr[i], mt[i]); for (g = 0; g < 20; g++) { sf(0x0b, cid, 0x43, 0xff, 1, NULL, 0); take8(); }
        OK(in8n == 4 + sizeof want - 1 && !memcmp(in8, "\x00\x11\x00\x01", 4) && !memcmp(in8 + 4, want, sizeof want - 1)); in8n = 0;
        for (k = 0; k < 4; k++) sf(0x0b, cid, 0x43, 0xef, 0, &"\x00\x00\x00\x02"[k], 1);       /* its question, one byte at a time */
        take8(); for (g = 0; g < 20; g++) { sf(0x0b, cid, 0x43, 0xff, 1, NULL, 0); take8(); }
        OK(in8n == 4 + sizeof info - 1 && in8[1] == sizeof info - 1 && in8[3] == 3 && !memcmp(in8 + 4, info, sizeof info - 1));
        logs[0] = 0; sf(0x0b, cid, 0x43, 0xef, 0, "\x00\x02\x00\x06\x08\x00\x00\x02\x00\x07\x08\x00", 12); OK(strstr(logs, "Wi-Fi: 0") && strstr(logs, "start: 0"));
        for (g = 0; g < 100; g++) { sf(0x0b, cid, 0x43, 0xef, 0, "\x00\x02\x00\x06\x08\x05", 6); OK(B.link[0].rf[0].given >= 7); }       /* it never runs out of room to send */
        nair = 0; sf(0x0b, cid, 0x43, 0x53, 0, NULL, 0); OK(rfr(0x43, 0x73) && !B.aa.link); sf(0x0b, cid, 0x43, 0x3f, 0, NULL, 0); OK(B.aa.link != NULL);
        left(0x0b); OK(!B.aa.link);
      } }
    { char l[80]; memset(l, 'x', 79); l[79] = 0; bt_wireless(&B, l, "secret words", "02:43:49:43:00:01", "1.2.3.4", 1); OK(!B.wireless); bt_wireless(&B, "n", l, "02:43:49:43:00:01", "1.2.3.4", 1); OK(!B.wireless); bt_wireless(&B, "n", "short", "02:43:49:43:00:01", "1.2.3.4", 1); OK(!B.wireless); }

    CASE("a phone that hangs up by itself is left alone for two minutes, one out of reach is called soon; the headset calls are counted over its connections");
    ready(); bt_wireless(&B, "CIC-test", "secret words", "02:43:49:43:00:01", "192.168.50.1", 5288); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); nair = 0; run(1700); say_where(0);
    { uint8_t d[4] = { 0, 0x0b, 0, 0x13 }; n = count[0x0405]; ev(0x05, d, 4); pump(); run(118000); OK(count[0x0405] == n); run(3000); OK(count[0x0405] == n + 1);
      B.hs_tries[0] = 3; ready(); B.hs_tries[0] = 3; B.wireless = 1; calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); nair = 0; run(60000); OK(!sigrsp(2));      /* three were enough */
      d[3] = 0x08; n = count[0x0405]; ev(0x05, d, 4); pump(); OK(B.hs_tries[0] == 0); run(5200); OK(count[0x0405] == n + 1);
      connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); nair = 0; run(1700); OK(sigrsp(2) != NULL);
      d[3] = 0x13; ev(0x05, d, 4); pump(); n = count[0x0405]; B.wireless = 0; bt_wireless(&B, "CIC-test", "secret words", "02:43:49:43:00:01", "192.168.50.1", 5288); run(1200); OK(count[0x0405] == n + 1); }
    CASE("the offer comes while a phone is connected: it is told, nobody lets go of it; no calls while we are to wait");
    B.wireless = 0; ready(); calls(1); connected(1, 0x0b); encrypted(0x0b); n = count[0x0406];
    bt_wireless(&B, "CIC-test", "secret words", "02:43:49:43:00:01", "192.168.50.1", 5288); pump(); nair = 0; run(1700); OK(count[0x0406] == n && sigrsp(2) != NULL); left(0x0b);
    n = count[0x0405]; run(5200); OK(count[0x0405] == n + 1);
    serial_up(7, 127); n = count[0x0406]; bt_wireless(&B, NULL, "", "", "", 0); bt_wireless(&B, "CIC-test", "secret words", "02:43:49:43:00:01", "192.168.50.1", 5288); pump(); OK(count[0x0406] == n); left(0x0b);
    ready(); B.hold = 1; n = count[0x0405]; run(60000); OK(count[0x0405] == n); B.hold = 0; run(300); OK(count[0x0405] == n + 1);

    CASE("noise on serial connections, 300000 frames with a right check value");
    for (i = 0; i < 300000; i++) {
        uint8_t p[300]; unsigned l, k, a, kd; static const uint8_t kinds[] = { 0x3f, 0x73, 0x1f, 0x53, 0xef, 0xff, 0xef, 0xff };
        if (i % 2000 == 0) cid = serial_up(1 + i % 7, 23 + i % 500);
        z = z * 1664525u + 1013904223u; l = (z >> 24) % (i & 1 ? 14 : 280); for (k = 0; k < l; k++) { z = z * 1664525u + 1013904223u; p[k] = z >> 24; }
        z = z * 1664525u + 1013904223u; kd = kinds[z >> 29]; a = z >> 28 & 1 ? 0x43 : z >> 27 & 1 ? 0x03 : (z >> 16 & 0xff) | 1;
        if (a == 3 && l > 1) { static const uint8_t types[] = { 0x83, 0xe3, 0x93, 0x53, 0x23, 0x13, 0x81 }; p[0] = types[p[0] % 7]; if (p[1] & 8) p[1] = (l - 2) << 1 | 1; }
        if (a == 0x43 && l > 4 && (p[0] & 1)) { p[0] = 0; p[2] = 0; p[3] %= 9; }
        nair = 0; sf(0x0b, cid, a, kd, z >> 8 & 0xff, p, l);
        OK(phones() == 1 && B.aa.have < sizeof B.aa.rx && B.aa.txat <= B.aa.txlen);
    }

    CASE("noise on every layer, 600000 times: stays inside its bounds, remembers and forgets nobody");
    memset(B.phone, 0, sizeof B.phone); B.seen = 0; ready(); pairs(1, 0x0b); left(0x0b); n = phones(); OK(n == 1);
    for (i = 0; i < 600000; i++) {
        uint8_t p[400]; unsigned l, k; uint8_t *c;
#define R() (z = z * 1664525u + 1013904223u, z >> 24)
        if (i % 3000 == 0) { T += 1000000; ready(); if (i % 6000) { calls(1); connected(1, 0x0b); encrypted(0x0b); } else { bt_make_visible(&B, 180); pump(); calls(5); connected(5, 0x0b); } B.wireless = 1; open_chan(0x0b, 1, 0x50, 48 + R(), 1000); nair = 0; }
        l = R() % (i & 1 ? 40 : 250); for (k = 0; k < l; k++) p[k] = R();
        if (i % 5 == 0) { if (l > 2) { static const uint8_t codes[] = { 3, 4, 5, 6, 7, 8, 0x13, 0x16, 0x17, 0x31, 0x33, 0x36 }; p[0] = codes[R() % 12]; p[1] = l - 2; if (l > 9 && R() & 1) memcpy(p + 2 + (p[0] == 3 ? 3 : 0), adr[R() & 1 ? 1 : 5], 6); }
            c = malloc(l + 1); memcpy(c, p, l); bt_event(&B, c, l, T); free(c); }
        else {
            if (l >= 14) { p[0] = 0x0b; p[1] = R() & 1 ? 0x20 : R() & 0x30; p[2] = l - 4; p[3] = 0; p[4] = l - 8; p[5] = 0; p[6] = R() & 1 ? 1 : 0x40; p[7] = 0;
                if (p[6] == 1) { p[8] = R() % 12; p[10] = l - 12; p[11] = 0; if (R() & 1) p[12] = 0x40, p[13] = 0; } else { p[8] = 2 + 2 * (R() % 3); p[11] = 0; p[12] = l - 13; if (l > 20 && R() & 1) p[13] = 0x35; } }
            c = malloc(l + 1); memcpy(c, p, l); bt_acl(&B, c, l, T); free(c); }
        if (nair > 200) nair = 0;
        pump(); if (i % 7 == 0) sent(0x0b, 8);
        if (i % 50 == 0) { T += 50; bt_tick(&B, T); pump(); }
        if (B.state != BT_READY) ready();
        OK(phones() == 1 && B.acl_free <= 8 && B.out_n <= BT_OUT && B.qn <= BT_QUEUE);
    }
    printf(bad ? "FAILED: %u of %u checks\n" : "Bluetooth connections: all %2$u checks ok\n", bad, checks);
    return bad != 0;
}
