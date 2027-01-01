/* gather.h -- copy one frame out of io-net's packet (a list of buffers, each with pieces) into one flat buffer.
 * Included by mod.c after <sys/io-net.h>, and by tests/test_ring.c after its own copies of the three types, so the
 * Mac test runs this very code.  Returns the frame's length, or -1 when the packet is not a frame we pass on:
 * longer than cap, shorter than an Ethernet header, pieces that do not add up to npkt->framelen, a piece without memory. */
#ifndef CICNET_GATHER_H
#define CICNET_GATHER_H
#include <string.h>

static int cn_gather(unsigned char *dst, unsigned cap, const npkt_t *npkt)
{
    const net_buf_t *nb;
    unsigned got = 0, pieces = 0;
    int i;

    if (npkt->framelen < CICNET_MIN || npkt->framelen > cap) return -1;
    for (nb = TAILQ_FIRST(&npkt->buffers); nb; nb = TAILQ_NEXT(nb, ptrs)) {
        if (nb->niov < 0 || (nb->niov && !nb->net_iov)) return -1;
        for (i = 0; i < nb->niov; i++) {
            const net_iov_t *v = &nb->net_iov[i];
            if (++pieces > 64) return -1;                    /* io-net's own packets have a handful */
            if (!v->iov_len) continue;
            if (!v->iov_base || v->iov_len > cap - got) return -1;
            memcpy(dst + got, v->iov_base, v->iov_len);
            got += v->iov_len;
        }
    }
    return got == npkt->framelen ? (int)got : -1;
}
#endif
