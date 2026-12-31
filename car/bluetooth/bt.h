/* bt.h -- the Bluetooth host's logic, without USB and without QNX: runs the same on the Mac under the sanitizers.
 *
 * Rules of this code (as in car/wifi/net/cicwlan/wl.h): every byte from the controller or from a phone is hostile, lengths
 * are checked before anything is read; no allocation, no waiting, no clock of its own; what leaves goes through struct bt_ops. */
#ifndef BT_H
#define BT_H
#include <stdint.h>
#include <stddef.h>

#define BT_CMD_MS      10000        /* a command without an answer after this: the controller is started again, which costs every connection. While the
                                     * stick's Wi-Fi starts, its many small transfers go the same way as our commands: 2 s were too short (2026-12-30) */
#define BT_VISIBLE_S   180          /* how long the CIC can be found after "make visible" */
#define BT_NAME_MAX    48
#define BT_QUEUE       24
#define BT_PHONES      8            /* phones remembered; a ninth is refused until the user removes one */
#define BT_LINKS       4            /* connected at once */
#define BT_CHANS       8            /* channels per connection */
#define BT_MTU         1017         /* the largest packet we take on a channel */
#define BT_ACL_MAX     1021
#define BT_OUT         32           /* packets waiting for the controller */
#define BT_ANSWER_MS   30000        /* the user has this long to confirm the code */
#define BT_PAGE_FIRST  5000         /* a remembered phone is called this long after the start, then after growing pauses */
#define BT_PAGE_MAX    120000

enum { BT_OFF = 0, BT_STARTING, BT_READY, BT_FAILED };

struct bt_phone { uint8_t used, keytype, addr[6], key[16]; char name[32]; uint32_t seen; };        /* seen: larger = connected later */

enum { CH_FREE = 0, CH_ASKED, CH_CONFIG, CH_OPEN };
struct bt_chan {
    uint8_t  state, mine, theirs, conf_sent, ours;                      /* mine/theirs: that side's settings are agreed; ours: we asked for it */
    uint16_t psm, cid, peer, mtu;                                       /* cid ours, peer theirs, mtu what they take */
};
#define RF_N 4                      /* serial connections per phone */
enum { RF_FREE = 0, RF_ASKED, RF_OPEN, RF_CLOSING, RF_SIZE, RF_CALLS };        /* RF_SIZE, RF_CALLS: we open it (size agreed first, then the call) */
struct rf_dlc { uint8_t state, nr, credits, out; uint16_t mtu; unsigned may_send, given; };     /* may_send: frames the phone takes now; given: what it may send us; out: we called */
#define BT_CH_WIRELESS 8            /* our serial channel for the start of wireless Android Auto (also in sdp.c) */
#define BT_CH_HEADSET  9            /* a headset in name only: a phone looks for wireless Android Auto only where it finds one (also in sdp.c) */
enum { LK_FREE = 0, LK_CALLING, LK_UP };
struct bt_link {
    uint8_t  state, addr[6], enc, paired;                               /* paired: its key is one the user confirmed */
    uint16_t handle; unsigned on_air;                                   /* packets the controller has not finished */
    uint8_t  sig_id;
    uint8_t  rx[4 + BT_MTU]; unsigned have;                             /* a packet that arrives in pieces */
    struct bt_chan ch[BT_CHANS];
    uint16_t rf_cid, rf_mtu; struct rf_dlc rf[RF_N];                    /* the serial session: the phone's channel number, 0 = none */
    uint8_t  rf_ours, rf_up, rf_want;                                   /* we opened the session; it stands; the phone's service to call when it does */
    struct { uint8_t step, nr; uint32_t t; } hs;                        /* headset.c */
};

struct bt;
struct bt_ops {
    void (*cmd)(struct bt *b, const uint8_t *p, unsigned len);          /* one HCI command: opcode, length, parameters */
    void (*acl)(struct bt *b, const uint8_t *p, unsigned len);          /* one ACL packet */
    void (*log)(struct bt *b, const char *text);
    void (*state)(struct bt *b);                                        /* state, visible, the code to confirm or a connection changed */
    void (*save)(struct bt *b);                                         /* the remembered phones changed */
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
    /* phones, connections, pairing */
    struct bt_phone phone[BT_PHONES]; uint32_t seen;
    struct bt_link  link[BT_LINKS];
    struct { uint8_t on, ask, yes, addr[6]; uint32_t code, t; } pair;    /* ask: the code waits for the user */
    unsigned acl_len, acl_n, acl_free;                                  /* the controller's packet buffers */
    struct { uint8_t link; uint16_t len; uint8_t p[4 + BT_ACL_MAX]; } out[BT_OUT]; unsigned out_n;
    uint32_t page_at, page_wait; unsigned page_nr;
    int      hold;                                                      /* 1: do not call phones yet */
    unsigned dropped;
    struct { struct bt_link *link; char name[33], password[64], bssid[18], ip[16]; unsigned port; uint8_t rx[600], tx[300]; unsigned have, txlen, txat; } aa;
    uint8_t  hs_tries[BT_PHONES];                                       /* headset.c: calls to each phone since Android Auto was offered */
    int      wireless;                                                  /* the start of wireless Android Auto is offered */
};

