/* wl.h -- the access point's logic, without USB and without QNX: everything in mlme.c, wpa.c, data.c and gate.c runs
 * the same on the Mac under the sanitizers (tests/test_wl.c).
 *
 * Rules of this code:
 *   - every frame from the air is hostile: no byte is read before its length was checked;
 *   - no allocation, no waiting, no clock of its own (the caller passes the time in ms), no file;
 *   - what leaves goes through three functions the caller gives (struct wl_ops).
 */
#ifndef WL_H
#define WL_H
#include <stdint.h>
#include <stddef.h>

#define WL_NSTA        4            /* devices at once; a fifth is refused */
#define WL_ETH_MAX     1514
#define WL_AIR_MAX     (24 + 2 + 4 + 8 + 8 + 1500 + 8)     /* 802.11 header, QoS, HT control, CCMP, LLC, data, MIC */
#define WL_NPORT       16
#define WL_PSQ         32           /* frames kept for one sleeping device: with 8 a phone in the middle of Android Auto lost 99 in a minute (2026-12-31) */
#define WL_TIM_MS      5000         /* "something waits for you" stays in the beacon this long after it was needed last */
#define WL_BEACON      50           /* a beacon every so many units of 1.024 ms: a dozing phone looks only then whether something waits for it */
#define WL_NFLOW       64           /* connections the CIC opened, remembered */
#define WL_NPORT6      32           /* IPv6 ports of the program that has IPv6 */
#define WL_NIP6        2            /* IPv6 addresses of one device, remembered */

#define WL_JOIN_MS     10000        /* a device that has not finished joining after this gives its place back */
#define WL_M_RETRY_MS  1000         /* handshake message again after this, */
#define WL_M_TRIES     4            /*   at most this often */
#define WL_PROBE_MS    10000        /* a quiet device is asked this often */
#define WL_REUSE_MS    90000        /* only a place whose device has not been heard for this long may be given to a fifth device */

enum { WL_FREE = 0, WL_AUTH, WL_ASSOC, WL_KEYED };          /* a place in the table */
enum { WPA_IDLE = 0, WPA_M1, WPA_M3, WPA_DONE };

struct wl_sta {
    uint8_t  state, wpa, tries, ps, probe_pending, psq_n;
    uint8_t  mac[6];
    uint32_t t_join, t_heard, t_probe, t_msg, t_wait;                                       /* t_wait: when the oldest frame was kept for it */
    uint8_t  rsn[42]; uint8_t rsn_len;                     /* the device's RSN element from its association */
    uint8_t  anonce[32];
    uint8_t  kck[16], kek[16], ntk[16];                    /* of the handshake that is running */
    uint8_t  tk[16];                                       /* in use; replaced only by a finished handshake */
    uint64_t replay;                                       /* counter of our last handshake message */
    uint64_t tx_pn;                                        /* packet number of our last encrypted frame; never goes back */
    uint64_t rx_pn[17];                                    /* highest packet number accepted, per traffic class (16 = none) */
    unsigned nth;                                          /* its last finished handshake was the nth of all: another number = it has joined again */
    uint8_t  hw;                                           /* the chip has its key */
    uint8_t  has_ip;                                       /* it asked for its address (DHCP) */
    struct { uint8_t used, id[8]; uint32_t t; } ip6[WL_NIP6];                              /* fe80::ID, as the device uses it (gate6.c) */
    uint16_t psq_len[WL_PSQ];
    uint8_t  psq[WL_PSQ][WL_ETH_MAX];
};

struct wl_flow { uint8_t used, sta, proto; uint16_t cic_port, sta_port; uint32_t t; };

