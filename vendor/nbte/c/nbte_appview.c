/* nbte_appview.c - see nbte_appview.h. */
#include "nbte_appview.h"
#include "qnxmini.h"

int nbte_appview_parse(const char *text) {
    const char *p = strstr(text, "focus ");
    if (!p || (p != text && p[-1] != '\n')) return -1;
    p += 6;
    return *p == '1' ? 1 : *p == '0' ? 0 : -1;
}

void nbte_appview_size(int hmi_w, int hmi_h, int top540, int *w, int *h, int *top) {
    *top = hmi_h > 0 ? (top540 * hmi_h + 270) / 540 : top540;
    *w = hmi_w;
    *h = hmi_h - *top;
}

int nbte_appview_open(NbteAppView *v, const char *run_path, int surface, int top540, const char *self) {
    int hmi_w = 1440, hmi_h = 540, dst[4];
    memset(v, 0, sizeof *v);
    v->focus = -1;
    snprintf(v->run_path, sizeof v->run_path, "%s", run_path);
    if (nbte_overlay_hmi_geometry(&hmi_w, &hmi_h, dst) != 0)
        nbte_screen_display_size(&hmi_w, &hmi_h);         /* the emulator: no LayerManager, the display is the HMI */
    nbte_appview_size(hmi_w, hmi_h, top540, &v->w, &v->h, &v->top);
    if (v->h < 100 || nbte_screen_open_as(&v->screen, v->w, v->h, 0, v->top, surface)) return -1;
    nbte_screen_visible(&v->screen, 0);
    v->ready = nbte_overlay_open_area(&v->overlay, surface, v->w, v->h, v->top, self) == 0;
    return 0;
}

static void apply(NbteAppView *v, int on) {
    if (on) {
        nbte_screen_visible(&v->screen, 1);
        if (v->ready && !v->shown) v->shown = nbte_overlay_show(&v->overlay) == 0;
        else if (v->ready) nbte_overlay_set_visible(&v->overlay, 1);
    } else {
        if (v->ready && v->shown) nbte_overlay_set_visible(&v->overlay, 0);
        nbte_screen_visible(&v->screen, 0);
    }
    v->focus = on;
}

int nbte_appview_poll(NbteAppView *v) {
    char text[128];
    int fd = open(v->run_path, O_RDONLY), n;
    if (fd < 0) return -1;
    n = (int)read(fd, text, sizeof text - 1);
    close(fd);
    text[n > 0 ? n : 0] = 0;
    int focus = nbte_appview_parse(text);
    if (focus < 0) return v->focus > 0;                   /* a half-written file: keep what is shown */
    if (focus != v->focus) apply(v, focus);
    return focus;
}

void nbte_appview_close(NbteAppView *v) {
    nbte_screen_visible(&v->screen, 0);
    if (v->ready) nbte_overlay_restore(&v->overlay);
    v->focus = 0;
}
