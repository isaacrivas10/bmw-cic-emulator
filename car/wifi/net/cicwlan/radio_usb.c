/* radio_usb.c -- the stick on QNX: libusbdi (BMW's io-usb) below, chip.c above.
 *
 * libusbdi calls us from its own thread: when the stick is plugged in or pulled out, and when a transfer is done.
 * The functions for the stick and for receiving only note the fact in a small queue and send a pulse; the ones for
 * sending only note that a transfer is back.  Attaching, every register access, every transfer we start: main thread only.
 * Every transfer we wait for has a time limit.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include <sys/usbdi.h>
#include "radio.h"
#include "chip.h"

#define RX_N        8
/* 16 KB at most: a larger transfer is split into two parts for the USB controller.  A received frame ends the first part
 * and we get it, but the second part stays with the controller and takes the next frame, which we never see.  With
 * 32 KB every second frame was lost (2026-12-30, recording of the USB traffic against our own log). */
#define RX_SIZE     16384
#define CTL_MS      500
#define OUT_MS      500
#define TX_N        8                       /* bundles of data frames; */
#define TX_KEEP     4                       /*   this many are kept free for frames of our own (login, DHCP, what waited for a sleeper) */
#define TX_BUSY     2                       /* with this many on their way a bundle that is not full waits for more frames */
#define TX_MS       5000                    /* a device out of range is tried many times: the chip may be full for a while */
#define RETRY_TICKS 50                      /* 5 s before a failed start is tried again; doubled each time up to 80 s */

enum { EV_INSERT = 1, EV_REMOVE, EV_RX };
struct ev { uint8_t what, n; uint16_t gen; uint32_t len; };
struct slot { struct usbd_urb *urb, *urb_end; struct chip_bundle b; int pending; };        /* pending: transfers not back yet */

static struct {
    int coid;
    struct usbd_connection *conn;
    pthread_mutex_t mu;                     /* guards q, qn and inst_new only */
    struct ev q[16]; unsigned qn;
    usbd_device_instance_t inst_new;
    pthread_mutex_t out_mu;                 /* guards out_busy, out_ok, tx_failed, tx_tell, tx[].pending only */
    pthread_cond_t out_cv;
    int out_busy, out_ok;
    struct slot tx[TX_N];                   /* .pending is guarded by out_mu; the rest is the main thread's while pending is 0 */
    int tx_failed, tx_tell;                 /* a transfer failed; the main thread wants a pulse when one is back */
    /* main thread only from here */
    usbd_device_instance_t inst;
    int present, attached, up, broken;
    unsigned gen;                           /* counts the attachments: a receive event of an earlier one is ignored */
    struct usbd_device *dev;
    struct usbd_pipe *ctl, *in, *out[CHIP_EP_MAX];
    unsigned nout, maxpkt;
    struct usbd_urb *urb_ctl, *urb_out, *urb_in[RX_N];
    uint8_t *buf_ctl, *buf_out, *buf_in[RX_N];
    int in_flight[RX_N];
    int no_usb;                             /* io-usb gave no memory: not asked again */
    unsigned look;
    unsigned retry_in, retry_wait, rx_errors, rx_transfers, rx_frames, rx_other, rx_ms_max, rx_len_max, tx_transfers, tx_frames, tx_full;
    uint8_t bcn[160]; unsigned bcn_len, bcn_n, bcn_late; int bcn_again;     /* the beacon; changes and failed tries since the last report; to be tried again in so many ticks */
    unsigned rx_opened, rx_closed;          /* encrypted frames that the chip decrypted; that it passed on as they were */
    unsigned rx_big, rx_again, rx_rate[9];  /* large data frames received; repeated ones; by rate 6 ... 54 Mbit/s, other */
    int cur;                                /* the bundle being filled, -1 = none */
    struct chip chip;
} R = { .mu = PTHREAD_MUTEX_INITIALIZER, .out_mu = PTHREAD_MUTEX_INITIALIZER, .cur = -1 };

