/* chip.c -- the RTL8821CU as an access point's radio.
 *
 * Written here, following what the Linux driver rtw88 (v6.12) does with this chip; its register names, start-up
 * tables and power sequences are in rtw8821c_data.h (BSD-3-Clause, Realtek).  The order of the steps is rtw88's:
 * power on, firmware into the chip's RAM, MAC setup, tables, radio calibration, channel, power, beacon.
 *
 * Kept on purpose:
 *   - legacy 802.11a only (6 to 54 Mbit/s, 20 MHz): no aggregation, so nothing has to be reordered or acknowledged
 *     in blocks.  Wider and faster modes are a later step.
 *   - the chip encrypts nothing: CCMP is done in data.c.
 *   - transmit power only from the stick's own calibration (efuse) and never above the lowest limit of rtw88's
 *     table for the channel (all rule sets); a stick without calibration values is refused.
 *   - the efuse is only read.  A write to it needs bit 31 of register 0x30 and the 2.5 V supply (bit 7 of 0x37):
 *     reg_w refuses both, whoever asks.
 */
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "chip.h"
#include "rtw8821c_data.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))
#define RATE_6M  4
#define RATE_24M 8
#define QSEL_BE 0
#define QSEL_BEACON 16
#define QSEL_MGMT 18
#define QSEL_H2C 19

static char errtext[160];
const char *chip_error(void) { return errtext; }

static void say(struct chip *c, const char *fmt, ...)
{
    char b[300];
    va_list ap;
    va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (c->io.log) c->io.log(c->io.ctx, b);
}

static int fail(struct chip *c, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt); vsnprintf(errtext, sizeof errtext, fmt, ap); va_end(ap);
    if (c->io.log) c->io.log(c->io.ctx, errtext);
    c->err = 1;
    return -1;
}

/* ---- registers --------------------------------------------------------------------------------------------------- */

static void reg_after(struct chip *c, unsigned addr, uint8_t first)
{
    /* rtw88 (rtw_usb_reg_sec): after an access to the always-powered registers, one byte to 0x4e0 */
    if (addr <= 0xff || (addr >= 0x1000 && addr <= 0x10ff)) c->io.ctl(c->io.ctx, 0, 0x4e0, &first, 1);
}