struct wl;
struct wl_ops {
    void (*air)(struct wl *w, const uint8_t *frame, unsigned len, int seal);        /* one 802.11 frame to send (no checksum at the end); seal: the
                                                                        * chip is to encrypt it: the 8 bytes with the packet number are there, the check value is not */
    void (*up)(struct wl *w, const uint8_t *eth, unsigned len);        /* one Ethernet frame for the CIC */
    void (*up6)(struct wl *w, const uint8_t *eth, unsigned len);       /* one with IPv6, for the program that has it; may be missing: no IPv6 */
    void (*beacon)(struct wl *w, const uint8_t *frame, unsigned len);  /* the beacon changed (first time, and the sleepers' map) */
    void (*rng)(struct wl *w, uint8_t *out, unsigned len);             /* random bytes */
    int  (*key)(struct wl *w, unsigned nr, const uint8_t *mac, const uint8_t *tk);    /* the chip encrypts and opens this device's frames from now on: 0;
                                                                        * else we do it (as without this function).  NR: its place in the table */
};

struct wl_stats {
    unsigned rx_short, rx_notours, rx_mgmt_bad, rx_unknown_sta, rx_plain_dropped, rx_mic_bad, rx_replay, rx_frag, rx_llc_bad;
    unsigned gate_up_drop, gate_down_drop, up, down, dhcp, arp_answered;
    unsigned joined, refused_full, reused, left, join_timeout, eapol_rx, eapol_bad, mic_wrong, handshake_ignored, psq_drop, bye_ignored, rekeyed;
    unsigned air_rx, air_tx, probes_answered, naps;
    unsigned wait_n, wait_ms, wait_max;                    /* how long frames waited for a sleeping device; the reader sets them back to 0 */
    unsigned up_bytes, down_bytes;                         /* of the packets that passed the gate */
    unsigned up6, down6, drop6_up, drop6_down, nd_answered;                    /* IPv6, while a program has it (before: gate_up_drop) */
};

struct wl {
    struct wl_ops ops;
    int      opened;                                       /* the frame in hand comes from wl_rx_opened */
    uint32_t now;                                          /* of the last call from outside */
    void    *user;
    char     ssid[33]; uint8_t ssid_len;
    uint8_t  channel;
    uint8_t  bssid[6];                                     /* = the CIC interface's address */
    uint8_t  pmk[32];
    uint8_t  gtk[16];
    uint16_t ports[WL_NPORT]; uint8_t nports;              /* TCP and UDP ports of the CIC a device may reach */
    uint8_t  six;                                          /* a program has IPv6; nobody: every IPv6 frame is dropped */
    uint16_t ports6[WL_NPORT6]; uint8_t nports6;           /* its ports: with IPv6 only these, and with IPv4 none of these */
    uint16_t seq;
    uint8_t  tim;                                          /* bit n: the device with number n has frames waiting */
    uint8_t  tim_used;                                     /* somebody needed it since the last tick */
    uint32_t t_tim;                                        /* when it was needed last */
    struct wl_sta sta[WL_NSTA];
    struct wl_flow flow[WL_NFLOW], flow6[WL_NFLOW];
    struct wl_stats st;
};

/* wl.c */
int  wl_init(struct wl *w, const struct wl_ops *ops, const char *ssid, const uint8_t pmk[32], const uint8_t bssid[6],
             unsigned channel, const uint16_t *ports, unsigned nports);       /* 0, or -1 for a setting we refuse */
void wl_rx(struct wl *w, const uint8_t *frame, unsigned len, uint32_t now);   /* a frame from the air */
void wl_rx_opened(struct wl *w, const uint8_t *frame, unsigned len, uint32_t now);        /* one that the chip has decrypted and found genuine; packet number and
                                                                              * check value are still in it */
void wl_down(struct wl *w, const uint8_t *eth, unsigned len, uint32_t now);   /* a frame from the CIC */
unsigned wl_ports_read(const char *text, uint16_t *ports, unsigned *n);       /* gate.c */
void wl_ports(struct wl *w, const uint16_t *ports, unsigned n);
void wl_tick(struct wl *w, uint32_t now);                                     /* about ten times a second */
int  wl_psk(const char *password, const char *ssid, uint8_t pmk[32]);         /* slow: 4096 rounds; -1 = password or name not allowed */
int  wl_channel_ok(unsigned ch);                                              /* 36-48 and 149-161 only: no radar channels */
int  wl_port_ok(unsigned port);                                               /* never telnet or FTP */
void wl_six(struct wl *w, int on);                                            /* gate6.c: a program has IPv6, or no longer; it starts with no port open */
int  wl_six_port_ok(unsigned port);                                           /* never ssh either */
int  wl_six_open(struct wl *w, unsigned port);                                /* 0, or -1: never open, or too many */
void wl_six_close(struct wl *w, unsigned port);
void wl_six_down(struct wl *w, const uint8_t *eth, unsigned len, uint32_t now);           /* a frame from that program */
void wl_six_addr(const uint8_t mac[6], uint8_t ip[16]);                       /* its address, and the only one: fe80:: and the CIC's hardware address */
unsigned wl_keyed(const struct wl *w);

