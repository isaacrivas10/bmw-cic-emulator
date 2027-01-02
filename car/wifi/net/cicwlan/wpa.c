/* wpa.c -- the WPA2 handshake of four messages, our side (the authenticator), one per device.
 * The cryptography is Mbed TLS's; here is only the order of the messages and what is checked in each.
 *
 *   we: M1 (our random number)        device: M2 (its random number, proof that it knows the password)
 *   we: M3 (the group key, wrapped)   device: M4 (yes)        then both use the new key
 *
 * What must hold (tests/test_wl.c has a case for each):
 *   - a key is put in use exactly once, when the M4 of this handshake arrives; packet numbers start then and are never
 *     set back.  After that every handshake message is ignored (the "KRACK" replays), until a new association starts
 *     a new handshake with new random numbers;
 *   - a wrong password is a wrong check value in M2: ignored, the place is given back after WL_JOIN_MS;
 *   - a device that already has keys keeps them while a new handshake runs, and when that one fails.
 */
#include <string.h>
#include <mbedtls/md.h>
#include <mbedtls/nist_kw.h>
#include <mbedtls/platform_util.h>
#include "wl.h"

#define EAPOL_FIXED 99                  /* 4 bytes of 802.1X, 95 of the key frame without key data */

static void hmac_sha1(const uint8_t *key, unsigned klen, const uint8_t *in, unsigned len, uint8_t out[20])
{
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA1), key, klen, in, len, out);
}

/* PRF of 802.11: HMAC-SHA1(key, label | 0 | data | counter), block after block */
void wpa_prf(const uint8_t *key, unsigned klen, const char *label, const uint8_t *data, unsigned dlen, uint8_t *out, unsigned olen)
{
    uint8_t in[32 + 1 + 76 + 1], h[20];
    unsigned ll = strlen(label), i, n;

    if (ll > 32 || dlen > 76) { memset(out, 0, olen); return; }
    memcpy(in, label, ll); in[ll] = 0; memcpy(in + ll + 1, data, dlen);
    for (i = 0; olen; i++, out += n, olen -= n) {
        in[ll + 1 + dlen] = i;
        hmac_sha1(key, klen, in, ll + 2 + dlen, h);
        n = olen < 20 ? olen : 20;
        memcpy(out, h, n);
    }
    mbedtls_platform_zeroize(h, sizeof h);
}

/* the pairwise keys: check key, key for the group key's wrapping, frame key */
void wpa_prf384(const uint8_t pmk[32], const uint8_t *aa, const uint8_t *spa, const uint8_t *an, const uint8_t *sn, uint8_t out[48])
{
    uint8_t d[76];

    if (memcmp(aa, spa, 6) < 0) { memcpy(d, aa, 6); memcpy(d + 6, spa, 6); } else { memcpy(d, spa, 6); memcpy(d + 6, aa, 6); }
    if (memcmp(an, sn, 32) < 0) { memcpy(d + 12, an, 32); memcpy(d + 44, sn, 32); } else { memcpy(d + 12, sn, 32); memcpy(d + 44, an, 32); }
    wpa_prf(pmk, 32, "Pairwise key expansion", d, 76, out, 48);
}

static int same(const uint8_t *a, const uint8_t *b, unsigned n)        /* without stopping at the first difference */
{
    unsigned i, d = 0;
    for (i = 0; i < n; i++) d |= a[i] ^ b[i];
    return d == 0;
}

static void put64(uint8_t *o, uint64_t v) { int i; for (i = 7; i >= 0; i--) { o[i] = (uint8_t)v; v >>= 8; } }
static uint64_t get64(const uint8_t *p) { uint64_t v = 0; int i; for (i = 0; i < 8; i++) v = v << 8 | p[i]; return v; }

/* build and send M1 or M3; eth = 14 bytes of Ethernet header + the EAPOL frame */
static void send_msg(struct wl *w, struct wl_sta *s, int m3, uint32_t now)
{
    uint8_t eth[14 + EAPOL_FIXED + 64], *e = eth + 14, kd[48], mic[20];
    unsigned info = m3 ? 0x13ca : 0x008a, kdlen = 0, n;

    memset(eth, 0, sizeof eth);
    memcpy(eth, s->mac, 6); memcpy(eth + 6, w->bssid, 6); eth[12] = 0x88; eth[13] = 0x8e;
    s->replay++;
    if (m3) {
        mbedtls_nist_kw_context kw;
        size_t out = 0;
        n = wl_rsn_ie(kd);
        kd[n++] = 0xdd; kd[n++] = 22; kd[n++] = 0x00; kd[n++] = 0x0f; kd[n++] = 0xac; kd[n++] = 1;
        kd[n++] = 1; kd[n++] = 0;                       /* group key number 1 */
        memcpy(kd + n, w->gtk, 16); n += 16;
        kd[n++] = 0xdd; while (n % 8) kd[n++] = 0;      /* 46 -> 48 */
        mbedtls_nist_kw_init(&kw);
        if (mbedtls_nist_kw_setkey(&kw, MBEDTLS_CIPHER_ID_AES, s->kek, 128, 1) ||
            mbedtls_nist_kw_wrap(&kw, MBEDTLS_KW_MODE_KW, kd, n, e + EAPOL_FIXED, &out, 64)) out = 0;
        mbedtls_nist_kw_free(&kw);
        mbedtls_platform_zeroize(kd, sizeof kd);
        if (!out) return;                               /* no message rather than one with a bare key; the retry timer goes on */
        kdlen = out;
    }
    e[0] = 2; e[1] = 3; e[2] = (95 + kdlen) >> 8; e[3] = 95 + kdlen;
    e[4] = 2;
    e[5] = info >> 8; e[6] = info;
    e[7] = 0; e[8] = 16;
    put64(e + 9, s->replay);
    memcpy(e + 17, s->anonce, 32);
    e[97] = kdlen >> 8; e[98] = kdlen;
    if (m3) {
        hmac_sha1(s->kck, 16, e, EAPOL_FIXED + kdlen, mic);
        memcpy(e + 81, mic, 16);
    }
    s->t_msg = now;
    data_tx(w, s, eth, 14 + EAPOL_FIXED + kdlen, 1);
}

