/* radio_rtl.c -- the access point on an RTL8821CU stick (TP-Link Archer T2UB Nano): bmw-cic-mmi's USB, radio, 802.11 and WPA2 parts
 * (taken unchanged by build.sh), tied together after its cpl/src/wireless/cp_wireless.c, without CarPlay, Bluetooth and lwIP.
 * Locks: rtl_lock around everything that touches the chip but rtl8821c_tx_frame.  The receiver holds it while it hands a frame on, so
 * radio_send only queues (txq); the frames ap_mlme makes are queued again (sndq) for a thread that sends without rtl_lock.
 * SPDX-License-Identifier: GPL-3.0-only */
#include "radio.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cp_log.h"
#include "cic/usb_rtl8821cu_qnx.h"
#include "wireless/ap_mlme.h"
#include "wireless/ap_wpa2.h"
#include "wireless/rtl8821c.h"
#define TAG "radio"
#define TXN 96
#define SNDN 128
#define FRAME 2400u                                          /* rtl8821c_tx_frame's limit */
struct item { struct rtl8821c_tx_meta m; size_t len; uint8_t d[FRAME]; };
struct queue { struct item *q; unsigned head, n, size, dropped, failed, sent; int stop, running; pthread_mutex_t m; pthread_cond_t c; pthread_t t; };
static struct radio_cfg C;
static struct cp_rtl_qnx *dev;
static struct rtl_usb *usb;
static struct rtl8821c_dev rtl;
static struct ap_mlme mlme;
static int mlme_ready;
static pthread_mutex_t rtl_lock = PTHREAD_MUTEX_INITIALIZER;
static struct queue txq = {.size = TXN}, sndq = {.size = SNDN};

static uint64_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static int push(struct queue *q, const struct rtl8821c_tx_meta *m, const uint8_t *d, size_t n) {
    if (!n || n > FRAME) return -1;
    pthread_mutex_lock(&q->m);
    int full = q->stop || !q->running || q->n >= q->size;
    if (full) q->dropped++;
    else {
        struct item *it = &q->q[(q->head + q->n++) % q->size];
        if (m) it->m = *m;
        it->len = n; memcpy(it->d, d, n); pthread_cond_signal(&q->c);
    }
    pthread_mutex_unlock(&q->m);
    return full ? -1 : 0;
}
/* The slot being worked on stays counted, so push() does not write it. */
static void *worker(void *arg) {
    struct queue *q = arg;
    pthread_mutex_lock(&q->m);
    for (;;) {
        int rc;
        while (!q->n && !q->stop) pthread_cond_wait(&q->c, &q->m);
        if (q->stop) break;
        struct item *it = &q->q[q->head];
        pthread_mutex_unlock(&q->m);
        if (q == &txq) { pthread_mutex_lock(&rtl_lock); rc = ap_mlme_tx_eth(&mlme, it->d, it->len); pthread_mutex_unlock(&rtl_lock); }
        else rc = rtl8821c_tx_frame(&rtl, &it->m, it->d, it->len);
        pthread_mutex_lock(&q->m);
        q->head = (q->head + 1) % q->size; q->n--;
        if (rc) q->failed++; else q->sent++;
    }
    pthread_mutex_unlock(&q->m);
    return 0;
}
static int q_start(struct queue *q) {
    pthread_mutex_init(&q->m, 0); pthread_cond_init(&q->c, 0);
    q->head = q->n = q->dropped = q->failed = q->sent = 0; q->stop = 0;
    if (!(q->q = malloc(q->size * sizeof *q->q))) return -1;
    q->running = 1;
    if (pthread_create(&q->t, 0, worker, q)) { q->running = 0; return -1; }
    return 0;
}
static void q_stop(struct queue *q) {
    if (q->running) {
        pthread_mutex_lock(&q->m); q->stop = 1; pthread_cond_broadcast(&q->c); pthread_mutex_unlock(&q->m);
        pthread_join(q->t, 0); q->running = 0;
    }
    free(q->q); q->q = 0;
}