/* mlme.c */
void     mlme_rx(struct wl *w, const uint8_t *f, unsigned len, uint32_t now);
unsigned mlme_beacon(struct wl *w, uint8_t *out, int probe_resp, const uint8_t *to);
struct wl_sta *sta_find(struct wl *w, const uint8_t *mac);
void     sta_free(struct wl *w, struct wl_sta *s, int tell, unsigned reason);
void     mlme_waiting(struct wl *w);                                                         /* the first frame for a sleeping device: announced at once */
void     mlme_tick(struct wl *w, uint32_t now);
void     mlme_stranger(struct wl *w, const uint8_t *mac);
unsigned wl_rsn_ie(uint8_t *out);

/* wpa.c */
void wpa_start(struct wl *w, struct wl_sta *s, uint32_t now);
void wpa_rx(struct wl *w, struct wl_sta *s, const uint8_t *eapol, unsigned len, uint32_t now);
void wpa_tick(struct wl *w, struct wl_sta *s, uint32_t now);
void wpa_prf(const uint8_t *key, unsigned klen, const char *label, const uint8_t *data, unsigned dlen, uint8_t *out, unsigned olen);
void wpa_prf384(const uint8_t pmk[32], const uint8_t *aa, const uint8_t *spa, const uint8_t *anonce, const uint8_t *snonce, uint8_t out[48]);

/* data.c */
void data_rx(struct wl *w, const uint8_t *f, unsigned len, uint32_t now);
void data_ctl(struct wl *w, const uint8_t *f, unsigned len, uint32_t now);
void data_tx(struct wl *w, struct wl_sta *s, const uint8_t *eth, unsigned len, int plain);   /* now, whatever the device's sleep */
void data_send(struct wl *w, struct wl_sta *s, const uint8_t *eth, unsigned len);            /* or kept while it sleeps */
void data_null(struct wl *w, struct wl_sta *s);
void data_wake(struct wl *w, struct wl_sta *s, int all);
int  ccmp_encrypt(const uint8_t tk[16], uint64_t pn, uint8_t *frame, unsigned hdr, unsigned len, unsigned cap);   /* new length or -1 */
int  ccmp_decrypt(const uint8_t tk[16], uint8_t *frame, unsigned hdr, unsigned len, uint64_t *pn);                /* new length or -1 */

/* gate.c */
void gate_up(struct wl *w, struct wl_sta *s, uint8_t *eth, unsigned len, uint32_t now);
void gate_down(struct wl *w, const uint8_t *eth, unsigned len, uint32_t now);
uint32_t gate_ip(const struct wl *w, const struct wl_sta *s);          /* 192.168.50.2 + its place, host byte order */
struct wl_flow *flow_find(struct wl_flow *t, unsigned sta, unsigned proto, unsigned cic_port, unsigned sta_port);
void flow_note(struct wl_flow *t, unsigned sta, unsigned proto, unsigned cic_port, unsigned sta_port, uint32_t now);

/* gate6.c */
void gate6_up(struct wl *w, struct wl_sta *s, uint8_t *eth, unsigned len, uint32_t now);
void gate6_left(struct wl *w, unsigned sta);                           /* the device of this place is gone */
#define WL_CIC_IP 0xc0a83201u                                          /* 192.168.50.1 */
#define WL_CABLE_IP 0xa9fec763u                                        /* 169.254.199.99: where the CIC's sshd listens */

static inline unsigned wl_sta_idx(const struct wl *w, const struct wl_sta *s) { return (unsigned)(s - w->sta); }
#endif
