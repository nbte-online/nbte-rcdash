/* nbte_roll.hpp - the stock BMW roll picker (RHMI editRoll + raRollModel) for plugin apps.
 *
 * What the user sees: a text field; pressing it opens the stock EditRoll popup (up to 7 columns turned with the
 * controller, the same popup as the clock and date settings). Press confirms a column and moves to the next, the
 * last press closes the popup with OK, Back closes it without a result. Found with UiLab 0.2.6/0.2.7 (Roll lab,
 * state 190), docs/sdk-custom-ui.md.
 *
 * RHMI XML:
 *   <raAction id="A" />
 *   <raRollModel id="M" columnCount="2" />
 *   <editRoll id="C" model="M" action="A" />
 *
 * Model (raRollModel) = a table with ONE row of 24 cells, sent with updateModel(M, DataTableBase):
 *   cell 0        string  text of the field
 *   cell 1        int     number of columns, 1..7
 *   cells 2..8    string  values of column k, joined with '\n' (other separators are not split)
 *   cells 9..15   int     selected index of column k; -1 for unused columns (0 there asserts "Row 0 out of range")
 *   cells 16..23  string  8 separators: 16 before column 0, 16+k+1 after column k (e.g. ":" between hours and minutes)
 * Sending the model while the popup is open turns the wheels at once; separators change at the next opening.
 * The field text is not changed by the HMI: set it again (push) when the popup closes with OK.
 *
 * Results come to action A only through the map dispatcher (addHandlerWithMap; a Parcel handler gets just the id):
 *   key 54        event: 0 opened, 3 a wheel turned, 1 closed with OK, 2 closed with Back (no other keys)
 *   key 47+k      selected index of column k (opened/OK: every column, turned: the column that moved)
 * changeAction / selectAction of <editRoll> never fire.
 *
 *   static const char* const cols[2] = { "00\n01\n...\n23", "00\n05\n...\n55" };
 *   static const char* const seps[8] = { "", ":", "", "", "", "", "", "" };
 *   nbte::RollState roll = { 2, { 7, 6 } };
 *   nbte::rollPush(app, M, "07:30", roll, cols, seps);
 *   bool onRoll(void*, const bmw::Map<unsigned, bmw::Variant>& args) {
 *       if (nbte::rollRead(args, &roll) == nbte::kRollClosed) { ...format text...; nbte::rollPush(...); }
 *       return true;
 *   }
 */
#ifndef NBTE_ROLL_HPP
#define NBTE_ROLL_HPP

#include "bmw_pluginapp.hpp"

namespace nbte {

enum { kRollMaxColumns = 7, kRollSeparators = 8, kRollCells = 2 + 2 * kRollMaxColumns + kRollSeparators };
enum { kRollKeyColumn0 = 47, kRollKeyEvent = 54 };
enum RollEvent { kRollOpened = 0, kRollClosed = 1, kRollAborted = 2, kRollTurned = 3, kRollUnknown = -1 };

struct RollState {
    unsigned columns;                    // 1..kRollMaxColumns
    int selected[kRollMaxColumns];       // index per column
};

namespace roll_detail {
inline void putString(bmw::Map<unsigned, bmw::Variant>& cell, const char* text) {
    typedef bmw::Variant::ObjectContainer< bmw::BasicString<char> > StringCell;
    cell[0].m_obj = new StringCell(bmw::BasicString<char>(text ? text : ""));
}
inline void putInt(bmw::Map<unsigned, bmw::Variant>& cell, int value) {
    cell[0].m_obj = new bmw::Variant::ObjectContainer<int>(value);
}
inline bool intArg(const bmw::Map<unsigned, bmw::Variant>& args, unsigned key, int* out) {
    const bmw::Variant* v = args.find(key);
    if (!v || !v->m_obj || v->m_obj->type() != bmw::Variant::kTypeInt) return false;
    *out = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(v->m_obj) + 4);
    return true;
}
}  // namespace roll_detail

// Sends text, columns (values[k] = '\n'-joined), selection and separators (8 strings or 0 for none).
inline void rollPush(bmw::PluginApp* app, unsigned model, const char* text, const RollState& state,
                     const char* const* values, const char* const* separators) {
    using namespace roll_detail;
    const unsigned n = state.columns < 1 ? 1 : (state.columns > kRollMaxColumns ? kRollMaxColumns : state.columns);
    bmw::Map<unsigned, bmw::Variant> cells[kRollCells];
    putString(cells[0], text);
    putInt(cells[1], (int)n);
    for (unsigned k = 0; k < kRollMaxColumns; ++k) {
        putString(cells[2 + k], k < n ? values[k] : "");
        putInt(cells[2 + kRollMaxColumns + k], k < n ? state.selected[k] : -1);
    }
    for (unsigned s = 0; s < kRollSeparators; ++s)
        putString(cells[2 + 2 * kRollMaxColumns + s], separators ? separators[s] : "");
    bmw::DataTableBase table(cells, kRollCells);
    app->updateModel(model, table);
}

// Reads one editRoll action: updates state->selected from the keys present and returns the event.
inline RollEvent rollRead(const bmw::Map<unsigned, bmw::Variant>& args, RollState* state) {
    int event = kRollUnknown;
    if (!roll_detail::intArg(args, kRollKeyEvent, &event)) return kRollUnknown;
    if (state && event != kRollAborted)
        for (unsigned k = 0; k < state->columns && k < kRollMaxColumns; ++k)
            roll_detail::intArg(args, kRollKeyColumn0 + k, &state->selected[k]);
    return (RollEvent)event;
}

}  // namespace nbte

#endif
