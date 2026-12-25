// nbte_deck_window.hpp - a plugin screen that App Installer's renderer draws over (Add apps, Apps), driven by the knob.
//
// App Installer (apps/deck) has a daemon, deck-qnx, and a renderer, addapps-qnx, that draws a full screen of tiles
// over the HMI. The HMI side is a state whose only item is a list of blank rows: the list gets the knob, this
// header turns its rows into steps for the daemon and follows the daemon's wish of where the HMI should be.
//
//   files in /dev/shmem/nbtdeck (all written whole):
//     cmd       this side -> daemon, one command: "aa open" (the store) | "aa open apps" (the manager) | "aa press" |
//               "aa back" | "aa close"
//     aa_ring   this side -> daemon: a running row count; the daemon takes the steps from it (a cmd file loses notches)
//     aa_nav    daemon -> this side: "list" | "card" | "card2" (the depth: state 0, 1, 2 of the window), "main" (the
//               App Installer's own screen), "open:APP" (an app's main screen, nbte_apps.hpp), "closed" (closed by
//               someone else: a window whose state is still on screen opens again)
//
// Use (the states' ids come from the plugin's XML: every one holds the same <list model=ringModel action=press
// selectAction=select>, a focusEvent per state lets the daemon move the HMI):
//   static nbte::DeckWindow win = {"aa open apps", {720, 722, 724}, {70, 71, 72}, 3, 740, &goMain, &openApp, &log};
//   select action   -> nbte::deckSelect(win, app, parcel)
//   press action    -> nbte::deckPress(win)
//   state k shown   -> nbte::deckShown(win, app, k, on)
//   every 250 ms    -> nbte::deckPoll(win, app)          (while one of the states is up, and a little after)
//
// The window opens on the list's first select or press, not on "shown": a parent screen's preview pane shows a
// state while the cursor only passes its button. It closes when no state of it is shown for two polls.
//
// native = true (Deck's addapps_view=native): the lists hold the screen's real rows, filled by the plugin from the
// daemon's model, and no renderer draws over them. Then there is no ring of blank rows and deckPress is not used: the
// plugin sends "aa tap N" / "aa tapb K" for the row pressed. Open, Back, close and aa_nav work as above.
#ifndef NBTE_DECK_WINDOW_HPP
#define NBTE_DECK_WINDOW_HPP

#include "qnxmini.h"
#include "bmw_pluginapp.hpp"

