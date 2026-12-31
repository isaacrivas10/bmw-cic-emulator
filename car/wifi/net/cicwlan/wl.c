/* wl.c -- the access point's entry points: a frame from the air, a frame from the CIC, the clock. */
#include <string.h>
#include <mbedtls/pkcs5.h>
#include "wl.h"

int wl_channel_ok(unsigned ch)          /* 5 GHz without radar duty only: 36-48 and 149-161 */
{
    return ch == 36 || ch == 40 || ch == 44 || ch == 48 || ch == 149 || ch == 153 || ch == 157 || ch == 161;
}

int wl_psk(const char *password, const char *ssid, uint8_t pmk[32])
{
    size_t pl = strlen(password), sl = strlen(ssid), i;

    if (pl < 12 || pl > 63 || sl < 1 || sl > 32) return -1;
    for (i = 0; i < pl; i++) if (password[i] < 32 || password[i] > 126) return -1;
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA1, (const unsigned char *)password, pl, (const unsigned char *)ssid, sl, 4096, 32, pmk) ? -1 : 0;
}

int wl_init(struct wl *w, const struct wl_ops *ops, const char *ssid, const uint8_t pmk[32], const uint8_t bssid[6],
            unsigned channel, const uint16_t *ports, unsigned nports)
{
    unsigned i;
    uint8_t b[128];

    memset(w, 0, sizeof *w);
    if (!ops || !ops->air || !ops->up || !ops->rng) return -1;
    if (strlen(ssid) < 1 || strlen(ssid) > 32 || !wl_channel_ok(channel) || (bssid[0] & 1) || nports > WL_NPORT) return -1;
    for (i = 0; i < nports; i++) if (!wl_port_ok(ports[i])) return -1;
    w->ops = *ops;
    w->ssid_len = strlen(ssid); memcpy(w->ssid, ssid, w->ssid_len);
    w->channel = channel;
    memcpy(w->bssid, bssid, 6);
    memcpy(w->pmk, pmk, 32);
    memcpy(w->ports, ports, nports * sizeof *ports); w->nports = nports;
    w->ops.rng(w, w->gtk, 16);
    if (w->ops.beacon) w->ops.beacon(w, b, mlme_beacon(w, b, 0, NULL));
    return 0;
}

unsigned wl_keyed(const struct wl *w)
{
    unsigned i, n = 0;
    for (i = 0; i < WL_NSTA; i++) n += w->sta[i].state == WL_KEYED;
    return n;
}

void wl_rx(struct wl *w, const uint8_t *f, unsigned len, uint32_t now)
{
    struct wl_sta *s;

    w->now = now; w->st.air_rx++;
    if (len < 10 || len > WL_AIR_MAX) { w->st.rx_short++; return; }
    if (f[0] & 0x03) return;                            /* not this version of 802.11 */
    switch (f[0] & 0x0c) {
    case 0x00:
        if (len < 24) { w->st.rx_short++; return; }
        if ((f[10] & 1) || !memcmp(f + 10, w->bssid, 6)) return;       /* the sender must be one device, and not us */
        if (!memcmp(f + 4, w->bssid, 6) && (s = sta_find(w, f + 10))) s->t_heard = now;
        mlme_rx(w, f, len, now);
        break;
    case 0x04:
        data_ctl(w, f, len, now);
        break;
    case 0x08:
        if (len < 24) { w->st.rx_short++; return; }
        data_rx(w, f, len, now);
        break;
    }
}

void wl_rx_opened(struct wl *w, const uint8_t *f, unsigned len, uint32_t now) { w->opened = 1; wl_rx(w, f, len, now); w->opened = 0; }
void wl_down(struct wl *w, const uint8_t *eth, unsigned len, uint32_t now) { w->now = now; gate_down(w, eth, len, now); }
void wl_tick(struct wl *w, uint32_t now) { w->now = now; mlme_tick(w, now); }
