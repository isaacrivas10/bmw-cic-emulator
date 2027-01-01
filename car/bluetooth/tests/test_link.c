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
/* programs at the entrance: what each was told; TAKES: how much their sockets hold now */
static char got[BT_CLIENTS + 1][70000]; static unsigned gotn[BT_CLIENTS + 1], ended[BT_CLIENTS + 1], takes = 1u << 30;
static int c_send(struct bt *b, unsigned nr, const uint8_t *p, unsigned n) { (void)b; OK(nr >= 1 && nr <= BT_CLIENTS && !ended[nr] && n > 0); if (n > takes) n = takes; if (gotn[nr] + n >= sizeof got[0]) gotn[nr] = 0; memcpy(got[nr] + gotn[nr], p, n); gotn[nr] += n; got[nr][gotn[nr]] = 0; if (takes < 1u << 29) takes -= n; return n; }
static void c_end(struct bt *b, unsigned nr) { (void)b; OK(!ended[nr]); ended[nr] = 1; }
static int snd = -1, mute; static uint8_t sndb[3000]; static unsigned sndn;      /* call sound: the link's handle, what went to the phone */
static int c_sound(struct bt *b, int handle) { (void)b; if (handle >= 0 && mute) return -1; snd = handle; return 0; }
static void c_sound_out(struct bt *b, const uint8_t *p, unsigned n) { (void)b; OK(n && !(n & 1)); if (sndn + n <= sizeof sndb) { memcpy(sndb + sndn, p, n); sndn += n; } }
static const struct bt_ops OPS = { c_cmd, c_acl, c_log, c_state, c_save, c_send, c_end, c_sound, c_sound_out };
static void pump(void) { while (evn) { uint8_t *e = malloc(evl[0]); unsigned n = evl[0]; memcpy(e, evq[0], n); evn--; memmove(evq, evq + 1, evn * sizeof evq[0]); memmove(evl, evl + 1, evn * sizeof evl[0]); bt_event(&B, e, n, T); free(e); } }
static void run(unsigned ms) { unsigned i; for (i = 0; i < ms; i += 100) { T += 100; bt_tick(&B, T); pump(); } }
static void ready(void) { struct bt_phone keep[BT_PHONES]; memcpy(keep, B.phone, sizeof keep); bt_init(&B, &OPS, NULL, 0, NULL, 0, "BMW CIC"); memcpy(B.phone, keep, sizeof keep); evn = nair = 0; takes = 1u << 30; memset(gotn, 0, sizeof gotn); memset(ended, 0, sizeof ended); memset(count, 0, sizeof count); logs[0] = 0; saves = 0; bt_start(&B, T); pump(); }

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
static char CONF[4000];                                /* the real file of the Android Auto app, and one with a channel for packets */
static const char MUSIC[] = "# test\nservice=sink\nuuid=110b\ntype=channel\nnumber=25\nprofile=110d 0103\nattr=0311 09000f\n";
static void offers(void) { bt_services_begin(&B); bt_services_add(&B, "aa", CONF, 0); bt_services_add(&B, "music", MUSIC, 0); }
static unsigned prog(const char *line) { unsigned nr = client_new(&B), n = strlen(line); OK(nr != 0); if (!nr) return 0; gotn[nr] = ended[nr] = 0; got[nr][0] = 0; while (n) { unsigned k = client_wants(&B, nr) < n ? client_wants(&B, nr) : n; OK(k > 0); if (client_from(&B, nr, (const uint8_t *)line, k) < 0) break; line += k; n -= k; } pump(); return nr; }
static int told(unsigned nr, const char *t) { int ok = !strcmp(got[nr], t); if (!ok) printf("  told \"%s\"\n", got[nr]); gotn[nr] = 0; got[nr][0] = 0; return ok; }
static void bye(unsigned nr) { client_left(&B, nr); ended[nr] = 0; pump(); }
/* what the phone gets on serial channel 8, put together, while it gives CREDITS frames at a time */
static uint8_t in8[70000]; static unsigned in8n, in8f, P8;
static void take8(void) { unsigned i; for (i = 0; i < nair; i++) if (airl[i] > 12 && air[i][8] == 0x41 && (air[i][9] & 0xef) == 0xef) { const uint8_t *q = air[i] + 8; unsigned n = q[2] >> 1, k = 3; if (!(q[2] & 1)) n |= q[3] << 7, k = 4; if (q[1] == 0xff) k++; OK(12 + k - 4 + n + 1 == airl[i] && chk(q, 2) == q[k + n]); memcpy(in8 + in8n, q + k, n); in8n += n; in8f += n != 0; } nair = 0; }
static unsigned serial_up(unsigned credits, unsigned mtu)      /* returns the L2CAP channel; serial channel 8 open with the program P8 */
{
    unsigned cid; uint8_t pn[10] = { 0x83, 0x11, 16, 0xf0, 7, 0, mtu, mtu >> 8, 0, credits }, ms[4] = { 0xe3, 0x05, 0x43, 0x8d }; const uint8_t *q;
    ready(); offers(); P8 = prog("serve aa-wireless\n"); OK(told(P8, "ok\n")); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200);
    cid = open_chan(0x0b, 3, 0x70, 672, 1000); OK(cid != 0); nair = 0; in8n = in8f = 0;
    sf(0x0b, cid, 0x03, 0x3f, 0, NULL, 0); q = rfr(0x03, 0x73); OK(q && !memcmp(q, "\x03\x73\x01\xd7", 4));                    /* the standard's bytes for "yes" */
    nair = 0; sf(0x0b, cid, 0x03, 0xef, 0, pn, 10); q = rfr(0x01, 0xef); OK(q && q[3] == 0x81 && q[5] == 16 && q[6] == 0xe0 && (q[9] | q[10] << 8) <= (int)mtu && q[12] == 7); OK(gotn[P8] == 0);
    nair = 0; sf(0x0b, cid, 0x43, 0x3f, 0, NULL, 0); OK(rfr(0x43, 0x73) != NULL && rfr(0x01, 0xef) != NULL); OK(!strncmp(got[P8], "connected 1 ", 12) && got[P8][gotn[P8] - 1] == '\n'); gotn[P8] = 0; take8();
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

