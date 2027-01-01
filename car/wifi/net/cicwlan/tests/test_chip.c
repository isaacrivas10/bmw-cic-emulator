/* test_chip.c -- chip.c on the Mac (tests/host.sh): the parts without hardware, and the whole start-up against a
 * pretend chip that answers each "are you done" at once.  What it can show: nothing is read or written out of bounds,
 * the efuse is never written, power stays under the table's limits, a stick that stops answering at any point ends
 * the start with an error instead of a hang.  What it cannot show: that the real chip comes up.  */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../chip.h"
#include "../rtw8821c_data.h"

static int fails, checks;
#define OK(c) do { checks++; if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define CASE(s) printf("  %s\n", s)

/* ---- the pretend chip -------------------------------------------------------------------------------------------- */
static uint8_t reg[0x10000], efuse_phy[512];
static uint32_t keytab[256]; static unsigned key_first, key_last, key_n;
static unsigned no_page, transfers, fail_at, efuse_writes, ldo_on, bulk_n, bulk_bytes, beacon_on, logs, slept, zero_pkts;
static uint32_t txagc[2];
static uint8_t last_bulk[5000]; static unsigned last_bulk_len, last_bulk_ep;

static int m_ctl(void *x, int in, unsigned addr, uint8_t *b, unsigned len)
{
    unsigned i;
    (void)x;
    if (++transfers >= fail_at && fail_at) return -1;
    if (addr + len > sizeof reg) return -1;
    if (in) {
        memcpy(b, reg + addr, len);
        for (i = 0; i < len; i++) {
            unsigned a = addr + i;
            if (a == REG_EFUSE_CTRL + 3) b[i] |= 0x80;                          /* efuse read done */
            if (a == REG_EFUSE_CTRL) b[i] = efuse_phy[(reg[REG_EFUSE_CTRL + 1] | reg[REG_EFUSE_CTRL + 2] << 8) & 0x1ff];
            if (a == LTECOEX_ACCESS_CTRL + 3) b[i] |= 0x20;                     /* ready */
            if (a == REG_DDMA_CH0CTRL + 3) b[i] &= ~0x88;                       /* copy done, checksum fine */
            if (a == REG_FIFOPAGE_CTRL_2 + 1) b[i] = no_page ? b[i] & 0x7f : b[i] | 0x80;                     /* reserved page taken */
            if (a == REG_AUTO_LLT_V1) b[i] &= ~1;
            if (a == 0x0006) b[i] |= 0x02;                                      /* power ready */
            if (a == 0x0005) b[i] &= ~0x03;
            if (a == REG_MCUFW_CTRL || a == REG_MCUFW_CTRL + 1) b[i] = (FW_READY >> (8 * (a - REG_MCUFW_CTRL))) & 0xff;
            if (a >= 0x2800 + (RF_DTXLOK << 2) && a < 0x2800 + (RF_DTXLOK << 2) + 4) b[i] = (0xabcde >> (8 * (a & 3))) & 0xff;
            if (a == REG_CR) b[i] = reg[a] ? reg[a] : 0xea;                     /* 0xea = powered off */
        }
        return 0;
    }
    for (i = 0; i < len; i++) {
        unsigned a = addr + i;
        if (a == REG_EFUSE_CTRL + 3 && (b[i] & 0x80)) efuse_writes++;
        if (a == REG_LDO_EFUSE_CTRL + 3 && (b[i] & 0x80)) ldo_on++;
        if (a == REG_FWHW_TXQ_CTRL + 2) beacon_on = (b[i] & 0x40) != 0;
        reg[a] = b[i];
    }
    if (addr == 0x670 && len == 4 && (b[2] & 1)) { key_last = b[0]; if (key_n++ == 0) key_first = b[0]; memcpy(&keytab[b[0]], reg + 0x674, 4); }
    if (addr == 0x1d04 && len == 4) memcpy(&txagc[0], b, 4);
    if (addr == 0x1d08 && len == 4) memcpy(&txagc[1], b, 4);
    return 0;
}
static int m_bulk(void *x, unsigned ep, const uint8_t *b, unsigned len)
{
    (void)x;
    if (++transfers >= fail_at && fail_at) return -1;
    OK(ep < 3 && len <= sizeof last_bulk);
    if (!len) { zero_pkts++; return 0; }
    bulk_n++; bulk_bytes += len;
    memcpy(last_bulk, b, len < sizeof last_bulk ? len : sizeof last_bulk); last_bulk_len = len; last_bulk_ep = ep;
    return 0;
}
static void m_sleep(void *x, unsigned n) { (void)x; slept += n; }
static void m_log(void *x, const char *t) { (void)x; (void)t; logs++; }
static const struct chip_io IO = { NULL, m_ctl, m_bulk, m_sleep, m_log, 3, 512 };

