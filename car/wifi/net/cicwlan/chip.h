/* chip.h -- the RTL8821CU: from "plugged in" to "sends our beacon and passes frames".
 * chip.c talks to the chip only through struct chip_io, so its pure parts run on the Mac too (tests/test_chip.c). */
#ifndef CHIP_H
#define CHIP_H
#include <stdint.h>

#define CHIP_TXDESC   48
#define CHIP_RXDESC   24
#define CHIP_EP_MAX   4

struct chip_io {
    void *ctx;
    int  (*ctl)(void *ctx, int in, unsigned addr, uint8_t *buf, unsigned len);        /* one register access; 0 = done */
    int  (*bulk_out)(void *ctx, unsigned ep, const uint8_t *buf, unsigned len);        /* ep: 0 = the first OUT endpoint; 0 = done */
    void (*sleep_ms)(void *ctx, unsigned ms);
    void (*log)(void *ctx, const char *text);
    unsigned nout;                      /* OUT endpoints the stick has: 2, 3 or 4 */
    unsigned maxpkt;                    /* their packet size: 512 at high speed, 64 at full speed */
};

struct chip {
    struct chip_io io;
    int      err;                       /* a register access failed: everything after it is skipped */
    unsigned cut, rfe, xtal, swing5g, share_ant;
    uint8_t  efuse_mac[6];
    uint8_t  pwr_base5g[14]; int pwr_ofdm_diff;
    uint8_t  txpwr[8];                  /* what we wrote for 6 ... 54 Mbit/s, for the log */
    unsigned rsvd_boundary, h2cq_page, fwtx_page;
    unsigned h2c_seq;
    unsigned channel;
    uint8_t  ep_mgmt, ep_data, ep_high;
    unsigned bcn_every, bad_seal;       /* bad_seal: frames it found forged or damaged */
    int      running, bcn_on;           /* bcn_on: a beacon is being sent */
    struct { unsigned n, lost, repeats, repeats_max, rate[9]; } rpt;       /* the firmware's reports on frames we sent, one of 8 */
};

/* several data frames in one USB transfer: the chip takes 3 at most (rtw88: usb_tx_agg_desc_num) */
#define CHIP_BUNDLE_MAX  3
#define CHIP_SEAL        8          /* chip_txdesc, in KIND: encrypted by the chip */
#define CHIP_BUNDLE_SIZE 5120
struct chip_bundle { uint8_t *buf; unsigned len, n, total; };                           /* buf: CHIP_BUNDLE_SIZE bytes; empty: len = n = 0 */

/* chip.c: sequences on the hardware */
int  chip_start(struct chip *c, const struct chip_io *io, const uint8_t *fw, unsigned fwlen, const uint8_t mac[6], unsigned channel);
int  chip_beacon(struct chip *c, const uint8_t *frame, unsigned len);
int  chip_tx(struct chip *c, const uint8_t *frame, unsigned len);
int  chip_key(struct chip *c, unsigned nr, const uint8_t mac[6], const uint8_t tk[16]);  /* the chip encrypts and decrypts this device's data from now on */
int  chip_is_data(const uint8_t *frame);                                               /* goes in a bundle, not through chip_tx() */
void chip_stop(struct chip *c);
const char *chip_error(void);
void chip_debug(struct chip *c);                       /* its state and its receiver's counters, into the log */

/* chip.c: pure parts */
int  chip_fw_check(const uint8_t *fw, unsigned len);                                   /* 0 = the sizes in its header add up */
void chip_txdesc(uint8_t d[CHIP_TXDESC], const uint8_t *frame, unsigned len, unsigned qsel, unsigned rate, int beacon);
int  chip_bundle_add(struct chip_bundle *b, const uint8_t *frame, unsigned len, int seal);       /* 0, or -1: no room, send this one first; seal: the chip encrypts it */
unsigned chip_bundle_end(struct chip_bundle *b);                                       /* ready to send: its length in bytes */
int  chip_rx_next(const uint8_t *buf, unsigned len, unsigned *off, const uint8_t **frame, unsigned *flen);   /* 1 frame, 3 a frame the chip has decrypted and found genuine, 2 firmware message, 4 a forged one, 0 other, -1 end */
void chip_message(struct chip *c, const uint8_t *m, unsigned len);
int  chip_efuse_step(const uint8_t *phy, unsigned have, unsigned *pos, uint8_t *log);  /* 1 go on, 0 end of map, -1 need more bytes, -2 broken */
int  chip_txpower(const uint8_t base5g[14], int ofdm_diff, unsigned channel, uint8_t idx[8]);   /* 0, or -1: no trustworthy value */
int  chip_table(struct chip *c, const uint32_t *t, unsigned npairs, void (*put)(struct chip *, uint32_t addr, uint32_t data));
unsigned chip_table_count(unsigned cut, unsigned rfe, const uint32_t *t, unsigned npairs, uint32_t *first_addr);
#endif
