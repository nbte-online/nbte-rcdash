/* nbte_appview.h - an app's own full-screen view that the HMI manages like one of its screens (NBT-218).
 *
 * The way the stock browser shows its layer: the HMI stays on screen with its title bar (home, the state's title),
 * the app's window covers it below that bar, and only while the app's plugin state has the focus. A popup, a
 * notification or Back takes the focus: the window hides at once (one LayerManagerControl call) and the HMI's own
 * popup shows as usual; the focus back shows it again. Leaving the state ends the program.
 *
 * Two halves talk through one small file, the run file (e.g. /dev/shmem/<app>/view):
 *   plugin (nbte_appview.hpp): state shown -> writes "focus 1" and starts the program; focus -> "focus 0|1";
 *                              state hidden -> removes the file.
 *   program (this file):       nbte_appview_open, then a loop: nbte_appview_poll (< 0: the file is gone, end),
 *                              draw and nbte_screen_present only when something changed; nbte_appview_close.
 *
 *   static NbteAppView v;
 *   if (nbte_overlay_guard_main(argc, argv)) return 0;
 *   if (nbte_appview_open(&v, "/dev/shmem/myapp/view", NBTE_OVERLAY_SURFACE, NBTE_APPVIEW_TOP, argv[0])) return 1;
 *   while (nbte_appview_poll(&v) >= 0) { if (changed) { draw(&v.screen.canvas); nbte_screen_present(&v.screen); }
 *                                        usleep(100000); }
 *   nbte_appview_close(&v);
 *
 * In the emulator (BDFS_SCREEN_LIB set) LayerManager is not used: the window itself is shown and hidden.
 */
#ifndef NBTE_APPVIEW_H
#define NBTE_APPVIEW_H

#include "nbte_overlay.h"
#include "nbte_screen.h"

#define NBTE_APPVIEW_TOP 64        /* the HMI's title bar at 540 lines; scaled to the HMI's own height */

typedef struct {
    NbteScreen screen;             /* draw into screen.canvas: w x h below the title bar */
    NbteOverlay overlay;
    char run_path[96];
    int w, h, top;                 /* the window and the title bar it leaves, in HMI pixels */
    int ready;                     /* the overlay is open (a car), 0 in the emulator */
    int shown;                     /* the overlay was shown once */
    int focus;                     /* the last focus applied: -1 none yet */
} NbteAppView;

/* The focus in a run file's text: 1, 0, or -1 when the text has no "focus N" line. */
int nbte_appview_parse(const char *text);
/* The window's size for an HMI of hmi_w x hmi_h with a title bar of top540 at 540 lines: *top, *w, *h. */
void nbte_appview_size(int hmi_w, int hmi_h, int top540, int *w, int *h, int *top);
/* Opens the window (hidden) and the overlay; 0, or -1 when there is no window. */
int nbte_appview_open(NbteAppView *v, const char *run_path, int surface, int top540, const char *self);
/* Reads the run file and shows or hides the window: -1 when the file is gone (end), else the focus (0 or 1). */
int nbte_appview_poll(NbteAppView *v);
/* Hides the window and gives the HMI its layer back. */
void nbte_appview_close(NbteAppView *v);

#endif
