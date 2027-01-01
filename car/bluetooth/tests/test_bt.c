/* test_bt.c -- the Bluetooth logic against a pretend RTL8821C, on this computer.  test_bt FW CONFIG */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../bt.h"

static unsigned checks, bad;
#define OK(c) do { checks++; if (!(c)) { bad++; if (bad < 20) printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define CASE(t) printf("  %s\n", t)

static struct bt B; static uint32_t T;
static uint8_t fw[100000], cfg[64], got[100000]; static unsigned fwlen, cfglen, gotlen, pieces, lastseen, scanv, names, rom = 1, mute, refuse, loaded, states;
static uint8_t pend[300]; static unsigned pendlen;     /* the answer the pretend chip has ready */
static char logs[20000];

static void c_log(struct bt *b, const char *t) { (void)b; strncat(logs, t, sizeof logs - strlen(logs) - 2); strcat(logs, "\n"); }
static void c_state(struct bt *b) { (void)b; states++; }
static void c_acl(struct bt *b, const uint8_t *p, unsigned n) { (void)b; (void)p; (void)n; }
static void reply(unsigned op, const uint8_t *r, unsigned n) { OK(!pendlen); pend[0] = 0x0e; pend[1] = 3 + n; pend[2] = 1; pend[3] = op; pend[4] = op >> 8; memcpy(pend + 5, r, n); pendlen = 5 + n; }
static void c_cmd(struct bt *b, const uint8_t *p, unsigned len)
{
    unsigned op = p[0] | p[1] << 8; uint8_t r[16] = { 0 };
    (void)b;
    OK(len == 3u + p[2]);
    if (op == mute) return;
    if (op == refuse) { r[0] = 0x12; reply(op, r, 1); return; }
    switch (op) {
    case 0x0c03: reply(op, r, 1); break;
    case 0x1001: r[1] = loaded ? 8 : 6; r[5] = 0x5d; r[7] = loaded ? 0x4c : 0x21; r[8] = loaded ? 0x99 : 0x88; reply(op, r, 9); break;
    case 0xfc6d: r[1] = rom; reply(op, r, 2); break;
    case 0xfc20: {
        unsigned nr = p[3] & 0x7f, want = pieces < 128 ? pieces : (pieces - 1) % 127 + 1;
        OK(nr == want && !lastseen && p[2] >= 2 && p[2] <= 253);
        memcpy(got + gotlen, p + 4, p[2] - 1); gotlen += p[2] - 1; pieces++;
        if (p[3] & 0x80) { lastseen = 1; loaded = 1; } else OK(p[2] == 253);
        r[1] = p[3]; reply(op, r, 2); break; }
    case 0x0c13: names++; OK(p[2] == 248 && !strcmp((const char *)p + 3, B.name)); reply(op, r, 1); break;
    case 0x0c52: OK(p[2] == 241 && p[5] == 9 && p[4] == 1 + strlen(B.name) && !memcmp(p + 6, B.name, strlen(B.name))); reply(op, r, 1); break;
    case 0x0c1a: scanv = p[3]; reply(op, r, 1); break;
    case 0x1009: memcpy(r + 1, "\x01\x02\x03\x04\x05\x06", 6); reply(op, r, 7); break;
    case 0x0c01: OK(p[2] == 8); reply(op, r, 1); break;
    case 0x080f: OK(p[2] == 2); reply(op, r, 1); break;
    case 0x1005: r[1] = 0xfd; r[2] = 3; r[4] = 8; reply(op, r, 8); break;
    case 0x0c24: OK(p[2] == 3); reply(op, r, 1); break;
    case 0x0c56: OK(p[2] == 1 && p[3] == 1); reply(op, r, 1); break;
    default: printf("unknown command %04x\n", op); OK(0);
    }
}
static const struct bt_ops OPS = { c_cmd, c_acl, c_log, c_state, NULL, NULL, NULL, NULL, NULL };
static void pump(void) { while (pendlen) { uint8_t e[300]; unsigned n = pendlen; memcpy(e, pend, n); pendlen = 0; bt_event(&B, e, n, T); } }
static void fresh(const char *name) { pendlen = gotlen = pieces = lastseen = scanv = names = loaded = mute = refuse = states = 0; logs[0] = 0; bt_init(&B, &OPS, fw, fwlen, cfg, cfglen, name); }

