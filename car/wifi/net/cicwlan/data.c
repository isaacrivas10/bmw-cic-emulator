/* data.c -- data frames: 802.11 <-> Ethernet, CCMP (AES-CCM from Mbed TLS), frames kept for sleeping devices. */
#include <string.h>
#include <mbedtls/ccm.h>
#include "wl.h"

/* the 13 bytes CCM calls nonce and the bytes it protects without encrypting them (802.11, CCMP) */
static unsigned ccmp_aad(const uint8_t *f, unsigned hdr, uint64_t pn, uint8_t *aad, uint8_t nonce[13])
{
    int qos = (f[0] & 0x80) != 0, i;
    unsigned n = 0;

    aad[n++] = f[0] & 0x8f;
    aad[n++] = (f[1] & (qos ? 0x47 : 0xc7)) | 0x40;
    memcpy(aad + n, f + 4, 18); n += 18;
    aad[n++] = f[22] & 0x0f; aad[n++] = 0;
    if (qos) { aad[n++] = f[24] & 0x0f; aad[n++] = 0; }
    nonce[0] = qos ? f[24] & 0x0f : 0;
    memcpy(nonce + 1, f + 10, 6);
    for (i = 0; i < 6; i++) nonce[7 + i] = (uint8_t)(pn >> (8 * (5 - i)));
    (void)hdr;
    return n;
}

static void pn_put(uint8_t *p, uint64_t pn) { p[0] = (uint8_t)pn; p[1] = (uint8_t)(pn >> 8); p[2] = 0; p[3] = 0x20; p[4] = (uint8_t)(pn >> 16); p[5] = (uint8_t)(pn >> 24); p[6] = (uint8_t)(pn >> 32); p[7] = (uint8_t)(pn >> 40); }
static int pn_get(const uint8_t *p, uint64_t *pn)       /* -1: not our pairwise key, number 0, with the long packet number */
{
    if ((p[3] & 0xe0) != 0x20 || p[2] != 0) return -1;
    *pn = p[0] | (uint64_t)p[1] << 8 | (uint64_t)p[4] << 16 | (uint64_t)p[5] << 24 | (uint64_t)p[6] << 32 | (uint64_t)p[7] << 40;
    return 0;
}

int ccmp_encrypt(const uint8_t tk[16], uint64_t pn, uint8_t *f, unsigned hdr, unsigned len, unsigned cap)
{
    mbedtls_ccm_context c;
    uint8_t aad[32], nonce[13];
    unsigned an, plen;
    int r;

    if (hdr < 24 || len < hdr || len + 16 > cap) return -1;
    plen = len - hdr;
    f[1] |= 0x40;
    memmove(f + hdr + 8, f + hdr, plen);
    pn_put(f + hdr, pn);
    an = ccmp_aad(f, hdr, pn, aad, nonce);
    mbedtls_ccm_init(&c);
    r = mbedtls_ccm_setkey(&c, MBEDTLS_CIPHER_ID_AES, tk, 128);
    if (!r) r = mbedtls_ccm_encrypt_and_tag(&c, plen, nonce, 13, aad, an, f + hdr + 8, f + hdr + 8, f + hdr + 8 + plen, 8);
    mbedtls_ccm_free(&c);
    return r ? -1 : (int)(len + 16);
}

int ccmp_decrypt(const uint8_t tk[16], uint8_t *f, unsigned hdr, unsigned len, uint64_t *pn_out)
{
    mbedtls_ccm_context c;
    uint8_t aad[32], nonce[13];
    unsigned an, plen;
    uint64_t pn;
    int r;

    if (hdr < 24 || len < hdr + 16) return -1;
    if (pn_get(f + hdr, &pn)) return -1;
    plen = len - hdr - 16;
    an = ccmp_aad(f, hdr, pn, aad, nonce);
    mbedtls_ccm_init(&c);
    r = mbedtls_ccm_setkey(&c, MBEDTLS_CIPHER_ID_AES, tk, 128);
    if (!r) r = mbedtls_ccm_auth_decrypt(&c, plen, nonce, 13, aad, an, f + hdr + 8, f + hdr, f + hdr + 8 + plen, 8);
    mbedtls_ccm_free(&c);
    if (r) return -1;
    *pn_out = pn;
    return (int)(hdr + plen);
}

