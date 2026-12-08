/* nbte_apps.hpp - one of our apps opens the screen of another one ("Apps" list in My Vehicle).
 *
 * All HMI plugins live in the same process, so no file or socket is needed: the app that can be opened exports one
 * C function, the caller finds it in the already loaded library and calls it on the HMI thread.
 *
 * An app that can be opened:
 *   1. its XML has an event whose target is its main screen:
 *        <events><focusEvent id="60" target="300" /></events>
 *   2. its source says which PluginApp and which event that is, once, outside any namespace:
 *        NBTE_OPEN_SCREEN(g_live, 60)
 *      (g_live is the app's PluginApp pointer, null while the app is not initialised).
 *   3. to be listed only in "Apps" and have no menu row of its own, its XML entry hooks to the stock main menu
 *      screen (3), which has no list for a row but is a valid parent, so Back returns to the previous screen:
 *        <pluginApp applicationType="Custom" insertStateID="3" entryButtonFocusID="..." ...>
 *
 * The caller:
 *        if (!nbte::openApp("RCDash")) ...   // false: the app is not installed, or it has no NBTE_OPEN_SCREEN
 *
 * The name is the plugin folder name; the library is looked up in the folders the HMI loads plugins from. */
#ifndef NBTE_APPS_HPP
#define NBTE_APPS_HPP

#include "qnxmini.h"

#define NBTE_OPEN_SCREEN_SYMBOL "nbte_open_screen"

#define NBTE_OPEN_SCREEN(app_pointer, event_id)                                         \
    extern "C" __attribute__((visibility("default"))) void nbte_open_screen() {         \
        if (app_pointer) (app_pointer)->triggerEvent(event_id);                         \
    }

namespace nbte {

/* Path of the plugin library of an installed app, or false when no plugin folder holds it. */
inline bool appLibrary(const char* name, char* path, size_t size) {
    static const char* const roots[] = {"/var/opt/hmi/data/ID5/Plugins", "/opt/hmi/ID5/data/rw/Plugins",
                                        "/fs/sda0/opt/hmi/ID5/data/rw/Plugins", 0};
    for (int i = 0; roots[i]; i++) {
        snprintf(path, size, "%s/%s/%s", roots[i], name, name);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        close(fd);
        return true;
    }
    return false;
}

inline bool appInstalled(const char* name) {
    char path[160];
    return appLibrary(name, path, sizeof path);
}

/* Shows the main screen of another app. Call it on the HMI thread (an action handler is one). */
inline bool openApp(const char* name) {
    char path[160];
    if (!appLibrary(name, path, sizeof path)) return false;
    void* library = dlopen(path, QM_RTLD_NOW);   // the HMI has it loaded: this returns the same library
    if (!library) return false;
    void (*open)() = reinterpret_cast<void (*)()>(dlsym(library, NBTE_OPEN_SCREEN_SYMBOL));
    if (!open) return false;
    open();
    return true;
}

}   // namespace nbte

#endif
