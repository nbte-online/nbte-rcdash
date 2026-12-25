/* nbte_screen.c - see nbte_screen.h. QNX only (needs libscreen at run time). */
#include "nbte_screen.h"
#include "qnxmini.h"
#include "nbte_screen_library.h"

enum {
    PROP_BUFFER_SIZE = 5, PROP_FORMAT = 14, PROP_ID_STRING = 20, PROP_RENDER_BUFFERS = 37, PROP_SIZE = 40, PROP_STRIDE = 44,
    PROP_POINTER = 34, PROP_POSITION = 35, PROP_USAGE = 48, PROP_VISIBLE = 51, PROP_ZORDER = 52,
    PROP_DISPLAY_COUNT = 59, PROP_DISPLAYS = 60,
    FORMAT_RGBA8888 = 8, USAGE_READ_WRITE = 6, ZORDER_OVER_HMI = 100,
};

int nbte_screen_open(NbteScreen *s, int w, int h, int x, int y) { return nbte_screen_open_as(s, w, h, x, y, 0); }

/* The largest display up to 1920x1080 (the CID; a car may have 1280x480 where the emulator has 1440x540).
 * Keeps *w, *h and returns -1 when libscreen does not tell. */
int nbte_screen_display_size(int *w, int *h) {
    int (*create_context)(void **, int);
    int (*context_iv)(void *, int, int *);
    int (*context_pv)(void *, int, void **);
    int (*display_iv)(void *, int, int *);
    const char *path = nbte_screen_library();
    void *lib = dlopen(path ? path : "libscreen.so.1", QM_RTLD_NOW), *context = 0, *displays[4];
    if (!lib) lib = dlopen("/usr/lib/libscreen.so.1", QM_RTLD_NOW);
    if (!lib) return -1;
    *(void **)&create_context = dlsym(lib, "screen_create_context");
    *(void **)&context_iv = dlsym(lib, "screen_get_context_property_iv");
    *(void **)&context_pv = dlsym(lib, "screen_get_context_property_pv");
    *(void **)&display_iv = dlsym(lib, "screen_get_display_property_iv");
    int count = 0, best = 0, size[2];
    if (!create_context || !context_iv || !context_pv || !display_iv || create_context(&context, 0)
        || context_iv(context, PROP_DISPLAY_COUNT, &count) || count <= 0) return -1;
    if (count > 4) count = 4;
    if (context_pv(context, PROP_DISPLAYS, displays)) return -1;
    for (int i = 0; i < count; i++)
        if (!display_iv(displays[i], PROP_SIZE, size) && size[0] >= 320 && size[1] >= 200 && size[0] <= 1920
            && size[1] <= 1080 && size[0] * size[1] > best)
            best = size[0] * size[1], *w = size[0], *h = size[1];
    return best ? 0 : -1;
}

/* the window's ID_STRING is the decimal ILM surface id LayerManager registers it under (nbte_overlay) */
static int name_window(void *lib, void *window, int surface) {
    int (*set_cv)(void *, int, int, const char *) = 0;
    *(void **)&set_cv = dlsym(lib, "screen_set_window_property_cv");
    char id[16];
    int n = snprintf(id, sizeof id, "%d", surface);
    if (!set_cv || set_cv(window, PROP_ID_STRING, n, id)) { printf("nbte_screen: no surface id %d\n", surface); return -1; }
    return 0;
}

int nbte_screen_open_as(NbteScreen *s, int w, int h, int x, int y, int surface) {
    int (*create_context)(void **, int);
    int (*create_window_type)(void **, void *, int);
    int (*create_buffers)(void *, int);
    int (*get_window_pv)(void *, int, void **);
    int (*get_buffer_pv)(void *, int, void **);
    int (*get_buffer_iv)(void *, int, int *);
    memset(s, 0, sizeof *s);
    const char *path = nbte_screen_library();
    void *lib = dlopen(path ? path : "libscreen.so.1", QM_RTLD_NOW);
    if (!lib) lib = dlopen("/usr/lib/libscreen.so.1", QM_RTLD_NOW);
    if (!lib) { printf("nbte_screen: no libscreen\n"); return -1; }
#define SYM(var, name) if (!(*(void **)&var = dlsym(lib, name))) { printf("nbte_screen: no %s\n", name); return -1; }
    SYM(create_context, "screen_create_context")
    SYM(create_window_type, "screen_create_window_type")
    SYM(s->set_iv, "screen_set_window_property_iv")
    SYM(create_buffers, "screen_create_window_buffers")
    SYM(get_window_pv, "screen_get_window_property_pv")
    SYM(get_buffer_pv, "screen_get_buffer_property_pv")
    SYM(get_buffer_iv, "screen_get_buffer_property_iv")
    SYM(s->post, "screen_post_window")
#undef SYM
    const int size[2] = { w, h }, pos[2] = { x, y }, format = FORMAT_RGBA8888, usage = USAGE_READ_WRITE;
    const int z = ZORDER_OVER_HMI, vis = 1;
    if (create_context(&s->context, 0) || create_window_type(&s->window, s->context, 0)
        || (surface > 0 && name_window(lib, s->window, surface))
        || s->set_iv(s->window, PROP_FORMAT, &format) || s->set_iv(s->window, PROP_USAGE, &usage)
        || s->set_iv(s->window, PROP_BUFFER_SIZE, size) || s->set_iv(s->window, PROP_SIZE, size)) {
        printf("nbte_screen: window failed\n");
        return -1;
    }
    s->set_iv(s->window, PROP_POSITION, pos);
    s->set_iv(s->window, PROP_ZORDER, &z);
    s->set_iv(s->window, PROP_VISIBLE, &vis);
    if (create_buffers(s->window, 1) || get_window_pv(s->window, PROP_RENDER_BUFFERS, &s->buffer)
        || get_buffer_pv(s->buffer, PROP_POINTER, (void **)&s->pixels) || get_buffer_iv(s->buffer, PROP_STRIDE, &s->stride)
        || !s->pixels || s->stride < w * 4) {
        printf("nbte_screen: buffer failed\n");
        return -1;
    }
    uint8_t *px = malloc((size_t)w * (size_t)h * 4);
    if (!px) { printf("nbte_screen: no memory for the canvas\n"); return -1; }
    nbte_canvas_init(&s->canvas, px, w, h, w * 4);
    s->x = x; s->y = y; s->visible = 1;
    return 0;
}

void nbte_screen_present(NbteScreen *s) {
    const NbteCanvas *c = &s->canvas;
    for (int y = 0; y < c->h; y++) {
        const uint8_t *p = c->px + y * c->stride;
        uint8_t *d = s->pixels + y * s->stride;
        for (int x = 0; x < c->w; x++, p += 4, d += 4) { d[0] = p[2]; d[1] = p[1]; d[2] = p[0]; d[3] = 255; }
    }
    const int dirty[4] = { 0, 0, c->w, c->h };
    s->post(s->window, s->buffer, 1, dirty, 0);
}

void nbte_screen_visible(NbteScreen *s, int on) {
    on = on != 0;
    if (on == s->visible) return;
    s->visible = on;
    s->set_iv(s->window, PROP_VISIBLE, &on);
}