int main(int argc, char **argv)
{
    FILE *f; const uint8_t *p; unsigned n, i, j; uint8_t v[4]; uint32_t z = 1;

    if (argc < 3 || !(f = fopen(argv[1], "rb"))) return 2;
    fwlen = fread(fw, 1, sizeof fw, f); fclose(f); f = fopen(argv[2], "rb"); cfglen = fread(cfg, 1, sizeof cfg, f); fclose(f);

    CASE("Realtek's file: the part for each ROM version, nothing outside the file, nonsense refused");
    for (i = 0, j = 0; i < 300; i++) if (!rtlfw_find(fw, fwlen, i, &p, &n, v)) { j++; OK(p >= fw && p + n <= fw + fwlen && !memcmp(v, fw + 8, 4)); printf("    ROM version %u: %u bytes\n", i, n); rom = i; }
    OK(j >= 1);
    for (i = 0; i < fwlen; i += 97) { uint8_t *c = malloc(i + 1); memcpy(c, fw, i); OK(rtlfw_find(c, i, rom, &p, &n, v) == -1); free(c); }
    for (i = 0; i < 200000; i++) {
        uint8_t c[400]; unsigned l;
        z = z * 1664525u + 1013904223u; l = 26 + (z >> 8) % 370; memcpy(c, fw, 8); for (j = 8; j < l; j++) { z = z * 1664525u + 1013904223u; c[j] = (z >> 24) & (j < 60 ? 0x07 : 0xff); }
        memcpy(c + l - 4, "\x51\x04\xfd\x77", 4);
        if (!rtlfw_find(c, l, i & 3, &p, &n, v)) OK(p >= c && p + n <= c + l && n >= 4);
    }

    CASE("the start: firmware whole and in order, its version at the end, the settings file behind it, then name, class, visible to nobody");
    fresh("BMW CIC"); bt_start(&B, T); pump();
    OK(B.state == BT_READY && names == 1 && scanv == 2 && !B.visible && !B.qn && !B.busy);
    OK(!rtlfw_find(fw, fwlen, rom, &p, &n, v) && gotlen == n + cfglen && !memcmp(got, p, n - 4) && !memcmp(got + n - 4, v, 4) && !memcmp(got + n, cfg, cfglen) && lastseen);
    printf("    %u bytes in %u commands\n", gotlen, pieces);

    CASE("already loaded (our program was started again, the stick kept its power): no second firmware");
    fresh("x"); loaded = 1; bt_start(&B, T); pump(); OK(B.state == BT_READY && pieces == 0);

    CASE("visible for the time asked, then hidden by itself; asked again: longer; hidden at once");
    bt_make_visible(&B, 180); pump(); OK(B.visible && scanv == 3);
    for (i = 0; i < 1799; i++) { T += 100; bt_tick(&B, T); pump(); } OK(B.visible && scanv == 3);
    bt_make_visible(&B, 180); pump(); T += 100000; bt_tick(&B, T); pump(); OK(B.visible); T += 80000; bt_tick(&B, T); pump(); OK(!B.visible && scanv == 2);
    bt_make_visible(&B, 180); pump(); bt_make_visible(&B, 0); pump(); OK(!B.visible && scanv == 2);

    CASE("every command left without an answer, or refused: said so, given up in time, and the next start works");
    { static const unsigned ops[] = { 0x0c03, 0x1001, 0xfc6d, 0xfc20, 0x0c01, 0x0c13, 0x0c24, 0x0c56, 0x0c52, 0x0c1a, 0x080f, 0x1005, 0x1009 };
      for (i = 0; i < 26; i++) {
        fresh("BMW CIC"); if (i < 13) mute = ops[i]; else refuse = ops[i - 13];
        bt_start(&B, T); pump(); for (j = 0; j < BT_CMD_MS / 100 + 5; j++) { if (i < 13 && j == BT_CMD_MS / 100 - 5) OK(B.state == BT_STARTING); T += 100; bt_tick(&B, T); pump(); }
        OK(B.state == BT_FAILED && !B.qn && !B.busy && logs[0]);
        bt_make_visible(&B, 180); OK(!B.visible);
        mute = refuse = pendlen = gotlen = pieces = lastseen = loaded = 0; bt_start(&B, T); pump(); OK(B.state == BT_READY);
      } }
    fresh("x"); rom = 77; bt_start(&B, T); pump(); OK(B.state == BT_FAILED); rom = 1;

    CASE("the longest name; noise from the controller at any moment");
    { char nm[80]; memset(nm, 'n', 79); nm[79] = 0; fresh(nm); OK(strlen(B.name) == BT_NAME_MAX); }
    for (i = 0; i < 300000; i++) {
        uint8_t e[260]; unsigned l;
        if (i % 1000 == 0) { fresh("BMW CIC"); bt_start(&B, T); if (i % 2000) pump(); }
        z = z * 1664525u + 1013904223u; l = (z >> 8) % 258; for (j = 0; j < l; j++) { z = z * 1664525u + 1013904223u; e[j] = z >> 24; }
        if (l > 5) { e[0] = 0x0e + (z >> 9 & 1); if (z >> 10 & 1) e[1] = l - 2; if (z >> 11 & 1) { e[3] = B.busy_op; e[4] = B.busy_op >> 8; } }
        { uint8_t *c = malloc(l + 1); memcpy(c, e, l); pendlen = 0; bt_event(&B, c, l, T); free(c); } pendlen = 0;
        T += 7; bt_tick(&B, T); pendlen = 0;
        OK(B.qn <= BT_QUEUE);
    }
    printf(bad ? "FAILED: %u of %u checks\n" : "Bluetooth logic: all %2$u checks ok\n", bad, checks);
    return bad != 0;
}