/* what a program that speaks for itself needs: our address, and the attribute 0008 (how free the service is) */
static void apps_cases(void)
{
    unsigned p, i, at8 = 0, at9 = 0; struct bt_service *s;
    CASE("our own address");
    ready(); for (i = 0; i < 6; i++) B.addr[i] = 6 - i;
    p = prog("address\n"); OK(told(p, "address 01:02:03:04:05:06\n") && ended[p]); bye(p);
    B.state = 0; OK(told(prog("address\n"), "failed off\n"));
    CASE("a service with attribute 0008");
    ready(); bt_services_begin(&B); logs[0] = 0;
    bt_services_add(&B, "x", "service=a\nuuid=1101\ntype=serial\nprofile=1101-0100\nattr=0008 08ff\nattr=0301 0800\n", 0);
    OK(B.svc_n == 1 && !*logs); s = &B.svc[0];
    for (i = 0; i + 3 <= s->rec_len; i++) { if (!memcmp(s->rec + i, "\x09\x00\x08\x08\xff", 5)) at8 = i; if (!memcmp(s->rec + i, "\x09\x00\x09\x35", 4)) at9 = i; }
    OK(at8 && at9 && at8 < at9);                                        /* the standard wants rising numbers */
    logs[0] = 0; bt_services_add(&B, "x", "service=b\nuuid=1101\ntype=serial\nattr=0008 08ff\nattr=0008 08ff\n", 0); OK(B.svc_n == 1 && strstr(logs, "attr="));
}

/* is this UUID, as on the air (low byte first), in the last inquiry response we set? */
static int eir_has(unsigned type, const uint8_t *u, unsigned n)
{
    const uint8_t *p = last + 1; unsigned i, k;
    for (i = 0; i < 240 && p[i]; i += 1 + p[i]) if (p[i + 1] == type) for (k = 2; k + n <= 1u + p[i]; k += n) if (!memcmp(p + i + k, u, n)) return 1;
    return 0;
}
static void eir_cases(void)
{
    static const uint8_t sink[] = { 0x0b, 0x11 }, cp[] = { 0xff, 0xca, 0xca, 0xde, 0xaf, 0xde, 0xca, 0xde, 0xde, 0xfa, 0xca, 0xde, 0, 0, 0, 0 },
        only[] = { 0xd3, 0x1f, 0xbf, 0x50, 0x5d, 0x57, 0x27, 0x97, 0xa2, 0x40, 0x41, 0xcd, 0x48, 0x43, 0x88, 0xec };
    unsigned n, s;
    CASE("what we offer stands in the inquiry response, and goes with its program");
    ready(); run(300); n = count[0x0c52];
    bt_services_begin(&B); bt_services_add(&B, "music", MUSIC, 0); run(300);
    OK(count[0x0c52] == n + 1 && eir_has(3, sink, 2) && !memcmp(last + 3, "BMW CIC", 7));
    run(1000); OK(count[0x0c52] == n + 1);                                     /* unchanged: not set again */
    s = prog("serve cp uuid=00000000-deca-fade-deca-deafdecacaff type=serial\n"); run(300); OK(eir_has(7, cp, 16) && eir_has(3, sink, 2));
    bye(s); run(300); OK(!eir_has(7, cp, 16) && eir_has(3, sink, 2));
    CASE("search=: only phones that search see it, it is not in the list of services; wrong ones are refused");
    s = prog("serve cp uuid=00000000-deca-fade-deca-deafdecacaff search=ec884348-cd41-40a2-9727-575d50bf1fd3 type=serial\n"); run(300);
    OK(told(s, "ok\n") && eir_has(7, cp, 16) && eir_has(7, only, 16) && eir_has(3, sink, 2));
    { struct bt_service *v = &B.svc[B.svc_n - 1]; unsigned i; OK(!strcmp(v->name, "cp") && v->rec[4] == 17); for (i = 0; i + 4 <= v->rec_len; i++) OK(memcmp(v->rec + i, "\xec\x88\x43\x48", 4)); }
    bye(s); run(300); OK(!eir_has(7, cp, 16) && !eir_has(7, only, 16));
    s = prog("serve cp uuid=1101 search=110b type=serial\n"); OK(!strncmp(got[s], "failed search=", 14) && ended[s]); bye(s);
    CASE("more UUIDs than fit: marked as not complete, inside its bounds");
    { char c[4000] = ""; unsigned i, k; for (i = 0; i < 5; i++) { snprintf(c + strlen(c), 100, "service=m%u\ntype=serial\n", i); for (k = 0; k < 4; k++) snprintf(c + strlen(c), 100, "uuid=%08x000010008000008000000000\n", 0xabc00000u + i * 16 + k); }
      bt_services_begin(&B); bt_services_add(&B, "many", c, 0); run(300); OK(B.svc_n == 5 && last_op == 0x0c52); for (i = 1, k = 0; i < 241 && last[i]; i += 1 + last[i]) { OK(i + 1 + last[i] <= 241); if (last[i + 1] == 6) k = (last[i] - 1) / 16; } OK(k == 14);
      bt_services_begin(&B); bt_services_add(&B, "music", MUSIC, 0); run(300); OK(eir_has(3, sink, 2)); }
    CASE("the inquiry response is set again later when there was no room for the command");
    s = prog("serve cp uuid=1101 type=serial\n"); n = count[0x0c52]; B.busy = 1; B.busy_t = T; B.busy_op = 0; B.qn = BT_QUEUE; bt_tick(&B, T); B.busy = 0; B.qn = 0; run(300); OK(count[0x0c52] == n + 1); bye(s);
}

