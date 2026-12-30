/* bt.h -- the Bluetooth host's logic, without USB and without QNX: runs the same on the Mac under the sanitizers.
 *
 * Rules of this code (as in car/wifi/net/cicwlan/wl.h): every byte from the controller or from a phone is hostile, lengths
 * are checked before anything is read; no allocation, no waiting, no clock of its own; what leaves goes through struct bt_ops. */
#ifndef BT_H
#define BT_H
#include <stdint.h>
#include <stddef.h>

#define BT_CMD_MS      2000         /* a command without an answer after this: the controller is started again */
#define BT_VISIBLE_S   180          /* how long the CIC can be found after "make visible" */
#define BT_NAME_MAX    48
#define BT_QUEUE       16

enum { BT_OFF = 0, BT_STARTING, BT_READY, BT_FAILED };

struct bt;
struct bt_ops {
    void (*cmd)(struct bt *b, const uint8_t *p, unsigned len);          /* one HCI command: opcode, length, parameters */
    void (*acl)(struct bt *b, const uint8_t *p, unsigned len);          /* one ACL packet */
    void (*log)(struct bt *b, const char *text);
    void (*state)(struct bt *b);                                        /* state or visible changed */
};

struct bt {
    struct bt_ops ops;
    void    *user;
    const uint8_t *fw, *cfg; unsigned fwlen, cfglen;                    /* Realtek's two files */
    char     name[BT_NAME_MAX + 1];
    int      state, visible;                                            /* visible: phones can find it now */
    uint32_t visible_end;
    uint8_t  addr[6];                                                   /* the controller's own, last byte first (as HCI has it) */
    uint16_t hci_rev, lmp_sub;
    /* the start, one command after the other */
    unsigned step; int loaded;                                          /* loaded: this start put the firmware in */
    uint8_t  rom;
    const uint8_t *patch; unsigned patchlen, total, sent; uint8_t patchver[4];
    /* commands on their way: one at a time */
    struct { uint8_t p[3 + 255]; unsigned len; } q[BT_QUEUE]; unsigned qn;
    int      busy; uint16_t busy_op; uint32_t busy_t;
    uint32_t now;
};

void bt_init(struct bt *b, const struct bt_ops *ops, const uint8_t *fw, unsigned fwlen, const uint8_t *cfg, unsigned cfglen, const char *name);
void bt_start(struct bt *b, uint32_t now);                              /* the controller is there */
void bt_stop(struct bt *b);                                             /* it is gone */
void bt_event(struct bt *b, const uint8_t *e, unsigned len, uint32_t now);      /* one HCI event: code, length, parameters */
void bt_tick(struct bt *b, uint32_t now);                               /* ten times a second */
void bt_make_visible(struct bt *b, unsigned seconds);                   /* 0 = at once hidden again */

/* rtlfw.c: the part of Realtek's file that fits this chip's ROM version; 0, or -1: not a file we understand */
int  rtlfw_find(const uint8_t *fw, unsigned len, unsigned rom, const uint8_t **patch, unsigned *patchlen, uint8_t version[4]);
#endif
