/* link.h -- the network side of cicwifi: Ethernet frames of the one Wi-Fi client <-> PPP on a pty (BMW's pppd makes ppp0 of it).
 * No I/O here: the callbacks do it, so tests/test_link.c runs it on the Mac.
 * SPDX-License-Identifier: GPL-3.0-only */
#ifndef LINK_H
#define LINK_H
#include <stddef.h>
#include <stdint.h>

#define LINK_PORTS 16
#define LINK_FLOWS 64
#define PPP_MAX 1600

/* what the Wi-Fi client may open: TCP port `port` of 192.168.50.1, passed on to ip:to (the unit's own address when ip is 0.0.0.0) */
struct link_port { uint16_t port, to; uint8_t ip[4]; };

struct link_cfg {
    uint8_t mac[6];                      /* the access point's */
    struct link_port ports[LINK_PORTS];
    int nports;
    void (*to_wifi)(void *user, const uint8_t *eth, size_t len);
    void (*to_ppp)(void *user, const uint8_t *bytes, size_t len);   /* one whole PPP frame, ready for the pty */
    void *user;
};
struct link_stats { unsigned to_cic, to_client, blocked, bad_frames, ppp_up, leases; uint16_t last_blocked; uint8_t last_proto; };
struct link {
    struct link_cfg cfg;
    uint8_t client[6];
    int have_client, lcp_up, ipcp_up;    /* 1: we took its request, 2: it took ours, 3: up */
    uint32_t accm;                       /* the control characters pppd wants escaped */
    uint8_t rx[PPP_MAX + 8]; size_t rxn; int esc, skip;
    uint8_t id, asked; unsigned out;      /* our last request: its number and protocol */
    struct { uint8_t ip[4]; uint16_t lport, rport; uint32_t at; } udp[LINK_FLOWS];
    struct link_stats st;
};
void link_init(struct link *l, const struct link_cfg *cfg);
void link_client(struct link *l, const uint8_t mac[6]);              /* the client joined; NULL: it left */
void link_from_wifi(struct link *l, const uint8_t *eth, size_t len, uint32_t now_s);
void link_from_ppp(struct link *l, const uint8_t *bytes, size_t len, uint32_t now_s);
void link_ppp_reset(struct link *l);                                 /* a new pppd */
void link_keepalive(struct link *l);                                 /* every 4 s: heard within 10 s, no other device can take its place (ap_mlme.c) */
void link_ppp_tick(struct link *l);                                  /* every 2 s: ask again until the link is up */
#endif