static void sound_asked(unsigned i) { uint8_t d[10] = { 0 }; memcpy(d, adr[i], 6); d[9] = 2; ev(0x04, d, 10); pump(); }
static void sound_up(unsigned i, unsigned handle) { uint8_t d[17] = { 0 }; d[1] = handle; memcpy(d + 3, adr[i], 6); d[9] = 2; ev(0x2c, d, 17); pump(); }
static void sound_cases(void)
{
    unsigned s, t, i;
    CASE("call sound: refused unless a program waits for it; then plain bytes both ways until the phone, the program or the link ends it");
    ready(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200);
    sound_asked(1); OK(last_op == 0x042a && snd == -1);
    s = prog("sound 1\n"); OK(told(s, "") && !ended[s]);
    t = prog("sound 1\n"); OK(!strncmp(got[t], "failed ", 7) && ended[t]); bye(t);
    sound_asked(1); OK(last_op == 0x0429 && last[16] == 0x60 && last[6] == 0x40 && last[7] == 0x1f);
    sound_up(1, 0x30); OK(snd == 0x30 && !strncmp(got[s], "connected 1 ", 12)); gotn[s] = 0; got[s][0] = 0;
    sndn = 0; OK(client_wants(&B, s) >= 4 && client_from(&B, s, (const uint8_t *)"abcd", 4) == 0 && sndn == 4 && !memcmp(sndb, "abcd", 4));
    bt_sound_in(&B, (const uint8_t *)"wxyz", 4); OK(told(s, "wxyz"));
    left(0x30); OK(ended[s] && snd == -1 && B.link[0].state == LK_UP); bye(s);
    s = prog("sound 1\n"); sound_asked(1); sound_up(1, 0x31); bye(s); OK(last_op == 0x0406 && last[0] == 0x31); left(0x31); OK(snd == -1);
    s = prog("sound 1\n"); sound_asked(1); sound_up(1, 0x32); left(0x0b); OK(ended[s] && snd == -1); bye(s);
    CASE("call sound: never to another phone's program, never without one");
    memset(B.phone, 0, sizeof B.phone); ready(); pairs(1, 0x0b); pairs(2, 0x0c); sent(0x0b, 200); sent(0x0c, 200);
    s = prog("sound 1\n"); sound_asked(1); bye(s); sound_up(1, 0x33); OK(last_op == 0x0406 && last[0] == 0x33 && snd == -1); left(0x33);      /* left before it came */
    s = prog("sound 1\n"); t = prog("sound 2\n"); sound_asked(1); OK(last_op == 0x0429);
    sound_asked(2); OK(last_op == 0x042a);                                      /* one is on its way already */
    sound_up(1, 0x34); OK(snd == 0x34 && !ended[s] && told(t, ""));
    bt_forget(&B, 0); pump(); OK(ended[s] && !ended[t]); left(0x34); left(0x0b); OK(snd == -1); bye(s); bye(t);
    memset(B.phone, 0, sizeof B.phone); ready(); pairs(1, 0x0b); sent(0x0b, 200);
    s = prog("sound 1\n"); sound_asked(1); sound_up(1, 0); OK(last_op == 0x0406 && !ended[s] && told(s, "") && snd == -1); bye(s);     /* 0 means "no sound" here: not taken */
    left(0x0b);
    s = prog("sound 1\n"); OK(told(s, "") && !ended[s]);                       /* the phone is away: the program waits */
    bt_stop(&B); OK(!strncmp(got[s], "failed ", 7) && ended[s]); bye(s);
    CASE("call sound: none from the stick: hung up and said, at the start and later");
    memset(B.phone, 0, sizeof B.phone); ready(); pairs(1, 0x0b); sent(0x0b, 200);
    mute = 1; s = prog("sound 1\n"); sound_asked(1); sound_up(1, 0x35); mute = 0;
    OK(told(s, "failed no sound from the stick\n") && ended[s] && last_op == 0x0406 && last[0] == 0x35); bye(s); left(0x35);
    s = prog("sound 1\n"); sound_asked(1); OK(last_op == 0x0429); sound_up(1, 0x36); OK(snd == 0x36);
    bt_sound_lost(&B); pump(); OK(ended[s] && last_op == 0x0406 && last[0] == 0x36); i = count[0x0406]; bt_sound_lost(&B); OK(count[0x0406] == i); bye(s); left(0x36); OK(snd == -1 && B.link[0].state == LK_UP);
    CASE("call sound: the program waits for the next link while one is open; half samples are put together");
    s = prog("sound 1\n"); sound_asked(1); sound_up(1, 0x37); t = prog("sound 1\n"); OK(told(t, "") && !ended[t]);
    i = prog("sound 1\n"); OK(told(i, "failed busy\n") && ended[i]); bye(i);
    sound_asked(1); OK(last_op == 0x042a);
    sndn = 0; OK(client_from(&B, s, (const uint8_t *)"a", 1) == 0 && sndn == 0 && client_from(&B, s, (const uint8_t *)"bcd", 3) == 0 && client_from(&B, s, (const uint8_t *)"efg", 3) == 0 && client_from(&B, s, (const uint8_t *)"h", 1) == 0 && sndn == 8 && !memcmp(sndb, "abcdefgh", 8));
    { uint8_t z[BT_MTU + 3]; for (i = 0; i < sizeof z; i++) z[i] = i; sndn = 0; i = client_wants(&B, s); OK(i == sizeof z - 1 && client_from(&B, s, z, i) == 0 && sndn == i - 1 && client_from(&B, s, z + i, 1) == 0 && sndn == i + 1 && !memcmp(sndb, z, sndn)); }
    left(0x37); OK(ended[s] && !ended[t]); bye(s);
    sound_asked(1); OK(last_op == 0x0429); sound_up(1, 0x38); OK(snd == 0x38 && !strncmp(got[t], "connected 1 ", 12)); left(0x38); bye(t); OK(snd == -1);
}

