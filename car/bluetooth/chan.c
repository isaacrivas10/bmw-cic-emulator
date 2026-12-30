/* chan.c -- which service a channel belongs to: 1 the questions what we can do (sdp.c), 3 serial connections (rfcomm.c);
 * and which service a serial connection belongs to: 8 the start of wireless Android Auto (wireless.c). */
#include "bt.h"

int  chan_wanted(struct bt *b, unsigned psm) { return psm == 1 || psm == 3; }
void chan_open(struct bt *b, struct bt_link *l, struct bt_chan *c) { if (c->psm == 3) { rf_reset(b, l); l->rf_cid = c->peer; l->rf_mtu = c->mtu; } }
void chan_closed(struct bt *b, struct bt_link *l, const struct bt_chan *c) { if (c->psm == 3 && l->rf_cid == c->peer) rf_reset(b, l); }
void chan_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len)
{
    if (c->psm == 1) sdp_receive(b, l, c, p, len);
    else if (c->peer == l->rf_cid) rf_receive(b, l, c, p, len);
}

int  serial_wanted(struct bt *b, unsigned ch) { return ch == BT_CH_WIRELESS && b->wireless; }
void serial_opened(struct bt *b, struct bt_link *l, unsigned ch) { if (ch == BT_CH_WIRELESS) wireless_opened(b, l); }
void serial_closed(struct bt *b, struct bt_link *l, unsigned ch) { if (ch == BT_CH_WIRELESS) wireless_closed(b, l); }
void serial_data(struct bt *b, struct bt_link *l, unsigned ch, const uint8_t *p, unsigned n) { if (ch == BT_CH_WIRELESS) wireless_data(b, l, p, n); }
void serial_room(struct bt *b, struct bt_link *l, unsigned ch) { if (ch == BT_CH_WIRELESS) wireless_room(b, l); }
