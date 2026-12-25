/* nbte_screen.h - own full-screen window for a custom UI (SDK UI level 3, `nbte-render`, decision D12).
 *
 * Every custom interface draws through this: an NbteCanvas (nbte_draw, nbte_ttf) shown in a QNX Screen window over
 * the HMI. libscreen is opened at run time (dlopen), so nothing links against it; BDFS_SCREEN_LIB may name another
 * library (the emulator's wrapper that shows the window in the emulator view).
 *
 *   NbteScreen s;
 *   if (nbte_screen_open(&s, 1440, 540, 0, 0) == 0) {
 *       draw into s.canvas ...;
 *       nbte_screen_present(&s);          // copy to the window and post it
 *       nbte_screen_visible(&s, 0);       // hide while the app's HMI screen is not shown
 *   }
 * The canvas is the SDK's R,G,B,A byte order; present converts to the window's RGBA8888 (0xAARRGGBB words).
 * A window alone is not on screen over the HMI: LayerManager composes the HMI's layer. Open it with
 * nbte_screen_open_as and a surface id, then nbte_overlay shows that surface in place of the HMI (nbte_overlay.h).
 */
#ifndef NBTE_SCREEN_H
#define NBTE_SCREEN_H

#include "nbte_draw.h"

typedef struct {
    NbteCanvas canvas;      /* draw here */
    int x, y, visible;
    /* private */
    int (*set_iv)(void *, int, const int *);
    int (*post)(void *, void *, int, const int *, int);
    void *context, *window, *buffer;
    uint8_t *pixels;
    int stride;
} NbteScreen;

/* 0 on success; -1 with a reason printed when libscreen, the window or the canvas memory is missing. */
int nbte_screen_open(NbteScreen *s, int w, int h, int x, int y);
/* the same, the window named as ILM surface `surface` (> 0) so nbte_overlay can show it in place of the HMI */
int nbte_screen_open_as(NbteScreen *s, int w, int h, int x, int y, int surface);
/* the size of the head unit's display (largest up to 1920x1080): 0, or -1 with *w, *h left as they were */
int nbte_screen_display_size(int *w, int *h);
void nbte_screen_present(NbteScreen *s);
void nbte_screen_visible(NbteScreen *s, int on);

#endif