static unsigned dhdr(struct wl *w, uint8_t *o, unsigned fc0, unsigned fc1, const uint8_t *to, const uint8_t *from)
{
    o[0] = fc0; o[1] = fc1 | 0x02; o[2] = o[3] = 0;     /* from the access point */
    memcpy(o + 4, to, 6); memcpy(o + 10, w->bssid, 6); memcpy(o + 16, from, 6);
    w->seq = (w->seq + 1) & 0xfff;
    o[22] = (w->seq << 4) & 0xff; o[23] = w->seq >> 4;
    return 24;
}

void data_null(struct wl *w, struct wl_sta *s)
{
    uint8_t b[24];
    w->ops.air(w, b, dhdr(w, b, 0x48, 0, s->mac, w->bssid), 0);
}

void data_tx(struct wl *w, struct wl_sta *s, const uint8_t *eth, unsigned len, int plain)
{
    static const uint8_t llc[6] = { 0xaa, 0xaa, 0x03, 0, 0, 0 };
    uint8_t f[WL_AIR_MAX];
    unsigned n;
    int r;

    if (len < 14 || len > WL_ETH_MAX) return;
    if (!plain && s->state != WL_KEYED) return;         /* nothing but the handshake goes out without a key */
    n = dhdr(w, f, 0x08, s->psq_n ? 0x20 : 0, s->mac, eth + 6);
    if (!plain && s->tx_pn >= 0xffffffffffffull) return;                    /* 2^48 frames with one key: never, and never again from 0 */
    if (!plain && s->hw) { f[1] |= 0x40; pn_put(f + n, ++s->tx_pn); n += 8; }       /* the chip does the rest */
    memcpy(f + n, llc, 6); n += 6;
    memcpy(f + n, eth + 12, len - 12); n += len - 12;
    if (!plain && !s->hw) {
        if ((r = ccmp_encrypt(s->tk, ++s->tx_pn, f, 24, n, sizeof f)) < 0) return;
        n = r;
    }
    w->ops.air(w, f, n, !plain && s->hw);
}

void data_send(struct wl *w, struct wl_sta *s, const uint8_t *eth, unsigned len)
{
    if (len < 14 || len > WL_ETH_MAX || s->state != WL_KEYED) return;
    if (!s->ps) { data_tx(w, s, eth, len, 0); return; }
    if (s->psq_n >= WL_PSQ) { w->st.psq_drop++; return; }
    memcpy(s->psq[s->psq_n], eth, len);
    s->psq_len[s->psq_n++] = len;
    if (s->psq_n == 1) { s->t_wait = w->now; mlme_waiting(w); }
}

/* the device is awake (all), or asks for one frame */
void data_wake(struct wl *w, struct wl_sta *s, int all)
{
    unsigned i, n = all ? s->psq_n : s->psq_n ? 1 : 0, left = s->psq_n - n;

    if (!n && (s->probe_pending || !all)) data_null(w, s);      /* it asked, and nothing is there: said so, or it stays awake for an answer */
    s->probe_pending = 0;
    if (n) {
        unsigned d = w->now - s->t_wait;
        w->st.wait_n++; w->st.wait_ms += d; if (d > w->st.wait_max) w->st.wait_max = d;
        s->t_wait = w->now;
    }
    for (i = 0; i < n; i++) {
        s->psq_n = left + (n - 1 - i);                  /* "more are waiting" in each frame but the last */
        data_tx(w, s, s->psq[i], s->psq_len[i], 0);
    }
    for (i = 0; i < left; i++) {
        memcpy(s->psq[i], s->psq[n + i], s->psq_len[n + i]);
        s->psq_len[i] = s->psq_len[n + i];
    }
    s->psq_n = left;
}

