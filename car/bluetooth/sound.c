/* sound.c -- the sound of a call, over the stick's interface 1.  Measured on the car (2026-12-28): QNX 6.3 moves one frame
 * per isochronous transfer, so one frame (1 ms) a transfer and 32 on their way each way, each sent again from its own
 * callback: the main loop may be busy for a second, the sound goes on. */
#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#include "sco.h"
#include "sound.h"

#define ALT    2                /* one link of 16 bit 8 kHz: 17 bytes a frame, as Linux's btusb picks */
#define URBS   32
#define HEARD  4096             /* bytes kept for the main loop: a quarter of a second; a power of two */
#define TELL   320              /* it is told every 20 ms of sound */

struct iso { struct usbd_pipe *pipe; struct usbd_urb *urb[URBS]; uint8_t *buf[URBS]; unsigned len, errors; int out; };

static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
static struct usbd_device *dev;
static struct iso in, out;
static struct bt_sco sco;                               /* M, but its receiving half is the IN callback's alone */
static uint8_t heard_buf[HEARD]; static unsigned wr, rd, told;  /* M */
static pthread_mutex_t R = PTHREAD_MUTEX_INITIALIZER;  /* run, flying: nothing is sent again once run is off */
static int run, flying, stuck;                          /* stuck: transfers never came back; their memory stays, no more sound */
static void (*signal_heard)(void);

static void done(struct usbd_urb *u, struct usbd_pipe *p, void *h);

static int send_urb(struct iso *x, int i)
{
    if (x->out) { pthread_mutex_lock(&M); bt_sco_out(&sco, x->buf[i], x->len); pthread_mutex_unlock(&M); }
    usbd_setup_isochronous(x->urb[i], (x->out ? URB_DIR_OUT : URB_DIR_IN | URB_SHORT_XFER_OK) | URB_ISOCH_ASAP, 0, x->buf[i], x->len);
    return usbd_io(x->urb[i], x->pipe, done, x, USBD_TIME_INFINITY);
}

static void samples(void *user, const uint8_t *p, size_t n)
{
    size_t i;
    (void)user;
    pthread_mutex_lock(&M);
    for (i = 0; i < n; i++) heard_buf[wr++ % HEARD] = p[i];
    if (wr - rd > HEARD) rd = wr - HEARD;               /* not taken in time: the oldest goes */
    pthread_mutex_unlock(&M);
    if (wr - told >= TELL) { told = wr; signal_heard(); }
}

static void done(struct usbd_urb *u, struct usbd_pipe *p, void *h)
{
    struct iso *x = h; uint32_t st = 0, got = 0; int i = 0, on;
    (void)p;
    pthread_mutex_lock(&R); on = run; if (!on) flying--; pthread_mutex_unlock(&R);
    if (!on) return;                                    /* the aborts at the end */
    while (i < URBS - 1 && u != x->urb[i]) i++;
    usbd_urb_status(u, &st, &got);
    if ((st & USBD_URB_STATUS_MASK) != USBD_STATUS_CMP) x->errors++;                /* in a row: a long call may lose many */
    else { x->errors = 0; if (!x->out && got) bt_sco_in(&sco, x->buf[i], got < x->len ? got : x->len, samples, NULL); }
    pthread_mutex_lock(&R);
    if (!run || x->errors >= 200 || send_urb(x, i) != EOK) { x->errors = 200; flying--; }       /* failing transfers must not spin for ever */
    pthread_mutex_unlock(&R);
}

static int open_iso(struct iso *x, int to_phone, unsigned config)
{
    struct usbd_desc_node *inode = NULL, *enode = NULL; usbd_descriptors_t *d; int i, k;
    if (!usbd_interface_descriptor(dev, config, 1, ALT, &inode)) return -1;
    for (i = 0; (d = usbd_parse_descriptors(dev, inode, USB_DESC_ENDPOINT, i, &enode)); i++) {
        if ((d->endpoint.bmAttributes & 3) != USB_ATTRIB_ISOCHRONOUS || !(d->endpoint.bEndpointAddress & USB_ENDPOINT_IN) != to_phone) continue;
        x->out = to_phone; x->len = d->endpoint.wMaxPacketSize;
        if (usbd_open_pipe(dev, d, &x->pipe) != EOK) return -1;
        for (k = 0; k < URBS; k++) {
            if (!(x->urb[k] = usbd_alloc_urb(NULL)) || !(x->buf[k] = usbd_alloc(x->len))) return -1;
            memset(x->buf[k], 0, x->len);
        }
        return 0;
    }
    return -1;
}

static void close_iso(struct iso *x)
{
    int k;
    if (x->pipe && usbd_close_pipe(x->pipe) != EOK) { stuck = 1; return; }
    for (k = 0; k < URBS; k++) { if (x->urb[k]) usbd_free_urb(x->urb[k]); if (x->buf[k]) usbd_free(x->buf[k]); }
    memset(x, 0, sizeof *x);
}

void sound_stop(void)
{
    int i, n;
    if (!dev || stuck) return;
    pthread_mutex_lock(&R); run = 0; pthread_mutex_unlock(&R);
    if (in.pipe) usbd_abort_pipe(in.pipe);
    if (out.pipe) usbd_abort_pipe(out.pipe);
    for (i = 0; ; i++) {                                /* the aborted transfers come back */
        pthread_mutex_lock(&R); n = flying; pthread_mutex_unlock(&R);
        if (!n) break;
        if (i == 60) { stuck = 1; return; }
        usleep(50000);
    }
    close_iso(&in); close_iso(&out);
    if (stuck) return;
    usbd_select_interface(dev, 1, 0);
    usbd_detach(dev); dev = NULL;
}

int sound_start(struct usbd_connection *conn, const usbd_device_instance_t *inst, int handle, void (*heard)(void))
{
    usbd_device_instance_t i1 = *inst; int i;
    sound_stop();
    if (stuck || usbd_attach(conn, &i1, 0, &dev) != EOK) { if (!stuck) dev = NULL; return -1; }
    bt_sco_init(&sco, handle); wr = rd = told = 0; signal_heard = heard;
    if (usbd_select_interface(dev, 1, ALT) != EOK || open_iso(&in, 0, inst->config) || open_iso(&out, 1, inst->config)) { sound_stop(); return -1; }
    pthread_mutex_lock(&R);
    run = 1;
    for (i = 0; i < URBS; i++) {
        if (send_urb(&in, i) != EOK) break;
        flying++;
        if (send_urb(&out, i) != EOK) break;
        flying++;
    }
    pthread_mutex_unlock(&R);
    if (i < URBS) { sound_stop(); return -1; }
    return 0;
}

void sound_put(const uint8_t *p, unsigned n) { pthread_mutex_lock(&M); bt_sco_put(&sco, p, n); pthread_mutex_unlock(&M); }

unsigned sound_take(uint8_t *p, unsigned max)
{
    unsigned n = 0;
    pthread_mutex_lock(&M);
    while (n < max && rd != wr) p[n++] = heard_buf[rd++ % HEARD];
    pthread_mutex_unlock(&M);
    return n;
}
