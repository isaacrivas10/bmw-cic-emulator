/* mlme.c -- joining and leaving: beacon, probe, authentication, association, the table of WL_NSTA devices.
 * Every frame here comes from anybody in range, before any key: lengths first, then content. */
#include <string.h>
#include "wl.h"

static const uint8_t RATES[] = { 0x01, 8, 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c };   /* 6 to 54 Mbit/s; 6, 12, 24 required */
static const uint8_t BCAST[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static unsigned answers;                /* management answers since the last tick: a flood of questions gets a few */
#define ANSWERS_PER_TICK 12

unsigned wl_rsn_ie(uint8_t *out)        /* WPA2, CCMP for all, one password; nothing else is offered */
{
    static const uint8_t ie[] = { 48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 2, 0, 0 };
    memcpy(out, ie, sizeof ie);
    return sizeof ie;
}

static unsigned hdr(struct wl *w, uint8_t *o, unsigned subtype, const uint8_t *to)
{
    o[0] = subtype; o[1] = 0; o[2] = o[3] = 0;
    memcpy(o + 4, to, 6); memcpy(o + 10, w->bssid, 6); memcpy(o + 16, w->bssid, 6);
    w->seq = (w->seq + 1) & 0xfff;
    o[22] = (w->seq << 4) & 0xff; o[23] = w->seq >> 4;
    return 24;
}

unsigned mlme_beacon(struct wl *w, uint8_t *o, int probe_resp, const uint8_t *to)
{
    unsigned n = hdr(w, o, probe_resp ? 0x50 : 0x80, probe_resp ? to : BCAST);
    memset(o + n, 0, 8); n += 8;                        /* the time: the chip writes it */
    o[n++] = WL_BEACON; o[n++] = 0;
    o[n++] = 0x11; o[n++] = 0x00;                       /* an access point, with encryption */
    o[n++] = 0; o[n++] = w->ssid_len; memcpy(o + n, w->ssid, w->ssid_len); n += w->ssid_len;
    memcpy(o + n, RATES, sizeof RATES); n += sizeof RATES;
    if (!probe_resp) {                                  /* who has frames waiting */
        o[n++] = 5; o[n++] = 4; o[n++] = 0; o[n++] = 1; o[n++] = 0; o[n++] = w->tim;
    }
    n += wl_rsn_ie(o + n);
    return n;                                           /* at most 24 + 12 + 34 + 10 + 6 + 22 = 108 */
}

/* The map "who has frames waiting" in the beacon.  A phone dozes and wakes several times a second, also in the middle of Android
 * Auto, and each change costs the chip several slow steps during which nothing else passes.  So "waiting" is announced at once when
 * the first frame is kept (every knob turn waits for it), but taken out only after 5 s without need: a phone that is in use finds
 * it in every beacon and looks each time, and the beacon does not change. */
static uint8_t waiting(const struct wl *w)
{
    uint8_t tim = 0; unsigned i;
    for (i = 0; i < WL_NSTA; i++)
        if (w->sta[i].state == WL_KEYED && w->sta[i].ps && (w->sta[i].psq_n || w->sta[i].probe_pending)) tim |= 2u << i;
    return tim;
}
static void tim_set(struct wl *w, uint8_t tim)
{
    uint8_t b[128];
    w->tim = tim;
    if (w->ops.beacon) w->ops.beacon(w, b, mlme_beacon(w, b, 0, NULL));
}
void mlme_waiting(struct wl *w) { uint8_t tim = waiting(w); w->tim_used = 1; if (tim & ~w->tim) tim_set(w, tim | w->tim); }
static void tim_tick(struct wl *w, uint32_t now)
{
    uint8_t tim = waiting(w);
    if (tim & ~w->tim) tim_set(w, tim | w->tim);
    else if (tim != w->tim && !w->tim_used && (uint32_t)(now - w->t_tim) >= WL_TIM_MS) tim_set(w, tim);
    if (tim == w->tim || w->tim_used) w->t_tim = now;
    w->tim_used = 0;
}

struct wl_sta *sta_find(struct wl *w, const uint8_t *mac)
{
    unsigned i;
    for (i = 0; i < WL_NSTA; i++)
        if (w->sta[i].state != WL_FREE && !memcmp(w->sta[i].mac, mac, 6)) return &w->sta[i];
    return NULL;
}

static void send_reason(struct wl *w, unsigned subtype, const uint8_t *to, unsigned reason)
{
    uint8_t b[26];
    unsigned n = hdr(w, b, subtype, to);
    b[n++] = reason; b[n++] = 0;
    w->ops.air(w, b, n, 0);
}

void sta_free(struct wl *w, struct wl_sta *s, int tell, unsigned reason)
{
    if (s->state == WL_FREE) return;
    if (tell) send_reason(w, 0xc0, s->mac, reason);
    if (s->hw) {                                        /* frames for it may still wait in the chip: they go out with a key nobody has, never without one */
        uint8_t k[16];
        w->ops.rng(w, k, 16); w->ops.key(w, s - w->sta, s->mac, k);
    }
    gate6_left(w, s - w->sta);
    memset(s, 0, sizeof *s);                            /* keys included */
}

static void sta_begin(struct wl_sta *s, const uint8_t *mac, uint32_t now)
{
    memset(s, 0, sizeof *s);
    memcpy(s->mac, mac, 6);
    s->state = WL_AUTH;
    s->t_join = s->t_heard = s->t_probe = now;
}

/* a place for a device that wants in: its own, a free one, or one whose device has been asked and not heard for
 * WL_REUSE_MS.  Never one of a device that answers. */
static struct wl_sta *sta_place(struct wl *w, const uint8_t *mac, uint32_t now)
{
    struct wl_sta *s = sta_find(w, mac), *old = NULL;
    unsigned i;

    if (s) return s;
    for (i = 0; i < WL_NSTA; i++)
        if (w->sta[i].state == WL_FREE) return &w->sta[i];
    for (i = 0; i < WL_NSTA; i++) {
        s = &w->sta[i];
        if (s->state != WL_KEYED) continue;             /* one still joining gives its place back by itself, in WL_JOIN_MS */
        if ((uint32_t)(now - s->t_heard) < WL_REUSE_MS) continue;
        if ((uint32_t)(s->t_probe - s->t_heard) == 0 || (uint32_t)(s->t_probe - s->t_heard) > 0x7fffffffu) continue;   /* not asked since */
        if (!old || (uint32_t)(now - s->t_heard) > (uint32_t)(now - old->t_heard)) old = s;
    }
    if (old) {
        w->st.reused++;
        sta_free(w, old, 1, 4);                         /* "left for being inactive", should it still listen */
    }
    return old;
}

/* the RSN element of an association request: 0 if it is exactly what we offer, else the status to answer */
static unsigned rsn_check(const uint8_t *ie, unsigned len)
{
    static const uint8_t ccmp[4] = { 0x00, 0x0f, 0xac, 4 }, psk[4] = { 0x00, 0x0f, 0xac, 2 };

    if (len < 18 || len > 40) return 40;                /* version, group, one pairwise, one key management at least */
    if (ie[0] != 1 || ie[1] != 0) return 44;
    if (memcmp(ie + 2, ccmp, 4)) return 41;
    if (ie[6] != 1 || ie[7] != 0 || memcmp(ie + 8, ccmp, 4)) return 42;
    if (ie[12] != 1 || ie[13] != 0 || memcmp(ie + 14, psk, 4)) return 43;
    if (len >= 20 && (ie[18] & 0x40)) return 31;        /* it demands protected management frames: we have none */
    return 0;
}

static void assoc_resp(struct wl *w, int re, const uint8_t *to, unsigned status, unsigned aid)
{
    uint8_t b[64];
    unsigned n = hdr(w, b, re ? 0x30 : 0x10, to);
    b[n++] = 0x11; b[n++] = 0;
    b[n++] = status; b[n++] = 0;
    b[n++] = aid; b[n++] = 0xc0;
    memcpy(b + n, RATES, sizeof RATES); n += sizeof RATES;
    w->ops.air(w, b, n, 0);
}

void mlme_rx(struct wl *w, const uint8_t *f, unsigned len, uint32_t now)
{
    unsigned sub = f[0] & 0xf0, i, status;
    const uint8_t *sa = f + 10, *body = f + 24, *ie, *rsn = NULL;
    unsigned blen = len - 24, rsn_len = 0, ssid_ok = 0;
    struct wl_sta *s;
    uint8_t b[128];

    /* the caller checked: len >= 24, the sender is one device's address and not ours */
    if (f[1] & 0x40) return;                            /* an encrypted management frame: we never agreed to those */
    if (sub == 0x40) {                                  /* probe request: to us or to all, for our name or for any */
        if (memcmp(f + 4, w->bssid, 6) && memcmp(f + 4, BCAST, 6)) return;
        if (memcmp(f + 16, w->bssid, 6) && memcmp(f + 16, BCAST, 6)) return;
        for (i = 0; i + 2 <= blen; i += 2 + body[i + 1]) {
            if (i + 2 + body[i + 1] > blen) return;
            if (body[i] == 0) {
                if (body[i + 1] == 0 || (body[i + 1] == w->ssid_len && !memcmp(body + i + 2, w->ssid, w->ssid_len))) ssid_ok = 1;
                break;
            }
        }
        if (!ssid_ok || answers >= ANSWERS_PER_TICK) return;
        answers++;
        w->st.probes_answered++;
        w->ops.air(w, b, mlme_beacon(w, b, 1, sa), 0);
        return;
    }
    if (memcmp(f + 4, w->bssid, 6) || memcmp(f + 16, w->bssid, 6)) { w->st.rx_notours++; return; }

    switch (sub) {
    case 0xb0:                                          /* authentication: the open kind, first message */
        if (blen < 6) { w->st.rx_mgmt_bad++; return; }
        if (answers >= ANSWERS_PER_TICK) return;
        answers++;
        status = 0;
        if (body[0] != 0 || body[1] != 0) status = 13;
        else if (body[2] != 1 || body[3] != 0) status = 14;
        else if (!(s = sta_place(w, sa, now))) { status = 17; w->st.refused_full++; }
        else if (s->state != WL_KEYED) sta_begin(s, sa, now);
        /* A device that has its keys and authenticates again gets "yes" and keeps everything: anybody can send this
         * frame with its address.  Only a finished new handshake (wpa.c) replaces its keys. */
        i = hdr(w, b, 0xb0, sa);
        b[i++] = 0; b[i++] = 0; b[i++] = 2; b[i++] = 0; b[i++] = status; b[i++] = 0;
        w->ops.air(w, b, i, 0);
        return;
    case 0x00: case 0x20: {                             /* association, or again */
        unsigned fixed = sub == 0x20 ? 10 : 4;
        if (blen < fixed) { w->st.rx_mgmt_bad++; return; }
        if (answers >= ANSWERS_PER_TICK) return;
        answers++;
        if (!(s = sta_find(w, sa))) { send_reason(w, 0xc0, sa, 6); return; }      /* not authenticated */
        s->t_heard = now;
        ie = body + fixed; blen -= fixed;
        for (i = 0; i + 2 <= blen; i += 2 + ie[i + 1]) {
            if (i + 2 + ie[i + 1] > blen) { w->st.rx_mgmt_bad++; return; }
            if (ie[i] == 0 && ie[i + 1] == w->ssid_len && !memcmp(ie + i + 2, w->ssid, w->ssid_len)) ssid_ok = 1;
            if (ie[i] == 48 && !rsn) { rsn = ie + i + 2; rsn_len = ie[i + 1]; }
        }
        status = !ssid_ok ? 1 : !rsn ? 40 : rsn_check(rsn, rsn_len);
        if (status) {
            assoc_resp(w, sub == 0x20, sa, status, 0);
            if (s->state != WL_KEYED) sta_free(w, s, 0, 0);
            return;
        }
        /* A device that has its keys and associates again (it lost them, or somebody pretends): a new handshake is
         * offered and the old keys stay in use until it is finished with the right password. */
        if (s->state != WL_KEYED) s->state = WL_ASSOC;
        s->rsn[0] = 48; s->rsn[1] = rsn_len; memcpy(s->rsn + 2, rsn, rsn_len); s->rsn_len = 2 + rsn_len;
        assoc_resp(w, sub == 0x20, sa, 0, wl_sta_idx(w, s) + 1);
        wpa_start(w, s, now);
        return;
    }
    case 0xa0: case 0xc0:                               /* it says goodbye */
        if (blen < 2) { w->st.rx_mgmt_bad++; return; }
        /* One that is still joining gives its place back.  One with keys keeps it: this frame is not protected, anybody
         * can send it.  If the device really left, its place is reused by the WL_REUSE_MS rule; if it comes back, it joins again. */
        if ((s = sta_find(w, sa)) && s->state != WL_KEYED) { w->st.left++; sta_free(w, s, 0, 0); }
        else if (s) w->st.bye_ignored++;
        return;
    }
}

/* data from an address that has no place here (we started again, or it never joined): tell it, so that it joins anew */
void mlme_stranger(struct wl *w, const uint8_t *mac)
{
    if (answers >= ANSWERS_PER_TICK) return;
    answers++;
    send_reason(w, 0xc0, mac, 7);
}

void mlme_tick(struct wl *w, uint32_t now)
{
    unsigned i;

    answers = 0;
    for (i = 0; i < WL_NSTA; i++) {
        struct wl_sta *s = &w->sta[i];
        if (s->state == WL_FREE) continue;
        if (s->state != WL_KEYED) {
            if ((uint32_t)(now - s->t_join) >= WL_JOIN_MS) { w->st.join_timeout++; sta_free(w, s, 1, 15); continue; }
            if (s->state == WL_ASSOC) wpa_tick(w, s, now);
            continue;
        }
        wpa_tick(w, s, now);                            /* a new handshake of a keyed device, if one is running */
        /* keyed: never dropped by a timer.  One that is quiet is asked, so that we know whether its place could be
         * given away if a fifth device ever wants in. */
        if ((uint32_t)(now - s->t_heard) >= WL_PROBE_MS && (uint32_t)(now - s->t_probe) >= WL_PROBE_MS) {
            s->t_probe = now;
            if (s->ps) s->probe_pending = 1;
            else data_null(w, s);
        }
    }
    tim_tick(w, now);
}
