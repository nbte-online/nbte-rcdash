// nbte_drive_cds.hpp - publish the driving experience switch from inside an HMI plugin (header only).
//
// The HMI's Car Data Service sends driving.mode ({"mode":N}; driving.mode35up on later car families) when the
// driver turns the switch. This header subscribes to both and keeps /dev/shmem/nbte/drive (nbte_drive.h) up to
// date, so any app or daemon can follow the mode without its own plugin:
//
//     #include "nbte_drive_cds.hpp"
//     nbte::drive::subscribe(app);     // when the plugin starts (HMI thread)
//     nbte::drive::refresh();          // from the plugin's poll timer: keeps t fresh, the CDS sends only changes
//     nbte::drive::unsubscribe(app);   // when it stops
//
// Several plugins may publish at once: they write the same value with one write() each.
#ifndef NBTE_DRIVE_CDS_HPP
#define NBTE_DRIVE_CDS_HPP

#include "bmw_pluginapp.hpp"
#include "nbte_drive.h"

namespace nbte {
namespace drive {

struct State {
    nbte_drive last;
    unsigned calls;         // CDS calls seen, for the caller's log
    bool on;
    State() : calls(0), on(false) { last.mode = NBTE_DRIVE_NONE, last.seq = 0, last.t = 0; }
};

inline State& state() {
    static State s;
    return s;
}

inline bool onMode(void*, const bmw::BasicString<unsigned short>& value) {
    char text[80];
    const unsigned short* w = value.raw();
    unsigned n = 0;
    while (w && w[n] && n + 1 < sizeof text) { text[n] = w[n] < 0x80 ? (char)w[n] : '?'; n++; }
    text[n] = 0;
    State& s = state();
    nbte_drive next = s.last;
    s.calls++;
    if (!nbte_drive_from_cds(text, &next) || (next.mode == s.last.mode && s.last.seq)) return true;
    s.last = next;
    nbte_drive_write(&s.last);
    return true;
}

// Rewrites the unchanged mode once a minute so readers can tell a live publisher from a stale file.
inline void refresh() {
    State& s = state();
    if (s.on && s.last.seq && (long)time(0) - s.last.t >= 60) nbte_drive_write(&s.last);
}

inline void subscribe(bmw::PluginApp* app) {
    State& s = state();
    if (s.on) return;
    bmw::BasicString<char> mode("driving.mode"), mode35("driving.mode35up");
    bmw::CdsDelegate d;
    d.object = app;
    d.stub = &onMode;
    app->cdsAddPropertyChangedEventHandler(mode, 0, d);
    app->cdsAddPropertyChangedEventHandler(mode35, 0, d);
    s.on = true;
}

inline void unsubscribe(bmw::PluginApp* app) {
    State& s = state();
    if (!s.on) return;
    bmw::BasicString<char> mode("driving.mode"), mode35("driving.mode35up");
    app->cdsRemovePropertyChangedEventHandler(mode);
    app->cdsRemovePropertyChangedEventHandler(mode35);
    s.on = false;
}

}  // namespace drive
}  // namespace nbte

#endif