int main(int argc, char **argv)
{
    { FILE *cf = argc > 1 ? fopen(argv[1], "r") : NULL; if (!cf) { printf("test_link FILE: the Android Auto app's bluetooth.conf\n"); return 2; } CONF[fread(CONF, 1, sizeof CONF - 1, cf)] = 0; fclose(cf); }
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

    CASE("what we can do: the device record and what the apps bring; long answers in parts, equal to the whole");
    for (j = 0; j < 2; j++) {
        static const unsigned mtus[] = { 1017, 672, 48, 60, 129 }; uint8_t whole[1100]; unsigned wn = 0, m;
        for (m = 0; m < 5; m++) for (i = 1; i < 1100; i = i * 3 + 1) {
            uint8_t ans[1100], cont[3] = { 0 }; unsigned an = 0, turns = 0, cn = 1;
            ready(); logs[0] = 0; offers(); OK(B.svc_n == 3 && !logs[0]); bt_make_visible(&B, 180); pump(); calls(11); connected(11, 0x2a); cid = open_chan(0x2a, 1, 0x50, mtus[m], i < 5 ? 5 : i); OK(cid == 0x40);
            do {
                memcpy(q, "\x06\x00\x01\x00\x00\x35\x03\x19\x01\x00\xff\xff\x35\x05\x0a\x00\x00\xff\xff", 19); q[4] = 14 + cn; memcpy(q + 19, cont, cn);       /* everything on L2CAP */
                if (!j) q[8] = 0x12, q[9] = 0;
                n = ask(0x2a, cid, q, 19 + cn, o, i < 5 ? 5 : i); OK(n >= 8 && n <= mtus[m] && o[0] == 7); if (n < 8) break;
                { unsigned c = o[5] << 8 | o[6]; memcpy(ans + an, o + 7, c); an += c; cn = 1 + o[7 + c]; memcpy(cont, o + 7 + c, cn); }
            } while (cn > 1 && ++turns < 100);
            OK(turns < 100); if (!wn) { wn = an; memcpy(whole, ans, an); } OK(an == wn && !memcmp(ans, whole, an));
        }
        printf("    %s: %u bytes\n", j ? "the apps" : "the device", wn); OK(wn > 40);
        if (j) { for (i = 0, n = 0; i + 16 <= wn; i++) n += !memcmp(whole + i, "\x4d\xe1\x7a\x00\x52\xcb\x11\xe6\xbd\xf4\x08\x00\x20\x0c\x9a\x66", 16); OK(n == 1); }
    }
    memcpy(q, "\x02\x00\x07\x00\x18\x35\x11\x1c\x4d\xe1\x7a\x00\x52\xcb\x11\xe6\xbd\xf4\x08\x00\x20\x0c\x9a\x66\x00\x10\x00", 27); q[4] = 22;
    n = ask(0x2a, cid, q, 27, o, 1000); OK(n == 14 && o[0] == 3 && o[6] == 1 && o[12] == 2);
    bt_services_begin(&B); n = ask(0x2a, cid, q, 27, o, 1000); OK(n == 10 && o[6] == 0);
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
    { uint8_t w[] = { 0x43, 0x53, 0x01, 0x00 }; nair = 0; tx(0x0b, cid, w, 4, 100); OK(nair == 0 && !ended[P8]); }
    nair = 0; sf(0x0b, cid, 0x4b, 0x3f, 0, NULL, 0); OK(rfr(0x4b, 0x1f) != NULL);      /* in the list, but no program serves it now */

    CASE("the apps' files: what is wrong is said, and only that service is left out");
    { static const struct { const char *t; unsigned n; const char *why; } F[] = {
        { "service=a\nuuid=1101\ntype=serial\nservice=b\nuuid=1101\ntype=serial\n", 2, "" }, { "service=a\ntype=serial\nservice=b\nuuid=1101\ntype=serial\n", 1, "no uuid=" },
        { "service=a\nuuid=1101\nservice=b\nuuid=1101\ntype=channel\nnumber=4097\n", 1, "no type=" }, { "service=a\nuuid=11g1\ntype=serial\n", 0, "line 2" }, { "service=a b\nuuid=1101\ntype=serial\n", 0, "line 1" },
        { "service=a\nuuid=1101\ntype=serial\nnumber=31\n", 0, "number=" }, { "service=a\nuuid=1101\ntype=channel\nnumber=4096\n", 0, "number=" }, { "service=a\nuuid=1101\ntype=channel\n", 0, "number=" },
        { "service=a\nuuid=1101\ntype=serial\nnumber=5\nservice=b\nuuid=1101\ntype=serial\nnumber=5\n", 1, "taken" }, { "service=a\nuuid=1101\ntype=serial\nservice=a\nuuid=1101\ntype=serial\n", 1, "taken" },
        { "service=a\nuuid=1101\ntype=serial\nattr=0302 28\n", 0, "line 4" }, { "service=a\nuuid=1101\ntype=serial\nattr=0302 2800\nattr=0301 2800\n", 0, "rising" }, { "hello\nservice=a\r\nuuid=1101\r\ntype=serial\r\n", 1, "line 1" }, { "\n\n=\n", 0, "line 3" } };
      for (i = 0; i < sizeof F / sizeof *F; i++) { ready(); logs[0] = 0; bt_services_begin(&B); bt_services_add(&B, "x", F[i].t, 0); if (B.svc_n != F[i].n || (*F[i].why ? !strstr(logs, F[i].why) : *logs)) printf("  file %u: %u services, %s\n", i, B.svc_n, logs); OK(B.svc_n == F[i].n && (*F[i].why ? strstr(logs, F[i].why) != NULL : !*logs)); }
      ready(); bt_services_begin(&B); bt_services_add(&B, "x", F[0].t, 0); OK(B.svc[0].nr == 10 && B.svc[1].nr == 11);
      for (i = 0; i < 20; i++) { char t[100]; snprintf(t, sizeof t, "service=n%u\nuuid=1101\ntype=serial\n", i); bt_services_add(&B, "x", t, 0); } OK(B.svc_n == BT_SERVICES && strstr(logs, "too many")); }

    CASE("a serial connection is the program's: bytes both ways, in any frame size; one that does not read stops the phone; closed from either side");
    { static const unsigned cr[] = { 7, 1, 7, 1 }, mt[] = { 127, 127, 23, 23 }; static uint8_t big[60000]; unsigned g, at, k;
      for (i = 0; i < sizeof big; i++) big[i] = i * 7 + (i >> 8);
      for (i = 0; i < 4; i++) {
        cid = serial_up(cr[i], mt[i]);
        for (at = g = 0; at < 5000 && g < 9000; g++) { k = client_wants(&B, P8); if (k > 5000 - at) k = 5000 - at; if (k) { OK(k <= mt[i]); OK(client_from(&B, P8, big + at, k) == 0); at += k; pump(); sent(0x0b, 200); take8(); } else { sf(0x0b, cid, 0x43, 0xff, 1, NULL, 0); take8(); } }
        OK(at == 5000 && in8n == 5000 && !memcmp(in8, big, 5000));
        takes = 100; gotn[P8] = 0;                      /* it reads 100 bytes, then nothing: the phone sends what it may, and no more is allowed */
        for (at = g = 0, k = 7; k && g < 100; g++) { unsigned a; nair = 0; sf(0x0b, cid, 0x43, 0xef, 0, big + at, 20); at += 20; k--; for (a = 0; a < nair; a++) if (airl[a] > 12 && air[a][8] == 0x41 && air[a][9] == 0xff) k += air[a][11]; }
        OK(k == 0 && gotn[P8] == 100 && at - 100 == client_waiting(&B, P8) && at <= 100 + 8 * 20);
        takes = 1u << 30; nair = 0; client_room(&B, P8); OK(gotn[P8] == at && !memcmp(got[P8], big, at) && rfr(0x41, 0xff) != NULL && client_waiting(&B, P8) == 0);
        nair = 0; if (i & 1) { sf(0x0b, cid, 0x43, 0x53, 0, NULL, 0); OK(rfr(0x43, 0x73) && ended[P8]); } else { bye(P8); OK(rfr(0x41, 0x53) != NULL); nair = 0; sf(0x0b, cid, 0x43, 0xef, 0, big, 9); OK(nair == 0); sf(0x0b, cid, 0x41, 0x73, 0, NULL, 0); }
        nair = 0; sf(0x0b, cid, 0x43, 0x3f, 0, NULL, 0); OK(rfr(0x43, 0x1f) != NULL);                /* nobody there any more */
        ended[P8] = 0; P8 = prog("serve aa-wireless\n"); nair = 0; sf(0x0b, cid, 0x43, 0x3f, 0, NULL, 0); OK(rfr(0x43, 0x73) != NULL && !strncmp(got[P8], "ok\nconnected 1 ", 15));       /* there again */
        left(0x0b); OK(ended[P8]);
      } }
    cid = serial_up(7, 127); takes = 0; for (i = 0; i < 200 && !ended[P8]; i++) { uint8_t w[120] = { 0 }; sf(0x0b, cid, 0x43, 0xef, 0, w, 120); } OK(ended[P8] && i > 60);        /* a phone that sends on without being allowed to */

    CASE("a program calls a service of a device: asked where it is, then connected; every way it can fail is said");
    for (j = 0; j < 2; j++) {                           /* 0: nobody has a session yet; 1: the phone has opened one */
        unsigned p, mb = j == 1 ? 0 : 2, nr = 5 << 1 | (j == 1), stage; const uint8_t *q;
        for (stage = 0; stage < 5; stage++) {           /* how far it gets before the program leaves; 4: all the way */
            ready(); offers(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200);
            if (j == 1) { cid = open_chan(0x0b, 3, 0x70, 672, 1000); sf(0x0b, cid, 0x03, 0x3f, 0, NULL, 0); }
            nair = 0; p = prog("call 1 serial 1112\n"); OK(gotn[p] == 0);
            if (stage == 0) { bye(p); run(200); OK(gotn[p] == 0); continue; }
            say_where(5); run(100);
            if (stage == 1) { bye(p); run(300); continue; }
            if (j != 1) { cid = take_chan(0x0b, 3, 0x70); q = data_to(0x70); OK(q && q[0] == 0x03 && q[1] == 0x3f); if (stage == 2) { bye(p); nair = 0; sf(0x0b, cid, 0x03, 0x73, 0, NULL, 0); OK(!data_to(0x70)); continue; } nair = 0; sf(0x0b, cid, 0x03, 0x73, 0, NULL, 0); }
            q = data_to(0x70); OK(q && q[0] == (1 | mb) && q[1] == 0xef && q[3] == 0x83 && q[5] == nr && q[6] == 0xf0);
            { uint8_t pn[10] = { 0x81, 0x11, nr, 0xe0, 7, 0, 0x7f, 0, 0, 7 }; nair = 0; sf(0x0b, cid, 1 | (mb ^ 2), 0xef, 0, pn, 10); OK(rfr(nr << 2 | mb | 1, 0x3f) != NULL); }
            if (stage == 3) { nair = 0; bye(p); OK(rfr(nr << 2 | mb | 1, 0x53) != NULL); continue; }
            nair = 0; sf(0x0b, cid, nr << 2 | mb | 1, 0x73, 0, NULL, 0); OK(!strncmp(got[p], "connected 1 ", 12) && !rfr(nr << 2 | mb | 1, 0x53)); gotn[p] = 0;
            sf(0x0b, cid, nr << 2 | (mb ^ 2) | 1, 0xef, 0, "RING", 4); OK(gotn[p] == 4 && !memcmp(got[p], "RING", 4)); nair = 0; OK(client_from(&B, p, (const uint8_t *)"OK", 2) == 0 && rfr(nr << 2 | mb | 1, 0xef) != NULL);
            nair = 0; bye(p); OK(rfr(nr << 2 | mb | 1, 0x53) != NULL); sf(0x0b, cid, nr << 2 | mb | 1, 0x73, 0, NULL, 0);
            for (stage = i = 0; i < RF_N; i++) stage += B.link[0].rf[i].state != RF_FREE; OK(stage == 0); stage = 4;
        }
    }
    { unsigned p, p2; uint8_t e[11] = { 0x04 };
      ready(); offers(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); nair = 0; p = prog("call 1 serial 1112\n"); say_where(0); OK(told(p, "failed no such service\n") && ended[p]);
      p = prog("call 1 serial 1112\n"); run(20500); OK(told(p, "failed no answer\n") && ended[p]); nair = 0; run(1000); OK(!sigrsp(2));
      p = prog("call 1 serial 1112\n"); left(0x0b); OK(!strncmp(got[p], "failed ", 7) && ended[p]); ended[p] = 0;
      n = count[0x0405]; p = prog("call 1 serial 7\n"); run(200); OK(count[0x0405] == n + 1 && !gotn[p]);      /* not here: called over the air */
      memcpy(e + 3, adr[1], 6); e[9] = 1; ev(0x03, e, 11); pump(); OK(told(p, "failed not here\n") && ended[p]);
      p = prog("call 1 serial 7\n"); run(200); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); nair = 0; run(100); OK(sigrsp(2) != NULL && !ended[p]); p2 = prog("call 1 serial 6\n"); run(200); OK(!gotn[p2] && !ended[p2]);        /* the second waits for the first */
      bye(p); bye(p2);
      OK(told(prog("call 2 serial 1112\n"), "failed not known\n")); OK(told(prog("call 9 serial 1112\n"), "failed not known\n")); OK(told(prog("call 1 serial 11\n"), "")); OK(told(prog("call 1 channel 1112\n"), "failed not understood\n")); OK(told(prog("call 1 serial xyz\n"), "failed not understood\n"));
      OK(told(prog("serve nothing\n"), "failed not known: say what it is (uuid= and type=), here or in a bluetooth.conf\n")); OK(told(prog("hello\n"), "failed not understood\n")); OK(told(prog("\n"), "failed not understood\n")); }

    CASE("no file needed: a running program says what it offers; in the list while it is there, for as many connections as it opens");
    { unsigned p, p2, k; uint8_t q[40], o[1100]; logs[0] = 0; ready(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); OK(B.svc_n == 0);
      p = prog("serve my-app uuid=4de17a00-52cb-11e6-bdf4-0800200c9a77 uuid=1101 type=serial profile=1101-0100 title=My own app\n"); OK(told(p, "ok\n") && B.svc_n == 1 && B.svc[0].nr == 10);
      p2 = prog("serve my-app uuid=4de17a00-52cb-11e6-bdf4-0800200c9a77 type=serial\n"); OK(told(p2, "ok\n") && B.svc_n == 1);
      cid = open_chan(0x0b, 1, 0x50, 672, 1000); memcpy(q, "\x06\x00\x01\x00\x0f\x35\x03\x19\x11\x01\xff\xff\x35\x05\x0a\x00\x00\xff\xff\x00", 20); k = ask(0x0b, cid, q, 20, o, 1000); OK(k > 60); o[k] = 0; { unsigned hit = 0; for (i = 0; i + 10 < k; i++) hit += !memcmp(o + i, "My own app", 10); OK(hit == 1); }
      offers(); OK(B.svc_n == 4); OK(told(prog("serve aa-wireless uuid=1101 type=serial\n"), "failed an app's bluetooth.conf has a service of this name\n")); offers(); OK(B.svc_n == 4);
      bye(p); OK(B.svc_n == 4); bye(p2); OK(B.svc_n == 3);                /* gone with the last program that serves it */
      OK(!strncmp(got[prog("serve x type=serial\n")], "failed no uuid=", 15)); OK(!strncmp(got[prog("serve x uuid=1101\n")], "failed no type=", 15)); OK(!strncmp(got[prog("serve x uuid=1101 type=serial number=8\n")], "failed this number is taken", 27)); OK(!strncmp(got[prog("serve x uuid=1101 type=serial colour=red\n")], "failed not understood", 21)); OK(!strncmp(got[prog("serve x uuid=1101 type=serial nonsense\n")], "failed not understood", 21)); OK(!strncmp(got[prog("serve \n")], "failed not known", 16)); OK(B.svc_n == 3);
      p = prog("serve snd uuid=110b type=channel number=27\n"); OK(told(p, "ok\n")); cid = open_chan(0x0b, 27, 0x66, 672, 1000); OK(cid && !strncmp(got[p], "connected 1 ", 12) && B.svc_n == 4); left(0x0b); OK(ended[p] && B.svc_n == 3); ended[p] = 0; }

    CASE("a channel with packets: whole ones both ways, from the phone and called by us; nobody serves it: refused");
    { unsigned p, k; uint8_t w[700]; const uint8_t *q; for (i = 0; i < sizeof w; i++) w[i] = i * 3;
      ready(); offers(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); OK(open_chan(0x0b, 25, 0x60, 672, 1000) == 0);
      p = prog("serve sink\n"); OK(told(p, "ok\n")); cid = open_chan(0x0b, 25, 0x60, 672, 1000); OK(cid && !strncmp(got[p], "connected 1 ", 12)); gotn[p] = 0;
      for (i = 1; i < 700; i = i * 2 + 1) { gotn[p] = 0; tx(0x0b, cid, w, i, 1000); OK(gotn[p] == 2 + i && (uint8_t)got[p][0] == (i & 0xff) && (uint8_t)got[p][1] == i >> 8 && !memcmp(got[p] + 2, w, i)); }
      for (i = 1; i <= 672; i = i * 2 + 1) { uint8_t f[702] = { i, i >> 8 }; unsigned at = 0; memcpy(f + 2, w, i); nair = 0; while (at < 2 + i) { k = client_wants(&B, p); OK(k > 0); if (k > 2 + i - at) k = 2 + i - at; if (k > 3 && at & 1) k = 3; OK(client_from(&B, p, f + at, k) == 0); at += k; } sent(0x0b, 200); q = data_to(0x60); OK(nair == 1 && q && airl[0] == 8 + i && !memcmp(q, w, i)); }
      OK(open_chan(0x0b, 25, 0x61, 672, 1000) == 0);    /* one socket, one connection */
      nair = 0; bye(p); OK(sigrsp(6) != NULL); nair = 0;
      p = prog("call 1 channel 23\n"); k = take_chan(0x0b, 23, 0x62); OK(!strncmp(got[p], "connected 1 ", 12)); gotn[p] = 0; tx(0x0b, k, w, 5, 1000); OK(gotn[p] == 7);
      { uint8_t f[2] = { 0xff, 0x03 }; OK(client_from(&B, p, f, 2) == -1 && ended[p]); }                           /* longer than the device takes */
    }

    CASE("which device used a service last: kept for each service, set by the user's choice, gone with the device");
    { unsigned p; struct bt_phone two; char t2[60]; ready(); memset(B.last, 0, sizeof B.last); offers(); two = B.phone[0]; memset(two.addr, 2, 6); two.addr[5] = 0xa0; strcpy(two.name, "Second"); B.phone[1] = two; who(2);
      OK(told(prog("last aa-wireless\n"), "last 0\n")); p = prog("serve aa-wireless\n"); calls(2); connected(2, 0x0b); encrypted(0x0b); sent(0x0b, 200); saves = 0;
      cid = open_chan(0x0b, 3, 0x70, 672, 1000); sf(0x0b, cid, 0x03, 0x3f, 0, NULL, 0); sf(0x0b, cid, 0x43, 0x3f, 0, NULL, 0); OK(strstr(got[p], "connected 2 Second") && saves == 1);
      OK(told(prog("last aa-wireless\n"), "last 2 Second\n")); OK(told(prog("last sink\n"), "last 0\n")); saves = 0; p = prog("last aa-wireless 1\n"); OK(!strncmp(got[p], "last 1", 6) && ended[p] && saves == 1);
      OK(told(prog("last aa-wireless 5\n"), "failed not known\n")); OK(told(prog("last aa-wireless x\n"), "failed not known\n")); OK(!strncmp(got[prog("last sink 2\n")], "last 2", 6)); OK(!strncmp(got[prog("last aa-wireless\n")], "last 1", 6));
      left(0x0b); bt_forget(&B, 1); pump(); OK(told(prog("last sink\n"), "last 0\n")); OK(!strncmp(got[prog("last aa-wireless\n")], "last 1", 6));
      for (i = 0; i < 40; i++) { snprintf(t2, sizeof t2, "last s%u 1\n", i); prog(t2); } for (i = n = 0; i < BT_SERVICES; i++) n += B.last[i].dev == 1; OK(n == BT_SERVICES && !strcmp(B.last[0].name, "s39")); memset(ended, 0, sizeof ended); OK(told(prog("last s1\n"), "last 0\n")); memset(B.last, 0, sizeof B.last); }

    CASE("a new app and a phone that was paired long before: no new pairing, no new connection; several programs share the one there is");
    { unsigned p[4], k, c1, h; const uint8_t *q; ready(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200); OK(B.svc_n == 0); h = count[0x0405] + count[0x0406];      /* the app does not exist yet; the phone is here */
      p[0] = prog("serve new-app uuid=4de17a00-52cb-11e6-bdf4-0800200c9a77 type=serial number=12\n"); OK(told(p[0], "ok\n"));
      { uint8_t w[40], o[1100]; c1 = open_chan(0x0b, 1, 0x50, 672, 1000); memcpy(w, "\x06\x00\x01\x00\x1d\x35\x11\x1c\x4d\xe1\x7a\x00\x52\xcb\x11\xe6\xbd\xf4\x08\x00\x20\x0c\x9a\x77\xff\xff\x35\x05\x0a\x00\x00\xff\xff\x00", 34); k = ask(0x0b, c1, w, 34, o, 1000); OK(k > 40 && sdp_serial_channel(o + 7, k - 8) == 12); }        /* it asks for that service now: there it is */
      cid = open_chan(0x0b, 3, 0x70, 672, 1000); sf(0x0b, cid, 0x03, 0x3f, 0, NULL, 0); sf(0x0b, cid, 12 << 3 | 3, 0x3f, 0, NULL, 0); OK(!strncmp(got[p[0]], "connected 1 ", 12));
      nair = 0; p[1] = prog("call 1 channel 25\n"); k = take_chan(0x0b, 25, 0x62); OK(!strncmp(got[p[1]], "connected 1 ", 12));          /* and two that call the phone, over the same connection */
      nair = 0; p[2] = prog("call 1 serial 3\n"); run(100); q = data_to(0x70); OK(q && q[3] == 0x83 && q[5] == (3 << 1 | 1)); { uint8_t pn[10] = { 0x81, 0x11, 7, 0xe0, 7, 0, 0x7f, 0, 0, 7 }; sf(0x0b, cid, 0x03, 0xef, 0, pn, 10); sf(0x0b, cid, 7 << 2 | 1, 0x73, 0, NULL, 0); } OK(!strncmp(got[p[2]], "connected 1 ", 12));
      for (i = 0; i < 3; i++) gotn[p[i]] = 0;
      tx(0x0b, k, (const uint8_t *)"music", 5, 1000); sf(0x0b, cid, 12 << 3 | 3, 0xef, 0, "one", 3); sf(0x0b, cid, 7 << 2 | 3, 0xef, 0, "two", 3); OK(gotn[p[1]] == 7 && gotn[p[0]] == 3 && !memcmp(got[p[0]], "one", 3) && gotn[p[2]] == 3 && !memcmp(got[p[2]], "two", 3));
      bye(p[2]); OK(!ended[p[0]] && !ended[p[1]] && B.link[0].state == LK_UP); OK(count[0x0405] + count[0x0406] == h && !B.pair.on && phones() == 1); }

    CASE("who comes and goes; no more programs than there is room for; one that has forgotten the socket");
    { unsigned p, e[BT_CLIENTS]; ready(); offers(); p = prog("events\n"); OK(!strncmp(got[p], "known 1 ", 8) && strstr(got[p], "\nready\n") && !strstr(got[p], "here")); gotn[p] = 0;
      calls(1); connected(1, 0x0b); OK(gotn[p] == 0); encrypted(0x0b); OK(!strncmp(got[p], "here 1 ", 7)); gotn[p] = 0; encrypted(0x0b); OK(gotn[p] == 0); left(0x0b); OK(told(p, "gone 1\n"));
      bt_stop(&B); OK(told(p, "off\n")); bt_start(&B, T); pump(); OK(told(p, "ready\n"));
      for (i = 0; i < BT_CLIENTS - 1; i++) e[i] = client_new(&B); OK(e[BT_CLIENTS - 2] && !client_new(&B)); bye(e[3]); OK(client_new(&B) == e[3]); }

    CASE("a phone that hangs up by itself is left alone for two minutes, one out of reach is called soon; no calls while we are to wait");
    ready(); offers(); calls(1); connected(1, 0x0b); encrypted(0x0b); sent(0x0b, 200);
    { uint8_t d[4] = { 0, 0x0b, 0, 0x13 }; n = count[0x0405]; ev(0x05, d, 4); pump(); run(118000); OK(count[0x0405] == n); run(3000); OK(count[0x0405] == n + 1); connected(1, 0x0b); encrypted(0x0b);
      d[3] = 0x08; n = count[0x0405]; ev(0x05, d, 4); pump(); run(5200); OK(count[0x0405] == n + 1); }
    ready(); B.hold = 1; run(60000); OK(count[0x0405] == 0); B.hold = 0; run(300); OK(count[0x0405] == 1);

    CASE("noise on serial connections, 300000 frames with a right check value");
    for (i = 0; i < 300000; i++) {
        uint8_t p[300]; unsigned l, k, a, kd; static const uint8_t kinds[] = { 0x3f, 0x73, 0x1f, 0x53, 0xef, 0xff, 0xef, 0xff };
        if (i % 2000 == 0) cid = serial_up(1 + i % 7, 23 + i % 500);
        z = z * 1664525u + 1013904223u; l = (z >> 24) % (i & 1 ? 14 : 280); for (k = 0; k < l; k++) { z = z * 1664525u + 1013904223u; p[k] = z >> 24; }
        z = z * 1664525u + 1013904223u; kd = kinds[z >> 29]; a = z >> 28 & 1 ? 0x43 : z >> 27 & 1 ? 0x03 : (z >> 16 & 0xff) | 1;
        if (a == 3 && l > 1) { static const uint8_t types[] = { 0x83, 0xe3, 0x93, 0x53, 0x23, 0x13, 0x81 }; p[0] = types[p[0] % 7]; if (p[1] & 8) p[1] = (l - 2) << 1 | 1; }
        if (a == 0x43 && l > 4 && (p[0] & 1)) { p[0] = 0; p[2] = 0; p[3] %= 9; }
        nair = 0; sf(0x0b, cid, a, kd, z >> 8 & 0xff, p, l);
        OK(phones() == 1 && client_waiting(&B, P8) <= BT_IN); if (ended[P8]) { ended[P8] = 0; P8 = prog("serve aa-wireless\n"); gotn[P8] = 0; }
    }

    CASE("noise on every layer, 600000 times: stays inside its bounds, remembers and forgets nobody");
    memset(B.phone, 0, sizeof B.phone); B.seen = 0; ready(); pairs(1, 0x0b); left(0x0b); n = phones(); OK(n == 1);
    for (i = 0; i < 600000; i++) {
        uint8_t p[400]; unsigned l, k; uint8_t *c;
#define R() (z = z * 1664525u + 1013904223u, z >> 24)
        if (i % 3000 == 0) { T += 1000000; ready(); if (i % 6000) { calls(1); connected(1, 0x0b); encrypted(0x0b); } else { bt_make_visible(&B, 180); pump(); calls(5); connected(5, 0x0b); } offers(); open_chan(0x0b, 1, 0x50, 48 + R(), 1000); nair = 0; }
        if (i % 11 == 0) {                              /* programs come, go, talk, and do not read */
            static const char *const says[] = { "serve aa-wireless\n", "serve sink\n", "call 1 serial 1112\n", "events\n", "call 1 channel 25\n", "serve aa-headset\n", "call 1 serial 3\n", "serve live uuid=1101 type=serial title=x\n", "serve live2 uuid=110a type=channel number=29\n", "last sink 1\n", "last aa-wireless\n" }; unsigned nr = 1 + R() % BT_CLIENTS, w;
            takes = R() & 3 ? 1u << 30 : 50;
            if (!B.client[nr - 1].state) { if (R() & 1) prog(says[R() % 11]); } else if (R() % 4 == 0) bye(nr); else { client_room(&B, nr); w = client_wants(&B, nr); if (w && B.client[nr - 1].state == CL_OPEN) { if (w > sizeof p) w = sizeof p; for (k = 0; k < w; k++) p[k] = R() & 7; client_from(&B, nr, p, w); } }
            for (nr = 1; nr <= BT_CLIENTS; nr++) if (ended[nr]) { OK(!B.client[nr - 1].state); ended[nr] = 0; }
        }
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
    apps_cases();
    eir_cases();
    sound_cases();
    printf(bad ? "FAILED: %u of %u checks\n" : "Bluetooth connections: all %2$u checks ok\n", bad, checks);
    return bad != 0;
}