/* ---- ap_mlme's callbacks ---- */
static int cb_tx(void *u, const struct rtl8821c_tx_meta *m, const uint8_t *f, size_t n) { (void)u; return sndq.running ? push(&sndq, m, f, n) : rtl8821c_tx_frame(&rtl, m, f, n); }
static int cb_key(void *u, uint8_t cam, uint8_t idx, int group, const uint8_t a[6], const uint8_t k[16]) { (void)u; return rtl8821c_cam_set_key(&rtl, cam, idx, group, a, k); }
static int cb_clear(void *u, uint8_t cam) { (void)u; return rtl8821c_cam_clear_key(&rtl, cam); }
static int cb_rate(void *u, uint8_t id, uint8_t bw, int vht, int sgi) { (void)u; return rtl8821c_sta_ra_init(&rtl, id, bw, vht, sgi); }
static int cb_media(void *u, uint8_t id, int on) { (void)u; return rtl8821c_sta_media_status(&rtl, id, on); }
static void cb_eth(void *u, const uint8_t *f, size_t n) { (void)u; if (mlme.sta_authorized) C.eth(f, n); }
static void cb_random(void *u, uint8_t *o, size_t n) { (void)u; C.random(o, n); }
static void cb_in(void *u, const uint8_t mac[6]) { (void)u; LOGI(TAG, "a device joined"); C.client(mac); }
static void cb_out(void *u, const uint8_t mac[6], int why) { (void)u; (void)mac; LOGI(TAG, "the device left: %s", ap_sta_gone_text(why)); C.client(0); }
static int cb_beacon(void *u) {
    uint8_t b[320], tim = 0; size_t n = ap_mlme_build_beacon(&mlme, b, sizeof b, &tim);
    (void)u; return n ? rtl8821c_update_beacon(&rtl, b, n, tim) : -1;
}

