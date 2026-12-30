/* ring.c -- see ring.h */
#include <string.h>
#include "ring.h"

void cn_ring_reset(struct cn_ring *r) { r->head = r->count = 0; }

uint8_t *cn_ring_reserve(struct cn_ring *r)
{
    if (r->count >= CICNET_RING) return NULL;
    return r->slot[(r->head + r->count) % CICNET_RING].data;
}

void cn_ring_commit(struct cn_ring *r, unsigned len)
{
    if (r->count >= CICNET_RING || !cn_len_ok(len)) return;
    r->slot[(r->head + r->count) % CICNET_RING].len = (uint16_t)len;
    r->count++;
}

const uint8_t *cn_ring_peek(const struct cn_ring *r, unsigned *len)
{
    if (!r->count) return NULL;
    *len = r->slot[r->head].len;
    return r->slot[r->head].data;
}

void cn_ring_pop(struct cn_ring *r)
{
    if (!r->count) return;
    r->head = (r->head + 1) % CICNET_RING;
    r->count--;
}

int cn_len_ok(unsigned len) { return len >= CICNET_MIN && len <= CICNET_MAX; }

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int cn_parse_mac(const char *opt, uint8_t mac[6])
{
    const char *p = opt;
    uint8_t m[6];
    int i, h, l;

    if (!opt) return 1;
    for (;;) {                                               /* find "mac=" at the start of an option */
        if (!strncmp(p, "mac=", 4)) break;
        p = strchr(p, ',');
        if (!p) return 1;
        p++;
    }
    p += 4;
    for (i = 0; i < 6; i++) {
        if (i && *p == ':') p++;
        if ((h = hexval(p[0])) < 0 || (l = hexval(p[1])) < 0) return -1;
        m[i] = (uint8_t)(h << 4 | l);
        p += 2;
    }
    if (*p && *p != ',') return -1;
    if (m[0] & 1) return -1;                                 /* a group address cannot be an interface's own */
    memcpy(mac, m, 6);
    return 0;
}
