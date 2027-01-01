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
#define BT_SERVICES    16           /* what the apps offer, all together */
#define BT_CLIENTS     16           /* programs at the entrance at once, one per connection */
#define BT_IN          8192         /* bytes kept for a program that does not read just now */
#define BT_ANSWER_MS   30000        /* the user has this long to confirm the code */
#define BT_PAGE_FIRST  5000         /* a remembered phone is called this long after the start, then after growing pauses */
#define BT_PAGE_MAX    120000

enum { BT_OFF = 0, BT_STARTING, BT_READY, BT_FAILED };

struct bt_phone { uint8_t used, keytype, addr[6], key[16]; char name[32]; uint32_t seen; };        /* seen: larger = connected later */

enum { CH_FREE = 0, CH_ASKED, CH_CONFIG, CH_OPEN };
struct bt_chan {
    uint8_t  state, mine, theirs, conf_sent, ours;                      /* mine/theirs: that side's settings are agreed; ours: we asked for it */
    uint16_t psm, cid, peer, mtu;                                       /* cid ours, peer theirs, mtu what they take */
    uint8_t  cl;                                                        /* the program it belongs to (its number at the entrance), 0 = ours */
};
#define RF_N 4                      /* serial connections per phone */
enum { RF_FREE = 0, RF_ASKED, RF_OPEN, RF_CLOSING, RF_SIZE, RF_CALLS };        /* RF_SIZE, RF_CALLS: we open it (size agreed first, then the call) */
struct rf_dlc { uint8_t state, nr, credits, cl; uint16_t mtu; unsigned may_send, given; };     /* may_send: frames the phone takes now; given: what it may send us; cl: the program it belongs to */
enum { LK_FREE = 0, LK_CALLING, LK_UP };
struct bt_link {
    uint8_t  state, addr[6], enc, paired;                               /* paired: its key is one the user confirmed */
    uint16_t handle; unsigned on_air;                                   /* packets the controller has not finished */
    uint8_t  sig_id;
    uint8_t  rx[4 + BT_MTU]; unsigned have;                             /* a packet that arrives in pieces */
    struct bt_chan ch[BT_CHANS];
    uint16_t rf_cid, rf_mtu; struct rf_dlc rf[RF_N];                    /* the serial session: the phone's channel number, 0 = none */
    uint8_t  rf_ours, rf_up, rf_want, rf_want_cl;                       /* we opened the session; it stands; the phone's service to call when it does, for whom */
    uint8_t  told;                                                      /* the programs know that it is here */
    uint16_t sco;                                                       /* the handle of its call sound, 0 = none */
};

enum { BT_SERIAL = 1, BT_CHANNEL, BT_SOUND };        /* BT_SOUND: the sound of a call, plain 16 bit 8 kHz mono both ways */
struct bt_service { char name[24]; uint8_t kind; uint16_t nr; uint8_t rec[320]; unsigned rec_len; uint8_t search[2][16], ns, live, boot, served; };       /* rec: its properties, as a phone gets them (services.c); search: what only a searching phone sees; live: from a running
                                                                         * program, not from a file; boot: its app starts at boot; served: a program has been there for it */
enum { CL_FREE = 0, CL_LINE, CL_SERVES, CL_EVENTS, CL_CALLS, CL_ASKS, CL_FOUND, CL_OPENS, CL_TAKEN, CL_OPEN, CL_WAITS };     /* CL_WAITS: for the phone to open the sound */
struct bt_client {                                                      /* a program at the entrance (clients.c) */
    uint8_t  state, kind, dev, rang, ulen, uuid[16]; char name[24];
    uint16_t id; uint32_t t; struct bt_link *link;                      /* id: the service's number at the phone */
    uint8_t  out[2 + BT_MTU]; unsigned out_n;                           /* from the program: its line, or a packet that is not whole yet */
    uint8_t  in[BT_IN]; unsigned at, n;                                 /* for the program: what it has not taken yet */
};