void data_ctl(struct wl *w, const uint8_t *f, unsigned len, uint32_t now)
{
    struct wl_sta *s;

    if ((f[0] & 0xf0) != 0xa0 || len < 16) return;      /* only "give me a frame" from a sleeping device */
    if (memcmp(f + 4, w->bssid, 6) || !(s = sta_find(w, f + 10)) || s->state != WL_KEYED) return;
    s->t_heard = now;
    data_wake(w, s, 0);
}

void data_rx(struct wl *w, const uint8_t *f, unsigned len, uint32_t now)
{
    uint8_t buf[WL_AIR_MAX], eth[WL_ETH_MAX];
    const uint8_t *b;
    struct wl_sta *s;
    unsigned hdr = 24, plen, type, tid = 16;
    int qos = (f[0] & 0x80) != 0, prot = (f[1] & 0x40) != 0, r;
    uint64_t pn = 0;

    /* the caller checked: a data frame, 24 <= len <= WL_AIR_MAX */
    if ((f[1] & 0x03) != 0x01 || memcmp(f + 4, w->bssid, 6)) { w->st.rx_notours++; return; }   /* from a device, to us */
    if (f[10] & 1) return;
    if (!(s = sta_find(w, f + 10))) { w->st.rx_unknown_sta++; mlme_stranger(w, f + 10); return; }
    s->t_heard = now;
    if (s->state == WL_KEYED) {                         /* it says in every frame whether it goes to sleep */
        int ps = (f[1] & 0x10) != 0;
        if (s->ps && !ps) { s->ps = 0; data_wake(w, s, 1); }
        else if (!s->ps && ps) { s->ps = 1; w->st.naps++; }
    }
    if (f[0] & 0x40) return;                            /* a frame without content */
    if (qos) { hdr += 2; if (len < hdr) { w->st.rx_short++; return; } tid = f[24] & 0x0f; if (f[1] & 0x80) hdr += 4; }
    if (len < hdr + 8) { w->st.rx_short++; return; }
    if ((f[1] & 0x04) || (f[22] & 0x0f) || (qos && (f[24] & 0x80))) { w->st.rx_frag++; return; }   /* pieces and bundles: not taken */
    b = f;
    if (prot) {
        if (s->state != WL_KEYED) { w->st.rx_mic_bad++; return; }
        if (w->opened) {                                /* the chip has checked it, with the key we gave it for this device */
            if (!s->hw || len < hdr + 16 || pn_get(f + hdr, &pn)) { w->st.rx_mic_bad++; return; }
            hdr += 8; r = len - 8;
        } else {
            memcpy(buf, f, len); b = buf;
            if ((r = ccmp_decrypt(s->tk, buf, hdr, len, &pn)) < 0) { w->st.rx_mic_bad++; return; }
        }
        if (pn <= s->rx_pn[tid]) { w->st.rx_replay++; return; }        /* checked only now that the frame is proven the device's */
        s->rx_pn[tid] = pn;
        len = r;
    }
    plen = len - hdr;
    if (plen < 8 || memcmp(b + hdr, "\xaa\xaa\x03\x00\x00\x00", 6)) { w->st.rx_llc_bad++; return; }
    type = b[hdr + 6] << 8 | b[hdr + 7];
    if (type == 0x888e) {
        /* the handshake: without encryption while the device has no key or a new handshake is running */
        if (s->state < WL_ASSOC || (!prot && s->state == WL_KEYED && s->wpa == WPA_DONE)) { w->st.rx_plain_dropped++; return; }
        w->st.eapol_rx++;
        wpa_rx(w, s, b + hdr + 8, plen - 8, now);
        return;
    }
    if (!prot || s->state != WL_KEYED) { w->st.rx_plain_dropped++; return; }
    if (plen - 8 > 1500) { w->st.rx_short++; return; }
    memcpy(eth, f + 16, 6);                             /* to: as the device wrote; from: the device whose key opened the frame */
    memcpy(eth + 6, s->mac, 6);
    memcpy(eth + 12, b + hdr + 6, plen - 6);
    gate_up(w, s, eth, 14 + plen - 8, now);
}
