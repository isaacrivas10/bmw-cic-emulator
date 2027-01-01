/* The SCO packets of one call-audio link over USB, both ways: handle LE16, length, samples (8 kHz mono S16LE), as a
 * byte stream cut anywhere. No locks: the caller's. */
#ifndef SCO_H
#define SCO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BT_SCO_PAYLOAD 48  /* 3 ms, what we send; what comes may be any length */
#define BT_SCO_RING 4096   /* bytes to send: a power of two */
#define BT_SCO_PRIME 640   /* 40 ms queued before sending starts, and again after it ran dry */
#define BT_SCO_LATE 1600   /* more than 100 ms queued: the oldest goes */

struct bt_sco {
    uint16_t handle;
    uint8_t rx[3 + 255];
    unsigned rx_len;
    uint8_t ring[BT_SCO_RING];
    unsigned wr, rd;
    unsigned off; /* in the packet being sent: it crosses transfers */
    int primed, data;
};

static inline void bt_sco_init(struct bt_sco *s, int handle)
{
    memset(s, 0, sizeof(*s));
    s->handle = (uint16_t)handle;
}

/* What came in: skips to a header of our link, hands each packet's samples to pcm: always whole ones, or all that follow
 * would be shifted by a byte. */
static inline void bt_sco_in(struct bt_sco *s, const uint8_t *d, size_t len,
                             void (*pcm)(void *user, const uint8_t *le, size_t n), void *user)
{
    for (size_t i = 0; i < len; i++) {
        uint8_t c = d[i];
        if ((s->rx_len == 0 && c != (uint8_t)s->handle) || (s->rx_len == 1 && (c & 0x0f) != s->handle >> 8)) {
            s->rx_len = c == (uint8_t)s->handle;
            s->rx[0] = c;
            continue;
        }
        if (s->rx_len == 2 && (!c || (c & 1))) { /* no packet of 16 bit samples: sound taken for a header after a loss */
            s->rx_len = c == (uint8_t)s->handle;
            s->rx[0] = c;
            continue;
        }
        s->rx[s->rx_len++] = c;
        if (s->rx_len >= 3 && s->rx_len == 3u + s->rx[2]) {
            pcm(user, s->rx + 3, s->rx[2]);
            s->rx_len = 0;
        }
    }
}

/* Queues samples to send; n even. */
static inline void bt_sco_put(struct bt_sco *s, const uint8_t *le, size_t n)
{
    for (size_t i = 0; i < n; i++)
        s->ring[s->wr++ % BT_SCO_RING] = le[i];
    if (s->wr - s->rd > BT_SCO_LATE)
        s->rd = s->wr - BT_SCO_LATE;
}

/* The next len bytes of the stream to the phone: queued samples, else silence. */
static inline void bt_sco_out(struct bt_sco *s, uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++, s->off = (s->off + 1) % (3 + BT_SCO_PAYLOAD)) {
        if (s->off == 0) { /* a whole packet is data or silence */
            unsigned have = s->wr - s->rd;
            if (have >= BT_SCO_PRIME)
                s->primed = 1;
            else if (have < BT_SCO_PAYLOAD)
                s->primed = 0;
            s->data = s->primed;
            buf[i] = (uint8_t)s->handle;
        } else if (s->off == 1) {
            buf[i] = (uint8_t)(s->handle >> 8);
        } else if (s->off == 2) {
            buf[i] = BT_SCO_PAYLOAD;
        } else {
            buf[i] = s->data ? s->ring[s->rd++ % BT_SCO_RING] : 0;
        }
    }
}

#endif