struct bt;
struct bt_ops {
    void (*cmd)(struct bt *b, const uint8_t *p, unsigned len);          /* one HCI command: opcode, length, parameters */
    void (*acl)(struct bt *b, const uint8_t *p, unsigned len);          /* one ACL packet */
    void (*log)(struct bt *b, const char *text);
    void (*state)(struct bt *b);                                        /* state, visible, the code to confirm or a connection changed */
    void (*save)(struct bt *b);                                         /* the remembered phones changed */
    int  (*app_send)(struct bt *b, unsigned client, const uint8_t *p, unsigned len);        /* how much its socket took */
    void (*app_end)(struct bt *b, unsigned client);                     /* close it */
    int  (*sound)(struct bt *b, int handle);                            /* a call's sound link is up: 0, or -1: the stick gives none; handle -1: it is gone.  May be NULL */
    void (*sound_out)(struct bt *b, const uint8_t *p, unsigned len);    /* a program's sound for the phone, whole samples */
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
    uint8_t  eir[241];                                                  /* the inquiry response as last set */
    struct { uint8_t on, addr[6]; uint32_t t; } sound_due;              /* call sound we said yes to, not there yet */
    unsigned acl_len, acl_n, acl_free;                                  /* the controller's packet buffers */
    struct { uint8_t link; uint16_t len; uint8_t p[4 + BT_ACL_MAX]; } out[BT_OUT]; unsigned out_n;
    uint32_t page_at, page_wait; unsigned page_nr;
    int      hold;                                                      /* 1: do not call phones yet */
    unsigned dropped;
    /* the programs */
    struct bt_service svc[BT_SERVICES]; unsigned svc_n;
    struct bt_client client[BT_CLIENTS];
    struct { char name[24]; uint8_t dev; } last[BT_SERVICES];           /* which device used a service last, the newest first; kept over restarts */
};

void bt_init(struct bt *b, const struct bt_ops *ops, const uint8_t *fw, unsigned fwlen, const uint8_t *cfg, unsigned cfglen, const char *name);
void bt_start(struct bt *b, uint32_t now);                              /* the controller is there */
void bt_stop(struct bt *b);                                             /* it is gone */
void bt_event(struct bt *b, const uint8_t *e, unsigned len, uint32_t now);      /* one HCI event: code, length, parameters */
void bt_tick(struct bt *b, uint32_t now);                               /* ten times a second */
void bt_make_visible(struct bt *b, unsigned seconds);                   /* 0 = at once hidden again */

void bt_acl(struct bt *b, const uint8_t *p, unsigned len, uint32_t now);        /* one ACL packet from the controller */
void bt_answer(struct bt *b, int yes);                                  /* the user's answer to the code */
void bt_services_begin(struct bt *b);                                   /* the list of what the apps' files offer: made anew, one file after the other (services.c) */
void bt_services_add(struct bt *b, const char *app, const char *text, int boot);
const char *bt_service_live(struct bt *b, const char *name, char *props);        /* a running program offers it; NULL, or what is wrong */
void bt_services_sweep(struct bt *b);                                   /* the ones whose program is gone */
void bt_forget(struct bt *b, unsigned nr);                              /* a remembered phone removed by the user */