static uint32_t reg_r(struct chip *c, unsigned addr, unsigned len)
{
    uint8_t b[4] = { 0, 0, 0, 0 };
    if (c->err) return 0;
    if (c->io.ctl(c->io.ctx, 1, addr, b, len)) { fail(c, "chip: reading register 0x%x failed", addr); return 0; }
    reg_after(c, addr, b[0]);
    return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

static void reg_w(struct chip *c, unsigned addr, uint32_t v, unsigned len)
{
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    unsigned i;

    if (c->err) return;
    for (i = 0; i < len; i++) {                         /* never: start an efuse write, switch its programming supply on */
        if (addr + i == REG_EFUSE_CTRL + 3 && (b[i] & 0x80)) { fail(c, "chip: refused a write to the efuse control"); return; }
        if (addr + i == REG_LDO_EFUSE_CTRL + 3 && (b[i] & 0x80)) { fail(c, "chip: refused to switch the efuse supply on"); return; }
    }
    if (c->io.ctl(c->io.ctx, 0, addr, b, len)) { fail(c, "chip: writing register 0x%x failed", addr); return; }
    reg_after(c, addr, b[0]);
}

#define r8(a)  ((uint8_t)reg_r(c, a, 1))
#define r16(a) ((uint16_t)reg_r(c, a, 2))
#define r32(a) reg_r(c, a, 4)
#define w8(a, v)  reg_w(c, a, v, 1)
#define w16(a, v) reg_w(c, a, v, 2)
#define w32(a, v) reg_w(c, a, v, 4)
#define set8(a, m)  w8(a, r8(a) | (m))
#define clr8(a, m)  w8(a, r8(a) & ~(m))
#define set16(a, m) w16(a, r16(a) | (m))
#define set32(a, m) w32(a, r32(a) | (m))
#define clr32(a, m) w32(a, r32(a) & ~(m))

static unsigned lowbit(uint32_t m) { unsigned n = 0; while (m && !(m & 1)) { m >>= 1; n++; } return n; }
static void m32(struct chip *c, unsigned a, uint32_t mask, uint32_t v) { w32(a, (r32(a) & ~mask) | ((v << lowbit(mask)) & mask)); }
static void m8(struct chip *c, unsigned a, uint32_t mask, uint32_t v) { w8(a, (r8(a) & ~mask) | ((v << lowbit(mask)) & mask)); }
static void ms(struct chip *c, unsigned n) { if (!c->err) c->io.sleep_ms(c->io.ctx, n); }

/* wait until (register & mask) == want; each look is one USB transfer, so this is bounded in time by tries */
static int wait32(struct chip *c, unsigned a, uint32_t mask, uint32_t want, unsigned tries)
{
    while (tries-- && !c->err) if ((r32(a) & mask) == want) return 1;
    return 0;
}
static int wait8(struct chip *c, unsigned a, uint32_t mask, uint32_t want, unsigned tries)
{
    while (tries-- && !c->err) if ((r8(a) & mask) == want) return 1;
    return 0;
}

static uint32_t rf_r(struct chip *c, unsigned addr) { return r32(0x2800 + ((addr & 0xff) << 2)) & RFREG_MASK; }
static void rf_w(struct chip *c, unsigned addr, uint32_t mask, uint32_t data)
{
    mask &= RFREG_MASK;
    if (mask != RFREG_MASK) data = (rf_r(c, addr) & ~mask) | ((data << lowbit(mask)) & mask);
    w32(0xc90, (((addr & 0xff) << 20) | (data & 0xfffff)) & 0x0fffffff);
}

/* ---- pure parts -------------------------------------------------------------------------------------------------- */

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

int chip_fw_check(const uint8_t *fw, unsigned len)
{
    uint32_t d, i, e;
    if (len < 64 + 16) return -1;
    d = le32(fw + 0x24); i = le32(fw + 0x30); e = (fw[0x18] & 0x10) ? le32(fw + 0x34) : 0;
    if (d > len || i > len || e > len) return -1;
    return 64 + d + 8 + i + 8 + (e ? e + 8 : 0) == len ? 0 : -1;
}

/* the 48 bytes in front of everything we send to the chip */
void chip_txdesc(uint8_t d[CHIP_TXDESC], const uint8_t *frame, unsigned len, unsigned qsel, unsigned rate, int kind)
{
    uint32_t w[10];
    unsigned i, x = 0;

    memset(w, 0, sizeof w);
    w[0] = (len & 0xffff) | (qsel == QSEL_H2C ? 0 : CHIP_TXDESC << 16);
    w[1] = (qsel & 0x1f) << 8;
    if (kind & CHIP_SEAL) { w[1] |= 3u << 22; kind &= ~CHIP_SEAL; }            /* AES-CCM with the key we gave it for the receiver: it adds the check value */
    if (kind) {                                         /* a real 802.11 frame (1; 3 with a report), the beacon (2); 0 = firmware, commands */
        if (frame[4] & 1) w[0] |= 1u << 24;             /* to a group */
        if (kind == 3) w[2] |= 1u << 19;                /* the firmware tells how it went: chip_message() */
        w[0] |= 1u << 26;                               /* the last piece */
        w[1] |= 7u << 16;                               /* rate table "G": legacy rates */
        w[3] |= 1u << 8;                                /* the rate is the one given here */
        w[4] |= rate & 0x7f;
        if ((frame[0] & 0x0c) != 0x08 || (frame[0] & 0x40) || kind == 2) {
            w[0] |= 1u << 31;                           /* management, "no data", beacon: the chip numbers them, */
            w[8] |= 1u << 15;
            w[3] |= 1u << 10;                           /*   and they are not sent slower when repeated */
        } else if (len >= 24) {
            w[9] |= ((frame[22] >> 4) | (uint32_t)frame[23] << 4) << 12;       /* data: our number */
        }
    }
    for (i = 0; i < 10; i++) put32(d + 4 * i, w[i]);
    memset(d + 40, 0, 8);
    for (i = 0; i < 16; i++) x ^= d[2 * i] | d[2 * i + 1] << 8;                /* the check the USB chips want */
    d[28] = x; d[29] = x >> 8;
}

/* A message from the firmware: ff, count, kind.  Kind 0f is the report on a frame we sent (rtw88: C2H_CCX_RPT, which has the
 * place of the result; those of repeats and last rate are from what we measured: a device that is not there gives 32 and
 * 6 Mbit/s, one that answers 0 and 24 Mbit/s). */
void chip_message(struct chip *c, const uint8_t *m, unsigned len)
{
    unsigned r;

    if (len < 16 || m[0] != 0xff || m[2] != 0x0f) return;
    c->rpt.n++;
    if (m[11] & 0xc0) c->rpt.lost++;
    r = m[12] & 0x3f;
    c->rpt.repeats += r;
    if (r > c->rpt.repeats_max) c->rpt.repeats_max = r;
    r = m[13] & 0x7f;
    c->rpt.rate[r >= 4 && r < 12 ? r - 4 : 8]++;
}

int chip_is_data(const uint8_t *frame) { return (frame[0] & 0x0c) == 0x08 && !(frame[0] & 0x40); }

int chip_bundle_add(struct chip_bundle *b, const uint8_t *frame, unsigned len, int seal)
{
    unsigned at = (b->len + 7) & ~7u;                   /* each frame's 48 bytes start at a multiple of 8 */

    if (b->n >= CHIP_BUNDLE_MAX || len < 10 || at + CHIP_TXDESC + len > CHIP_BUNDLE_SIZE) return -1;
    memset(b->buf + b->len, 0, at - b->len);
    chip_txdesc(b->buf + at, frame, len, QSEL_BE, RATE_24M, (++b->total % 8 ? 1 : 3) | (seal ? CHIP_SEAL : 0));
    memcpy(b->buf + at + CHIP_TXDESC, frame, len);
    b->len = at + CHIP_TXDESC + len;
    b->n++;
    return 0;
}

unsigned chip_bundle_end(struct chip_bundle *b)         /* the first one says how many there are; its check value again */
{
    uint8_t *d = b->buf;
    unsigned i, x = 0;

    if (b->n > 1) {
        d[31] = b->n; d[28] = d[29] = 0;
        for (i = 0; i < 16; i++) x ^= d[2 * i] | d[2 * i + 1] << 8;
        d[28] = x; d[29] = x >> 8;
    }
    return b->len;
}

/* one unit of a bulk-in transfer: a received frame (1), something else (0), or the end (-1) */
int chip_rx_next(const uint8_t *buf, unsigned len, unsigned *off, const uint8_t **frame, unsigned *flen)
{
    uint32_t w0, w2;
    unsigned plen, head, total;

    if (*off > len || len - *off < CHIP_RXDESC) return -1;
    w0 = le32(buf + *off); w2 = le32(buf + *off + 8);
    plen = w0 & 0x3fff;
    head = CHIP_RXDESC + ((w0 >> 16) & 0xf) * 8 + ((w0 >> 24) & 3);
    total = head + plen;
    if (!plen || total > len - *off) return -1;
    *frame = buf + *off + head;
    *off += (total + 7) & ~7u;
    if (w2 & (1u << 28)) { *flen = plen; return 2; }    /* a message from the firmware */
    if (w0 & (1u << 14)) return 0;                      /* damaged on the air */
    if (w0 & (1u << 15)) return 4;                      /* whole, but its check value is wrong */
    if (plen < 4 + 10) return 0;
    *flen = plen - 4;                                   /* without the checksum at the end */
    return (w0 >> 20 & 7) == 4 && !(w0 & (1u << 27)) ? 3 : 1;                  /* AES, and not "to be decrypted by software" */
}

/* the efuse stores "block number, which of its 4 words, the words": one such entry per call */
int chip_efuse_step(const uint8_t *phy, unsigned have, unsigned *pos, uint8_t *log)
{
    unsigned p = *pos, blk, en, i, idx;

    if (p + 2 > have) return -1;
    if (phy[p] == 0xff) return 0;
    if ((phy[p] & 0x1f) == 0x0f) {
        if (phy[p + 1] == 0xff) return 0;
        blk = ((phy[p + 1] & 0xf0) >> 1) | ((phy[p] >> 5) & 7); en = phy[p + 1] & 0x0f; p += 2;
    } else { blk = phy[p] >> 4; en = phy[p] & 0x0f; p += 1; }
    for (i = 0; i < 4; i++) {
        if (en & (1u << i)) continue;
        idx = (blk << 3) + (i << 1);
        if (idx + 2 > 512) return -2;
        if (p + 2 > have) return -1;
        log[idx] = phy[p]; log[idx + 1] = phy[p + 1];
        p += 2;
    }
    *pos = p;
    return 1;
}

static int bcd(uint32_t v, unsigned i) { return ((v >> (i * 8 + 4)) & 0xf) * 10 + ((v >> (i * 8)) & 0xf); }

/* power index for 6 ... 54 Mbit/s on a 5 GHz channel: the stick's own base value plus the table's step for the rate,
 * never above the lowest limit any rule set of the table has for that channel */
int chip_txpower(const uint8_t base5g[14], int ofdm_diff, unsigned channel, uint8_t idx[8])
{
    int group, pg[8], have = 0, lim = 127, base, i, v, step;
    unsigned k;

    switch (channel) {
    case 36: case 40: group = 0; break;
    case 44: case 48: group = 1; break;
    case 149: case 153: group = 10; break;
    case 157: case 161: group = 11; break;
    default: return -1;
    }
    if (base5g[group] == 0xff || base5g[group] > 0x3f || ofdm_diff < -8 || ofdm_diff > 7) return -1;     /* not calibrated */
    for (k = 0; k < N(rtw8821c_bb_pg_type0); k++) {
        const uint32_t *r = rtw8821c_bb_pg_type0[k];
        if (r[0] != 1 || r[1] != 0) continue;
        if (r[3] == 0xc24) { for (i = 0; i < 4; i++) pg[i] = bcd(r[5], i); have |= 1; }
        if (r[3] == 0xc28) { for (i = 0; i < 4; i++) pg[4 + i] = bcd(r[5], i); have |= 2; }
    }
    if (have != 3) return -1;
    for (k = 0; k < N(rtw8821c_txpwr_lmt_type0); k++) {
        const int8_t *r = rtw8821c_txpwr_lmt_type0[k];
        if (r[1] == 1 && r[2] == 0 && r[3] == 1 && (uint8_t)r[4] == channel && r[5] < lim) lim = r[5];
    }
    if (lim == 127) return -1;                          /* the table has no limit for this channel: do not send */
    base = base5g[group] + ofdm_diff;
    for (i = 0; i < 8; i++) {
        step = pg[i] - pg[7];
        if (lim - pg[7] < step) step = lim - pg[7];
        v = base + step;
        if (v < 0) v = 0;
        if (v > 0x3f) v = 0x3f;
        idx[i] = v;
    }
    return 0;
}

/* a start-up table: pairs of register and value, with "if this board" lines in between (rtw88's format) */
static int cond_ok(unsigned cut, unsigned rfe, uint32_t w)
{
    unsigned ccut = (w >> 24) & 0xf, cpkg = (w >> 12) & 0xf, cintf = (w >> 8) & 0xf, crfe = w & 0xff;
    unsigned mycut = cut ? cut : 15, mypkg = (rfe & 0x20) ? 1 : 15;
    if (ccut && ccut != mycut) return 0;
    if (cpkg && cpkg != mypkg) return 0;
    if (cintf && cintf != 2) return 0;                  /* 2 = USB */
    return crfe == (rfe & 0x1f);
}

static unsigned table_walk(struct chip *c, unsigned cut, unsigned rfe, const uint32_t *t, unsigned npairs,
                           void (*put)(struct chip *, uint32_t, uint32_t), uint32_t *first)
{
    uint32_t pos = 0;
    int matched = 1, skipped = 0;
    unsigned i, n = 0;

    for (i = 0; i < npairs; i++) {
        uint32_t a = t[2 * i], d = t[2 * i + 1];
        if (a & 0x80000000u) {
            switch ((a >> 28) & 3) {
            case 3: matched = 1; skipped = 0; break;
            case 2: matched = !skipped; break;
            default: pos = a; break;
            }
        } else if (a & 0x40000000u) {
            if (!skipped) { matched = skipped = cond_ok(cut, rfe, pos); }
            else matched = 0;
        } else if (matched) {
            if (!n && first) *first = a;
            n++;
            if (put) put(c, a, d);
        }
    }
    return n;
}

unsigned chip_table_count(unsigned cut, unsigned rfe, const uint32_t *t, unsigned npairs, uint32_t *first)
{
    return table_walk(NULL, cut, rfe, t, npairs, NULL, first);
}
int chip_table(struct chip *c, const uint32_t *t, unsigned npairs, void (*put)(struct chip *, uint32_t, uint32_t))
{
    table_walk(c, c->cut, c->rfe | (c->rfe & 0x20), t, npairs, put, NULL);
    return c->err ? -1 : 0;
}

static void put_mac(struct chip *c, uint32_t a, uint32_t d) { w8(a, d); }
static void put_bb(struct chip *c, uint32_t a, uint32_t d)
{
    if (a == 0xfe) ms(c, 50);
    else if (a == 0xfd) ms(c, 5);
    else if (a == 0xfc) ms(c, 1);
    else if (a == 0xfb || a == 0xfa || a == 0xf9) ;     /* waits far shorter than one USB transfer */
    else w32(a, d);
}
static void put_rf(struct chip *c, uint32_t a, uint32_t d)
{
    if (a == 0xffe) ms(c, 50);
    else if (a == 0xfe) ;
    else rf_w(c, a, RFREG_MASK, d);
}

/* ---- sending to the chip ----------------------------------------------------------------------------------------- */

static uint8_t txbuf[CHIP_TXDESC + 4096 + 8];

static int send(struct chip *c, unsigned ep, const uint8_t *data, unsigned len, unsigned qsel, unsigned rate, int kind)
{
    unsigned n = CHIP_TXDESC + len;

    if (c->err || len > 4096 + 1) return -1;
    memcpy(txbuf + CHIP_TXDESC, data, len);
    chip_txdesc(txbuf, data, len, qsel, rate, kind);
    if (c->io.bulk_out(c->io.ctx, ep, txbuf, n)) return fail(c, "chip: sending to endpoint %u failed", ep);
    if (c->io.maxpkt && n % c->io.maxpkt == 0) c->io.bulk_out(c->io.ctx, ep, txbuf, 0);      /* tells the chip "that was all" */
    return 0;
}

/* a packet into the chip's "reserved pages": the firmware pieces go this way, and the beacon */
static int rsvd_page(struct chip *c, unsigned page, const uint8_t *data, unsigned len, int beacon)
{
    uint8_t cr1;
    int ok, i;

    w16(REG_FIFOPAGE_CTRL_2, (page & BIT_MASK_BCN_HEAD_1_V1) | BIT_BCN_VALID_V1);
    cr1 = r8(REG_CR + 1);
    w8(REG_CR + 1, cr1 | (BIT_ENSWBCN >> 8));
    send(c, c->ep_high, data, len, QSEL_BEACON, RATE_6M, beacon ? 2 : 0);
    if (!beacon || !c->bcn_on) ok = wait32(c, REG_FIFOPAGE_CTRL_2, BIT_BCN_VALID_V1, BIT_BCN_VALID_V1, 1000);
    else for (ok = i = 0; i < 25 && !ok && !c->err; i++) { if (i > 4) ms(c, 1); ok = wait32(c, REG_FIFOPAGE_CTRL_2, BIT_BCN_VALID_V1, BIT_BCN_VALID_V1, 1); }      /* frames wait meanwhile */
    w16(REG_FIFOPAGE_CTRL_2, c->rsvd_boundary | BIT_BCN_VALID_V1);
    w8(REG_CR + 1, cr1);
    if (!ok && !c->err) return beacon && c->bcn_on ? 1 : fail(c, "chip: it did not take a reserved page");
    return c->err ? -1 : 0;
}

static void h2c(struct chip *c, unsigned sub, unsigned total, uint32_t w2)
{
    uint8_t p[32];
    memset(p, 0, sizeof p);
    put32(p, 0x01 | 0xff << 8 | sub << 16);
    put32(p + 4, total | (c->h2c_seq++ & 0xffff) << 16);
    put32(p + 8, w2);
    send(c, c->ep_high, p, 32, QSEL_H2C, 0, 0);
}

/* ---- the steps --------------------------------------------------------------------------------------------------- */

static int pwr_seq(struct chip *c, const uint16_t (*t)[7])
{
    unsigned cutmask = 1u << (c->cut + 1);

    for (; (*t)[4] != RTW_PWR_CMD_END && !c->err; t++) {
        const uint16_t *e = *t;
        if (!(e[2] & RTW_PWR_INTF_USB_MSK) || !(e[1] & cutmask)) continue;
        switch (e[4]) {
        case RTW_PWR_CMD_WRITE: w8(e[0], (r8(e[0]) & ~e[5]) | (e[6] & e[5])); break;
        case RTW_PWR_CMD_POLLING:
            if (!wait8(c, e[0], e[5], e[6] & e[5], 4000)) return fail(c, "chip: power step at register 0x%x did not finish", e[0]);
            break;
        case RTW_PWR_CMD_DELAY: ms(c, e[6] ? e[0] : 1); break;
        }
    }
    return c->err ? -1 : 0;
}

static void pre_system_cfg(struct chip *c)
{
    w8(REG_RSV_CTRL, 0);
    set32(REG_PAD_CTRL1, BIT_PAPE_WLBT_SEL | BIT_LNAON_WLBT_SEL);
    clr32(REG_LED_CFG, BIT_PAPE_SEL_EN | BIT_LNAON_SEL_EN);
    set32(REG_GPIO_MUXCFG, BIT_WLRFE_4_5_EN);
    clr8(REG_SYS_FUNC_EN, BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST);           /* baseband and radio off */
    clr8(REG_RF_CTRL, BIT_RF_SDM_RSTB | BIT_RF_RSTB | BIT_RF_EN);
    clr32(REG_WLRF1, BIT_WLRF1_BBRF_EN);
}

static int power(struct chip *c, int on)
{
    int is_on;

    if (r16(REG_MCUFW_CTRL) == 0xC078)                  /* a firmware from before is still there */
        w8(0xfe58, (r8(0xfe58) ^ BIT_RPWM_TOGGLE) & BIT_RPWM_TOGGLE);
    is_on = !(r8(REG_CR) == 0xea || (r8(REG_SYS_STATUS1 + 1) & 1));
    if (is_on == on) return 1;
    if (on) {
        if (pwr_seq(c, trans_carddis_to_cardemu_8821c) || pwr_seq(c, trans_cardemu_to_act_8821c)) return -1;
        clr8(REG_SYS_STATUS1 + 1, 1);
    } else {
        if (pwr_seq(c, trans_act_to_cardemu_8821c) || pwr_seq(c, trans_cardemu_to_carddis_8821c)) return -1;
    }
    return c->err ? -1 : 0;
}

static int power_on(struct chip *c)
{
    int r;
    uint32_t v;

    pre_system_cfg(c);
    if ((r = power(c, 1)) == 1) {                       /* it was on (we were killed, or the unit restarted warm): off first */
        if (power(c, 0) < 0) return -1;
        pre_system_cfg(c);
        r = power(c, 1);
    }
    if (r) return fail(c, "chip: power on failed");
    set32(REG_CPU_DMEM_CON, BIT_WL_PLATFORM_RST | BIT_DDMA_EN);
    set8(REG_SYS_FUNC_EN + 1, 0xD8);
    w8(REG_CR_EXT + 3, (r8(REG_CR_EXT + 3) & 0xF0) | 0x0C);
    v = r32(REG_MCUFW_CTRL);
    if (v & BIT_BOOT_FSPI_EN) {
        w32(REG_MCUFW_CTRL, v & ~BIT_BOOT_FSPI_EN);
        clr32(REG_GPIO_MUXCFG, BIT_FSPI_EN);
    }
    return c->err ? -1 : 0;
}

static void cpu_enable(struct chip *c, int on)
{
    if (on) { set8(REG_RSV_CTRL + 1, BIT_WLMCU_IOIF); set8(REG_SYS_FUNC_EN + 1, BIT_FEN_CPUEN); }
    else { clr8(REG_SYS_FUNC_EN + 1, BIT_FEN_CPUEN); clr8(REG_RSV_CTRL + 1, BIT_WLMCU_IOIF); }
}

static int fw_part(struct chip *c, const uint8_t *data, uint32_t dst, uint32_t size)
{
    uint32_t off = 0, n, ctl;
    int first = 1;

    set32(REG_DDMA_CH0CTRL, BIT_DDMACH0_RESET_CHKSUM_STS);
    while (size && !c->err) {
        n = size > 0x1000 ? 0x1000 : size;
        if (rsvd_page(c, 0, data + off, ((n + CHIP_TXDESC) & 511) ? n : n + 1, 0)) return -1;     /* rtw88: never a whole number of 512 */
        if (!wait32(c, REG_DDMA_CH0CTRL, BIT_DDMACH0_OWN, 0, 1000)) return fail(c, "chip: firmware copy is busy");
        ctl = BIT_DDMACH0_CHKSUM_EN | BIT_DDMACH0_OWN | (n & BIT_MASK_DDMACH0_DLEN) | (first ? 0 : BIT_DDMACH0_CHKSUM_CONT);
        w32(REG_DDMA_CH0SA, 0x18780000 + CHIP_TXDESC);                     /* from the transmit buffer */
        w32(REG_DDMA_CH0DA, dst + off);
        w32(REG_DDMA_CH0CTRL, ctl);
        if (!wait32(c, REG_DDMA_CH0CTRL, BIT_DDMACH0_OWN, 0, 1000)) return fail(c, "chip: firmware copy did not finish");
        first = 0; off += n; size -= n;
    }
    if (r32(REG_DDMA_CH0CTRL) & BIT_DDMACH0_CHKSUM_STS) return fail(c, "chip: firmware checksum wrong at 0x%x", (unsigned)dst);
    set8(REG_MCUFW_CTRL, dst < 0x00200000 ? (BIT_IMEM_DW_OK | BIT_IMEM_CHKSUM_OK) : (BIT_DMEM_DW_OK | BIT_DMEM_CHKSUM_OK));
    return c->err ? -1 : 0;
}

/* the firmware goes into the chip's RAM; it is gone when the stick loses power */
static int firmware(struct chip *c, const uint8_t *fw, unsigned len)
{
    uint32_t dmem = le32(fw + 0x24) + 8, imem = le32(fw + 0x30) + 8, emem = (fw[0x18] & 0x10) ? le32(fw + 0x34) + 8 : 0;
    uint32_t lte = 0, rq;
    uint8_t pq, cr, bcn;
    uint16_t fifo1, v;
    int r = -1;

    if (!wait32(c, LTECOEX_ACCESS_CTRL, LTECOEX_READY, LTECOEX_READY, 1000)) return fail(c, "chip: coexistence register busy");
    w32(LTECOEX_ACCESS_CTRL, 0x800F0000 | 0x38); lte = r32(LTECOEX_READ_DATA);
    cpu_enable(c, 0);
    pq = r8(REG_TXDMA_PQ_MAP + 1); w8(REG_TXDMA_PQ_MAP + 1, 3 << 6);       /* remembered, set for the download, put back after */
    cr = r8(REG_CR); w8(REG_CR, BIT_HCI_TXDMA_EN | BIT_TXDMA_EN);
    w32(REG_H2CQ_CSR, BIT_H2CQ_FULL);
    fifo1 = r16(REG_FIFOPAGE_INFO_1); rq = r32(REG_RQPN_CTRL_2) | BIT_LD_RQPN;
    w16(REG_FIFOPAGE_INFO_1, 0x200); w32(REG_RQPN_CTRL_2, rq);
    bcn = r8(REG_BCN_CTRL); w8(REG_BCN_CTRL, (bcn & ~BIT_EN_BCN_FUNCTION) | BIT_DIS_TSF_UDT);
    clr8(REG_CPU_DMEM_CON + 2, BIT_WL_PLATFORM_RST >> 16); clr8(REG_SYS_CLK_CTRL + 1, BIT_CPU_CLK_EN >> 8);
    set8(REG_CPU_DMEM_CON + 2, BIT_WL_PLATFORM_RST >> 16); set8(REG_SYS_CLK_CTRL + 1, BIT_CPU_CLK_EN >> 8);

    w16(REG_MCUFW_CTRL, (r16(REG_MCUFW_CTRL) & 0x3800) | BIT_MCUFWDL_EN);
    if (fw_part(c, fw + 64, le32(fw + 0x20) & 0x7fffffff, dmem)) goto out;
    if (fw_part(c, fw + 64 + dmem, le32(fw + 0x3c) & 0x7fffffff, imem)) goto out;
    if (emem && fw_part(c, fw + 64 + dmem + imem, le32(fw + 0x38) & 0x7fffffff, emem)) goto out;

    w8(REG_TXDMA_PQ_MAP + 1, pq); w8(REG_CR, cr); w32(REG_H2CQ_CSR, BIT_H2CQ_FULL);
    w16(REG_FIFOPAGE_INFO_1, fifo1); w32(REG_RQPN_CTRL_2, rq); w8(REG_BCN_CTRL, bcn);
    w32(REG_TXDMA_STATUS, BTI_PAGE_OVF);
    v = r16(REG_MCUFW_CTRL);
    if ((v & BIT_CHECK_SUM_OK) == BIT_CHECK_SUM_OK) w16(REG_MCUFW_CTRL, (v | BIT_FW_DW_RDY) & ~BIT_MCUFWDL_EN);
    cpu_enable(c, 1);
    if (!wait32(c, LTECOEX_ACCESS_CTRL, LTECOEX_READY, LTECOEX_READY, 1000)) { fail(c, "chip: coexistence register busy"); goto out; }
    w32(LTECOEX_WRITE_DATA, lte); w32(LTECOEX_ACCESS_CTRL, 0xC00F0000 | 0x38);
    if (!wait32(c, REG_MCUFW_CTRL, FW_READY_MASK, FW_READY, 3000)) { fail(c, "chip: the firmware did not start (0x%x)", (unsigned)r32(REG_MCUFW_CTRL)); goto out; }
    c->h2c_seq = 0;
    r = 0;
out:
    if (r) {
        int e = c->err; c->err = 0;
        clr8(REG_MCUFW_CTRL, BIT_MCUFWDL_EN); set8(REG_SYS_FUNC_EN + 1, BIT_FEN_CPUEN);
        c->err = e ? e : 1;
    }
    (void)len;
    return r;
}

/* the stick's calibration values.  Read only, and only as far as the map is filled. */
static int efuse(struct chip *c)
{
    static uint8_t phy[512 - 96 + 16], log[512];
    unsigned have = 0, pos = 0, end = 512 - 96, i;
    uint32_t ctl;
    int r;

    m32(c, REG_LDO_EFUSE_CTRL, BIT_MASK_EFUSE_BANK_SEL, 0);
    clr8(REG_LDO_EFUSE_CTRL + 3, 0x80);                 /* the programming supply stays off */
    memset(log, 0xff, sizeof log);
    memset(phy, 0xff, sizeof phy);
    ctl = r32(REG_EFUSE_CTRL);
    for (;;) {
        unsigned want = pos + 10 < end ? pos + 10 : end;
        for (; have < want && !c->err; have++) {
            ctl = (ctl & ~(BIT_MASK_EF_DATA | BITS_EF_ADDR)) | (have << BIT_SHIFT_EF_ADDR);
            w32(REG_EFUSE_CTRL, ctl & ~BIT_EF_FLAG);    /* bit 31 clear = read */
            for (i = 0; i < 2000 && !c->err; i++) if ((ctl = r32(REG_EFUSE_CTRL)) & BIT_EF_FLAG) break;
            if (i == 2000) return fail(c, "chip: efuse does not answer");
            phy[have] = ctl & 0xff;
        }
        if (c->err) return -1;
        r = chip_efuse_step(phy, have, &pos, log);
        if (r == 0 || (r == -1 && have >= end)) break;  /* the end mark, or the end of the efuse */
        if (r < 0) return fail(c, "chip: efuse content not understood at %u", pos);
    }
    memcpy(c->pwr_base5g, log + 0x22, 14);
    c->pwr_ofdm_diff = (int8_t)(log[0x30] << 4) >> 4;   /* low 4 bits, signed */
    c->xtal = log[0xb9] == 0xff ? 0 : log[0xb9];
    c->swing5g = log[0xc7] == 0xff ? 0 : log[0xc7];
    c->share_ant = log[0xc3] & 1;
    c->rfe = log[0xca] & 0x3f;                          /* bit 5: the package type */
    memcpy(c->efuse_mac, log + 0x107, 6);
    say(c, "chip: efuse %u bytes used, board type %u, crystal %u", pos, c->rfe & 0x1f, c->xtal);
    if ((c->rfe & 0x1f) != 0 && (c->rfe & 0x1f) != 2 && (c->rfe & 0x1f) != 4 && (c->rfe & 0x1f) != 6)
        return fail(c, "chip: board type %u has no tables", c->rfe & 0x1f);
    return 0;
}

static int mac_init(struct chip *c)
{
    static const uint8_t map[5][6] = {                  /* queues to the chip's four priorities, by number of OUT endpoints */
        { 0 }, { 0 }, { 2, 2, 2, 3, 3, 3 }, { 2, 2, 1, 1, 3, 3 }, { 2, 2, 1, 1, 0, 3 } };    /* vo vi be bk mgmt high */
    static const uint16_t pages[5][5] = { { 0 }, { 0 }, { 16, 16, 0, 0, 1 }, { 16, 16, 16, 0, 1 }, { 16, 16, 16, 14, 1 } };   /* high normal low extra gap */
    static const uint8_t to_ep[4] = { 3, 2, 1, 0 };     /* priority extra, low, normal, high -> OUT endpoint */
    const uint8_t *q = map[c->io.nout];
    const uint16_t *pg = pages[c->io.nout];
    unsigned pub, h2cq, wp, rp;

    if (c->io.nout < 2 || c->io.nout > 4) return fail(c, "chip: %u OUT endpoints", c->io.nout);
    c->ep_mgmt = to_ep[q[4]]; c->ep_high = to_ep[q[5]]; c->ep_data = to_ep[q[2]];
    if (c->ep_mgmt >= c->io.nout || c->ep_high >= c->io.nout || c->ep_data >= c->io.nout) return fail(c, "chip: endpoint map");
    w16(REG_TXDMA_PQ_MAP, BIT_TXDMA_HIQ_MAP(q[5]) | BIT_TXDMA_MGQ_MAP(q[4]) | BIT_TXDMA_BKQ_MAP(q[3]) | BIT_TXDMA_BEQ_MAP(q[2]) | BIT_TXDMA_VIQ_MAP(q[1]) | BIT_TXDMA_VOQ_MAP(q[0]));
    w8(REG_CR, 0); w8(REG_CR, MAC_TRX_ENABLE);
    w32(REG_H2CQ_CSR, BIT_H2CQ_FULL);
    set8(REG_TXDMA_PQ_MAP, BIT_RXDMA_ARBBW_EN);

    /* the transmit buffer: 512 pages of 128 bytes; the last 52 are reserved (8 ours for the beacon, the rest the firmware's) */
    c->rsvd_boundary = 512 - 52; c->fwtx_page = 512 - 4; c->h2cq_page = 512 - 4 - 8;
    pub = c->rsvd_boundary - pg[0] - pg[1] - pg[2] - pg[3] - pg[4];
    w16(REG_FIFOPAGE_INFO_1, pg[0]); w16(REG_FIFOPAGE_INFO_2, pg[2]); w16(REG_FIFOPAGE_INFO_3, pg[1]); w16(REG_FIFOPAGE_INFO_4, pg[3]);
    w16(REG_FIFOPAGE_INFO_5, pub);
    set32(REG_RQPN_CTRL_2, BIT_LD_RQPN);
    w16(REG_FIFOPAGE_CTRL_2, c->rsvd_boundary);
    set8(REG_FWHW_TXQ_CTRL + 2, BIT_EN_WR_FREE_TAIL >> 16);
    w16(REG_BCNQ_BDNY_V1, c->rsvd_boundary);
    w16(REG_FIFOPAGE_CTRL_2 + 2, c->rsvd_boundary);
    w16(REG_BCNQ1_BDNY_V1, c->rsvd_boundary);
    w32(REG_RXFF_BNDY, 16384 - 256 - 1);
    m8(c, REG_AUTO_LLT_V1, BIT_MASK_BLK_DESC_NUM, 3);
    w8(REG_AUTO_LLT_V1 + 3, 3);
    set8(REG_TXDMA_OFFSET_CHK + 1, 0x02);
    set8(REG_AUTO_LLT_V1, BIT_AUTO_INIT_LLT_V1);
    if (!wait32(c, REG_AUTO_LLT_V1, BIT_AUTO_INIT_LLT_V1, 0, 1000)) return fail(c, "chip: transmit buffer setup did not finish");
    w8(REG_CR + 3, 0);

    h2cq = c->h2cq_page << 7;                           /* the queue for our commands to the firmware */
    w32(REG_H2C_HEAD, (r32(REG_H2C_HEAD) & 0xFFFC0000) | h2cq);
    w32(REG_H2C_READ_ADDR, (r32(REG_H2C_READ_ADDR) & 0xFFFC0000) | h2cq);
    w32(REG_H2C_TAIL, (r32(REG_H2C_TAIL) & 0xFFFC0000) | (h2cq + (8 << 7)));
    w8(REG_H2C_INFO, (r8(REG_H2C_INFO) & 0xFC) | 0x01);
    w8(REG_H2C_INFO, (r8(REG_H2C_INFO) & 0xFB) | 0x04);
    w8(REG_TXDMA_OFFSET_CHK + 1, (r8(REG_TXDMA_OFFSET_CHK + 1) & 0x7f) | 0x80);
    wp = r32(REG_H2C_PKT_WRITEADDR) & 0x3FFFF; rp = r32(REG_H2C_PKT_READADDR) & 0x3FFFF;
    if (!c->err && (wp >= rp ? (8u << 7) - (wp - rp) : rp - wp) != (8u << 7)) return fail(c, "chip: command queue not empty");

    /* protocol and timing values of rtw88 for this chip */
    w8(REG_AMPDU_MAX_TIME_V1, WLAN_AMPDU_MAX_TIME);
    set8(REG_TX_HANG_CTRL, BIT_EN_EOF_V1);
    w8(REG_PRECNT_CTRL, (WLAN_PRE_TXCNT_TIME_TH | BIT_EN_PRECNT) & 0xff);
    w8(REG_PRECNT_CTRL + 1, (WLAN_PRE_TXCNT_TIME_TH | BIT_EN_PRECNT) >> 8);
    w32(REG_PROT_MODE_CTRL, WLAN_RTS_LEN_TH | (WLAN_RTS_TX_TIME_TH << 8) | (WLAN_MAX_AGG_PKT_LIMIT << 16) | ((uint32_t)WLAN_RTS_MAX_AGG_PKT_LIMIT << 24));
    w16(REG_BAR_MODE_CTRL + 2, WLAN_BAR_RETRY_LIMIT | WLAN_RA_TRY_RATE_AGG_LIMIT << 8);
    w8(REG_FAST_EDCA_VOVI_SETTING, FAST_EDCA_VO_TH); w8(REG_FAST_EDCA_VOVI_SETTING + 2, FAST_EDCA_VI_TH);
    w8(REG_FAST_EDCA_BEBK_SETTING, FAST_EDCA_BE_TH); w8(REG_FAST_EDCA_BEBK_SETTING + 2, FAST_EDCA_BK_TH);
    set8(REG_INIRTS_RATE_SEL, BIT(5));
    clr8(REG_TIMER0_SRC_SEL, BIT_TSFT_SEL_TIMER0);
    w16(REG_TXPAUSE, 0);
    w8(REG_SLOT, WLAN_SLOT_TIME); w8(REG_PIFS, WLAN_PIFS_TIME); w32(REG_SIFS, WLAN_SIFS_CFG);
    w16(REG_EDCA_VO_PARAM + 2, WLAN_VO_TXOP_LIMIT); w16(REG_EDCA_VI_PARAM + 2, WLAN_VI_TXOP_LIMIT);
    w32(REG_RD_NAV_NXT, WLAN_NAV_CFG);
    w16(REG_RXTSF_OFFSET_CCK, WLAN_RX_TSF_CFG);
    set8(REG_BCN_CTRL, BIT_EN_BCN_FUNCTION);
    w32(REG_TBTT_PROHIBIT, WLAN_TBTT_TIME);
    w8(REG_DRVERLYINT, WLAN_DRV_EARLY_INT); w8(REG_BCNDMATIM, WLAN_BCN_DMA_TIME);
    clr8(REG_TX_PTCL_CTRL + 1, BIT_SIFS_BK_EN >> 8);
    w32(REG_RXFLTMAP0, WLAN_RX_FILTER0); w16(REG_RXFLTMAP2, WLAN_RX_FILTER2);
    w32(REG_RCR, WLAN_RCR_CFG);
    w8(REG_RX_PKT_LIMIT, WLAN_RXPKT_MAX_SZ_512);
    w8(REG_TCR + 2, WLAN_TX_FUNC_CFG2); w8(REG_TCR + 1, WLAN_TX_FUNC_CFG1);
    w8(REG_ACKTO_CCK, 0x40);
    w16(REG_RETRY_LIMIT, 0x0c0c);                       /* the chip's own 32 or more held everybody up for 60 ms per frame to a device that had left */
    set8(REG_WMAC_TRXPTCL_CTL_H, BIT(1));
    set8(REG_SND_PTCL_CTRL, BIT_DIS_CHK_VHTSIGB_CRC);
    w32(REG_WMAC_OPTION_FUNCTION + 8, WLAN_MAC_OPT_FUNC2);
    w8(REG_WMAC_OPTION_FUNCTION + 4, WLAN_MAC_OPT_NORM_FUNC1);

    w8(REG_RX_DRVINFO_SZ, 4);                           /* 4 x 8 bytes of signal data in front of each received frame */
    w8(REG_TRXFF_BNDY + 1, (r8(REG_TRXFF_BNDY + 1) & 0xF0) | 0x0F);
    set32(REG_RCR, BIT_APP_PHYSTS);
    clr32(REG_WMAC_OPTION_FUNCTION + 4, BIT(8) | BIT(9));
    w8(REG_RXDMA_MODE, BIT_DMA_BURST_CNT | BIT_DMA_MODE | ((c->io.maxpkt == 512 ? BIT_DMA_BURST_SIZE_512 : BIT_DMA_BURST_SIZE_64) << 4));
    set16(REG_TXDMA_OFFSET_CHK, BIT_DROP_DATA_EN);
    /* received frames are bundled: a transfer ends when it has 3 pages of 4 KB, or after a while (rtw88: 5 pages, the same
       while, and only when there is much traffic).  3 pages and the frame that fills them stay below our 16 KB buffer. */
    set8(REG_TXDMA_PQ_MAP, BIT_RXDMA_AGG_EN);
    clr8(REG_RXDMA_AGG_PG_TH + 3, BIT(7));
    w16(REG_RXDMA_AGG_PG_TH, 0x2003);
    return c->err ? -1 : 0;
}

static void phy_init(struct chip *c)
{
    uint8_t v;

    v = r8(REG_SYS_FUNC_EN) | BIT_FEN_PCIEA; w8(REG_SYS_FUNC_EN, v);
    v |= BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST; w8(REG_SYS_FUNC_EN, v);     /* baseband: reset once */
    v &= ~(BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST); w8(REG_SYS_FUNC_EN, v);
    v |= BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST; w8(REG_SYS_FUNC_EN, v);
    w8(REG_RF_CTRL, BIT_RF_EN | BIT_RF_RSTB | BIT_RF_SDM_RSTB);
    w8(REG_WLRF1 + 3, BIT_RF_EN | BIT_RF_RSTB | BIT_RF_SDM_RSTB);
    clr32(REG_RXPSEL, BIT_RX_PSEL_RST);
    chip_table(c, rtw8821c_mac, N(rtw8821c_mac) / 2, put_mac);
    chip_table(c, rtw8821c_bb, N(rtw8821c_bb) / 2, put_bb);
    chip_table(c, rtw8821c_agc, N(rtw8821c_agc) / 2, put_bb);
    if ((c->rfe & 0x1f) == 2 || (c->rfe & 0x1f) == 4) chip_table(c, rtw8821c_agc_btg_type2, N(rtw8821c_agc_btg_type2) / 2, put_bb);
    chip_table(c, rtw8821c_rf_a, N(rtw8821c_rf_a) / 2, put_rf);
    m32(c, REG_AFE_XTAL_CTRL, 0x7e000000, c->xtal & 0x3f);
    m32(c, REG_AFE_PLL_CTRL, 0x7e, c->xtal & 0x3f);
    m32(c, REG_CCK0_FAREPORT, BIT(18) | BIT(22), 0);
    set32(REG_RXPSEL, BIT_RX_PSEL_RST);
    w32(0x1C94, 0xAFFFAFFF);
}

/* the stick also has Bluetooth; we use only the 5 GHz radio and say so: the antenna is ours */
static void antenna(struct chip *c)
{
    unsigned rfe = c->rfe & 0x1f, inverse = rfe == 3 || rfe == 11 || rfe == 4 || rfe == 12;
    unsigned no_switch = rfe == 5 || rfe == 13 || rfe == 6 || rfe == 14;
    unsigned shared = rfe == 2 || rfe == 10 || rfe == 7 || rfe == 15 || rfe == 4 || rfe == 12;   /* 2.4 GHz Wi-Fi on the Bluetooth path */
    unsigned pos;
    uint32_t v;

    /* the switch position rtw88 ends up with for 5 GHz (coex.c "5G runtime", rtw8821c_coex_cfg_ant_switch): on boards
       with the shared path the position is the one called "Wi-Fi 2.4 GHz and Bluetooth", not the 5 GHz one */
    if (shared && !inverse) pos = (rfe != 4 && rfe != 2) ? 3 : 2;
    else pos = inverse ? 2 : 1;

    /* rtw88's coexistence setup, the parts that are register writes (coex.c: power_on_setting, init_hw_config, "5G") */
    clr32(REG_PAD_CTRL1, BIT_BTGP_SPI_EN); clr32(REG_PAD_CTRL1, BIT_BTGP_JTAG_EN);
    clr32(REG_GPIO_MUXCFG, BIT_FSPI_EN); clr32(REG_PAD_CTRL1, BIT_LED1DIS);
    clr32(REG_SYS_SDIO_CTRL, BIT_SDIO_INT); clr32(REG_SYS_SDIO_CTRL, BIT_DBG_GNT_WL_BT);
    w8(0xff1a, 0);
    set8(REG_BCN_CTRL, BIT_EN_BCN_FUNCTION);
    m8(c, REG_BT_TDMA_TIME, BIT_MASK_SAMPLE_RATE, 0x5);
    w8(REG_BT_STAT_CTRL, BT_CNT_ENABLE);
    set32(REG_GPIO_MUXCFG, BIT_BT_PTA_EN); set32(REG_GPIO_MUXCFG, BIT_PO_BT_PTA_PINS);
    set8(REG_QUEUE_CTRL, BIT_PTA_WL_TX_EN); clr8(REG_QUEUE_CTRL, BIT_PTA_EDCCA_EN);
    set16(REG_BT_COEX_V2, BIT_GNT_BT_POLARITY);
    m8(c, REG_BT_COEX_TABLE_H + 3, BIT_BCN_QUEUE, BCN_PRI_EN);
    set8(REG_BT_COEX_TABLE_H, BIT(3) | BIT(4));         /* our answers and our beacon go first */
    set8(REG_BT_COEX_TABLE_H + 3, BIT(3));
    v = c->share_ant ? 0x55555555 : 0xffffffff;         /* what Wi-Fi may do while Bluetooth asks for the air: everything */
    w32(REG_BT_COEX_TABLE0, v); w32(REG_BT_COEX_TABLE1, v); w32(REG_BT_COEX_BRK_TABLE, 0xf0ffffff);
    w16(REG_WIFI_BT_INFO, 0x0003 | BIT_BT_INT_EN);      /* told to the Bluetooth half: Wi-Fi is on and active */
    /* "grant" lines as rtw88 has them at 5 GHz: Bluetooth by the hardware's arbiter (0), Wi-Fi always (3).
       (Tried 2026-12-30: "Bluetooth never" (1) instead; with it this stick received nothing in three starts.) */
    if (!wait32(c, LTECOEX_ACCESS_CTRL, LTECOEX_READY, LTECOEX_READY, 1000)) { fail(c, "chip: coexistence register busy"); return; }
    w32(LTECOEX_ACCESS_CTRL, 0x800F0000 | LTE_COEX_CTRL); v = r32(LTECOEX_READ_DATA);
    v = (v & ~0xff00u) | 0x3300;
    if (!wait32(c, LTECOEX_ACCESS_CTRL, LTECOEX_READY, LTECOEX_READY, 1000)) { fail(c, "chip: coexistence register busy"); return; }
    w32(LTECOEX_WRITE_DATA, v); w32(LTECOEX_ACCESS_CTRL, 0xC00F0000 | LTE_COEX_CTRL);
    set8(REG_SYS_SDIO_CTRL + 3, BIT_LTE_MUX_CTRL_PATH >> 24);
    if (!no_switch) {                                   /* the antenna switch to the 5 GHz side */
        clr32(REG_LED_CFG, BIT_DPDT_SEL_EN); set32(REG_LED_CFG, BIT_DPDT_WL_SEL);
        m8(c, REG_RFE_CTRL8, BIT_MASK_RFE_SEL89, DPDT_CTRL_PIN);
        m32(c, REG_RFE_CTRL8, BIT_MASK_R_RFE_SEL_15, pos);
        set8(REG_CTRL_TYPE, BIT_CTRL_TYPE1); set8(REG_CTRL_TYPE, BIT_CTRL_TYPE2);
    }
}

static int channel(struct chip *c, unsigned ch)
{
    static const uint16_t swing[4] = { 0x200, 0x16a, 0x101, 0x0b6 };
    uint32_t v, rf18;
    unsigned i;

    if (!(ch == 36 || ch == 40 || ch == 44 || ch == 48 || ch == 149 || ch == 153 || ch == 157 || ch == 161))
        return fail(c, "chip: channel %u is not one of ours", ch);
    if (chip_txpower(c->pwr_base5g, c->pwr_ofdm_diff, ch, c->txpwr)) return fail(c, "chip: no calibrated power for channel %u: not sending", ch);

    /* baseband */
    m32(c, REG_ENTXCCK, BIT(18), 1); m32(c, REG_CCK_CHECK, BIT(7), 1); m32(c, REG_RXPSEL, BIT(28), 0);
    m32(c, REG_RXCCAMSK, 0x0000FC00, 15);
    m32(c, REG_TXSCALE_A, 0xf00, ch <= 64 ? 1 : 3);
    m32(c, REG_CLKTRK, 0x1ffe0000, ch <= 48 ? 0x494 : 0x412);
    v = (r32(REG_ADCCLK) & 0xffcffc00) | 0x10010000; w32(REG_ADCCLK, v);    /* 20 MHz */
    m32(c, REG_ADC160, BIT(30), 1);
    m32(c, REG_TXSCALE_A, GENMASK(31, 21), swing[(c->swing5g > 9 ? 0 : c->swing5g) / 3]);
    /* MAC */
    w8(REG_DATA_SC, 0);
    clr32(REG_WMAC_TRXPTCL_CTL, BIT_RFMOD);
    w32(REG_AFE_CTRL1, (r32(REG_AFE_CTRL1) & ~BIT_MAC_CLK_SEL) | (MAC_CLK_HW_DEF_80M << BIT_SHIFT_MAC_CLK_SEL));
    w8(REG_USTIME_TSF, MAC_CLK_SPEED); w8(REG_USTIME_EDCA, MAC_CLK_SPEED);
    set8(REG_CCK_CHECK, BIT_CHECK_CCK_EN);
    /* radio */
    rf18 = rf_r(c, 0x18) & ~(RF18_BAND_MASK | RF18_CHANNEL_MASK | RF18_RFSI_MASK | RF18_BW_MASK);
    rf18 |= RF18_BAND_5G | (ch & RF18_CHANNEL_MASK) | (ch > 140 ? RF18_RFSI_GT : 0) | RF18_BW_20M;
    set32(REG_DMEM_CTRL, BIT_WL_RST); set32(REG_SYS_CTRL, BIT_FEN_EN);
    v = r32(REG_RFECTL); v |= B_WL_SWITCH | B_WLA_SWITCH; v &= ~(B_BTG_SWITCH | B_CTRL_SWITCH | B_WLG_SWITCH); w32(REG_RFECTL, v);
    rf_w(c, RF_LUTDBG, BIT(6), 0);
    rf_w(c, 0x18, RFREG_MASK, rf18);
    rf_w(c, RF_XTALX2, BIT(19), 0); rf_w(c, RF_XTALX2, BIT(19), 1);
    m32(c, REG_ACBB0, BIT(29) | BIT(28), 2); m32(c, REG_ACBBRXFIR, BIT(29) | BIT(28), 2);
    m32(c, REG_TXDFIR, BIT(31), 1); m32(c, REG_CHFIR, BIT(31), 0);
    /* power, for the rates we use (6 ... 54 Mbit/s): two registers of four rates each */
    for (i = 0, v = 0; i < 4; i++) v |= (uint32_t)c->txpwr[i] << (8 * i);
    w32(0x1d00 + 4, v);
    for (i = 0, v = 0; i < 4; i++) v |= (uint32_t)c->txpwr[4 + i] << (8 * i);
    w32(0x1d00 + 8, v);
    c->channel = ch;
    return c->err ? -1 : 0;
}

/* The chip's table of keys (rtw88 sec.c): entry = 8 words, written from the last to the first, which makes it valid.  Entries 0 to 3 are for
 * group keys, which we do not use.  A frame finds its key by the other side's address. */
#define SEC_CMD    0x670
#define SEC_WRITE  0x674
#define SEC_CONFIG 0x680
static void sec_on(struct chip *c)
{
    w32(SEC_CMD, 1u << 31 | 1u << 30);                  /* all empty */
    w16(REG_CR, r16(REG_CR) | 1u << 9);
    w16(SEC_CONFIG, r16(SEC_CONFIG) | 0x00cf);          /* sending and receiving; for frames without an entry of their own: the group entries (empty) */
}
int chip_key(struct chip *c, unsigned nr, const uint8_t mac[6], const uint8_t tk[16])
{
    unsigned e = (4 + nr) << 3; int i;
    if (!c->running || nr > 27) return -1;
    for (i = 7; i >= 0; i--) {
        uint32_t v = i > 5 ? 0 : i > 1 ? le32(tk + 4 * (i - 2)) : i ? le32(mac + 2) : 4u << 2 | 1u << 15 | (uint32_t)mac[0] << 16 | (uint32_t)mac[1] << 24;
        w32(SEC_WRITE, v); w32(SEC_CMD, 1u << 31 | 1u << 16 | (e + i));
    }
    return c->err ? -1 : 0;
}

int chip_start(struct chip *c, const struct chip_io *io, const uint8_t *fw, unsigned fwlen, const uint8_t mac[6], unsigned ch)
{
    unsigned i;
    uint32_t v;

    memset(c, 0, sizeof *c);
    c->io = *io;
    errtext[0] = 0;
    if (chip_fw_check(fw, fwlen)) return fail(c, "chip: this is not the firmware file");
    v = r32(REG_SYS_CFG1);
    c->cut = BIT_GET_CHIP_VER(v);
    if (v & BIT_RF_TYPE_ID) return fail(c, "chip: not a one-antenna 8821C");
    if (power_on(c)) return -1;
    if (firmware(c, fw, fwlen)) return -1;
    if (efuse(c)) return -1;
    if (mac_init(c)) return -1;
    phy_init(c);
    if (c->err) return -1;
    h2c(c, 0x0D, 8 + 4, (c->fwtx_page - c->rsvd_boundary) << 16);                           /* where the firmware's own buffer starts */
    h2c(c, 0x11, 8 + 8, (c->rfe & 0x1f) | 4u << 8 | c->cut << 16 | 1u << 24 | 1u << 28);    /* board, one antenna, cut */
    antenna(c);
    /* what we receive: frames to our address, to everybody (probe requests), no "all frames" mode;
       the chip adds the checksum (we cut it) and the signal data.  Not BIT_CBSSID_DATA ("only data of my network"): it is for a
       device that joined a network, rtw88 never sets it, and data_rx() looks at the address itself.
       BIT_AICV: also what the chip finds forged, marked as such; chip_rx_next() says so, it is counted and thrown away.
       This is the setting the check with a wrong key was done with (README.md, "The stick encrypts") */
    w32(REG_RCR, BIT_AICV | BIT_APP_FCS | BIT_APP_MIC | BIT_APP_ICV | BIT_PKTCTL_DLEN | BIT_HTC_LOC_CTRL | BIT_APP_PHYSTS | BIT_AB | BIT_APM | BIT_VHT_DACK);
    w16(REG_RXFLTMAP0, 0x1c15);                         /* management: association, probe request, goodbye, authentication;
                                                           so no beacons or probe answers of other networks */
    w16(REG_RXFLTMAP1, BIT(10));                        /* control: only "give me a frame" from a sleeper */
    for (i = 0; i < 6; i++) w8(0x0610 + i, mac[i]);     /* our address, and the network's */
    for (i = 0; i < 6; i++) w8(0x0618 + i, mac[i]);
    m32(c, REG_CR, 0x30000, 3);                         /* an access point */
    w8(REG_BCN_CTRL, BIT_EN_BCN_FUNCTION | BIT_DIS_TSF_UDT);
    if (channel(c, ch)) return -1;
    /* waiting times before sending (best effort and the others): 802.11's defaults for an access point at 5 GHz */
    w32(REG_EDCA_BE_PARAM, (3 * 9 + 16) | 4 << 8 | 6 << 12);
    w32(REG_EDCA_BK_PARAM, (7 * 9 + 16) | 4 << 8 | 10 << 12);
    w32(REG_EDCA_VI_PARAM, (1 * 9 + 16) | 3 << 8 | 4 << 12 | 94u << 16);
    w32(REG_EDCA_VO_PARAM, (1 * 9 + 16) | 2 << 8 | 3 << 12 | 47u << 16);
    set32(REG_TCR, BIT_TCR_UPDATE_HGQMD);
    /* radio calibration by the firmware (rtw88: "IQK"); it says when it is done */
    h2c(c, 0x0E, 8 + 1, 0);
    for (i = 0; i < 300 && !c->err; i++) { if (rf_r(c, RF_DTXLOK) == 0xabcde) break; ms(c, 20); }
    rf_w(c, RF_DTXLOK, RFREG_MASK, 0);
    say(c, "chip: calibration %s (%u), failed parts 0x%02x", i < 300 ? "done" : "did not answer", i, (unsigned)(r32(REG_IQKFAILMSK) & 0xff));
    set32(REG_TCR, BIT_TCR_UPDATE_TIMIE);
    w8(REG_DTIM_COUNTER_ROOT, 0);
    sec_on(c);
    c->bcn_every = r16(0x0554);                         /* a beacon every so many units of 1.024 ms (the chip's default: 100): chip_beacon */
    if (c->err) return -1;
    c->running = 1;
    say(c, "chip: cut %u, channel %u, power index %u (6 Mbit/s) to %u (54 Mbit/s)", c->cut, ch, c->txpwr[0], c->txpwr[7]);
    return 0;
}

/* 0; 1 = the chip did not take it now: the one before stays, to be tried again; -1 = the stick does not answer */
int chip_beacon(struct chip *c, const uint8_t *frame, unsigned len)
{
    unsigned every; int r;
    if (!c->running || len < 36 || len > 8 * 128 - CHIP_TXDESC) return -1;
    every = frame[32] | frame[33] << 8;                 /* as the beacon itself says */
    if (every >= 20 && every != c->bcn_every) { w16(0x0554, every); c->bcn_every = every; }
    if ((r = rsvd_page(c, c->rsvd_boundary, frame, len, 1))) return r;
    if (!c->bcn_on) set32(REG_FWHW_TXQ_CTRL, BIT_EN_BCNQ_DL);
    c->bcn_on = !c->err;
    return c->err ? -1 : 0;
}

int chip_tx(struct chip *c, const uint8_t *frame, unsigned len)
{
    if (!c->running || len < 10 || len > 2400) return -1;
    return send(c, c->ep_mgmt, frame, len, QSEL_MGMT, RATE_6M, 1);
}

/* radio off.  Also when a register access failed before: as far as the stick still answers. */
void chip_stop(struct chip *c)
{
    c->running = c->bcn_on = 0;
    c->err = 0;
    clr32(REG_FWHW_TXQ_CTRL, BIT_EN_BCNQ_DL);
    w8(REG_BCN_CTRL, BIT_DIS_TSF_UDT);
    w16(REG_TXPAUSE, 0xffff);
    power(c, 0);
}

/* a look at the chip for the log (SIGUSR1): what it is set to, and what its receiver has counted since the last look */
void chip_debug(struct chip *c)
{
    uint32_t crc, cca;

    if (!c->running) return;
    say(c, "chip: CR %08x BCN_CTRL %02x TXPAUSE %04x TXQ_CTRL %08x FIFOPAGE_CTRL_2 %08x MCUFW %08x", (unsigned)r32(REG_CR), r8(REG_BCN_CTRL), r16(REG_TXPAUSE),
        (unsigned)r32(REG_FWHW_TXQ_CTRL), (unsigned)r32(REG_FIFOPAGE_CTRL_2), (unsigned)r32(REG_MCUFW_CTRL));
    say(c, "chip: RCR %08x FLT0 %04x FLT1 %04x FLT2 %04x SYS_FUNC_EN %04x RF_CTRL %02x RF18 %05x RFECTL %08x LED_CFG %08x", (unsigned)r32(REG_RCR), r16(REG_RXFLTMAP0), r16(REG_RXFLTMAP1),
        r16(REG_RXFLTMAP2), r16(REG_SYS_FUNC_EN), r8(REG_RF_CTRL), (unsigned)rf_r(c, 0x18), (unsigned)r32(REG_RFECTL), (unsigned)r32(REG_LED_CFG));
    say(c, "chip: reports on %u sent frames: %u lost, %u.%02u repeats each, %u at most; ended at 6/9/12/18/24/36/48/54 Mbit/s: %u/%u/%u/%u/%u/%u/%u/%u, other %u", c->rpt.n, c->rpt.lost,
        c->rpt.n ? c->rpt.repeats / c->rpt.n : 0, c->rpt.n ? c->rpt.repeats * 100 / c->rpt.n % 100 : 0, c->rpt.repeats_max, c->rpt.rate[0], c->rpt.rate[1], c->rpt.rate[2], c->rpt.rate[3],
        c->rpt.rate[4], c->rpt.rate[5], c->rpt.rate[6], c->rpt.rate[7], c->rpt.rate[8]);
    crc = r32(REG_CRC_OFDM); cca = r32(REG_CCA_OFDM);
    say(c, "chip: receiver: OFDM frames good %u, bad %u, carrier seen %u, false alarms %u; free pages hi %08x lo %08x normal %08x public %08x",
        (unsigned)(crc & 0xffff), (unsigned)(crc >> 16), (unsigned)(cca >> 16), r16(REG_FA_OFDM),
        (unsigned)r32(REG_FIFOPAGE_INFO_1), (unsigned)r32(REG_FIFOPAGE_INFO_2), (unsigned)r32(REG_FIFOPAGE_INFO_3), (unsigned)r32(REG_FIFOPAGE_INFO_5));
    set32(REG_FAS, BIT(17)); clr32(REG_FAS, BIT(17));               /* counters back to 0 (rtw88: false_alarm_statistics) */
    clr32(REG_RXDESC, BIT(15)); set32(REG_RXDESC, BIT(15));
    set32(REG_CNTRST, BIT(0)); clr32(REG_CNTRST, BIT(0));
}

