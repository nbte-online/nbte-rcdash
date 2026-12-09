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
 *   4. to be listed in "Apps", its nbtapp.ini (installed next to the plugin) says so; the row shows its title:
 *        title=RaceChrono Display
 *        apps_list=yes                       (first: the row goes on top, App Installer uses it)
 *
 * The caller:
 *        if (!nbte::openApp("RCDash")) ...   // false: the app is not installed, or it has no NBTE_OPEN_SCREEN
 *        nbte::ListedApp rows[24];
 *        unsigned n = nbte::listApps(rows, 24);   // installed apps with apps_list, "first" ones on top, then by title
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

const char* const kPluginRoots[] = {"/var/opt/hmi/data/ID5/Plugins", "/opt/hmi/ID5/data/rw/Plugins",
                                    "/fs/sda0/opt/hmi/ID5/data/rw/Plugins", 0};

/* Path of the plugin library of an installed app, or false when no plugin folder holds it. */
inline bool appLibrary(const char* name, char* path, size_t size) {
    for (int i = 0; kPluginRoots[i]; i++) {
        snprintf(path, size, "%s/%s/%s", kPluginRoots[i], name, name);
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

/* One row of the "Apps" list: the plugin folder name (for openApp) and the title from its nbtapp.ini. */
struct ListedApp {
    char plugin[32];
    char title[48];
    bool first;
};

/* Value of KEY in nbtapp.ini text (lines "key=value", '#' comments), copied into out; false when absent. */
inline bool iniValue(const char* text, const char* key, char* out, size_t size) {
    size_t keyLength = strlen(key);
    for (const char* line = text; *line; ) {
        const char* end = line;
        while (*end && *end != '\n') end++;
        if (strncmp(line, key, keyLength) == 0 && line[keyLength] == '=') {
            const char* value = line + keyLength + 1;
            size_t n = (size_t)(end - value);
            while (n && (value[n - 1] == '\r' || value[n - 1] == ' ')) n--;
            if (n >= size) n = size - 1;
            memcpy(out, value, n);
            out[n] = 0;
            return true;
        }
        line = *end ? end + 1 : end;
    }
    return false;
}

inline int compareTitles(const char* a, const char* b) {
    for (;; a++, b++) {
        int x = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a, y = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
        if (x != y || !x) return x - y;
    }
}

/* Reads PLUGIN_DIR/nbtapp.ini into row when it asks for the "Apps" list. */
inline bool readListed(const char* root, const char* plugin, ListedApp* row) {
    char path[160], text[2048], flag[16];
    snprintf(path, sizeof path, "%s/%s/nbtapp.ini", root, plugin);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    long n = (long)read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0) return false;
    text[n] = 0;
    if (!iniValue(text, "apps_list", flag, sizeof flag)) return false;
    if (strcmp(flag, "yes") != 0 && strcmp(flag, "first") != 0) return false;
    snprintf(row->plugin, sizeof row->plugin, "%s", plugin);
    if (!iniValue(text, "title", row->title, sizeof row->title) || !row->title[0])
        snprintf(row->title, sizeof row->title, "%s", plugin);
    row->first = strcmp(flag, "first") == 0;
    return true;
}

inline bool listedBefore(const ListedApp& a, const ListedApp& b) {
    if (a.first != b.first) return a.first;
    return compareTitles(a.title, b.title) < 0;
}

/* Installed apps whose nbtapp.ini has apps_list=yes / first, sorted; returns how many were written (<= max). A
 * plugin found in two roots is listed once (the first root wins); roots: for host tests. Reads a few small files:
 * call it when the list screen gets the focus. */
inline unsigned listApps(ListedApp* rows, unsigned max, const char* const* roots = kPluginRoots) {
    unsigned count = 0;
    for (int r = 0; roots[r] && count < max; r++) {
        DIR* dir = opendir(roots[r]);
        if (!dir) continue;
        for (void* entry; count < max && (entry = readdir(dir)) != 0; ) {
            const char* name = qm_dirent_name(entry);
            if (name[0] == '.' || strlen(name) >= sizeof rows[0].plugin) continue;
            bool seen = false;
            for (unsigned i = 0; i < count && !seen; i++) seen = strcmp(rows[i].plugin, name) == 0;
            if (!seen && readListed(roots[r], name, &rows[count])) count++;
        }
        closedir(dir);
    }
    for (unsigned i = 1; i < count; i++)   // insertion sort: a couple of dozen rows at most
        for (unsigned j = i; j > 0 && listedBefore(rows[j], rows[j - 1]); j--) {
            ListedApp t = rows[j]; rows[j] = rows[j - 1]; rows[j - 1] = t;
        }
    return count;
}

}   // namespace nbte

#endif