/* between the files */
void bt_say(struct bt *b, const char *fmt, ...);
void bt_cmd(struct bt *b, unsigned op, const void *par, unsigned len);
#define OP(ogf, ocf) ((ogf) << 10 | (ocf))
void conn_event(struct bt *b, unsigned code, const uint8_t *e, unsigned len);   /* conn.c: connections and pairing */
void conn_reset(struct bt *b);
void conn_tick(struct bt *b);
int  conn_call(struct bt *b, unsigned phone);                           /* call this one now; 0: another call is on its way */
struct bt_phone *phone_find(struct bt *b, const uint8_t *addr);
void link_hangup(struct bt *b, struct bt_link *l, unsigned reason);
void l2_receive(struct bt *b, struct bt_link *l, unsigned start, const uint8_t *p, unsigned len);        /* l2cap.c */
int  l2_send(struct bt *b, struct bt_link *l, unsigned cid, const uint8_t *p, unsigned len);             /* 0, or -1: no room */
void out_pump(struct bt *b);
struct bt_chan *l2_open(struct bt *b, struct bt_link *l, unsigned psm);         /* NULL: no place; else chan_open or chan_closed follows */
void l2_close(struct bt *b, struct bt_link *l, struct bt_chan *c);
int  chan_wanted(struct bt *b, unsigned psm);                           /* chan.c: is there somebody for this one now? */
void chan_taken(struct bt *b, struct bt_link *l, struct bt_chan *c);
int  chan_call(struct bt *b, struct bt_link *l, unsigned psm, unsigned client);          /* 0: no place */
unsigned chan_mtu(struct bt_link *l, unsigned client);
int  chan_send(struct bt *b, struct bt_link *l, unsigned client, const uint8_t *p, unsigned len);
void chan_close(struct bt *b, struct bt_link *l, unsigned client);
void chan_open(struct bt *b, struct bt_link *l, struct bt_chan *c);
void chan_closed(struct bt *b, struct bt_link *l, const struct bt_chan *c);
void chan_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);
void rf_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);     /* rfcomm.c */
void rf_reset(struct bt *b, struct bt_link *l);
int  rf_send(struct bt *b, struct bt_link *l, unsigned client, const uint8_t *p, unsigned len);          /* -1: not open, or the phone takes nothing now */
unsigned rf_room(struct bt_link *l, unsigned client);
void rf_took(struct bt *b, struct bt_link *l, unsigned client);                                          /* the program has read: the phone may send more */
void rf_close(struct bt *b, struct bt_link *l, unsigned client);
int  rf_open(struct bt *b, struct bt_link *l, unsigned channel, unsigned client);                        /* call a service of the phone; 1: another call is on its way; -1: cannot */
void rf_started(struct bt *b, struct bt_link *l, struct bt_chan *c);                                     /* a channel for the serial session is open */
void sdp_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);    /* sdp.c */
unsigned sdp_serial_channel(const uint8_t *p, unsigned len);                                             /* the first serial channel in a phone's answer, 0 = none */
int  sdp_one_value(const uint8_t *p, unsigned len);                                                      /* exactly one value as the standard writes it? */
unsigned sdp_uuid_text(const char *t, uint8_t *o);                                                       /* 4 or 32 hex digits: 2 or 16 bytes, else 0 */
unsigned client_new(struct bt *b);                                                                       /* clients.c; numbers from 1, 0 = no place */
void client_left(struct bt *b, unsigned client);
unsigned client_wants(struct bt *b, unsigned client);
int  client_from(struct bt *b, unsigned client, const uint8_t *p, unsigned n);
void client_room(struct bt *b, unsigned client);
unsigned client_waiting(struct bt *b, unsigned client);
unsigned client_for(struct bt *b, unsigned kind, unsigned nr);
void client_taken(struct bt *b, unsigned client, struct bt_link *l, unsigned kind, unsigned id);
void client_opened(struct bt *b, unsigned client, unsigned id);
void client_closed(struct bt *b, unsigned client);
int  client_data(struct bt *b, unsigned client, const uint8_t *p, unsigned n);
void client_asks_opened(struct bt *b, unsigned client, struct bt_link *l, struct bt_chan *c);
void client_answer(struct bt *b, unsigned client, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len);
void clients_state(struct bt *b, int ready);
void clients_named(struct bt *b, unsigned device);
void clients_here(struct bt *b, struct bt_link *l);
void clients_gone(struct bt *b, struct bt_link *l);
void clients_not_reached(struct bt *b, const uint8_t *addr);
void clients_forgotten(struct bt *b, unsigned device);
void last_set(struct bt *b, const char *name, unsigned device);         /* 0: nobody */
void clients_tick(struct bt *b);
int  clients_sound_wanted(struct bt *b, struct bt_link *l);             /* the program waiting for this phone's sound, 0 = none */
void clients_sound_up(struct bt *b, struct bt_link *l);
void clients_sound_down(struct bt *b, struct bt_link *l);
void bt_sound_in(struct bt *b, const uint8_t *p, unsigned len);         /* sound from the phone, for its program */
void bt_sound_lost(struct bt *b);                                       /* the stick gives no more sound for this link */

/* rtlfw.c: the part of Realtek's file that fits this chip's ROM version; 0, or -1: not a file we understand */
int  rtlfw_find(const uint8_t *fw, unsigned len, unsigned rom, const uint8_t **patch, unsigned *patchlen, uint8_t version[4]);
#endif
