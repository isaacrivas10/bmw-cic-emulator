/* gfxhog MIB_LEFT -- EMULATOR test: takes the graphics memory, first in pieces of a whole screen (1280x480x32), then what is left between
 * them in smaller ones, checks that no two overlap, gives back until about MIB_LEFT are free and keeps the rest until it is killed
 * (cic test gfxmem: what an app does when there is no room for its window) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
extern int gf_dev_attach(void **, const char *, void *); extern int gf_dev_select_zone(void *, int);
extern int gf_surface_create(void **, void *, int, int, unsigned, const void *, unsigned); extern void *gf_surface_get_info(void *, void *); extern void gf_surface_free(void *);
#pragma pack(1)
typedef struct { unsigned sid; int w, h; unsigned fmt, stride; unsigned char *vaddr; unsigned long long paddr; int nc; void *c; unsigned flags; long r[6]; } Info;
#pragma pack()
#define MAX 1000
static const int SIZE[][2] = { { 1280, 480 }, { 640, 240 }, { 160, 120 } };
static void *s[MAX]; static double mib[MAX];

int main(int argc, char **argv)
{
    static char di[256]; void *d; Info in; int n = 0, big = 0, i, k; double left = argc > 1 ? atof(argv[1]) : 0, all = 0, given = 0;
    if (gf_dev_attach(&d, 0, di)) { printf("HOG no graphics device\n"); return 1; }
    gf_dev_select_zone(d, 2);
    for (i = 0; i < 3; i++) {
        int w = SIZE[i][0], h = SIZE[i][1];
        while (n < MAX && !gf_surface_create(&s[n], d, w, h, 0x1420, 0, 0)) {
            memset(&in, 0, sizeof in); gf_surface_get_info(s[n], &in);
            if (!in.paddr) { gf_surface_free(s[n]); break; }               /* graphics memory is full: this one is main memory */
            *(volatile unsigned *)in.vaddr = n; *(volatile unsigned *)(in.vaddr + (h - 1) * in.stride + (w - 1) * 4) = n;
            mib[n] = w * h * 4 / 1048576.0; all += mib[n++];
        }
        if (!i) big = n;
    }
    for (k = 0; k < n; k++) {
        memset(&in, 0, sizeof in); gf_surface_get_info(s[k], &in);
        if (*(volatile unsigned *)in.vaddr != (unsigned)k || *(volatile unsigned *)(in.vaddr + (in.h - 1) * in.stride + (in.w - 1) * 4) != (unsigned)k) { printf("HOG piece %d overwritten\n", k); return 2; }
    }
    printf("HOG free before: %.1f MiB (%d screens, %d smaller pieces)\n", all, big, n - big);
    for (k = 0; given < left && k < big; k++) { gf_surface_free(s[k]); given += mib[k]; }
    printf("HOG holds the rest, left about %.1f MiB\n", given); fflush(stdout);
    pause(); return 0;
}
