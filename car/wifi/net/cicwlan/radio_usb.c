/* radio_usb.c -- the stick on QNX: libusbdi (BMW's io-usb) below, chip.c above.
 *
 * libusbdi calls us from its own thread: when the stick is plugged in or pulled out, and when a transfer is done.
 * The functions for the stick and for receiving only note the fact in a small queue and send a pulse; the one for
 * sending only wakes io_out().  Attaching, every register access, every transfer we start: main thread only.
 * Every transfer we wait for has a time limit.
 */
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <sys/neutrino.h>
#include <sys/usbdi.h>
#include "radio.h"
#include "chip.h"

#define RX_N        2
/* 16 KB at most: a larger transfer is split into two parts for the USB controller.  A received frame ends the first part
 * and we get it, but the second part stays with the controller and takes the next frame, which we never see.  With
 * 32 KB every second frame was lost (2026-12-30, recording of the USB traffic against our own log). */
#define RX_SIZE     16384
#define CTL_MS      500
#define OUT_MS      500
#define RETRY_TICKS 50                      /* 5 s before a failed start is tried again; doubled each time up to 80 s */

enum { EV_INSERT = 1, EV_REMOVE, EV_RX };
struct ev { uint8_t what, n; uint16_t gen; uint32_t len; };

static struct {
    int coid;
    struct usbd_connection *conn;
    pthread_mutex_t mu;                     /* guards q, qn and inst_new only */
    struct ev q[16]; unsigned qn;
    usbd_device_instance_t inst_new;
    pthread_mutex_t out_mu;                 /* guards out_busy and out_ok only */
    pthread_cond_t out_cv;
    int out_busy, out_ok;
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
    unsigned retry_in, retry_wait, rx_errors, rx_transfers, rx_frames, rx_other, rx_ms_max;
    struct chip chip;
} R = { .mu = PTHREAD_MUTEX_INITIALIZER, .out_mu = PTHREAD_MUTEX_INITIALIZER };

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

/* ---- main thread ---- */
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
    R.retry_wait = 0;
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
    unsigned off, flen, ms;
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
            clock_gettime(CLOCK_MONOTONIC, &t0);
            if (e.len <= RX_SIZE && R.up)
                for (off = 0, guard = 0; guard < 64 && (r = chip_rx_next(R.buf_in[e.n], e.len, &off, &f, &flen)) >= 0; guard++) {
                    if (r == 1) { R.rx_frames++; app_rx(f, flen); } else R.rx_other++;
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
    /* a failure is only noted where it happens (that can be deep inside the access point's code); acted on here */
    if (R.broken) failed("the stick stopped answering");
    if (R.retry_in && --R.retry_in == 0) start();
}

int radio_tx(const uint8_t *frame, unsigned len)
{
    if (!R.up || R.broken) return -1;
    if (chip_tx(&R.chip, frame, len)) { R.broken = 1; return -1; }
    return 0;
}

int radio_beacon(const uint8_t *frame, unsigned len)
{
    if (!R.up || R.broken) return -1;
    if (chip_beacon(&R.chip, frame, len)) { R.broken = 1; return -1; }
    return 0;
}

int radio_setup(int coid)
{
    static usbd_device_ident_t ident = { 0x0bda, 0xc820, 0xff, 0xff, 0xff };    /* the stick's Wi-Fi interface, not its Bluetooth ones */
    static usbd_funcs_t funcs = { _USBDI_NFUNCS, on_insert, on_remove, NULL };
    usbd_connect_parm_t parm;
    pthread_condattr_t ca;
    unsigned i;
    int e;

    pthread_condattr_init(&ca); pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);     /* the car sets its clock while running */
    pthread_cond_init(&R.out_cv, &ca);
    R.coid = coid;
    memset(&parm, 0, sizeof parm);
    parm.vusb = USB_VERSION; parm.vusbd = USBD_VERSION;
    parm.ident = &ident; parm.funcs = &funcs;
    parm.connect_wait = 5;
    parm.evtprio = 9;
    if ((e = usbd_connect(&parm, &R.conn)) != EOK) { app_log("no connection to io-usb (%d)", e); return -1; }
    /* transfer blocks and buffers: once, for every attachment (libusbdi may still look at one after the stick is gone) */
    R.urb_ctl = usbd_alloc_urb(NULL); R.urb_out = usbd_alloc_urb(NULL);
    R.buf_ctl = usbd_alloc(64); R.buf_out = usbd_alloc(8192);
    for (i = 0; i < RX_N; i++) { R.urb_in[i] = usbd_alloc_urb(NULL); R.buf_in[i] = usbd_alloc(RX_SIZE); if (!R.urb_in[i] || !R.buf_in[i]) e = -1; }
    if (e || !R.urb_ctl || !R.urb_out || !R.buf_ctl || !R.buf_out) { app_log("no memory from io-usb"); return -1; }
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

void radio_debug(void)
{
    app_log("stick: present %d, attached %d, up %d; receive transfers %u with %u frames and %u other units; longest handling of one, answers included: %u ms",
            R.present, R.attached, R.up, R.rx_transfers, R.rx_frames, R.rx_other, R.rx_ms_max);
    if (R.up && !R.broken) chip_debug(&R.chip);
}
