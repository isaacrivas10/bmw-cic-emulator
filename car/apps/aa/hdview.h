/* hdview.h -- the HD picture: c64avc on the video DSP writes RGBA5551 pictures straight into graphics memory, naad copies each finished one
 * into its own 16-bit window (car/apps/doom/qnx_backend.c: behind the rear-view camera check of every app).  No video capture, no route.
 * All calls from one thread. */
#ifndef NAA_HDVIEW_H
#define NAA_HDVIEW_H
void hd_screen(int *w, int *h); /* the screen's size as the display reports it, at most the picture's 1280x480; before the other calls */
int hd_surfaces(void);          /* the three picture buffers, made once; their addresses for cicaalive_hd in AAP_L1_SHM.  0 = ok */
/* The window is always the whole screen, alone, whatever its size: a narrower one beside the HMI's own windows restarted the car's unit (2026-12-23). */
int hd_pump(int on);            /* on: AA has the focus.  Opens / closes the window, shows a new picture.  1 = one was shown, 0 = none, -1 = not shown, -2 = no window to be had */
extern unsigned hd_shown, hd_late;     /* pictures shown; pictures that came while the one before was being shown */
#endif