/* a physical efuse map from a logical one: every block that is not all 0xff, one-byte or two-byte header */
static unsigned efuse_encode(const uint8_t *log, uint8_t *phy)
{
    unsigned blk, i, n = 0;
    memset(phy, 0xff, 512);
    for (blk = 0; blk < 64; blk++) {
        unsigned en = 0xf;
        for (i = 0; i < 4; i++) if (log[blk * 8 + i * 2] != 0xff || log[blk * 8 + i * 2 + 1] != 0xff) en &= ~(1u << i);
        if (en == 0xf) continue;
        if (blk < 15) phy[n++] = blk << 4 | en;
        else { phy[n++] = (blk & 7) << 5 | 0x0f; phy[n++] = (blk >> 3) << 4 | en; }
        for (i = 0; i < 4; i++) if (!(en & (1u << i))) { phy[n++] = log[blk * 8 + i * 2]; phy[n++] = log[blk * 8 + i * 2 + 1]; }
    }
    return n;
}
static void efuse_default(uint8_t *log, unsigned base, unsigned rfe)
{
    static const uint8_t mac[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
    memset(log, 0xff, 512);
    memset(log + 0x22, base, 14); log[0x30] = 0x0e;      /* 5 GHz base values; OFDM is 2 steps below (-2) */
    log[0xb9] = 0x20; log[0xc7] = 0; log[0xca] = rfe; memcpy(log + 0x107, mac, 6);
}
static void chip_reset(unsigned base, unsigned rfe)
{
    uint8_t log[512];
    memset(reg, 0, sizeof reg);
    efuse_default(log, base, rfe); efuse_encode(log, efuse_phy);
    transfers = fail_at = efuse_writes = ldo_on = bulk_n = bulk_bytes = beacon_on = zero_pkts = 0; txagc[0] = txagc[1] = 0;
}

int main(int argc, char **argv)
{
    static uint8_t fw[200000], buf[40000], log[512], phy[600], log2[512];
    static const uint8_t MAC[6] = { 0x02, 0x43, 0x49, 0x43, 0x00, 0x01 };
    struct chip c;
    unsigned fwlen, i, j, k, n, off, flen, pos;
    const uint8_t *fr;
    uint8_t d[48], idx[8], base[14];
    FILE *f;
    int r;
    uint32_t z = 7, first;

    if (argc < 2 || !(f = fopen(argv[1], "rb"))) { printf("usage: test_chip rtw8821c_fw.bin\n"); return 2; }
    fwlen = fread(fw, 1, sizeof fw - 16, f); fclose(f);

    CASE("the firmware file: sizes in its header");
    OK(chip_fw_check(fw, fwlen) == 0);
    OK(chip_fw_check(fw, fwlen - 1) < 0 && chip_fw_check(fw, fwlen + 1) < 0 && chip_fw_check(fw, 10) < 0 && chip_fw_check(fw, 0) < 0);
    memcpy(buf, fw, 100); buf[0x27] = 0xff; OK(chip_fw_check(buf, fwlen) < 0);
    memcpy(buf, fw, 100); buf[0x33] = 0x7f; OK(chip_fw_check(buf, fwlen) < 0);

    CASE("the 48 bytes in front of a frame");
    memset(buf, 0, 200); buf[0] = 0x08; buf[1] = 0x42; buf[4] = 0x02; buf[22] = 0x30; buf[23] = 0x12;          /* data, to one device, number 0x123 */
    chip_txdesc(d, buf, 100, 0, 8, 1);
    for (i = 0, k = 0; i < 16; i++) k ^= d[2 * i] | d[2 * i + 1] << 8;
    OK(k == 0);                                                                                                  /* the check adds up */
    OK(d[0] == 100 && d[1] == 0 && d[2] == 48 && (d[3] & 0x05) == 0x04 && !(d[3] & 0x80) && d[5] == 0 && d[16] == 8 && (d[13] & 1));
    OK((d[37] >> 4 | d[38] << 4) == 0x123 && !(d[33] & 0x80));
    buf[0] = 0xb0; buf[4] = 0x02; chip_txdesc(d, buf, 30, 18, 4, 1);
    OK(d[5] == 18 && d[16] == 4 && (d[3] & 0x80) && (d[33] & 0x80) && (d[13] & 4));                              /* management: numbered by the chip, 6 Mbit/s */
    buf[0] = 0x80; memset(buf + 4, 0xff, 6); chip_txdesc(d, buf, 90, 16, 4, 2);
    OK(d[5] == 16 && (d[3] & 0x01) && d[2] == 48);                                                               /* beacon: to all */
    chip_txdesc(d, buf, 32, 19, 0, 0); OK(d[2] == 0 && d[5] == 19 && d[16] == 0 && d[12] == 0 && d[13] == 0);    /* command to the firmware */
    for (i = 0, k = 0; i < 16; i++) k ^= d[2 * i] | d[2 * i + 1] << 8;
    OK(k == 0);

    CASE("several data frames in one transfer: three at most, each with its own 48 bytes, the first says how many");
    {
        static uint8_t bb[CHIP_BUNDLE_SIZE], one[CHIP_TXDESC], fr1[2400];
        struct chip_bundle b = { bb, 0, 0 };
        unsigned lens[3] = { 1564, 77, 1500 }, at[3], q, h;
        for (i = 0; i < 2400; i++) fr1[i] = i * 7;
        fr1[0] = 0x08; fr1[1] = 0x02; fr1[4] = 2;
        for (q = 0; q < 3; q++) { OK(chip_bundle_add(&b, fr1, lens[q], 0) == 0); at[q] = b.len - lens[q] - CHIP_TXDESC; OK(at[q] % 8 == 0 && b.n == q + 1); }
        OK(chip_bundle_add(&b, fr1, 100, 0) == -1 && b.n == 3);                     /* a fourth: no */
        OK(chip_bundle_end(&b) == at[2] + CHIP_TXDESC + 1500);
        for (q = 0; q < 3; q++) {
            chip_txdesc(one, fr1, lens[q], 0, 8, 1);
            if (q) OK(!memcmp(bb + at[q], one, CHIP_TXDESC)); else OK(!memcmp(bb, one, 28) && bb[31] == 3 && bb[30] == 0);
            OK(!memcmp(bb + at[q] + CHIP_TXDESC, fr1, lens[q]));
            for (i = 0, h = 0; i < 16; i++) h ^= bb[at[q] + 2 * i] | bb[at[q] + 2 * i + 1] << 8;
            OK(h == 0);
        }
        b.len = b.n = 0; OK(chip_bundle_add(&b, fr1, 100, 0) == 0 && chip_bundle_end(&b) == 148);     /* one alone: as before bundles */
        chip_txdesc(one, fr1, 100, 0, 8, 1); OK(!memcmp(bb, one, CHIP_TXDESC));
        b.len = b.n = 0; OK(chip_bundle_add(&b, fr1, 100, 1) == 0 && (b.buf[6] & 0xc0) == 0xc0 && chip_bundle_add(&b, fr1, 100, 0) == 0 && !(b.buf[152 + 6] & 0xc0)); b.total = 0;      /* encrypted by the chip or not, frame by frame */
        b.len = b.n = 0; OK(chip_bundle_add(&b, fr1, 9, 0) == -1 && chip_bundle_add(&b, fr1, 5073, 0) == -1 && b.n == 0);
        for (q = 0; q < 2; q++) OK(chip_bundle_add(&b, fr1, 2400, 0) == 0); OK(chip_bundle_add(&b, fr1, 2400, 0) == -1 && b.len <= CHIP_BUNDLE_SIZE);
        fr1[0] = 0x88; OK(chip_is_data(fr1)); fr1[0] = 0x48; OK(!chip_is_data(fr1)); fr1[0] = 0xb0; OK(!chip_is_data(fr1));
    }

    CASE("what the chip hands us: frames in a row, cut and nonsense lengths");
    memset(buf, 0, 400);
    buf[0] = 60; buf[2] = 4; buf[3] = 0;                                         /* 60 bytes, 32 of signal data */
    buf[24 + 32] = 0x40;
    n = (24 + 32 + 60 + 7) & ~7u;
    buf[n] = 30; buf[n + 2] = 0; buf[n + 3] = 2;                                 /* 30 bytes, shifted by 2 */
    off = 0;
    OK(chip_rx_next(buf, n + 24 + 2 + 30, &off, &fr, &flen) == 1 && fr == buf + 56 && flen == 56 && off == n);
    OK(chip_rx_next(buf, n + 24 + 2 + 30, &off, &fr, &flen) == 1 && fr == buf + n + 26 && flen == 26);
    OK(chip_rx_next(buf, n + 24 + 2 + 30, &off, &fr, &flen) == -1);
    for (i = 0; i < n + 56; i++) { off = 0; r = chip_rx_next(buf, i, &off, &fr, &flen); OK(r == -1 || (r == 1 && i >= 24 + 32 + 60)); }
    buf[1] = 0x40; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == 0 && off == n);       /* damaged on the air */
    buf[1] = 0x80; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == 4 && off == n);       /* whole, but forged: the chip's check value did not fit */
    buf[1] = 0; buf[2] = 0x40; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == 3 && flen == 56);      /* AES, opened by the chip */
    buf[3] = 0x08; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == 1);       /* AES, but it had no key */
    buf[3] = 0; buf[2] = 0x20; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == 1);       /* another kind of encryption: not its word */
    buf[2] = 0;
    buf[1] = 0; buf[11] = 0x10; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == 2 && flen == 60);      /* a firmware message */
    buf[11] = 0; buf[0] = 0; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == -1);        /* length 0: no endless loop */
    buf[0] = 0xff; buf[1] = 0x3f; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == -1);   /* longer than the transfer */
    buf[0] = 10; buf[1] = 0; off = 0; OK(chip_rx_next(buf, 400, &off, &fr, &flen) == 0);                     /* too short for a frame */
    for (i = 0; i < 300000; i++) {                                               /* noise: stays inside, always ends */
        unsigned len;
        z = z * 1664525u + 1013904223u; len = (z >> 8) % 3000;
        for (j = 0; j < len; j += 4) { z = z * 1664525u + 1013904223u; memcpy(buf + j, &z, 4); if ((j & 63) == 0) { buf[j + 1] &= 0x07; buf[j + 2] &= 0x07; } }
        for (off = 0, k = 0; (r = chip_rx_next(buf, len, &off, &fr, &flen)) >= 0; k++) {
            if (r == 2) OK(fr >= buf && fr + flen <= buf + len);
            if (r == 1) { OK(fr >= buf && fr + flen + 4 <= buf + len); if (flen) { volatile uint8_t t = fr[0] ^ fr[flen - 1]; (void)t; } }
            if (k > 400) break;
        }
        OK(k <= 400 && off <= len + 8);
    }

    CASE("the efuse map: decoded as written; nonsense maps");
    efuse_default(log, 0x28, 0x20); log[0] = 0x21; log[1] = 0x88; log[0x1f8] = 5;
    n = efuse_encode(log, phy); memset(log2, 0xff, 512);
    pos = 0; do r = chip_efuse_step(phy, 512, &pos, log2); while (r == 1);
    OK(r == 0 && pos == n && !memcmp(log, log2, 512));
    for (i = 0; i < n; i++) { memset(log2, 0xff, 512); pos = 0; do r = chip_efuse_step(phy, i, &pos, log2); while (r == 1); OK(r == -1 && pos <= i); }
    for (i = 0; i < 200000; i++) {
        for (j = 0; j < 64; j += 4) { z = z * 1664525u + 1013904223u; memcpy(phy + j, &z, 4); }
        for (pos = 0, k = 0; (r = chip_efuse_step(phy, 64, &pos, log2)) == 1; k++) OK(pos <= 64);
        OK(k < 64 && pos <= 64);
    }

    CASE("transmit power: from the stick's own values, never above the table's lowest limit, only our channels");
    { static const unsigned chans[] = { 36, 40, 44, 48, 149, 153, 157, 161 };
      static const unsigned pgv[8] = { 34, 34, 34, 34, 32, 30, 28, 26 };
      for (i = 0; i < 8; i++) {
          int lim = 127;
          for (k = 0; k < sizeof rtw8821c_txpwr_lmt_type0 / 6; k++) {
              const int8_t *q = rtw8821c_txpwr_lmt_type0[k];
              if (q[1] == 1 && q[2] == 0 && q[3] == 1 && (uint8_t)q[4] == chans[i] && q[5] < lim) lim = q[5];
          }
          OK(lim > 0 && lim < 60);
          for (j = 0; j <= 0x3f; j++) for (r = -8; r <= 7; r++) {
              memset(base, j, 14);
              OK(chip_txpower(base, r, chans[i], idx) == 0);
              for (k = 0; k < 8; k++) {
                  int cal = (int)j + r + (int)pgv[k] - 26, cap = (int)j + r + lim - 26;      /* the calibrated value, the limit */
                  OK(idx[k] <= 0x3f && (int)idx[k] <= (cal < 0 ? 0 : cal) && (int)idx[k] <= (cap < 0 ? 0 : cap));
                  OK(k == 0 || idx[k] <= idx[k - 1]);                                         /* faster rates never stronger */
              }
          }
          if (i == 0) printf("    channel 36: limit %d half-dBm; base 40 gives %d..%d\n", lim, (memset(base, 40, 14), chip_txpower(base, 0, 36, idx), idx[0]), idx[7]);
      }
      memset(base, 0xff, 14); OK(chip_txpower(base, 0, 36, idx) == -1);                       /* not calibrated */
      memset(base, 0x40, 14); OK(chip_txpower(base, 0, 36, idx) == -1);
      memset(base, 0x20, 14);
      for (i = 0; i < 256; i++) { int ours = 0; for (j = 0; j < 8; j++) ours |= chans[j] == i; OK((chip_txpower(base, 0, i, idx) == 0) == ours); }   /* 52-144 (radar), 165, 2.4 GHz: no */
    }

    CASE("the start-up tables: what applies to which board");
    for (i = 0; i < 4; i++) {
        unsigned rfe = i * 2;
        OK(chip_table_count(2, rfe, rtw8821c_mac, sizeof rtw8821c_mac / 8, &first) > 50 && first == 0x010);
        OK(chip_table_count(2, rfe, rtw8821c_bb, sizeof rtw8821c_bb / 8, &first) > 300 && first == 0x800);
        OK(chip_table_count(2, rfe, rtw8821c_agc, sizeof rtw8821c_agc / 8, &first) > 100);
        n = chip_table_count(2, rfe, rtw8821c_rf_a, sizeof rtw8821c_rf_a / 8, &first);
        OK(n > 300 && n < sizeof rtw8821c_rf_a / 8);
    }
    { static const uint32_t t[] = { 0x100, 1, 0x80000002, 0, 0x40000000, 0, 0x104, 2, 0x90000004, 0, 0x40000000, 0, 0x108, 3, 0xA0000000, 0, 0x10c, 4, 0xB0000000, 0, 0x110, 5,
                                    0x80000002, 0, 0x40000000, 0, 0x114, 6 };          /* if 2 / else if 4 / else / end; an "if" left open at the end */
      OK(chip_table_count(1, 2, t, 14, NULL) == 4 && chip_table_count(1, 4, t, 14, NULL) == 3 && chip_table_count(1, 0, t, 14, NULL) == 3);
      OK(chip_table_count(1, 2, t, 13, NULL) == 3 && chip_table_count(1, 2, t, 0, NULL) == 0); }

    CASE("the whole start against the pretend chip: efuse never written, power as computed, beacon only at the end");
    chip_reset(0x28, 0);
    r = chip_start(&c, &IO, fw, fwlen, MAC, 36);
    if (r) printf("    %s\n", chip_error());
    OK(r == 0 && c.running && efuse_writes == 0 && ldo_on == 0 && !beacon_on && c.cut == 0 && c.rfe == 0 && c.xtal == 0x20);
    OK(!memcmp(reg + 0x610, MAC, 6) && !memcmp(reg + 0x618, MAC, 6) && (reg[REG_CR + 2] & 3) == 3);
    OK(bulk_bytes > fwlen - 64 && bulk_n >= fwlen / 4096 + 3);                               /* the firmware and three commands went out */
    OK(chip_txpower(c.pwr_base5g, c.pwr_ofdm_diff, 36, idx) == 0 && c.pwr_ofdm_diff == -2);
    for (i = 0; i < 8; i++) OK(((txagc[i / 4] >> (8 * (i % 4))) & 0xff) == idx[i] && idx[i] <= 0x28 - 2 + 8);
    /* not "all frames", not the filter of a joined device (it lost the login answers); no beacons */
    OK(!(reg[REG_RCR] & 1) && !(reg[REG_RCR] & 0x40) && reg[REG_RXFLTMAP0] == 0x15 && reg[REG_RXFLTMAP0 + 1] == 0x1c && reg[REG_RXFLTMAP1 + 1] == 0x04);
    OK((reg[REG_RCR + 1] & 3) == 2);                                                         /* forged ones marked and counted, damaged ones not at all */
    printf("    start: %u register accesses, %u ms of waiting asked for, %u bulk transfers\n", transfers, slept, bulk_n);
    memset(buf, 0, 200); buf[0] = 0x80; memset(buf + 4, 0xff, 6);
    OK(chip_beacon(&c, buf, 108) == 0 && beacon_on && last_bulk_len == 48 + 108 && last_bulk[5] == 16);
    { static const uint8_t mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, tk[16] = "0123456789abcde"; unsigned w = 6 * 8;        /* the table of keys, as the chip has it */
      memset(keytab, 0, sizeof keytab); key_n = 0;
      OK((reg[0x101] & 2) && (reg[0x680] & 0xcf) == 0xcf); OK(chip_key(&c, 2, mac, tk) == 0);
      OK(keytab[w] == (4u << 2 | 1u << 15 | 0x02u << 16 | 0x11u << 24) && !memcmp(&keytab[w + 1], mac + 2, 4) && !memcmp(&keytab[w + 2], tk, 16) && !keytab[w + 6] && !keytab[w + 7] && key_first == w + 7 && key_last == w && key_n == 8);
      OK(chip_key(&c, 28, mac, tk) == -1 && key_n == 8); }
    no_page = 1; n = transfers; OK(chip_beacon(&c, buf, 108) == 1 && c.running && !c.err && beacon_on && transfers - n < 40);     /* not taken: no reason to stop, and no long wait */
    OK(chip_tx(&c, buf, 100) == 0); no_page = 0; OK(chip_beacon(&c, buf, 108) == 0 && beacon_on);
    buf[4] = 2; OK(c.ep_data == 2);     /* bundles go to endpoint 3 */
    buf[0] = 0x50; OK(chip_tx(&c, buf, 100) == 0 && last_bulk_ep == 0 && last_bulk[16] == 4);
    zero_pkts = 0; OK(chip_tx(&c, buf, 512 - 48) == 0 && zero_pkts == 1 && chip_tx(&c, buf, 1024 - 48) == 0 && zero_pkts == 2 && chip_tx(&c, buf, 465) == 0 && zero_pkts == 2);
    OK(chip_tx(&c, buf, 5000) == -1 && chip_tx(&c, buf, 9) == -1 && chip_beacon(&c, buf, 2000) == -1);
    chip_stop(&c); OK(!c.running && !beacon_on && efuse_writes == 0 && chip_tx(&c, buf, 100) == -1);

    CASE("settings and sticks we refuse to send with");
    { static const unsigned bad[] = { 1, 6, 14, 52, 64, 100, 116, 140, 165, 0, 255 };
      for (i = 0; i < sizeof bad / sizeof *bad; i++) { chip_reset(0x28, 0); OK(chip_start(&c, &IO, fw, fwlen, MAC, bad[i]) == -1 && !c.running && !beacon_on && txagc[0] == 0); } }
    chip_reset(0xff, 0); OK(chip_start(&c, &IO, fw, fwlen, MAC, 36) == -1 && !c.running && txagc[0] == 0);     /* no calibration in the efuse */
    chip_reset(0x28, 1); OK(chip_start(&c, &IO, fw, fwlen, MAC, 36) == -1);                                    /* a board type without tables */
    chip_reset(0x28, 0); OK(chip_start(&c, &IO, fw, fwlen - 5, MAC, 36) == -1 && transfers == 0);              /* not the firmware file */
    chip_reset(0x28, 0); reg[REG_SYS_CFG1 + 3] = 0x08; OK(chip_start(&c, &IO, fw, fwlen, MAC, 36) == -1);      /* a two-antenna chip */
    for (i = 0; i < 4; i++) { chip_reset(0x28, i * 2); OK(chip_start(&c, &IO, fw, fwlen, MAC, 149) == 0 && efuse_writes == 0); }

    CASE("the stick stops answering at any point of the start: an error, never a hang");
    chip_reset(0x28, 0); chip_start(&c, &IO, fw, fwlen, MAC, 36); n = transfers;
    for (i = 1; i < n + 5; i += (i < 600 ? 1 : 37)) {
        chip_reset(0x28, 0); fail_at = i;
        r = chip_start(&c, &IO, fw, fwlen, MAC, 36);
        OK((r == -1 && !c.running) || i > n);
        OK(efuse_writes == 0 && ldo_on == 0 && transfers < n + 10);
        fail_at = 0; chip_stop(&c);
    }

    printf(fails ? "FAILED: %d of %d checks\n" : "chip logic: all %d checks ok\n", fails ? fails : checks, checks);
    return fails != 0;
}