namespace nbte {

const char* const kDeckStateDir = "/dev/shmem/nbtdeck";
const unsigned kDeckLevels = 3, kDeckRingRows = 2000;

struct DeckWindow {
    const char* openCmd;                           // "aa open", "aa open native" or "aa open apps"
    unsigned states[kDeckLevels];                  // hmiState per depth: the list, a card, a card over a card
    unsigned events[kDeckLevels];                  // focusEvent to each of them
    unsigned levels;                               // how many of them the XML has
    unsigned ringModel;                            // raListModel of the blank rows
    void (*onMain)(bmw::PluginApp* app);           // aa_nav "main"
    bool (*onOpenApp)(const char* app);            // aa_nav "open:APP"
    void (*log)(const char* line);                 // or 0
    bool native;                                   // the plugin fills the lists itself (see above)
    // state
    bool open, shown[kDeckLevels], left[kDeckLevels];
    int row, count, gone, level;                  // level: the depth aa_nav named last
    bool filled;                                   // the blank rows are in the model (every list shares them)
    char nav[48];
};

// ---- the daemon: find, start, talk to it --------------------------------------------------------------------------
struct DeckServer {
    char exe[200], conf[200], plugins[160];
};

inline DeckServer& deckServer() { static DeckServer server; return server; }

inline void deckPath(char* dst, size_t n, const char* name) { snprintf(dst, n, "%s/%s", kDeckStateDir, name); }

inline int deckRead(const char* path, char* buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)cap - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

inline bool deckWrite(const char* name, const char* text) {
    char path[128];
    deckPath(path, sizeof path, name);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return false;
    int n = (int)strlen(text);
    bool ok = write(fd, text, (size_t)n) == n;
    close(fd);
    return ok;
}

/* deck-qnx in one of the plugin folders; false when App Installer is not installed */
inline bool deckFind() {
    static const char* const roots[] = {"/var/opt/hmi/data/ID5/Plugins", "/opt/hmi/ID5/data/rw/Plugins",
                                        "/opt/hmi/ID5/data/ro/Plugins", "/fs/sda0/opt/hmi/ID5/data/rw/Plugins", 0};
    DeckServer& s = deckServer();
    if (s.exe[0]) return true;
    for (int i = 0; roots[i]; i++) {
        snprintf(s.exe, sizeof s.exe, "%s/Deck/deck-qnx", roots[i]);
        if (access(s.exe, F_OK) != 0) continue;
        snprintf(s.conf, sizeof s.conf, "%s/Deck/deck.conf", roots[i]);
        snprintf(s.plugins, sizeof s.plugins, "%s", roots[i]);   // apps go next to Deck itself
        return true;
    }
    s.exe[0] = 0;
    return false;
}

/* pid of a live daemon, 0 if none */
inline int deckPid() {
    char path[128], buf[32];
    deckPath(path, sizeof path, "deck.pid");
    if (deckRead(path, buf, sizeof buf) <= 0) return 0;
    int pid = (int)strtol(buf, 0, 10);
    return pid > 0 && kill(pid, 0) == 0 ? pid : 0;
}

/* Starts the daemon directly (no shell: system() fails inside HmiMain3D): stdio on /dev/null, own process group,
 * default signal dispositions and an empty mask, so it outlives the screen and ignores the HMI's signal setup. */
inline int deckSpawn() {
    DeckServer& s = deckServer();
    int nullfd = open("/dev/null", O_RDWR);
    if (nullfd < 0) return -1;
    int fdmap[3] = {nullfd, nullfd, nullfd};
    struct qm_inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF | QM_SPAWN_SETSIGMASK;
    inh.pgroup = QM_SPAWN_NEWPGROUP;
    inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
    char arg0[] = "deck-qnx", arg1[] = "serve", arg2[] = "--conf", arg4[] = "--plugins";
    char* argv[] = {arg0, arg1, arg2, s.conf, arg4, s.plugins, 0};
    char env0[] = "PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin";
    char env1[] = "LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib";
    char* envp[] = {env0, env1, 0};
    int pid = spawn(s.exe, 3, fdmap, &inh, argv, envp);
    close(nullfd);
    return pid;
}

/* the daemon running (started when it is not); false when App Installer is missing */
inline bool deckEnsure() {
    if (!deckFind()) return false;
    if (deckPid()) return true;
    mkdir(kDeckStateDir, 0777);
    return deckSpawn() > 0;
}

inline bool deckCmd(const char* cmd) {
    char line[80];
    snprintf(line, sizeof line, "%s\n", cmd);
    return deckWrite("cmd", line);
}

// ---- the window ---------------------------------------------------------------------------------------------------
inline void deckLog(const DeckWindow& w, const char* fmt, ...) {
    if (!w.log) return;
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    w.log(line);
}

inline void deckSend(const DeckWindow& w, const char* cmd) {
    bool ok = deckCmd(cmd);
    deckLog(w, "cmd %s -> %d", cmd, (int)ok);
}

inline void deckWriteRing(const DeckWindow& w) {
    char line[24];
    snprintf(line, sizeof line, "%d\n", w.count);
    deckWrite("aa_ring", line);
}

inline void deckFillRing(const DeckWindow& w, bmw::PluginApp* app) {
    bmw::Map<unsigned, bmw::Variant> cells;
    bmw::DataTableBase table(&cells, 1);
    for (unsigned i = 0; i < kDeckRingRows; i++) {
        bmw::Variant& v = cells[i];
        if (v.m_obj) delete v.m_obj;
        v.m_obj = new bmw::Variant::ObjectContainer< bmw::BasicString<char> >(bmw::BasicString<char>(" "));
    }
    app->updateModel(w.ringModel, table);
}

/* the depth an aa_nav text names, -1 for "main" / "open:" / "closed" */
inline int deckNavLevel(const char* nav) {
    if (!strcmp(nav, "list")) return 0;
    if (!strcmp(nav, "card")) return 1;
    if (!strcmp(nav, "card2")) return 2;
    return -1;
}

inline void deckReadNav(char* nav, int cap) {
    char path[128];
    deckPath(path, sizeof path, "aa_nav");
    int n = deckRead(path, nav, cap);
    if (n < 0) nav[0] = 0;
    while (n > 0 && (nav[n - 1] == '\n' || nav[n - 1] == ' ')) nav[--n] = 0;
}

/* The renderer is asked to draw: the list really has the focus. The aa_nav of the last window is taken as seen, so
 * only what the daemon writes for this one moves the HMI. hmiRow: the row the HMI list is on (it keeps it when Back
 * comes from an app); the window opens on the same row, so the knob reaches every row of both. */
/* The HMI's language as a code for deck-qnx and addapps (their texts, apps/deck/src/aa_lang.h): hmiplugin's
 * ResourceManager, getLanguage at vtable +0xc (HMI language numbers: 17 Russian). Unknown -> "en". */
inline int hmiLanguageNumber() {
    typedef void* (*GetRm)();
    typedef int (*GetLang)(void*);
    static GetRm get;
    if (!get) {                                  // weak in HmiMain3D's dynsym: RTLD_DEFAULT misses it on QNX 6.5
        const char* name = "_ZN9hmiplugin18getResourceManagerEv";
        void* self = dlopen(0, QM_RTLD_NOW);
        get = reinterpret_cast<GetRm>(self ? dlsym(self, name) : 0);
        if (!get) get = reinterpret_cast<GetRm>(dlsym(QM_RTLD_DEFAULT, name));
        if (!get) return -1;
    }
    void* holder = get ? get() : 0;
    void* rm = holder ? *reinterpret_cast<void**>(static_cast<char*>(holder) + 8) : 0;
    void** vtbl = rm ? *reinterpret_cast<void***>(rm) : 0;
    return vtbl && vtbl[3] ? reinterpret_cast<GetLang>(vtbl[3])(rm) : -1;
}

inline const char* hmiLanguage() {
    switch (hmiLanguageNumber()) {
    case 1: return "de";
    case 17: return "ru";
    default: return "en";
    }
}

/* the HMI's language for the daemon's texts; the native lists get them as UTF-16 (nbte_deck_list.hpp), Cyrillic too */
inline void deckWriteLanguage() {
    static const char* last;
    const char* code = hmiLanguage();
    if (code != last && deckWrite("hmi_lang", code)) last = code;
}

inline void deckOpen(DeckWindow& w, int hmiRow = 0) {
    if (w.open) return;
    deckWriteLanguage();
    w.open = true;
    w.level = 0;
    deckReadNav(w.nav, sizeof w.nav);
    if (hmiRow <= 0 || strcmp(w.openCmd, "aa open apps")) { deckSend(w, w.openCmd); return; }   // the store: row 0
    char cmd[64];
    snprintf(cmd, sizeof cmd, "%s @%d", w.openCmd, hmiRow);
    deckSend(w, cmd);
}

/* selectAction: the action id, then the row as a big-endian int32. The first report only sets where the list is. */
inline void deckSelect(DeckWindow& w, const bmw::Parcel& p) {
    const unsigned char* d = p.getRawData();
    if (!d || p.size() < 6) return;
    const unsigned n = p.size();
    const int row = (int)((unsigned)d[n - 4] << 24 | (unsigned)d[n - 3] << 16 | (unsigned)d[n - 2] << 8 | d[n - 1]);
    if (w.native) {                                // no ring: the row is the plugin's to map
        if (row >= 0) deckOpen(w);
        w.row = row;
        return;
    }
    deckOpen(w, row);
    if (w.row >= 0 && row != w.row) { w.count += row - w.row; deckWriteRing(w); }
    w.row = row;
}

inline void deckPress(DeckWindow& w) {
    if (!w.open) { deckOpen(w); return; }          // a press before any row report only opens the window
    deckSend(w, "aa press");
}

/* State k shown or hidden. Showing a deeper state does not hide the one under it, and leaving it does not show that
 * one again: a deeper state hidden while the daemon still is at its depth is the Back key. */
inline void deckShown(DeckWindow& w, bmw::PluginApp* app, unsigned k, bool on) {
    if (k >= w.levels) return;
    w.shown[k] = on;
    w.row = -1;                                    // the other list reports its own row next: a new base, no jump
    if (on) {
        deckEnsure();
        if (!w.native && !w.filled) {                  // once: a refill takes seconds, the list drops notches
            deckFillRing(w, app);
            w.filled = true;                           // not in native mode: a later overlay opening needs the rows
        }
        if (!w.native && !w.open) { w.count = 1000; deckWriteRing(w); }   // the base deck-qnx reads as the start
        if (k + 1 < w.levels && w.left[k + 1] && w.open) deckSend(w, "aa back");
        if (k + 1 < w.levels) w.left[k + 1] = false;
        return;
    }
    if (!k || !w.open || w.level < (int)k) return;   // the daemon moved the HMI itself
    bool under = false;
    for (unsigned j = 0; j < k; j++) under = under || w.shown[j];
    if (under) { w.level = (int)k - 1; deckSend(w, "aa back"); }
    else w.left[k] = true;                         // the state under it reports "shown" next
}

inline bool deckAnyShown(const DeckWindow& w) {
    for (unsigned k = 0; k < w.levels; k++)
        if (w.shown[k]) return true;
    return false;
}

inline void deckFollow(DeckWindow& w, bmw::PluginApp* app, const char* nav) {
    int level = deckNavLevel(nav);
    if (level >= (int)w.levels) level = (int)w.levels - 1;
    if (level >= 0) {
        int top = -1;
        for (unsigned k = 0; k < w.levels; k++)
            if (w.shown[k]) top = (int)k;
        w.level = level;
        if (top != level) app->triggerEvent(w.events[level]);
    } else if (!strcmp(nav, "main")) {
        w.open = false;
        if (w.onMain) w.onMain(app);
    } else if (!strncmp(nav, "open:", 5)) {
        w.open = false;
        bool ok = w.onOpenApp && w.onOpenApp(nav + 5);
        deckLog(w, "open %s -> %d", nav + 5, (int)ok);
    }
}

/* Every poll: follow the daemon's aa_nav with the HMI state, close a window left behind (Back from the list, Home,
 * another screen). */
inline void deckPoll(DeckWindow& w, bmw::PluginApp* app) {
    char nav[48];
    deckReadNav(nav, sizeof nav);
    if (w.open && nav[0] && strcmp(nav, w.nav)) {
        snprintf(w.nav, sizeof w.nav, "%s", nav);
        deckLog(w, "nav %s", nav);
        if (!strcmp(nav, "closed")) {              // closed by someone else (App Installer starting): open again
            w.open = false;
            if (deckAnyShown(w)) deckOpen(w);
        } else if (deckAnyShown(w)) deckFollow(w, app, nav);
    }
    if (!w.open || deckAnyShown(w)) { w.gone = 0; return; }
    if (++w.gone >= 2) {
        w.open = false;
        w.gone = 0;
        deckSend(w, "aa close");
    }
}

/* the window goes now (the plugin's parent screen took the focus) */
inline void deckClose(DeckWindow& w) {
    if (!w.open) return;
    w.open = false;
    deckSend(w, "aa close");
}

}   // namespace nbte

#endif
