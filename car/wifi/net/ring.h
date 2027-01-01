/* ring.h -- the module's logic that needs no io-net: the fixed queue of frames for the driver, the gathering of a frame
 * from io-net's pieces, the address option.  No allocation, no waiting; tested on the Mac (tests/test_ring.c). */
#ifndef CICNET_RING_H
#define CICNET_RING_H
#include <stdint.h>
#include <stddef.h>
#include "cicnet.h"

struct cn_slot { uint16_t len; uint8_t data[CICNET_MAX]; };
struct cn_ring { unsigned head, count; struct cn_slot slot[CICNET_RING]; };

void     cn_ring_reset(struct cn_ring *r);
uint8_t *cn_ring_reserve(struct cn_ring *r);                 /* room for the next frame (CICNET_MAX bytes), NULL = full */
void     cn_ring_commit(struct cn_ring *r, unsigned len);    /* the reserved room now holds a frame of len bytes */
const uint8_t *cn_ring_peek(const struct cn_ring *r, unsigned *len);   /* the oldest frame, NULL = empty */
void     cn_ring_pop(struct cn_ring *r);
int      cn_len_ok(unsigned len);                            /* CICNET_MIN..CICNET_MAX */
int      cn_parse_mac(const char *opt, uint8_t mac[6]);      /* "mac=021a2b3c4d5e" or with colons, in a list of options with
                                                                commas; 0 = found and valid, 1 = no mac= there, -1 = invalid */
#endif
