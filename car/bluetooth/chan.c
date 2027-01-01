/* chan.c -- who a channel belongs to: 1 the questions what we can do (sdp.c; a program's question to the phone: clients.c), 3 the serial
 * connections (rfcomm.c), any other number the program that serves it or called it (clients.c). */
#include "bt.h"

static struct bt_chan *of(struct bt_link *l, unsigned client) { unsigned i; for (i = 0; i < BT_CHANS; i++) if (l->ch[i].state && l->ch[i].cl == client && l->ch[i].psm != 1) return &l->ch[i]; return NULL; }

int  chan_wanted(struct bt *b, unsigned psm) { return psm == 1 || psm == 3 || client_for(b, BT_CHANNEL, psm); }
void chan_taken(struct bt *b, struct bt_link *l, struct bt_chan *c)     /* the phone opens it */
{
    if (c->psm == 1 || c->psm == 3) return;
    c->cl = client_for(b, BT_CHANNEL, c->psm);
    client_taken(b, c->cl, l, BT_CHANNEL, c->psm);
}
int  chan_call(struct bt *b, struct bt_link *l, unsigned psm, unsigned client) { struct bt_chan *c = l2_open(b, l, psm); if (c) c->cl = client; return c != NULL; }
void chan_open(struct bt *b, struct bt_link *l, struct bt_chan *c)
{
    if (c->psm == 3) rf_started(b, l, c);
    else if (c->psm != 1) client_opened(b, c->cl, c->psm);
    else if (c->ours) client_asks_opened(b, c->cl, l, c);
}
void chan_closed(struct bt *b, struct bt_link *l, const struct bt_chan *c)
{
    if (c->psm == 3) { if (c->ours ? !l->rf_cid || l->rf_cid == c->peer : l->rf_cid == c->peer) rf_reset(b, l); }
    else if (c->cl) client_closed(b, c->cl);
}
void chan_receive(struct bt *b, struct bt_link *l, struct bt_chan *c, const uint8_t *p, unsigned len)
{
    if (c->psm == 1) { if (c->ours) client_answer(b, c->cl, l, c, p, len); else sdp_receive(b, l, c, p, len); }
    else if (c->psm == 3) { if (c->peer == l->rf_cid) rf_receive(b, l, c, p, len); }
    else client_data(b, c->cl, p, len);
}
unsigned chan_mtu(struct bt_link *l, unsigned client) { struct bt_chan *c = of(l, client); return c && c->state == CH_OPEN ? c->mtu : 0; }
int  chan_send(struct bt *b, struct bt_link *l, unsigned client, const uint8_t *p, unsigned len) { struct bt_chan *c = of(l, client); return c && c->state == CH_OPEN ? l2_send(b, l, c->peer, p, len) : -1; }
void chan_close(struct bt *b, struct bt_link *l, unsigned client) { unsigned i; for (i = 0; i < BT_CHANS; i++) if (l->ch[i].state && l->ch[i].cl == client) { l->ch[i].cl = 0; l2_close(b, l, &l->ch[i]); } }
