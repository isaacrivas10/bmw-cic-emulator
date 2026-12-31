/* headset.c -- we show ourselves to a phone as a headset, in name only.
 *
 * A phone looks for wireless Android Auto only at a device it knows as a headset.  So we announce one (sdp.c, serial channel 9) and,
 * when a remembered phone is here and has not come to us by itself, call its own headset service.  Whoever called, the connection
 * is closed as soon as the phone has asked for Android Auto, or after a few seconds: its calls stay with the car's own hands-free.
 * (Closed at once it was too short: the phone still looks up what we are while it stands, 2026-12-30.)
 *
 *   wait a moment -> ask the phone on which serial channel its headset service is -> open that -> close it
 *   the phone has not asked for Android Auto after that: twice more, 15 s apart, then no more, also when it connects again: each call
 *   makes us its headset for a moment, and that is not to happen again and again beside a real one.  From the start again when Android
 *   Auto is offered anew, or when the phone was out of reach. */
#include "bt.h"

#define FIRST_MS  1500                  /* the phone's own chance to come to us */
#define AGAIN_MS  15000
#define STANDS_MS 5000
#define STUCK_MS  10000
#define TRIES     3
enum { HS_OFF = 0, HS_WAIT, HS_ASKS, HS_OPENS, HS_STANDS, HS_ASKED };

static void later(struct bt *b, struct bt_link *l, unsigned ms) { l->hs.step = HS_WAIT; l->hs.t = b->now + ms; }
static uint8_t *tries(struct bt *b, struct bt_link *l) { static uint8_t none; struct bt_phone *p = phone_find(b, l->addr); if (!p) none = TRIES; return p ? &b->hs_tries[p - b->phone] : &none; }
static void over(struct bt *b, struct bt_link *l) { if (*tries(b, l) < TRIES) later(b, l, AGAIN_MS); else l->hs.step = HS_OFF; }
void headset_here(struct bt *b, struct bt_link *l) { if (!l->hs.step && *tries(b, l) < TRIES) later(b, l, FIRST_MS); }        /* a remembered phone, encrypted */
void headset_again(struct bt *b, struct bt_link *l) { *tries(b, l) = 0; if (l->hs.step == HS_ASKED && b->aa.link != l) l->hs.step = HS_OFF; headset_here(b, l); }
void headset_left(struct bt *b, struct bt_link *l, unsigned why) { if (why == 0x08) *tries(b, l) = 0; }        /* out of reach */

/* the phone asks for Android Auto */
void headset_done(struct bt *b, struct bt_link *l) { if (l->hs.step == HS_STANDS) rf_close(b, l, l->hs.nr); l->hs.step = HS_ASKED; *tries(b, l) = 0; }

static void stands(struct bt *b, struct bt_link *l, unsigned nr, const char *how)
{
    if (b->aa.link == l) { rf_close(b, l, nr); return; }                /* it has asked already */
    bt_say(b, "headset connection %s: now the phone can look for Android Auto", how);
    if (l->hs.step == HS_STANDS && l->hs.nr != nr) rf_close(b, l, l->hs.nr);
    l->hs.step = HS_STANDS; l->hs.nr = nr; l->hs.t = b->now + STANDS_MS;
}
void headset_came(struct bt *b, struct bt_link *l) { stands(b, l, BT_CH_HEADSET << 1 | l->rf_ours, "from the phone"); }
void headset_opened(struct bt *b, struct bt_link *l, unsigned nr) { stands(b, l, nr, "to the phone"); }      /* the phone's headset service answers on our call */
void headset_failed(struct bt *b, struct bt_link *l)
{
    if (l->hs.step != HS_ASKS && l->hs.step != HS_OPENS) return;
    bt_say(b, "the phone did not take the headset connection");
    over(b, l);
}

void headset_channel_open(struct bt *b, struct bt_link *l, struct bt_chan *c)           /* our question to the phone: its headset service, where? */
{
    static const uint8_t q[] = { 6, 0, 1, 0, 15, 0x35, 3, 0x19, 0x11, 0x12, 0x02, 0x00, 0x35, 5, 0x0a, 0, 4, 0, 4, 0 };
    if (l2_send(b, l, c->peer, q, sizeof q)) l2_close(b, l, c);
}
void headset_answer(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len)
{
    unsigned n, ch = 0;
    if (len >= 7 && p[0] == 7 && (n = p[5] << 8 | p[6]) <= len - 7) ch = sdp_serial_channel(p + 7, n);
    l2_close(b, l, c);                                  /* chan_closed: only a failure while we still ask */
    if (l->hs.step != HS_ASKS) return;
    if (!ch) { bt_say(b, "the phone has no headset service"); l->hs.step = HS_OFF; return; }
    l->hs.step = HS_OPENS;
    if (rf_open(b, l, ch)) headset_failed(b, l);
}

void headset_tick(struct bt *b, struct bt_link *l)
{
    if (l->state != LK_UP || !l->hs.step || l->hs.step == HS_ASKED || (int32_t)(b->now - l->hs.t) < 0) return;
    if (l->hs.step == HS_STANDS) { rf_close(b, l, l->hs.nr); over(b, l); return; }
    if (l->hs.step != HS_WAIT) { headset_failed(b, l); return; }                        /* stuck */
    if (!b->wireless || b->aa.link || b->pair.on || !l->enc || !l->paired) { l->hs.t = b->now + 1000; return; }
    ++*tries(b, l); l->hs.step = HS_ASKS; l->hs.t = b->now + STUCK_MS;
    if (!l2_open(b, l, 1)) headset_failed(b, l);
}
