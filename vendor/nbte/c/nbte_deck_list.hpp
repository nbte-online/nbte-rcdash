// nbte_deck_list.hpp - App Installer's window in a plugin's own HMI lists (the native view of a DeckWindow).
//
// Drawn over the HMI, App Installer's window (Add apps, Apps) is a renderer over blank rows (nbte_deck_window.hpp).
// Native, it is the plugin's own lists: deck-qnx writes the rows of the depth it is at (nbte_deck_rows.h), this
// header puts them into the list of that depth, two columns each (the icon's ImageID, the text), and sends the
// command of the row pressed. Open, Back, close and aa_nav stay DeckWindow's (native = true). Nothing is decided
// here, so every plugin that shows the window shows it the same way.
//
// The XML: per depth a state with <list model=M action=A selectAction=S> and a focusEvent to it (DeckWindow), M a
// raListModel; give the list <properties><property id="6" value="64,700"/></properties> (LIST_COLUMNWIDTH: the icon
// column, then the text) and the plugin an ImageDB with the icons at the ImageIDs the daemon names (Deck's
// Deck_ALL_Images.zip: the site's icons, ImageID = index + 1).
//
// Which view: deckNativeView() reads addapps_view from App Installer's deck.conf as deck-qnx does (its shipped
// defaults under the owner's /var/opt/nbtdeck/deck.conf): native unless overlay or list; read it each time it opens.
//
// Use:
//   static nbte::DeckWindow win = {"aa open apps native", {760, 762, 764}, {75, 76, 77}, 3, 0, &goMain, &openApp,
//                                  &log, true};
//   static nbte::DeckList list = {{761, 763, 765}};          // the raListModel of each depth
//   state k shown   -> nbte::deckListShown(list, win, app, k, on)   (then poll)
//   select action   -> nbte::deckSelect(win, parcel)
//   press on depth k -> nbte::deckListPress(list, win, k, parcel)
//   every poll      -> nbte::deckListRefresh(list, win, app); nbte::deckPoll(win, app)
//
// Facts the code leans on (emulator, NBT-55): the HMI shows char strings of a list as Latin-1 but UTF-16 strings
// (Variant type 0x25) whole, so the texts go as UTF-16 and Russian shows as in the drawn window; a list with no
// rows takes no focus, so it gets "Loading..." until the rows come; a model sent inside the Shown handler is drawn only
// with the next update, so rows sent there are sent once more from the next poll; a model with other rows resets the
// list's focus, so rows go only when they changed. A state keeps its focus row between openings when its rows are the
// same: a card opened again (Home's options of another tile with the same buttons) came up on the row pressed last
// time. A state shown deeper than the last one is a new opening: its list gets an empty model first (no rows, no
// focus), then its rows, so it starts on row 0; Back to a shallower state keeps the row it was on.
#ifndef NBTE_DECK_LIST_HPP
#define NBTE_DECK_LIST_HPP

#include "nbte_deck_window.hpp"
#include "nbte_deck_rows.h"
#include "nbte_config.h"

