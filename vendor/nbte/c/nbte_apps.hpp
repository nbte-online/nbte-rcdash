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
 *      An app that must also work on a unit without "Apps" hooks its entry to the ConnectedDrive apps menu instead
 *      (insertAfterFocusID="7514" insertStateID="50") and calls, in its start function,
 *        nbte::showEntryWithoutApps(app, 1)   // 1 = the id of its <entryButton>
 *      so the row is there only while "Apps" is not installed.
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
 * An app made of web pages (web=index.html in nbtapp.ini) needs none of 1-3: openApp shows it in Browser's screen.
 *
 * The name is the plugin folder name; the library is looked up in the folders the HMI loads plugins from.
 *
 * A card of its own on the home screen (App Installer >= 1.7.0 builds the cards past the stock six from these):
 *   one line per pad the app offers for a card, in its nbtapp.ini:
 *        card=<card>|<pad id>|<variant name>[|<file>:<key>]
 *        card=Weather|950|Weather|/dev/shmem/weather/current.txt:place
 *        card=Weather|951|Weather (picture)|/dev/shmem/weather/current.txt:place
 *   <card> names the card (its title and its group in Contents of main menu; apps may share one card), <pad id> is a
 *   <pad> of the app's XML (registered as for the ConnectedDrive tile, see nbte_pad.hpp), <variant name> the row in
 *   Contents of main menu. The optional <file>:<key> gives a live title: the value of key=... in that text file
 *   when it is there and not empty (the weather card shows the city). A press on the card opens the app (openApp).
 *        nbte::CardDecl cards[16];
 *        unsigned n = nbte::listCards(cards, 16);   // by plugin folder name, then line order */
#ifndef NBTE_APPS_HPP
#define NBTE_APPS_HPP

#include "bmw_pluginapp.hpp"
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

/* The app's own menu row, shown only on a unit that has no "Apps" to open the app from. */
inline void showEntryWithoutApps(bmw::PluginApp* app, unsigned entryButton) {
    bmw::Parcel visible(!appInstalled("Apps"));
    app->setProperty(entryButton, bmw::kPropVisible, visible);
}

/* An exported symbol of another installed app's plugin, or 0 when the app or the symbol is not there. */
inline void* appSymbol(const char* name, const char* symbol) {
    char path[160];
    if (!appLibrary(name, path, sizeof path)) return 0;
    void* library = dlopen(path, QM_RTLD_NOW);   // the HMI has it loaded: this returns the same library
    return library ? dlsym(library, symbol) : 0;
}

/* Calls `extern "C" void symbol()` of another installed app; false when the app or the symbol is not there. Call it
 * on the HMI thread (an action handler is one). */
