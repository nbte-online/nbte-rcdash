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
    char restore_path[96], self[160];
} NbteOverlay;

/* 0 when the HMI stands the usual way (o is ready to show); -1 with a reason printed. Starts no guard yet. */
int nbte_overlay_open(NbteOverlay *o, int surface, int w, int h, const char *self);
int nbte_overlay_show(NbteOverlay *o);
void nbte_overlay_restore(NbteOverlay *o);
/* 1 when argv asks for the guard: it has run to the end (the watched process is gone); main returns then. */
int nbte_overlay_guard_main(int argc, char **argv);

/* helpers, no side effects */
int nbte_overlay_parse_order(const char *text, char *out, int cap);   /* count of ids, -1 when not found */
int nbte_overlay_parse_visibility(const char *text);                  /* 0 / 1, -1 when not found */
int nbte_overlay_has_surface(const char *text, int surface);
int nbte_overlay_commands(const NbteOverlay *o, int show, char *out, int cap);   /* LMC argument lines */

#endif