static void post(unsigned what, unsigned n, unsigned gen, uint32_t len)        /* any thread */
{
    pthread_mutex_lock(&R.mu);
    if (R.qn < 16) { R.q[R.qn].what = what; R.q[R.qn].n = n; R.q[R.qn].gen = gen; R.q[R.qn].len = len; R.qn++; }
    pthread_mutex_unlock(&R.mu);
    MsgSendPulse(R.coid, -1, PULSE_RADIO, 0);
}

/* ---- libusbdi's thread ---- */
static int ours(usbd_device_instance_t *i) { return i->ident.vendor == 0x0bda && i->ident.device == 0xc820; }

static void on_insert(struct usbd_connection *conn, usbd_device_instance_t *inst)
{
    if (!ours(inst)) return;
    pthread_mutex_lock(&R.mu); R.inst_new = *inst; pthread_mutex_unlock(&R.mu);
    post(EV_INSERT, 0, 0, 0);
}
static void on_remove(struct usbd_connection *conn, usbd_device_instance_t *inst)
{
    if (ours(inst)) post(EV_REMOVE, inst->devno, 0, 0);
}
static void on_rx(struct usbd_urb *urb, struct usbd_pipe *pipe, void *handle)
{
    uint32_t status = 0, len = 0;
    usbd_urb_status(urb, &status, &len);
    post(EV_RX, (uintptr_t)handle & 0xff, (uintptr_t)handle >> 8, (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP ? len : 0xffffffffu);
}

static void on_out(struct usbd_urb *urb, struct usbd_pipe *pipe, void *handle)
{
    uint32_t status = 0, len = 0;
    usbd_urb_status(urb, &status, &len);
    pthread_mutex_lock(&R.out_mu);
    R.out_busy = 0;
    R.out_ok = (status & USBD_URB_STATUS_MASK) == USBD_STATUS_CMP;
    pthread_cond_signal(&R.out_cv);
    pthread_mutex_unlock(&R.out_mu);
}

static void on_data(struct usbd_urb *urb, struct usbd_pipe *pipe, void *handle)
{
    uint32_t status = 0, len = 0;
    int tell;
    usbd_urb_status(urb, &status, &len);
    pthread_mutex_lock(&R.out_mu);
    R.tx[(uintptr_t)handle].pending--;
    if ((status & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP) R.tx_failed = 1;
    tell = R.tx_tell || R.tx_failed; R.tx_tell = 0;
    pthread_cond_signal(&R.out_cv);
    pthread_mutex_unlock(&R.out_mu);
    if (tell) MsgSendPulse(R.coid, -1, PULSE_RADIO, 0);
}

/* ---- main thread ---- */
static unsigned tx_busy_locked(void) { unsigned i, n = 0; for (i = 0; i < TX_N; i++) n += R.tx[i].pending > 0; return n; }

static int tx_submit(void)                  /* the bundle being filled goes out; does not wait */
{
    struct slot *s = &R.tx[R.cur];
    void *h = (void *)(uintptr_t)R.cur;
    unsigned len = chip_bundle_end(&s->b);
    int end = R.maxpkt && len % R.maxpkt == 0;          /* then an empty transfer tells the chip "that was all" */

    R.tx_transfers++; R.tx_frames += s->b.n;
    R.cur = -1;
    s->b.len = s->b.n = 0;
    pthread_mutex_lock(&R.out_mu); s->pending = 1 + end; pthread_mutex_unlock(&R.out_mu);
    usbd_setup_bulk(s->urb, URB_DIR_OUT, s->b.buf, len);
    if (usbd_io(s->urb, R.out[R.chip.ep_data], on_data, h, TX_MS) != EOK) {
        pthread_mutex_lock(&R.out_mu); s->pending = 0; pthread_mutex_unlock(&R.out_mu);
        return -1;
    }
    if (end) {
        usbd_setup_bulk(s->urb_end, URB_DIR_OUT, s->b.buf, 0);
        if (usbd_io(s->urb_end, R.out[R.chip.ep_data], on_data, h, TX_MS) != EOK) {
            pthread_mutex_lock(&R.out_mu); s->pending--; pthread_mutex_unlock(&R.out_mu);
            return -1;
        }
    }
    return 0;
}

static void tx_drain(void)                  /* the transfers were aborted: until all are back, half a second at most */
{
    struct timespec t;
    unsigned left;

    clock_gettime(CLOCK_MONOTONIC, &t);
    if ((t.tv_nsec += 500000000) >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    pthread_mutex_lock(&R.out_mu);
    while (tx_busy_locked() && pthread_cond_timedwait(&R.out_cv, &R.out_mu, &t) == EOK) ;
    left = tx_busy_locked();
    R.tx_failed = R.tx_tell = 0;
    pthread_mutex_unlock(&R.out_mu);
    if (left) app_log("stick: %u transfers did not come back; their buffers stay unused", left);
    if (R.cur >= 0) { R.tx[R.cur].b.len = R.tx[R.cur].b.n = 0; R.cur = -1; }
}

static int out_wait(unsigned ms)            /* until the stick has taken the transfer; 0 = not within ms */
{
    struct timespec t;
    int done;

    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += ms / 1000; t.tv_nsec += (ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    pthread_mutex_lock(&R.out_mu);
    while (R.out_busy && pthread_cond_timedwait(&R.out_cv, &R.out_mu, &t) == EOK) ;
    done = !R.out_busy;
    pthread_mutex_unlock(&R.out_mu);
    return done;
}

static int io_ctl(void *x, int in, unsigned addr, uint8_t *b, unsigned len)
{
    int r;
    app_beat();
    if (!R.attached || len > 8) return -1;
    if (!in) memcpy(R.buf_ctl, b, len);
    usbd_setup_vendor(R.urb_ctl, in ? URB_DIR_IN : URB_DIR_OUT, 0x05, in ? 0xc0 : 0x40, addr, 0, R.buf_ctl, len);
    r = usbd_io(R.urb_ctl, R.ctl, NULL, NULL, CTL_MS);
    if (r != EOK) return -1;
    if (in) memcpy(b, R.buf_ctl, len);
    return 0;
}
static int io_out(void *x, unsigned ep, const uint8_t *b, unsigned len)
{
    int busy;

    if (!R.attached || ep >= R.nout || len > 8192) return -1;
    pthread_mutex_lock(&R.out_mu); busy = R.out_busy; R.out_busy = 1; R.out_ok = 0; pthread_mutex_unlock(&R.out_mu);
    if (busy) return -1;                    /* one that never came back still owns the buffer: not touched again */
    if (len) memcpy(R.buf_out, b, len);
    usbd_setup_bulk(R.urb_out, URB_DIR_OUT, R.buf_out, len);
    /* With a function to call, always: without one, usbd_io() came back from an OUT transfer before the stick had taken
     * the data, and the next one overwrote it in the buffer.  The firmware never got its first message that way
     * (seen in a recording of the USB traffic, 2026-12-30). */
    if (usbd_io(R.urb_out, R.out[ep], on_out, NULL, OUT_MS) != EOK) {
        pthread_mutex_lock(&R.out_mu); R.out_busy = 0; pthread_mutex_unlock(&R.out_mu);
        return -1;
    }
    if (!out_wait(OUT_MS + 200)) { usbd_abort_pipe(R.out[ep]); out_wait(OUT_MS); return -1; }
    return R.out_ok ? 0 : -1;
}
static void io_sleep(void *x, unsigned n) { delay(n); }
static void io_log(void *x, const char *t) { app_log("%s", t); }

static void connect_usb(void);

static void rx_submit(unsigned n)
{
    if (!R.attached || R.in_flight[n]) return;
    usbd_setup_bulk(R.urb_in[n], URB_DIR_IN | URB_SHORT_XFER_OK, R.buf_in[n], RX_SIZE);
    if (usbd_io(R.urb_in[n], R.in, on_rx, (void *)(uintptr_t)(n | (R.gen & 0xffff) << 8), USBD_TIME_INFINITY) == EOK) R.in_flight[n] = 1;
}

static void detach(void)
{
    unsigned i;

    if (R.up) { R.up = 0; app_radio_down(); }
    if (!R.attached) return;
    R.attached = 0;
    R.gen++;
    R.broken = 0;
    if (R.in) usbd_abort_pipe(R.in);        /* the receive transfers come back as failed; their events carry the old count */
    memset(R.in_flight, 0, sizeof R.in_flight);
    if (R.nout > R.chip.ep_data && R.out[R.chip.ep_data]) usbd_abort_pipe(R.out[R.chip.ep_data]);
    tx_drain();
    if (R.in) usbd_close_pipe(R.in);
    for (i = 0; i < R.nout; i++) if (R.out[i]) usbd_close_pipe(R.out[i]);
    if (R.ctl) usbd_close_pipe(R.ctl);
    R.in = R.ctl = NULL; memset(R.out, 0, sizeof R.out); R.nout = 0;
    if (R.dev) usbd_detach(R.dev);
    R.dev = NULL;
}

static int attach(void)
{
    struct usbd_desc_node *inode, *enode;
    usbd_interface_descriptor_t *id;
    usbd_endpoint_descriptor_t *ed;
    unsigned i;
    int e;

    if ((e = usbd_attach(R.conn, &R.inst, 0, &R.dev)) != EOK) { app_log("stick: attach failed (%d)", e); R.dev = NULL; return -1; }
    R.attached = 1;
    if (usbd_open_pipe(R.dev, (usbd_descriptors_t *)usbd_device_descriptor(R.dev, &inode), &R.ctl) != EOK) goto bad;
    id = usbd_interface_descriptor(R.dev, R.inst.config, R.inst.iface, R.inst.alternate, &inode);
    if (!id) goto bad;
    for (i = 0; i < 16 && (ed = (usbd_endpoint_descriptor_t *)usbd_parse_descriptors(R.dev, inode, USB_DESC_ENDPOINT, i, &enode)); i++) {
        if ((ed->bmAttributes & 3) != 2) continue;      /* bulk only */
        if (ed->bEndpointAddress & 0x80) {
            if (!R.in && usbd_open_pipe(R.dev, (usbd_descriptors_t *)ed, &R.in) != EOK) goto bad;
        } else if (R.nout < CHIP_EP_MAX) {
            if (usbd_open_pipe(R.dev, (usbd_descriptors_t *)ed, &R.out[R.nout]) != EOK) goto bad;
            R.nout++;
            R.maxpkt = ed->wMaxPacketSize & 0x7ff;
        }
    }
    if (!R.in || R.nout < 2) { app_log("stick: interface %u has %u OUT endpoints and %s IN", (unsigned)R.inst.iface, R.nout, R.in ? "one" : "no"); goto bad; }
    return 0;
bad:
    app_log("stick: cannot use it as found");
    detach();
    return -1;
}

static void start(void)
{
    struct chip_io io = { NULL, io_ctl, io_out, io_sleep, io_log, 0, 0 };
    unsigned fwlen, i;
    const uint8_t *fw = app_firmware(&fwlen);
    struct timespec t0, t1;

    R.retry_in = 0;
    if (!R.present || R.attached) return;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    if (attach()) goto again;
    io.nout = R.nout; io.maxpkt = R.maxpkt;
    app_log("stick: found, %u OUT endpoints of %u bytes; starting it", R.nout, R.maxpkt);
    if (chip_start(&R.chip, &io, fw, fwlen, app_mac(), app_channel())) {
        app_log("stick: start failed: %s", chip_error());
        chip_stop(&R.chip);
        detach();
        goto again;
    }
    for (i = 0; i < RX_N; i++) rx_submit(i);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    app_log("stick: radio ready after %ld ms", (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000));
    R.up = 1;
    R.retry_wait = 0; R.bcn_again = 0;
    app_radio_up();
    return;
again:
    R.retry_wait = R.retry_wait ? (R.retry_wait < 800 ? R.retry_wait * 2 : 800) : RETRY_TICKS;
    R.retry_in = R.retry_wait;
}

static void failed(const char *why)
{
    app_log("stick: %s; radio off, trying again in %u s", why, (R.retry_wait ? R.retry_wait * 2 : RETRY_TICKS) / 10);
    if (R.attached) chip_stop(&R.chip);
    detach();
    R.retry_wait = R.retry_wait ? (R.retry_wait < 800 ? R.retry_wait * 2 : 800) : RETRY_TICKS;
    R.retry_in = R.retry_wait;
}

void radio_pulse(int value)
{
    struct ev e;
    usbd_device_instance_t inst;
    const uint8_t *f;
    unsigned off, at, flen, ms;
    struct timespec t0, t1;
    int r, guard;

    for (;;) {
        pthread_mutex_lock(&R.mu);
        if (!R.qn) { pthread_mutex_unlock(&R.mu); return; }
        e = R.q[0]; R.qn--; memmove(R.q, R.q + 1, R.qn * sizeof e);
        inst = R.inst_new;
        pthread_mutex_unlock(&R.mu);
        switch (e.what) {
        case EV_INSERT:
            if (R.present) break;           /* we have it already */
            R.inst = inst; R.present = 1; R.retry_wait = 0;
            start();
            break;
        case EV_REMOVE:
            if (!R.present || e.n != R.inst.devno) break;
            app_log("stick: removed");
            R.present = 0; R.retry_in = 0;
            detach();
            break;
        case EV_RX:
            if (!R.attached || e.n >= RX_N || e.gen != (R.gen & 0xffff)) break;
            R.in_flight[e.n] = 0;
            if (e.len == 0xffffffffu) { if (++R.rx_errors >= 8) { R.rx_errors = 0; R.broken = 1; } else rx_submit(e.n); break; }
            R.rx_errors = 0;
            R.rx_transfers++;
            if (e.len > R.rx_len_max) R.rx_len_max = e.len;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            if (e.len <= RX_SIZE && R.up)
                for (off = 0, guard = 0; guard < 64 && (at = off, r = chip_rx_next(R.buf_in[e.n], e.len, &off, &f, &flen)) >= 0; guard++) {
                    if (r == 4) { R.chip.bad_seal++; continue; }            /* forged: goes no further */
                    if (r == 1 || r == 3) {
                        if (flen > 1000) {
                            unsigned rate = R.buf_in[e.n][at + 12] & 0x7f;
                            R.rx_big++; R.rx_again += (f[1] & 0x08) != 0; R.rx_rate[rate >= 4 && rate < 12 ? rate - 4 : 8]++;
                        }
                        R.rx_frames++; if (r == 3) R.rx_opened++; else if ((f[0] & 0x0c) == 0x08 && (f[1] & 0x40)) R.rx_closed++;
                        app_rx(f, flen, r == 3);
                    } else { R.rx_other++; if (r == 2) chip_message(&R.chip, f, flen); }
                }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            ms = (unsigned)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
            if (ms > R.rx_ms_max) R.rx_ms_max = ms;
            rx_submit(e.n);
            break;
        }
    }
}

void radio_tick(void)
{
    int bad;

    if (!R.conn) { if (!R.no_usb && ++R.look % 20 == 0) connect_usb(); return; }
    pthread_mutex_lock(&R.out_mu); bad = R.tx_failed; pthread_mutex_unlock(&R.out_mu);
    if (bad && R.up) R.broken = 1;
    /* a failure is only noted where it happens (that can be deep inside the access point's code); acted on here */
    if (R.up && !R.broken && R.bcn_again && --R.bcn_again == 0) radio_beacon(R.bcn, R.bcn_len);
    if (R.broken) failed("the stick stopped answering");
    if (R.retry_in && --R.retry_in == 0) start();
}

int radio_key(unsigned nr, const uint8_t mac[6], const uint8_t tk[16])
{
    if (!R.up || R.broken) return -1;
    if (chip_key(&R.chip, nr, mac, tk)) { R.broken = 1; return -1; }
    return 0;
}

int radio_tx(const uint8_t *frame, unsigned len, int seal)
{
    if (!R.up || R.broken) return -1;
    if (!chip_is_data(frame)) {
        if (chip_tx(&R.chip, frame, len)) { R.broken = 1; return -1; }
        return 0;
    }
    for (;;) {
        if (R.cur < 0) {                    /* a free bundle */
            int i;
            pthread_mutex_lock(&R.out_mu);
            for (i = 0; i < TX_N && R.tx[i].pending; i++) ;
            pthread_mutex_unlock(&R.out_mu);
            if (i == TX_N) { R.tx_full++; return -1; }  /* like any network that is full: this frame is lost */
            R.cur = i;
        }
        if (!chip_bundle_add(&R.tx[R.cur].b, frame, len, seal)) break;
        if (!R.tx[R.cur].b.n) return -1;    /* a length we never send */
        if (tx_submit()) { R.broken = 1; return -1; }
    }
    if (R.tx[R.cur].b.n == CHIP_BUNDLE_MAX && tx_submit()) { R.broken = 1; return -1; }
    return 0;
}

/* A bundle that is not full goes out at once while the stick has little to do, else when a transfer is back: so it
 * fills up by itself under load, and nothing waits when there is none. */
void radio_flush(void)
{
    int busy;

    if (R.cur < 0 || !R.tx[R.cur].b.n || !R.up || R.broken) return;
    pthread_mutex_lock(&R.out_mu);
    if ((busy = tx_busy_locked() >= TX_BUSY)) R.tx_tell = 1;
    pthread_mutex_unlock(&R.out_mu);
    if (!busy && tx_submit()) R.broken = 1;
}

int radio_room(void)
{
    int room;

    if (!R.up || R.broken) return 1;        /* the frames are dropped then, not kept */
    pthread_mutex_lock(&R.out_mu);
    if (!(room = TX_N - tx_busy_locked() > TX_KEEP)) R.tx_tell = 1;
    pthread_mutex_unlock(&R.out_mu);
    return room;
}

int radio_beacon(const uint8_t *frame, unsigned len)
{
    if (!R.up || R.broken) return -1;
    if (len > sizeof R.bcn) return -1;
    if (frame != R.bcn) { memcpy(R.bcn, frame, len); R.bcn_len = len; R.bcn_n++; }
    R.bcn_again = 0;
    switch (chip_beacon(&R.chip, R.bcn, len)) {
    case 0: return 0;
    case 1:                                 /* the radio goes on with the one before: nobody loses the connection over this */
        if (!R.bcn_late++) app_log("stick: it did not take a new beacon, tried again");
        R.bcn_again = R.bcn_late < 5 ? 2 : 10;
        return 0;
    }
    R.broken = 1;
    return -1;
}

/* At boot we can be there long before io-usb: looked for every 2 s, for as long as it takes. */
static void connect_usb(void)
{
    static usbd_device_ident_t ident = { 0x0bda, 0xc820, 0xff, 0xff, 0xff };    /* the stick's Wi-Fi interface, not its Bluetooth ones */
    static usbd_funcs_t funcs = { _USBDI_NFUNCS, on_insert, on_remove, NULL };
    usbd_connect_parm_t parm;
    unsigned i;
    int e;

    if (access("/dev/io-usb/io-usb", F_OK)) return;
    memset(&parm, 0, sizeof parm);
    parm.vusb = USB_VERSION; parm.vusbd = USBD_VERSION;
    parm.ident = &ident; parm.funcs = &funcs;
    parm.connect_wait = 1;
    parm.evtprio = 9;
    if ((e = usbd_connect(&parm, &R.conn)) != EOK) { R.conn = NULL; app_log("no connection to io-usb (%d)", e); return; }
    /* transfer blocks and buffers: once, for every attachment (libusbdi may still look at one after the stick is gone) */
    R.urb_ctl = usbd_alloc_urb(NULL); R.urb_out = usbd_alloc_urb(NULL);
    R.buf_ctl = usbd_alloc(64); R.buf_out = usbd_alloc(8192);
    for (i = 0; i < RX_N; i++) { R.urb_in[i] = usbd_alloc_urb(NULL); R.buf_in[i] = usbd_alloc(RX_SIZE); if (!R.urb_in[i] || !R.buf_in[i]) e = -1; }
    for (i = 0; i < TX_N; i++) {
        R.tx[i].urb = usbd_alloc_urb(NULL); R.tx[i].urb_end = usbd_alloc_urb(NULL); R.tx[i].b.buf = usbd_alloc(CHIP_BUNDLE_SIZE);
        if (!R.tx[i].urb || !R.tx[i].urb_end || !R.tx[i].b.buf) e = -1;
    }
    if (e || !R.urb_ctl || !R.urb_out || !R.buf_ctl || !R.buf_out) { app_log("no memory from io-usb"); usbd_disconnect(R.conn); R.conn = NULL; R.no_usb = 1; return; }
    app_log("waiting for the stick");
}

int radio_setup(int coid)
{
    pthread_condattr_t ca;

    pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);     /* the car sets its clock while running */
    pthread_cond_init(&R.out_cv, &ca);
    R.coid = coid;
    connect_usb();
    if (!R.conn) app_log("waiting for the CIC's USB");
    return 0;
}

void radio_shutdown(void)
{
    R.present = 0;
    if (R.attached) chip_stop(&R.chip);
    detach();
    if (R.conn) usbd_disconnect(R.conn);
    R.conn = NULL;
}

void radio_report(char *out, unsigned size)
{
    struct chip *c = &R.chip;
    snprintf(out, size, "to the devices: %u.%02u repeats per frame, %u of %u lost, %u dropped; from them: %u of %u repeated; %u opened by the stick, %u not, %u forged; %u beacon changes, %u not taken at once",
             c->rpt.n ? c->rpt.repeats / c->rpt.n : 0, c->rpt.n ? c->rpt.repeats * 100 / c->rpt.n % 100 : 0, c->rpt.lost, c->rpt.n, R.tx_full, R.rx_again, R.rx_big, R.rx_opened, R.rx_closed, c->bad_seal, R.bcn_n, R.bcn_late);
    R.rx_opened = R.rx_closed = c->bad_seal = 0;
    memset(&c->rpt, 0, sizeof c->rpt);
    R.rx_big = R.rx_again = R.tx_full = R.bcn_n = R.bcn_late = 0; memset(R.rx_rate, 0, sizeof R.rx_rate);
}

void radio_debug(void)
{
    app_log("stick: present %d, attached %d, up %d; receive transfers %u with %u frames and %u other units; longest handling of one, answers included: %u ms, largest %u bytes",
            R.present, R.attached, R.up, R.rx_transfers, R.rx_frames, R.rx_other, R.rx_ms_max, R.rx_len_max);
    app_log("stick: sent %u data frames in %u transfers, dropped %u because it was busy", R.tx_frames, R.tx_transfers, R.tx_full);
    app_log("stick: received %u large data frames, %u of them repeats; at 6/9/12/18/24/36/48/54 Mbit/s: %u/%u/%u/%u/%u/%u/%u/%u, other %u", R.rx_big, R.rx_again, R.rx_rate[0],
            R.rx_rate[1], R.rx_rate[2], R.rx_rate[3], R.rx_rate[4], R.rx_rate[5], R.rx_rate[6], R.rx_rate[7], R.rx_rate[8]);
    if (R.up && !R.broken) chip_debug(&R.chip);
}