static int cancelled(void) { return *C.stop; }
static int fail(const char *what) { LOGE(TAG, "the access point did not start: %s", what); radio_close(); return -1; }
int radio_open(const struct radio_cfg *c, uint8_t mac[6]) {
    struct ap_mlme_cfg mc; struct ap_mlme_ops ops; char path[300]; uint8_t b[320], tim = 0; size_t n;
    C = *c;
    memset(&rtl, 0, sizeof rtl); memset(&mlme, 0, sizeof mlme); mlme_ready = 0;
    if (!(dev = cp_rtl_qnx_open((int64_t)ms() + 10000, cancelled, &usb, 0))) return -1;     /* no stick: not worth a line each time */
    memset(&mc, 0, sizeof mc);
    if (ap_wpa2_pbkdf2_pmk(C.password, C.ssid, mc.pmk)) return fail("key");
    snprintf(path, sizeof path, "%s/fw", C.dir);
    char ef[300]; snprintf(ef, sizeof ef, "%s/efuse.bin", C.dir);
    if (rtl8821c_boot_dir(&rtl, usb, path, ef) || rtl8821c_radio_init(&rtl)) return fail(rtl.failed ? rtl.failed : "chip");
    static const uint8_t none[6]; memcpy(mac, rtl.efuse.mac, 6);
    if (!memcmp(mac, none, 6) || mac[0] & 1) { C.random(mac, 6); mac[0] = (mac[0] & 0xfc) | 2; }
    if (*C.stop) return fail("stopped");
    if (rtl8821c_start_ap(&rtl, mac, C.channel, C.width)) return fail("channel");
    memcpy(mc.bssid, mac, 6); snprintf(mc.ssid, sizeof mc.ssid, "%s", C.ssid); C.random(mc.gtk, sizeof mc.gtk);
    mc.channel = C.channel; mc.bw_mhz = C.width; mc.sta_idle_timeout_ms = 0x7fffffff;   /* never: a device is not thrown out for being quiet (user, 2026-12-29) */
    memset(&ops, 0, sizeof ops);
    ops.tx_80211 = cb_tx; ops.cam_set_key = cb_key; ops.cam_clear_key = cb_clear; ops.sta_ra_init = cb_rate; ops.sta_media_status = cb_media; ops.rx_eth = cb_eth;
    ops.rand_bytes = cb_random; ops.on_sta_authorized = cb_in; ops.on_sta_disconnected = cb_out; ops.beacon_changed = cb_beacon;
    ap_mlme_init(&mlme, &mc, &ops); mlme_ready = 1;
    memset(&mc, 0, sizeof mc);
    if (!(n = ap_mlme_build_beacon(&mlme, b, sizeof b, &tim)) || rtl8821c_set_beacon(&rtl, b, n, tim)) return fail("beacon");
    if (q_start(&sndq) || q_start(&txq)) return fail("memory");
    LOGI(TAG, "the Wi-Fi network is up: channel %d, %d MHz", C.channel, C.width);
    return 0;
}
void radio_send(const uint8_t *eth, size_t n) { if (txq.running) push(&txq, 0, eth, n); }
void radio_run(void) {
    uint8_t *buf = malloc(RTL8821C_RX_KEEP_MAX + RTL_USB_MAX_BULK_SZ);
    size_t keep = 0; uint64_t tick = ms(), rssi = tick, line = tick + 10000; int wait = 250; unsigned heard = 0, probes = 0, lines = 0;
    if (!buf) return;
    while (!*C.stop) {
        int got = usb->bulk_in(usb, buf + keep, RTL_USB_MAX_BULK_SZ, wait); uint64_t now = ms();
        if (got < 0) { LOGW(TAG, "the stick is gone"); break; }
        if (got > 0) {
            size_t len = keep + got, off = 0;
            while (off + RTL8821C_RX_DESC_SZ <= len) {
                struct rtl8821c_rx_info in; size_t p = 0, next = 0;
                if (rtl8821c_parse_rx_desc(buf + off, len - off, &in, &p, &next)) break;
                pthread_mutex_lock(&rtl_lock);
                if (in.is_c2h) rtl8821c_handle_c2h(&rtl, buf + off + p, in.pkt_len);
                else if (!in.crc32_err) { heard++; probes += buf[off + p] == 0x40; ap_mlme_rx_80211(&mlme, buf + off + p, in.pkt_len, &in, now); }
                pthread_mutex_unlock(&rtl_lock);
                if (!next) break;
                off += next;
            }
            keep = rtl8821c_rx_cut(buf, len, off, (size_t)got == RTL_USB_MAX_BULK_SZ);
            if (keep) memmove(buf, buf + off, keep);
        }
        pthread_mutex_lock(&rtl_lock);
        int due = ap_mlme_poll(&mlme, now);
        wait = due < 0 || due > 250 ? 250 : due < 1 ? 1 : due;
        if (now - tick >= 500) {
            tick = now; ap_mlme_tick(&mlme, now);
            if (mlme.sta_assoc && now - rssi >= 2000) { rssi = now; rtl8821c_send_rssi_monitor(&rtl, 1, mlme.last_rssi_pct); }
        }
        if (now >= line) {                                   /* every 10 s for two minutes, then once a minute */
            line = now + (++lines <= 12 ? 10000 : 60000);
            LOGI(TAG, "heard %u frames (%u of phones looking for networks), device %s, signal %u %%; to it %u sent, %u failed, %u dropped; acknowledged %u, given up %u",
                 heard, probes, mlme.sta_authorized ? "connected" : "not here", (unsigned)mlme.last_rssi_pct, sndq.sent, sndq.failed, sndq.dropped + txq.dropped, rtl.tx_stats.acked, rtl.tx_stats.failed);
        }
        pthread_mutex_unlock(&rtl_lock);
    }
    free(buf);
}
void radio_close(void) {
    q_stop(&txq); q_stop(&sndq);
    if (rtl.usb) { if (rtl.ap_running && mlme_ready) ap_mlme_deauth_sta(&mlme, 3); rtl8821c_deinit(&rtl); }
    if (mlme_ready) ap_mlme_free(&mlme);
    mlme_ready = 0;
    if (dev) cp_rtl_qnx_close(dev);
    dev = 0; usb = 0;
}
