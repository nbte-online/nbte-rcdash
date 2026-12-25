/* nbte_tilestate.hpp - show plugin widgets (pads) in another home tile than ConnectedDrive.
 *
 * Why: CRhmiPadService in HmiMain3D (the service behind plugin pads) is written for one tile: every call it makes to
 * CHmiPadManager passes the fixed padState 2230, the ConnectedDrive tile. All home tiles have the same RHMITable slot
 * in their pad layouts, so that constant is the only thing that ties plugin pads to ConnectedDrive
 * (docs/connecteddrive-weather.md 18.13).
 *
 * What: in our own process (plugins run inside HmiMain3D) the `movw rN, #state` immediates of the three
 * CHmiPadManager calls (show content, clear, replacement graphic) get the state of the chosen tile. The choice of
 * the pad, the LUM link and Contents of main menu stay on ConnectedDrive: the user still picks the widget there, it
 * is drawn in the chosen tile. Nothing is written to disk: each patched 4 KB code page is copied to a RAM file and
 * mapped over the original (MAP_PRIVATE | MAP_FIXED); the text is a shared file mapping, mprotect gives EACCES.
 * Every site is checked first (a movw with a home tile state); on other firmware nothing is changed. A restart of
 * the HMI drops the patch. Can run at any time: the sites are read when a pad is shown, not cached.
 *
 *   unsigned state = nbte::homeTileState("navigation");   // 0 for an unknown name
 *   nbte::tileStatePatch(state, log);                      // 0 = patched, -1 = other firmware, -2 = remap failed
 *
 * A tap on the tile still goes to the tile's own pad controller (Communication opens the phone menu). For the tiles
 * in kTileTaps the padClicked slot of that controller's vtable can point to a handler of ours instead; the handler
 * gets the controller and may call the stock one (tileTapStock) when it has nothing to open:
 *
 *   int onTap(void* controller) { return nbte::openApp("Apps") ? 1 : nbte::tileTapStock(2162)(controller); }
 *   nbte::tileTapPatch(2162, &onTap, log);                 // same return values as tileStatePatch
 *
 * Two tiles at once: tileStatePatch moves every plugin pad. padShowInTile instead shows one registered pad in
 * one tile, once, with the stock code: it finds CRhmiPadService in the heap (nbte_hmiscan.hpp, by its vtables),
 * looks the pad up in its map and makes the same CHmiPadManager call as the stock show, with that tile's state.
 * ConnectedDrive keeps the user's own choice:
 *
 *   nbte::padShowInTile(750, 2162, log);   // 0 = shown, -1 = no pad service, -2 = pad 750 not registered yet
 *
 * Tiles (padState from CHmiPadManager::registerControllerForPadState, checked in the emulator): media 2156,
 * navigation 2157, communication 2162, myvehicle 2180, notifications 2181, connecteddrive 2230.
 */
#ifndef NBTE_TILESTATE_HPP
#define NBTE_TILESTATE_HPP

#include "qnxmini.h"
#include "nbte_hmiscan.hpp"