void bt_init(struct bt *b, const struct bt_ops *ops, const uint8_t *fw, unsigned fwlen, const uint8_t *cfg, unsigned cfglen, const char *name);
void bt_start(struct bt *b, uint32_t now);                              /* the controller is there */
void bt_stop(struct bt *b);                                             /* it is gone */
void bt_event(struct bt *b, const uint8_t *e, unsigned len, uint32_t now);      /* one HCI event: code, length, parameters */
void bt_tick(struct bt *b, uint32_t now);                               /* ten times a second */
void bt_make_visible(struct bt *b, unsigned seconds);                   /* 0 = at once hidden again */

void bt_acl(struct bt *b, const uint8_t *p, unsigned len, uint32_t now);        /* one ACL packet from the controller */
void bt_answer(struct bt *b, int yes);                                  /* the user's answer to the code */
void bt_wireless(struct bt *b, const char *name, const char *password, const char *bssid, const char *ip, unsigned port);        /* offer the start of wireless Android Auto; name NULL: no */
void bt_forget(struct bt *b, unsigned nr);                              /* a remembered phone removed by the user */

/* between the files */
void bt_say(struct bt *b, const char *fmt, ...);
void bt_cmd(struct bt *b, unsigned op, const void *par, unsigned len);
#define OP(ogf, ocf) ((ogf) << 10 | (ocf))
void conn_event(struct bt *b, unsigned code, const uint8_t *e, unsigned len);   /* conn.c: connections and pairing */
void conn_reset(struct bt *b);
void conn_tick(struct bt *b);
void conn_news(struct bt *b);
struct bt_phone *phone_find(struct bt *b, const uint8_t *addr);
void link_hangup(struct bt *b, struct bt_link *l, unsigned reason);
void l2_receive(struct bt *b, struct bt_link *l, unsigned start, const uint8_t *p, unsigned len);        /* l2cap.c */
int  l2_send(struct bt *b, struct bt_link *l, unsigned cid, const uint8_t *p, unsigned len);             /* 0, or -1: no room */
void out_pump(struct bt *b);
struct bt_chan *l2_open(struct bt *b, struct bt_link *l, unsigned psm);         /* NULL: no place; else chan_open or chan_closed follows */
void l2_close(struct bt *b, struct bt_link *l, struct bt_chan *c);
int  chan_wanted(struct bt *b, unsigned psm);                           /* chan.c: which service a channel belongs to */
void chan_open(struct bt *b, struct bt_link *l, struct bt_chan *c);
void chan_closed(struct bt *b, struct bt_link *l, const struct bt_chan *c);
void chan_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);
void rf_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);     /* rfcomm.c */
void rf_reset(struct bt *b, struct bt_link *l);
int  rf_send(struct bt *b, struct bt_link *l, unsigned channel, const uint8_t *p, unsigned len);         /* -1: not open, or the phone takes nothing now */
unsigned rf_room(struct bt_link *l, unsigned channel);
void rf_close(struct bt *b, struct bt_link *l, unsigned nr);                                             /* serial_closed does not follow */
int  rf_open(struct bt *b, struct bt_link *l, unsigned channel);                                         /* call a service of the phone: headset_opened or headset_failed follows; -1: cannot */
void rf_started(struct bt *b, struct bt_link *l, struct bt_chan *c);                                     /* a channel for the serial session is open */
int  serial_wanted(struct bt *b, unsigned channel);                                                     /* chan.c */
void serial_opened(struct bt *b, struct bt_link *l, unsigned channel);
void serial_closed(struct bt *b, struct bt_link *l, unsigned channel);
void serial_data(struct bt *b, struct bt_link *l, unsigned channel, const uint8_t *p, unsigned len);
void serial_room(struct bt *b, struct bt_link *l, unsigned channel);
void wireless_opened(struct bt *b, struct bt_link *l);                                                  /* wireless.c */
void wireless_closed(struct bt *b, struct bt_link *l);
void wireless_data(struct bt *b, struct bt_link *l, const uint8_t *p, unsigned len);
void wireless_room(struct bt *b, struct bt_link *l);
void sdp_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);    /* sdp.c */
unsigned sdp_serial_channel(const uint8_t *p, unsigned len);                                             /* the first serial channel in a phone's answer, 0 = none */
void headset_here(struct bt *b, struct bt_link *l);                                                     /* headset.c */
void headset_done(struct bt *b, struct bt_link *l);
void headset_again(struct bt *b, struct bt_link *l);
void headset_left(struct bt *b, struct bt_link *l, unsigned why);
void headset_came(struct bt *b, struct bt_link *l);
void headset_opened(struct bt *b, struct bt_link *l, unsigned nr);
void headset_failed(struct bt *b, struct bt_link *l);
void headset_channel_open(struct bt *b, struct bt_link *l, struct bt_chan *c);
void headset_answer(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);
void headset_tick(struct bt *b, struct bt_link *l);

/* rtlfw.c: the part of Realtek's file that fits this chip's ROM version; 0, or -1: not a file we understand */
int  rtlfw_find(const uint8_t *fw, unsigned len, unsigned rom, const uint8_t **patch, unsigned *patchlen, uint8_t version[4]);
#endif