namespace nbte {

struct DeckListLevel {
    NbteDeckRow rows[NBTE_DECK_ROWS_MAX];
    int count;
    bool sent;
};

struct DeckList {
    unsigned models[kDeckLevels];                   // the raListModel of each depth's list
    // state
    DeckListLevel level[kDeckLevels];
    char file[NBTE_DECK_ROWS_MAX * (NBTE_DECK_ROW_TEXT + 24) + 64], seen[sizeof file];
    unsigned shownDepth;                            // the state shown last: deeper than it = a new opening
};

/* App Installer's window goes into the plugins' own lists unless its conf says addapps_view=overlay or list. The value
   grid counts as native: it was the shipped default before Deck 1.6.32 and stays in old plugin folders, from where the
   config merge would carry it over the new default, so it never meant an owner's choice. */
inline bool deckNativeView() {
    if (!deckFind()) return false;
    static char conf[2 * NBTE_CONF_SIZE];
    nbte_config(conf, deckServer().conf, "Deck", NBTE_DECK_DATA, NBTE_DECK_DATA);
    for (const char* line = conf; line && *line;) {
        if (!strncmp(line, "addapps_view=", 13)) {
            const char* v = line + 13;
            size_t n = strcspn(v, "\r\n");
            return !((n == 7 && !strncmp(v, "overlay", 7)) || (n == 4 && !strncmp(v, "list", 4)));
        }
        line = strchr(line, '\n');
        if (line) line++;
    }
    return true;
}

/* the rows of depth k into its model: column 0 the ImageID (0 = an empty cell), column 1 the text in UTF-16 */
inline void deckListSend(DeckList& l, bmw::PluginApp* app, unsigned k) {
    DeckListLevel& level = l.level[k];
    bmw::Map<unsigned, bmw::Variant> cells[2];
    for (int r = 0; r < level.count; r++) {
        unsigned short text[NBTE_DECK_ROW_TEXT];
        nbte_utf16(level.rows[r].text, text, NBTE_DECK_ROW_TEXT);
        bmw::Variant& icon = cells[0][(unsigned)r];
        if (icon.m_obj) delete icon.m_obj;
        icon.m_obj = new bmw::Variant::ObjectContainer<bmw::ImageID>(bmw::ImageID((unsigned)level.rows[r].image));
        bmw::Variant& v = cells[1][(unsigned)r];
        if (v.m_obj) delete v.m_obj;
        v.m_obj = new bmw::Variant::ObjectContainer< bmw::BasicString<unsigned short> >(text);
    }
    bmw::DataTableBase table(cells, 2);
    app->updateModel(l.models[k], table);
    level.sent = true;
}

inline bool deckListSame(const DeckListLevel& level, const NbteDeckRow* rows, int count) {
    if (!level.sent || level.count != count) return false;
    for (int r = 0; r < count; r++)
        if (strcmp(level.rows[r].text, rows[r].text) || level.rows[r].kind != rows[r].kind
            || level.rows[r].arg != rows[r].arg || level.rows[r].image != rows[r].image)
            return false;
    return true;
}

/* Every poll while the window is up: new rows from the daemon go to the list of their depth, only when they changed.
 * -> true when a model was sent */
inline bool deckListRefresh(DeckList& l, const DeckWindow& w, bmw::PluginApp* app) {
    if (!w.open && !deckAnyShown(w)) return false;
    int n = deckRead(NBTE_DECK_ROWS_FILE, l.file, (int)sizeof l.file);
    if (n <= 0 || !strcmp(l.file, l.seen)) return false;
    snprintf(l.seen, sizeof l.seen, "%s", l.file);
    static NbteDeckRow rows[NBTE_DECK_ROWS_MAX];
    int depth = 0, focus = 0;
    const int count = nbte_deck_rows_parse(l.file, rows, NBTE_DECK_ROWS_MAX, &depth, &focus);
    const unsigned k = depth < 0 ? 0u : depth >= (int)w.levels ? w.levels - 1 : (unsigned)depth;
    if (deckListSame(l.level[k], rows, count)) return false;
    memcpy(l.level[k].rows, rows, sizeof rows[0] * (unsigned)count);
    l.level[k].count = count;
    deckListSend(l, app, k);
    deckLog(w, "rows: depth %u, %d rows", k, count);
    return true;
}

/* a press on the list of depth k: the command of the row it is on (a press before the window is up only opens it) */
inline void deckListPress(DeckList& l, DeckWindow& w, unsigned k, const bmw::Parcel& p) {
    if (!w.open) { deckOpen(w); return; }
    const unsigned char* d = p.getRawData();
    const unsigned n = p.size();
    if (!d || n < 6 || k >= w.levels) return;
    const int row = (int)((unsigned)d[n - 4] << 24 | (unsigned)d[n - 3] << 16 | (unsigned)d[n - 2] << 8 | d[n - 1]);
    const DeckListLevel& level = l.level[k];
    if (row < 0 || row >= level.count) return;
    char cmd[32];
    if (nbte_deck_row_command(&level.rows[row], cmd, sizeof cmd)) deckSend(w, cmd);
}

/* state k shown or hidden: DeckWindow's bookkeeping, "Loading..." in an empty list, the window opens with the list */
inline void deckListShown(DeckList& l, DeckWindow& w, bmw::PluginApp* app, unsigned k, bool on) {
    if (k >= w.levels) return;
    deckShown(w, app, k, on);
    if (!on) {                                      // the deepest one gone (Back): the one under it is shown again,
        if (k && k == l.shownDepth) l.shownDepth = k - 1;   // with no Shown of its own
        return;
    }
    if (!k && !l.level[0].sent) {                   // a list with no rows takes no focus
        l.level[0].count = 1;
        snprintf(l.level[0].rows[0].text, NBTE_DECK_ROW_TEXT, "%s", "Loading...");
        l.level[0].rows[0].kind = 'i';
        l.level[0].rows[0].image = 0;
        deckListSend(l, app, 0);
    }
    if (k > l.shownDepth) {                         // a new opening: from row 0, whatever the rows were last time
        bmw::Map<unsigned, bmw::Variant> none[2];
        bmw::DataTableBase empty(none, 2);
        app->updateModel(l.models[k], empty);
        l.level[k].sent = false;
        l.seen[0] = 0;
    }
    l.shownDepth = k;
    if (!k) deckOpen(w);                            // no knob ring to wait for: the rows come from the daemon
    if (deckListRefresh(l, w, app)) {               // drawn only with the next update: send them again from the poll
        l.level[k].sent = false;
        l.seen[0] = 0;
    }
}

}   // namespace nbte

#endif