namespace nbte {

struct HomeTile {
    const char* name;
    unsigned state;
};

static const HomeTile kHomeTiles[] = {{"connecteddrive", 2230}, {"media", 2156},      {"communication", 2162},
                                      {"navigation", 2157},     {"myvehicle", 2180}, {"notifications", 2181}};
static const unsigned kHomeTileCount = sizeof kHomeTiles / sizeof kHomeTiles[0];

/* CHmiPadManager calls of CRhmiPadService in the ID6 HmiMain3D: setPadContent (vtbl+0x10) and the clean-up
 * (vtbl+0x14) in setActivePadViewInternal, setPadContent in displayReplacementGraphic. */
static const unsigned kTileStateSites[] = {0x10618a0, 0x1061b60, 0x1060730};
static const unsigned kTileStateSiteCount = sizeof kTileStateSites / sizeof kTileStateSites[0];
static const unsigned kTileStatePage = 0x1000;

/* The tap on a home tile: CHmi<Tile>PadController::padClicked(this) is vtable slot 21 of the tile's controller and
 * returns 1 when handled. `slot` is the address of that vtable entry, `stock` the function it holds on the ID6
 * HmiMain3D. Communication: the stock handler opens the phone menu (state 30, or 0x1fa with a phone). */
struct TileTap {
    unsigned state;
    unsigned slot;
    unsigned stock;
};
static const TileTap kTileTaps[] = {{2162, 0x2c78284, 0xbeff80}};
static const unsigned kTileTapCount = sizeof kTileTaps / sizeof kTileTaps[0];
typedef int (*TileTapHandler)(void* controller);

/* The padState of a tile name ("navigation", "navigation\n"); 0 when the name is not a home tile. */
inline unsigned homeTileState(const char* text) {
    size_t n = 0;
    while (text[n] && text[n] != '\n' && text[n] != '\r' && text[n] != ' ') n++;
    for (unsigned i = 0; i < kHomeTileCount; i++)
        if (strlen(kHomeTiles[i].name) == n && strncmp(kHomeTiles[i].name, text, n) == 0) return kHomeTiles[i].state;
    return 0;
}

inline bool isHomeTileState(unsigned state) {
    for (unsigned i = 0; i < kHomeTileCount; i++)
        if (kHomeTiles[i].state == state) return true;
    return false;
}

/* ARM `movw rd, #imm16` (A1 encoding) with the condition and register of an existing movw. */
inline unsigned tileStateMovw(unsigned word, unsigned imm) {
    return (word & 0xfff0f000u) | ((imm >> 12) << 16) | (imm & 0xfffu);
}

/* The kTileTaps row of a tile state, or 0 when a tap on that tile cannot be taken over. */
inline const TileTap* tileTap(unsigned state) {
    for (unsigned i = 0; i < kTileTapCount; i++)
        if (kTileTaps[i].state == state) return &kTileTaps[i];
    return 0;
}

/* The stock tap handler of a tile, to call from an own handler; 0 when the tile is not in kTileTaps. */
inline TileTapHandler tileTapStock(unsigned state) {
    const TileTap* tap = tileTap(state);
    return tap ? reinterpret_cast<TileTapHandler>(tap->stock) : 0;
}

/* True for `movw rN, #s` with s a home tile state: a site the patch may change, patched or not. */
inline bool tileStateSiteOk(unsigned word) {
    if ((word & 0x0ff00000u) != 0x03000000u) return false;
    return isHomeTileState(((word >> 4) & 0xf000u) | (word & 0xfffu));
}

#ifdef QNX_TARGET

/* Copies one code page, sets `count` words on it (addresses in `where`, values in `value`), maps the copy over the
 * original in one call (other threads never see a hole). The RAM file is unlinked at once: the mapping keeps it
 * alive. `prot` is the protection of the new mapping (a data page needs QM_PROT_READ | QM_PROT_WRITE). */
inline int remapCodeWords(unsigned page, const unsigned* where, const unsigned* value, unsigned count,
                          int prot = QM_PROT_READ | QM_PROT_EXEC) {
    static unsigned char copy[kTileStatePage];
    memcpy(copy, reinterpret_cast<void*>(page), kTileStatePage);
    for (unsigned i = 0; i < count; i++)
        if ((where[i] & ~(kTileStatePage - 1)) == page) memcpy(copy + (where[i] - page), &value[i], 4);
    const char* path = "/dev/shmem/nbte-tilestate.page";
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    bool written = write(fd, copy, kTileStatePage) == (ssize_t)kTileStatePage;
    void* mapped = written ? mmap(reinterpret_cast<void*>(page), kTileStatePage, prot,
                                  QM_MAP_PRIVATE | QM_MAP_FIXED, fd, 0) : 0;
    close(fd);
    unlink(path);
    return mapped == reinterpret_cast<void*>(page) ? 0 : -1;
}

/* Sets the movw sites on one code page to `state`. */
inline int tileStateRemapPage(unsigned page, unsigned state) {
    unsigned value[kTileStateSiteCount];
    for (unsigned i = 0; i < kTileStateSiteCount; i++) {
        memcpy(&value[i], reinterpret_cast<void*>(kTileStateSites[i]), 4);
        value[i] = tileStateMovw(value[i], state);
    }
    return remapCodeWords(page, kTileStateSites, value, kTileStateSiteCount);
}

/* A tap on the tile with padState `state` calls `handler` (0 = the stock handler again). See the header. */
inline int tileTapPatch(unsigned state, TileTapHandler handler, void (*log)(const char*)) {
    char line[160];
    const TileTap* tap = tileTap(state);
    unsigned now;
    if (tap) memcpy(&now, reinterpret_cast<void*>(tap->slot), 4);
    if (!tap || (now != tap->stock && now != reinterpret_cast<unsigned>(handler) && handler)) {
        snprintf(line, sizeof line, "tiletap: no known tap handler for padState %u", state);
        if (log) log(line);
        return -1;
    }
    unsigned value = handler ? reinterpret_cast<unsigned>(handler) : tap->stock;
    if (now == value) return 0;
    if (remapCodeWords(tap->slot & ~(kTileStatePage - 1), &tap->slot, &value, 1)) {
        snprintf(line, sizeof line, "tiletap: remapping %08x failed, errno %d", tap->slot, qm_errno);
        if (log) log(line);
        return -2;
    }
    snprintf(line, sizeof line, "tiletap: a tap on padState %u now goes to %s", state,
             handler ? "our handler" : "stock");
    if (log) log(line);
    return 0;
}

/* Plugin widgets go to the tile with padState `state` (kHomeTiles). See the header for the return values. */
inline int tileStatePatch(unsigned state, void (*log)(const char*)) {
    char line[160];
    for (unsigned i = 0; i < kTileStateSiteCount; i++) {
        unsigned word;
        memcpy(&word, reinterpret_cast<void*>(kTileStateSites[i]), 4);
        if (!isHomeTileState(state) || !tileStateSiteOk(word)) {
            snprintf(line, sizeof line, "tilestate: %08x holds %08x: other firmware, widgets stay on ConnectedDrive",
                     kTileStateSites[i], word);
            if (log) log(line);
            return -1;
        }
    }
    unsigned done[kTileStateSiteCount] = {0};
    for (unsigned i = 0; i < kTileStateSiteCount; i++) {
        unsigned page = kTileStateSites[i] & ~(kTileStatePage - 1);
        bool seen = false;
        for (unsigned j = 0; j < i; j++) seen = seen || done[j] == page;
        done[i] = page;
        if (seen) continue;
        if (tileStateRemapPage(page, state)) {
            snprintf(line, sizeof line, "tilestate: remapping %08x failed, errno %d", page, qm_errno);
            if (log) log(line);
            return -2;
        }
    }
    snprintf(line, sizeof line, "tilestate: plugin widgets now go to padState %u", state);
    if (log) log(line);
    return 0;
}

/* CRhmiPadService of the ID6 HmiMain3D: its three vtable pointers (the object's first words), the service locator
 * whose +8 is CHmiPadManager, and the release of a pad view holder (intrusive count through the virtual base). */
static const unsigned kPadServiceVtables[] = {0x2d7ba18, 0x2d7ba70, 0x2d7ba88};
static const unsigned kPadServiceLocator = 0x2d9ee8;
static const unsigned kPadViewRelease = 0x2803d8;

/* The node of the pad `padId` (the pad id of its app XML) in the service's std::map, 0 when it has none. */
inline unsigned padServiceNode(unsigned service, unsigned padId) {
    const unsigned* words = reinterpret_cast<const unsigned*>(service);
    unsigned header = service + 0x10, node = words[6];
    for (unsigned i = 0; node && node != header && i < 256; i++) {
        const unsigned* w = reinterpret_cast<const unsigned*>(node);
        if (w[5] == padId) return node;
        if (w[3]) {
            node = w[3];
            while (reinterpret_cast<const unsigned*>(node)[2]) node = reinterpret_cast<const unsigned*>(node)[2];
            continue;
        }
        unsigned up = w[1];
        while (up != header && reinterpret_cast<const unsigned*>(up)[3] == node) {
            node = up;
            up = reinterpret_cast<const unsigned*>(up)[1];
        }
        node = up;
    }
    return 0;
}

/* The pad `padId` of a plugin app is drawn in the home tile `state`, beside the one picked for ConnectedDrive: the
 * same CHmiPadManager call CRhmiPadService makes for the active pad (setActivePadViewInternal), with another state.
 * 0 = shown, -1 = no service (other firmware), -2 = the pad is not registered (yet). Not kept over an HMI restart. */
inline int padShowInTile(unsigned padId, unsigned state, void (*log)(const char*)) {
    static unsigned service;
    char line[160];
    if (!objectAlive(service, kPadServiceVtables, 3) && findObjects(kPadServiceVtables, 3, &service, 1) != 1) {
        if (log) log("padshow: no pad service: other firmware");
        return -1;
    }
    unsigned node = padServiceNode(service, padId);
    const unsigned* w = reinterpret_cast<const unsigned*>(node);
    if (!node || !w[6] || !w[8]) {
        snprintf(line, sizeof line, "padshow: pad %u not registered", padId);
        if (log) log(line);
        return -2;
    }
    unsigned view = w[8];
    unsigned* count = reinterpret_cast<unsigned*>(view + reinterpret_cast<const int*>(*(unsigned*)view)[-3] + 4);
    ++*count;                                                    // the holder's reference, released after the call
    unsigned holder = view;
    unsigned locator = reinterpret_cast<unsigned (*)()>(kPadServiceLocator)();
    unsigned manager = locator ? reinterpret_cast<const unsigned*>(locator)[2] : 0;
    if (manager) {
        typedef void (*SetPadContent)(unsigned, unsigned, unsigned, unsigned, unsigned*);
        reinterpret_cast<SetPadContent>(reinterpret_cast<const unsigned*>(*(unsigned*)manager)[4])(
            manager, 3, state, w[6], &holder);
    }
    reinterpret_cast<void (*)(unsigned*)>(kPadViewRelease)(&holder);
    snprintf(line, sizeof line, "padshow: pad %u %s padState %u", padId,
             manager ? "shown in" : "NOT shown (no manager):", state);
    if (log) log(line);
    return manager ? 0 : -1;
}

#endif  // QNX_TARGET

}   // namespace nbte

#endif
