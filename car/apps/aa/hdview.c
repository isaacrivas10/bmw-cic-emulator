/* hdview.c -- see hdview.h */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>
#include "aap_paths.h"
#include "hdview.h"
#include "hdshm.h"
#include "qnx_backend.h"

#define W 1280                                  /* the decoder's picture; a smaller screen shows its top left part, where the phone's UI then is */
#define H 480
static int g_w = W, g_h = H;                    /* the screen, at most W x H */
#define F_1555 0x1710u                          /* the name of the 16-bit format; the display reads it as R 15..11, G 10..6, B 5..1, A 0 */
#define ZONE 1                                  /* the memory zone with room for 5 such buffers; zone 2 has 2, zone 0 has 1, and the next one
                                                   silently lands in main memory (paddr 0) (car, 2026-12-23) */
#pragma pack(1)
typedef struct { unsigned sid; int width, height; unsigned format, stride; unsigned char *vaddr; unsigned long long paddr; int ncolors;
                 void *colors; unsigned flags; long reserved[6]; } Info;
#pragma pack()
extern int gf_dev_attach(void **, const char *, void *);
extern int gf_dev_select_zone(void *, int);
extern int gf_surface_create(void **, void *, int, int, unsigned, const void *, unsigned);
extern Info *gf_surface_get_info(void *, Info *);
extern void gf_surface_free(void *);

unsigned hd_shown, hd_late;
static void *g_dev, *g_s[HD_BUFS];
static CfQnxGfx G; static CfLmgr L; static int g_open;
static volatile hd_status *g_st; static unsigned g_seq, g_session;

void hd_screen(int *w, int *h)
{
    CfQnxGfx q; int dw, dh;
    if (cf_qnx_gfx_init(&q, &dw, &dh) == 0) { g_w = dw < W ? dw : W; g_h = dh < H ? dh : H; cf_qnx_gfx_finish(&q); }
    *w = g_w; *h = g_h;
}
int hd_surfaces(void)
{
    static char dev_info[256]; char t[96]; Info in[HD_BUFS]; int i, k, n, fd, rc;
    if (g_s[0]) return 0;
    if (!g_dev && gf_dev_attach(&g_dev, (const char *)0, dev_info)) { g_dev = 0; printf("HD no graphics device\n"); return -1; }
    if ((rc = gf_dev_select_zone(g_dev, ZONE))) { printf("HD memory zone %d refused (%d)\n", ZONE, rc); return -1; }
    for (i = 0; i < HD_BUFS; i++) {
        rc = gf_surface_create(&g_s[i], g_dev, W, H, F_1555, 0, 0);
        memset(&in[i], 0, sizeof in[i]);
        if (rc || !g_s[i] || !gf_surface_get_info(g_s[i], &in[i]) || !in[i].vaddr || in[i].stride != W * 2 || !in[i].paddr) {
            printf("HD picture buffer %d refused (%d, stride %u, address %08x)\n", i, rc, in[i].stride, (unsigned)in[i].paddr);
            for (k = 0; k <= i; k++) { if (g_s[k]) gf_surface_free(g_s[k]); g_s[k] = 0; }
            gf_dev_select_zone(g_dev, 0);
            return -1;
        }
        for (k = 0; k < W * H / 2; k++) ((volatile unsigned *)in[i].vaddr)[k] = 0x00010001u;
    }
    gf_dev_select_zone(g_dev, 0);
    n = sprintf(t, "AAL1 %u %x %x %x %x\n", HD_BUFS, in[0].stride, (unsigned)in[0].paddr, (unsigned)in[1].paddr, (unsigned)in[2].paddr);
    fd = open(AAP_L1_SHM, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || write(fd, t, n) != n) { printf("HD %s not written\n", AAP_L1_SHM); if (fd >= 0) close(fd); return -1; }
    close(fd);
    printf("HD picture buffers at %08x %08x %08x\n", (unsigned)in[0].paddr, (unsigned)in[1].paddr, (unsigned)in[2].paddr);
    return 0;
}

static int window_open(void)
{
    int w, h;
    memset(&L, 0, sizeof L);
    if (cf_qnx_gfx_init(&G, &w, &h)) return -1;
    G.window16 = 1;
    if (w < g_w || h < g_h || cf_lmgr_open(&L, &cf_qnx_lmgr_ops, &G, g_w, g_h)) { cf_qnx_gfx_finish(&G); return -1; }
    g_open = 1; g_seq = 0;
    return 0;
}
static void window_close(void)
{
    int i;
    for (i = 1; i <= HD_BUFS; i++) G.canvas[i] = 0;            /* the buffers stay: the DSP may still write into them */
    cf_lmgr_close(&L); cf_qnx_gfx_finish(&G); g_open = 0;
}

int hd_pump(int on)
{
    static struct timespec re; struct timespec now; unsigned s, b; int i, fd;
    if (!on) { if (g_open) { window_close(); printf("HD window closed\n"); } return 0; }
    if (!g_st) {
        if ((fd = shm_open(HD_STATUS, O_RDONLY, 0)) < 0) return 0;
        g_st = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0); close(fd);
        if (g_st == MAP_FAILED) { g_st = 0; return 0; }
    }
    s = g_st->seq; b = g_st->buffer;
    if (g_st->magic != HD_MAGIC || !s || b >= HD_BUFS || g_st->seq != s) return 0;
    if (!g_open && window_open()) return -2;
    if (g_st->session != g_session) { g_session = g_st->session; g_seq = 0; }
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (s == g_seq) {                          /* nothing new: shown again twice a second (the HMI took the screen, or the camera is off again) */
        if ((now.tv_sec - re.tv_sec) * 1000 + (now.tv_nsec - re.tv_nsec) / 1000000 >= 500) { re = now; cf_lmgr_reassert(&L); }
        return 0;
    }
    if (g_seq && s > g_seq + 1) hd_late += s - g_seq - 1;          /* (smaller: the feeder was started again) */
    if (!G.canvas[1]) { for (i = 0; i < HD_BUFS; i++) G.canvas[1 + i] = g_s[i]; L.ncanvas = 1 + HD_BUFS; }
    if (cf_lmgr_commit_from(&L, 1 + (int)b, 0, 0, g_w, g_h)) return -1;
    if (!g_seq) printf("HD first picture (buffer %u)\n", b);
    g_seq = s; hd_shown++;
    return 1;
}