inline bool callApp(const char* name, const char* symbol) {
    void (*call)() = reinterpret_cast<void (*)()>(appSymbol(name, symbol));
    if (!call) return false;
    call();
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

/* A web app (web=PAGE in its nbtapp.ini, no plugin library) opens in Browser's screen: Browser finds its name here. */
const char* const kWantPath = "/dev/shmem/browser/want";

inline bool openWebApp(const char* name) {
    char path[160], text[2048], page[64];
    long n = 0;
    for (int i = 0; kPluginRoots[i] && n <= 0; i++) {
        snprintf(path, sizeof path, "%s/%s/nbtapp.ini", kPluginRoots[i], name);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        n = (long)read(fd, text, sizeof text - 1);
        close(fd);
    }
    if (n <= 0) return false;
    text[n] = 0;
    if (!iniValue(text, "web", page, sizeof page) || !page[0]) return false;
    int fd = open(kWantPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    write(fd, name, strlen(name));
    close(fd);
    if (callApp("Browser", NBTE_OPEN_SCREEN_SYMBOL)) return true;
    unlink(kWantPath);                           // Browser is not installed
    return false;
}

/* Shows the main screen of another app (its NBTE_OPEN_SCREEN), or its page when it is a web app. */
inline bool openApp(const char* name) { return callApp(name, NBTE_OPEN_SCREEN_SYMBOL) || openWebApp(name); }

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

/* One card=... line of an installed app's nbtapp.ini (see the top of this file). */
struct CardDecl {
    char plugin[32];    // the app folder: opened by a press on the card
    char card[24];      // card name: title and group in Contents of main menu
    char variant[32];   // row in Contents of main menu
    char titleFile[128];   // live title source, "" = none
    char titleKey[16];
    unsigned pad;       // <pad id> in the app's XML
};

/* Copies the next '|' field of `p` (spaces around it trimmed) into out; returns the text after the field. */
inline const char* cardField(const char* p, const char* end, char* out, size_t size) {
    while (p < end && *p == ' ') p++;
    const char* stop = p;
    while (stop < end && *stop != '|') stop++;
    size_t n = (size_t)(stop - p);
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\r')) n--;
    if (n >= size) n = size - 1;
    memcpy(out, p, n);
    out[n] = 0;
    return stop < end ? stop + 1 : stop;
}

/* Parses one "card=" value (line..end) into decl; false when a required field is missing. */
inline bool parseCard(const char* line, const char* end, const char* plugin, CardDecl* decl) {
    char pad[12], title[160];
    memset(decl, 0, sizeof *decl);
    snprintf(decl->plugin, sizeof decl->plugin, "%s", plugin);
    line = cardField(line, end, decl->card, sizeof decl->card);
    line = cardField(line, end, pad, sizeof pad);
    line = cardField(line, end, decl->variant, sizeof decl->variant);
    cardField(line, end, title, sizeof title);
    decl->pad = (unsigned)strtol(pad, 0, 10);
    char* colon = title;
    while (*colon && *colon != ':') colon++;
    if (*colon == ':' && colon > title && colon[1]) {
        *colon = 0;
        snprintf(decl->titleFile, sizeof decl->titleFile, "%s", title);
        snprintf(decl->titleKey, sizeof decl->titleKey, "%s", colon + 1);
    }
    return decl->card[0] && decl->pad && decl->variant[0];
}

/* The card=... lines of PLUGIN's nbtapp.ini appended to out[*count..max). */
inline void readCards(const char* root, const char* plugin, CardDecl* out, unsigned* count, unsigned max) {
    char path[160], text[2048];
    snprintf(path, sizeof path, "%s/%s/nbtapp.ini", root, plugin);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    long n = (long)read(fd, text, sizeof text - 1);
    close(fd);
    text[n > 0 ? n : 0] = 0;
    for (const char* line = text; *line && *count < max; ) {
        const char* end = line;
        while (*end && *end != '\n') end++;
        if (strncmp(line, "card=", 5) == 0 && parseCard(line + 5, end, plugin, &out[*count])) ++*count;
        line = *end ? end + 1 : end;
    }
}

/* Every card=... line of the installed apps: by plugin folder name, then line order; a plugin found in two roots is
 * read once (the first root wins). Returns how many were written (<= max). */
inline unsigned listCards(CardDecl* out, unsigned max, const char* const* roots = kPluginRoots) {
    char seen[24][32];
    unsigned plugins = 0, count = 0;
    for (int r = 0; roots[r]; r++) {
        DIR* dir = opendir(roots[r]);
        if (!dir) continue;
        for (void* entry; plugins < 24 && (entry = readdir(dir)) != 0; ) {
            const char* name = qm_dirent_name(entry);
            bool known = name[0] == '.' || strlen(name) >= sizeof seen[0];
            for (unsigned i = 0; i < plugins && !known; i++) known = strcmp(seen[i], name) == 0;
            if (known) continue;
            snprintf(seen[plugins++], sizeof seen[0], "%s", name);
            unsigned before = count;
            readCards(roots[r], name, out, &count, max);
            for (unsigned i = before; i < count; i++)   // keep plugin order: insert this plugin's block in place
                for (unsigned j = i; j > 0 && compareTitles(out[j].plugin, out[j - 1].plugin) < 0; j--) {
                    CardDecl t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
                }
        }
        closedir(dir);
    }
    return count;
}

/* The card's title now: the value of its title key when the file has a non-empty one, else the card name. */
inline void cardTitleNow(const CardDecl& decl, char* out, size_t size) {
    snprintf(out, size, "%s", decl.card);
    if (!decl.titleFile[0]) return;
    char text[1024], value[64];
    int fd = open(decl.titleFile, O_RDONLY);
    if (fd < 0) return;
    long n = (long)read(fd, text, sizeof text - 1);
    close(fd);
    text[n > 0 ? n : 0] = 0;
    if (iniValue(text, decl.titleKey, value, sizeof value) && value[0]) snprintf(out, size, "%s", value);
}

}   // namespace nbte

#endif