void wpa_start(struct wl *w, struct wl_sta *s, uint32_t now)
{
    w->ops.rng(w, s->anonce, 32);
    s->wpa = WPA_M1;
    s->tries = 0;
    send_msg(w, s, 0, now);
}

static void wpa_forget(struct wl_sta *s)                /* the running handshake's secrets; the key in use stays */
{
    mbedtls_platform_zeroize(s->kck, 16); mbedtls_platform_zeroize(s->kek, 16);
    mbedtls_platform_zeroize(s->ntk, 16); mbedtls_platform_zeroize(s->anonce, 32);
}

void wpa_tick(struct wl *w, struct wl_sta *s, uint32_t now)
{
    if (s->wpa != WPA_M1 && s->wpa != WPA_M3) return;
    if ((uint32_t)(now - s->t_msg) < WL_M_RETRY_MS) return;
    if (s->tries + 1 >= WL_M_TRIES) {
        if (s->state == WL_KEYED) { s->wpa = WPA_DONE; wpa_forget(s); }       /* it keeps what it had */
        else { w->st.join_timeout++; sta_free(w, s, 1, 15); }
        return;
    }
    s->tries++;
    send_msg(w, s, s->wpa == WPA_M3, now);              /* the same random number, the next counter */
}

void wpa_rx(struct wl *w, struct wl_sta *s, const uint8_t *e, unsigned len, uint32_t now)
{
    uint8_t ptk[48], mic[20], copy[EAPOL_FIXED + 256];
    unsigned body, total, info, kdlen, i;
    uint64_t rc;

    if (len < EAPOL_FIXED || e[1] != 3) { w->st.eapol_bad++; return; }
    body = e[2] << 8 | e[3];
    total = 4 + body;
    if (body < 95 || total > len || total > sizeof copy || e[4] != 2) { w->st.eapol_bad++; return; }
    info = e[5] << 8 | e[6];
    kdlen = e[97] << 8 | e[98];
    if (EAPOL_FIXED + kdlen > total) { w->st.eapol_bad++; return; }
    /* the device's two messages: version 2, pairwise, with a check value; no ack, install, error, request, encrypted data */
    if ((info & ~0x0200u) != 0x010a) { w->st.eapol_bad++; return; }
    if (s->wpa != WPA_M1 && s->wpa != WPA_M3) { w->st.handshake_ignored++; return; }   /* done, or none running */
    rc = get64(e + 9);
    if (rc > s->replay || s->replay - rc > s->tries) { w->st.eapol_bad++; return; }    /* answers one of our messages of this round */

    memcpy(copy, e, total);
    memset(copy + 81, 0, 16);
    if (!(info & 0x0200)) {                             /* M2 */
        if (s->wpa != WPA_M1) { w->st.handshake_ignored++; return; }      /* after M2 was accepted: M3 is sent again by the timer */
        wpa_prf384(w->pmk, w->bssid, s->mac, s->anonce, e + 17, ptk);
        hmac_sha1(ptk, 16, copy, total, mic);
        if (!same(mic, e + 81, 16)) {                   /* the wrong password, or not this handshake */
            w->st.mic_wrong++;
            mbedtls_platform_zeroize(ptk, sizeof ptk);
            return;
        }
        for (i = 0; i + 2 <= kdlen; i += 2 + e[EAPOL_FIXED + i + 1]) {    /* its RSN element must be the one it associated with */
            const uint8_t *k = e + EAPOL_FIXED + i;
            if (i + 2 + k[1] > kdlen) break;
            if (k[0] == 48) {
                if (2u + k[1] == s->rsn_len && !memcmp(k, s->rsn, s->rsn_len)) goto rsn_ok;
                break;
            }
        }
        mbedtls_platform_zeroize(ptk, sizeof ptk);
        w->st.eapol_bad++;
        if (s->state != WL_KEYED) sta_free(w, s, 1, 17);
        else { s->wpa = WPA_DONE; wpa_forget(s); }
        return;
rsn_ok:
        memcpy(s->kck, ptk, 16); memcpy(s->kek, ptk + 16, 16); memcpy(s->ntk, ptk + 32, 16);
        mbedtls_platform_zeroize(ptk, sizeof ptk);
        s->wpa = WPA_M3;
        s->tries = 0;
        send_msg(w, s, 1, now);
        return;
    }
    /* M4 */
    if (s->wpa != WPA_M3) { w->st.handshake_ignored++; return; }
    hmac_sha1(s->kck, 16, copy, total, mic);
    if (!same(mic, e + 81, 16)) { w->st.mic_wrong++; return; }
    memcpy(s->tk, s->ntk, 16);                          /* the one place where a key goes into use */
    /* s->tx_pn goes on counting, also with a new key (a device's own count begins anew, so any higher number is good): frames numbered under the
     * old key may still wait in the chip and go out with the new one, and no number may be used twice with a key */
    s->hw = w->ops.key && !w->ops.key(w, s - w->sta, s->mac, s->tk);
    memset(s->rx_pn, 0, sizeof s->rx_pn);
    s->wpa = WPA_DONE;
    wpa_forget(s);
    if (s->state == WL_KEYED) w->st.rekeyed++;
    else { s->state = WL_KEYED; w->st.joined++; }
    s->nth = w->st.joined + w->st.rekeyed;
    s->t_heard = s->t_probe = now;
}
