/* test_ring.c -- on the Mac:  cc -fsanitize=address,undefined -o /tmp/test_ring tests/test_ring.c ring.c && /tmp/test_ring */
#include <stdio.h>
#include <stdlib.h>
#include <sys/queue.h>
#include "../ring.h"

/* the three types of <sys/io-net.h> that gather.h reads, with the same names */
typedef struct { void *iov_base; unsigned long iov_phys; size_t iov_len; } net_iov_t;
typedef struct _net_buf { TAILQ_ENTRY(_net_buf) ptrs; int niov; net_iov_t *net_iov; } net_buf_t;
typedef struct { TAILQ_HEAD(, _net_buf) buffers; unsigned framelen; } npkt_t;
#include "../gather.h"

static int fails;
#define OK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static struct cn_ring ring;

int main(void)
{
    uint8_t mac[6] = { 9, 9, 9, 9, 9, 9 }, *p, out[CICNET_MAX], src[4000];
    const uint8_t *q;
    unsigned len, i, round;

    /* the ring: order, full, empty, wrap */
    cn_ring_reset(&ring);
    OK(!cn_ring_peek(&ring, &len));
    cn_ring_pop(&ring); OK(ring.count == 0);
    for (round = 0; round < 5; round++) {
        for (i = 0; i < CICNET_RING; i++) {
            OK((p = cn_ring_reserve(&ring)) != NULL);
            if (!p) break;
            memset(p, i, CICNET_MAX); cn_ring_commit(&ring, CICNET_MIN + i);
        }
        OK(!cn_ring_reserve(&ring));
        cn_ring_commit(&ring, 100); OK(ring.count == CICNET_RING);         /* a commit without room changes nothing */
        for (i = 0; i < CICNET_RING; i++) {
            OK((q = cn_ring_peek(&ring, &len)) && len == CICNET_MIN + i && q[0] == (uint8_t)i && q[len - 1] == (uint8_t)i);
            cn_ring_pop(&ring);
            if (i == 10 && round == 2) {                                   /* room again after a pop, at the end of the line */
                OK((p = cn_ring_reserve(&ring)) != NULL); cn_ring_commit(&ring, 20); p[0] = 77;
            }
        }
        if (round == 2) { OK((q = cn_ring_peek(&ring, &len)) && len == 20 && q[0] == 77); cn_ring_pop(&ring); }
        OK(!cn_ring_peek(&ring, &len));
    }
    p = cn_ring_reserve(&ring); cn_ring_commit(&ring, 13); OK(ring.count == 0);       /* lengths outside are not taken */
    cn_ring_commit(&ring, 1515); OK(ring.count == 0);
    OK(!cn_len_ok(0) && !cn_len_ok(13) && cn_len_ok(14) && cn_len_ok(1514) && !cn_len_ok(1515) && !cn_len_ok(0xffffffffu));

    /* the address option */
    OK(cn_parse_mac(NULL, mac) == 1 && cn_parse_mac("", mac) == 1 && cn_parse_mac("verbose,x=1", mac) == 1 && mac[0] == 9);
    OK(cn_parse_mac("mac=021a2b3c4d5e", mac) == 0 && mac[0] == 2 && mac[5] == 0x5e);
    OK(cn_parse_mac("a=b,mac=02:AA:bb:cc:dd:ee,z", mac) == 0 && mac[1] == 0xaa && mac[5] == 0xee);
    mac[0] = 9;
    OK(cn_parse_mac("mac=", mac) == -1 && cn_parse_mac("mac=021a2b3c4d5", mac) == -1 && cn_parse_mac("mac=021a2b3c4d5e7", mac) == -1);
    OK(cn_parse_mac("mac=021a2b3c4dzz", mac) == -1 && cn_parse_mac("mac=011a2b3c4d5e", mac) == -1 && cn_parse_mac("mac=02:1a:2b", mac) == -1);
    OK(cn_parse_mac("xmac=021a2b3c4d5e", mac) == 1 && mac[0] == 9);

    /* gathering a frame from pieces */
    {
        npkt_t n; net_buf_t b1, b2, b3; net_iov_t v1[2], v2[3], v3[1], many[70];
        for (i = 0; i < sizeof src; i++) src[i] = i * 7;
        TAILQ_INIT(&n.buffers);
        n.framelen = 100; OK(cn_gather(out, CICNET_MAX, &n) == -1);                     /* no pieces at all */
        b1.niov = 2; b1.net_iov = v1; v1[0].iov_base = src; v1[0].iov_len = 14; v1[1].iov_base = src + 14; v1[1].iov_len = 20;
        b2.niov = 3; b2.net_iov = v2; v2[0].iov_base = src + 34; v2[0].iov_len = 0; v2[1].iov_base = NULL; v2[1].iov_len = 0;
        v2[2].iov_base = src + 34; v2[2].iov_len = 66;
        TAILQ_INSERT_TAIL(&n.buffers, &b1, ptrs); TAILQ_INSERT_TAIL(&n.buffers, &b2, ptrs);
        memset(out, 0, sizeof out);
        OK(cn_gather(out, CICNET_MAX, &n) == 100 && !memcmp(out, src, 100) && out[100] == 0);
        n.framelen = 99; OK(cn_gather(out, CICNET_MAX, &n) == -1);                      /* pieces say more than the packet */
        n.framelen = 101; OK(cn_gather(out, CICNET_MAX, &n) == -1);                     /* and less */
        n.framelen = 100; OK(cn_gather(out, 99, &n) == -1);                             /* no room */
        v2[2].iov_base = NULL; OK(cn_gather(out, CICNET_MAX, &n) == -1); v2[2].iov_base = src + 34;
        b3.niov = 1; b3.net_iov = v3; v3[0].iov_base = src; v3[0].iov_len = 1414; TAILQ_INSERT_TAIL(&n.buffers, &b3, ptrs);
        n.framelen = 1514; OK(cn_gather(out, CICNET_MAX, &n) == 1514);
        v3[0].iov_len = 1415; n.framelen = 1515; OK(cn_gather(out, CICNET_MAX, &n) == -1);
        v3[0].iov_len = 0xfffffff0u; n.framelen = 1514; OK(cn_gather(out, CICNET_MAX, &n) == -1);   /* a huge piece */
        v3[0].iov_len = (size_t)-1; OK(cn_gather(out, CICNET_MAX, &n) == -1);
        n.framelen = 13; OK(cn_gather(out, CICNET_MAX, &n) == -1);
        b3.niov = -1; n.framelen = 100; OK(cn_gather(out, CICNET_MAX, &n) == -1);
        b3.niov = 1; b3.net_iov = NULL; OK(cn_gather(out, CICNET_MAX, &n) == -1);
        TAILQ_INIT(&n.buffers); b1.niov = 70; b1.net_iov = many; TAILQ_INSERT_TAIL(&n.buffers, &b1, ptrs);
        for (i = 0; i < 70; i++) { many[i].iov_base = src + i; many[i].iov_len = 1; }
        n.framelen = 70; OK(cn_gather(out, CICNET_MAX, &n) == -1);                      /* more pieces than we walk */
        b1.niov = 64; n.framelen = 64; OK(cn_gather(out, CICNET_MAX, &n) == 64);
    }
    printf(fails ? "FAILED: %d\n" : "ring, address option, gather: all ok\n", fails);
    return fails != 0;
}
