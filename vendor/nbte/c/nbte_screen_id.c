/* nbte_screen_id.c - a QNX Screen library in front of the real one that names every new window with a LayerManager
 * surface id (NBT-219). For a program we do not rebuild that opens its Screen library by the BDFS_SCREEN_LIB path
 * (the Browser engine wkscreen): its window then gets the ILM surface id nbte_overlay needs to place it.
 *
 *   build:  source nbte/c/qnx-build.sh; qnx_lib OUT/nbte-screen-id.so nbte-screen-id.so nbte/c/nbte_screen_id.c
 *   use:    BDFS_SCREEN_LIB=<dir>/nbte-screen-id.so NBTE_SURFACE_ID=3421 [NBTE_SCREEN_NEXT=<lib>] program ...
 *
 * Every function forwards to NBTE_SCREEN_NEXT (default libscreen.so.1, then /usr/lib/libscreen.so.1): in the
 * emulator that is the sidecar wrapper, which shows the window itself. After screen_create_window(_type) succeeds
 * the window's ID_STRING becomes NBTE_SURFACE_ID; a library without screen_set_window_property_cv leaves it unnamed.
 * Only the calls the Browser engine and nbte_screen make are here; add one with FORWARD when a program needs it.
 * Host test: tests/test_screen_id.py (a fake libscreen records the calls).
 */
#include "qnxmini.h"

enum { PROP_ID_STRING = 20 };

static void *next_lib(void) {
    static void *lib;
    if (lib) return lib;
    const char *path = getenv("NBTE_SCREEN_NEXT");
    if (path && *path) lib = dlopen(path, QM_RTLD_NOW);
    if (!lib) lib = dlopen("libscreen.so.1", QM_RTLD_NOW);
    if (!lib) lib = dlopen("/usr/lib/libscreen.so.1", QM_RTLD_NOW);
    if (!lib) printf("nbte_screen_id: no Screen library to forward to\n");
    return lib;
}

static void *next_symbol(const char *name) {
    void *lib = next_lib();
    return lib ? dlsym(lib, name) : 0;
}

/* one exported function that calls the same one of the next library; -1 when it has none */
#define FORWARD(name, params, args)                                  \
    int name params {                                                \
        static int (*real) params;                                   \
        if (!real) *(void **)&real = next_symbol(#name);             \
        return real ? real args : -1;                                \
    }

FORWARD(screen_create_context, (void **context, int type), (context, type))
FORWARD(screen_destroy_context, (void *context), (context))
FORWARD(screen_destroy_window, (void *window), (window))
FORWARD(screen_set_window_property_iv, (void *window, int prop, const int *value), (window, prop, value))
FORWARD(screen_set_window_property_cv, (void *window, int prop, int len, const char *value),
        (window, prop, len, value))
FORWARD(screen_get_window_property_iv, (void *window, int prop, int *value), (window, prop, value))
FORWARD(screen_get_window_property_pv, (void *window, int prop, void **value), (window, prop, value))
FORWARD(screen_create_window_buffers, (void *window, int count), (window, count))
FORWARD(screen_get_buffer_property_iv, (void *buffer, int prop, int *value), (buffer, prop, value))
FORWARD(screen_get_buffer_property_pv, (void *buffer, int prop, void **value), (buffer, prop, value))
FORWARD(screen_post_window, (void *window, void *buffer, int count, const int *dirty, int flags),
        (window, buffer, count, dirty, flags))
FORWARD(screen_get_context_property_iv, (void *context, int prop, int *value), (context, prop, value))
FORWARD(screen_get_context_property_pv, (void *context, int prop, void **value), (context, prop, value))
FORWARD(screen_get_display_property_iv, (void *display, int prop, int *value), (display, prop, value))

/* the id from NBTE_SURFACE_ID on a window just made; quiet when it is not set */
static void name_window(void *window) {
    const char *id = getenv("NBTE_SURFACE_ID");
    if (!id || !*id) return;
    if (screen_set_window_property_cv(window, PROP_ID_STRING, (int)strlen(id), id))
        printf("nbte_screen_id: window not named %s\n", id);
    else
        printf("nbte_screen_id: window named %s\n", id);
}

int screen_create_window_type(void **window, void *context, int type) {
    static int (*real)(void **, void *, int);
    if (!real) *(void **)&real = next_symbol("screen_create_window_type");
    int r = real ? real(window, context, type) : -1;
    if (r == 0 && window && *window) name_window(*window);
    return r;
}

int screen_create_window(void **window, void *context) {
    static int (*real)(void **, void *);
    if (!real) *(void **)&real = next_symbol("screen_create_window");
    int r = real ? real(window, context) : -1;
    if (r == 0 && window && *window) name_window(*window);
    return r;
}
