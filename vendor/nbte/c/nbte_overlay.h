/* nbte_overlay.h - show an NbteScreen window in place of the HMI through LayerManagerControl (custom UI route G).
 *
 * A QNX Screen window alone is not on screen over the HMI: LayerManager composes layer 0x80000000, whose render
 * order holds the HMI's own surface 256. While shown, this module makes that layer hold only our surface and hides
 * 256; restore puts the original order and 256's visibility back. The HMI keeps taking the controller while it is
 * hidden, so the app's plugin still gets every turn and press.
 *
 *   int main(int argc, char **argv) {
 *       if (nbte_overlay_guard_main(argc, argv)) return 0;      // this process is the guard of another one
 *       NbteScreen s; NbteOverlay o;
 *       nbte_screen_open_as(&s, 1440, 540, 0, 0, NBTE_OVERLAY_SURFACE);
 *       if (nbte_overlay_open(&o, NBTE_OVERLAY_SURFACE, 1440, 540, argv[0]) == 0) {
 *           ... draw, nbte_screen_present(&s);
 *           nbte_overlay_show(&o);       // 0 = shown; -1 = the HMI stays as it was
 *           ...
 *           nbte_overlay_restore(&o);    // the HMI back exactly as it was
 *       }
 *   }
 *
 * Area mode (NBT-218, nbte_overlay_open_area): the way the stock browser shows its layer. The HMI stays visible and
 * keeps its status bar (home icon, title, clock); our surface goes over it only below the top `top` HMI pixels.
 * Show it while the app's plugin state has the focus and hide it when the focus goes (a popup, a notification,
 * Back): nbte_overlay_set_visible is one LayerManagerControl call, the HMI's own popups then draw as usual.
 *
 * Safety: open refuses unless 256 is on layer 0x80000000 and visible (the usual state). While shown, a restore file
 * in /dev/shmem holds the restore commands, and a guard process (the same program, spawned with
 * --nbte-overlay-guard PID FILE) runs them when the app's process ends in any way. With BDFS_SCREEN_LIB set (the
 * emulator's wrapper, which shows the window itself) open returns -1 and LayerManager is left alone: in the
 * emulator a hidden 256 also stops the keys reaching the HMI. LMC= in the environment names
 * another LayerManagerControl. The parse and command helpers have no side effects (host test: tests/overlay_host.c).
 */
#ifndef NBTE_OVERLAY_H
#define NBTE_OVERLAY_H

#define NBTE_OVERLAY_SURFACE 3420         /* our ILM surface id; the window's ID_STRING carries it */
#define NBTE_OVERLAY_HMI_SURFACE 256
#define NBTE_OVERLAY_LAYER "0x80000000"

typedef struct {
    int surface, w, h, shown;
    char order[256];                      /* the layer's original render order, "256" or "256,300" */
    int hmi_visible;                      /* surface 256's original visibility */
    int area_top;                         /* area mode: HMI pixels left to the HMI at the top; -1 = whole screen */
    int visible;                          /* area mode: our surface currently visible */
    int crop_top;                         /* area mode: rows at the top of our window LayerManager leaves out */
    int dst[4];                           /* 256's destination region on the screen (x y w h), ours goes there */
    char restore_path[96], self[160];
} NbteOverlay;

/* 0 when the HMI stands the usual way (o is ready to show); -1 with a reason printed. Starts no guard yet. */
int nbte_overlay_open(NbteOverlay *o, int surface, int w, int h, const char *self);
int nbte_overlay_show(NbteOverlay *o);
/* Area mode: as open, but the HMI stays shown and ours covers it below its top `top` pixels; w x h is our window,
 * the HMI's width and its height less `top` (from nbte_overlay_hmi_geometry). Show once, then toggle with
 * set_visible on focus; restore as usual. */
int nbte_overlay_open_area(NbteOverlay *o, int surface, int w, int h, int top, const char *self);
/* Area mode, before show: LayerManager shows our window from row `rows` down, so a program that draws its own header
 * (the Browser engine) can give it a window `rows` taller and the header stays off screen. 0, or -1 outside area
 * mode. */
int nbte_overlay_crop_top(NbteOverlay *o, int rows);
/* Area mode, after show: our surface on (1) or off (0); 0 when done or already so. */
int nbte_overlay_set_visible(NbteOverlay *o, int visible);
void nbte_overlay_restore(NbteOverlay *o);
/* The HMI's own surface 256: its size (what the HMI draws, 1280x480 on some cars where the emulator has 1440x540)
 * and where LayerManager puts it on the screen. Draw a window of that size and it lands where the HMI was.
 * 0, or -1 with w, h, dst left as they were (no LayerManagerControl, no surface 256). */
int nbte_overlay_hmi_geometry(int *w, int *h, int dst[4]);
/* 1 when argv asks for the guard: it has run to the end (the watched process is gone); main returns then. */
int nbte_overlay_guard_main(int argc, char **argv);

/* helpers, no side effects */
int nbte_overlay_parse_order(const char *text, char *out, int cap);   /* count of ids, -1 when not found */
int nbte_overlay_parse_visibility(const char *text);                  /* 0 / 1, -1 when not found */
int nbte_overlay_has_surface(const char *text, int surface);
/* "- original size: x=W, y=H" -> 2 values, "- destination region: x=.., y=.., w=.., h=.." -> 4; -1 when absent */
int nbte_overlay_parse_numbers(const char *text, const char *key, int *out, int count);
int nbte_overlay_commands(const NbteOverlay *o, int show, char *out, int cap);   /* LMC argument lines */

#endif
