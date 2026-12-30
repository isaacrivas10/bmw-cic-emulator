/* bench.c -- TEST ONLY: what one frame costs this processor.  cicwlan-bench [cicnet]
 * "cicnet": also what a frame costs through /dev/cicnet (needs the module, and no cicwlan running). */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <devctl.h>
#include "../wl.h"
#include "../../cicnet.h"

void gate_up(struct wl *w, struct wl_sta *s, uint8_t *e, unsigned l, uint32_t n) { }
void mlme_stranger(struct wl *w, const uint8_t *m) { }
void mlme_tim(struct wl *w) { }
void wpa_rx(struct wl *w, struct wl_sta *s, const uint8_t *e, unsigned l, uint32_t n) { }
struct wl_sta *sta_find(struct wl *w, const uint8_t *m) { return NULL; }

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
#define RUN(what, n, code) do { int i; double t = now(); for (i = 0; i < n; i++) { code; } t = now() - t; printf("%-44s %7.3f ms each\n", what, t / n); fflush(stdout); } while (0)

int main(int argc, char **argv)
{
    static uint8_t f[1600], g[1600], k[16] = "0123456789abcde";
    uint64_t pn;
    int len = 0, bad = 0, fd, up = 1;

    memset(f, 7, sizeof f); f[0] = 0x08; f[1] = 1;
    RUN("copy 1536 bytes", 2000, memcpy(g, f, 1536));
    RUN("encrypt a frame of 1500 bytes", 200, f[1] = 1; len = ccmp_encrypt(k, i + 1, f, 24, 1524, sizeof f));
    RUN("decrypt it (a copy included)", 200, memcpy(g, f, len); if (ccmp_decrypt(k, g, 24, len, &pn) < 0) bad++);
    if (bad || len != 1540) printf("BAD %d %d\n", bad, len);
    if (argc > 1) {
        if ((fd = open(CICNET_NODE, O_RDWR | O_NONBLOCK)) < 0) { perror(CICNET_NODE); return 1; }
        devctl(fd, CICNET_SET_LINK, &up, sizeof up, NULL);
        memset(g, 0, sizeof g); memset(g, 0x02, 12); g[12] = 0x88; g[13] = 0xb5;       /* a type nobody listens to */
        RUN("write 1514 bytes to /dev/cicnet", 1000, write(fd, g, 1514));
        RUN("read /dev/cicnet, nothing there", 1000, read(fd, g, sizeof g));
    }
    return 0;
}
