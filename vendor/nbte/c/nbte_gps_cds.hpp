// nbte_gps_cds.hpp - publish the car's GPS position from inside an HMI plugin (header only).
//
// The HMI's Car Data Service broadcasts navigation.GPSPosition (latitude / longitude) and
// navigation.GPSExtendedInfo (altitude, heading, speed, quality) whether or not a route is active, and
// navigation.currentPositionDetailedInfo (the map's street and city: only the city is kept). This header subscribes
// to all three and keeps /dev/shmem/nbte/gps (nbte_gps.h) up to date, so any app or daemon on the unit can
// read the position without its own plugin:
//
//     #include "nbte_gps_cds.hpp"
//     nbte::gps::subscribe(app);      // when the plugin starts (HMI thread)
//     nbte::gps::refresh();           // from the plugin's poll timer: keeps t fresh while the car stands
//     nbte::gps::unsubscribe(app);    // when it stops
//
// Several plugins may publish at once: they write the same values, each write is one write() call. The handlers run
// on the HMI thread and do only a parse and one small RAM write; the position is never logged.
#ifndef NBTE_GPS_CDS_HPP
#define NBTE_GPS_CDS_HPP

#include "bmw_pluginapp.hpp"
#include "nbte_gps.h"

namespace nbte {
namespace gps {

struct State {
    nbte_gps last;          // what was published
    unsigned positions;     // CDS calls seen, for a "usable" log line by the caller
    unsigned fixes;
    bool on;
    State() : positions(0), fixes(0), on(false) { nbte_gps_clear(&last); }
};

inline State& state() {
    static State s;
    return s;
}

// UTF-16 CDS value -> ASCII (non-ASCII becomes '?', the JSON keys and numbers are ASCII).
inline void ascii(const bmw::BasicString<unsigned short>& value, char* out, unsigned cap) {
    const unsigned short* w = value.raw();
    unsigned n = 0;
    while (w && w[n] && n + 1 < cap) { out[n] = w[n] < 0x80 ? (char)w[n] : '?'; n++; }
    out[n] = 0;
}

// UTF-16 CDS value -> UTF-8, for the city name (umlauts, Cyrillic). Surrogate pairs become '?'.
inline void utf8(const bmw::BasicString<unsigned short>& value, char* out, unsigned cap) {
    const unsigned short* w = value.raw();
    unsigned n = 0;
    for (; w && *w; w++) {
        unsigned c = *w, need = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
        if (c >= 0xD800 && c < 0xE000) c = '?', need = 1;
        if (n + need + 1 > cap) break;
        if (need == 1) out[n++] = (char)c;
        else if (need == 2) out[n++] = (char)(0xC0 | c >> 6), out[n++] = (char)(0x80 | (c & 0x3F));
        else out[n++] = (char)(0xE0 | c >> 12), out[n++] = (char)(0x80 | ((c >> 6) & 0x3F)),
             out[n++] = (char)(0x80 | (c & 0x3F));
    }
    out[n] = 0;
}

inline bool onPlace(void*, const bmw::BasicString<unsigned short>& value) {
    char text[400];
    State& s = state();
    utf8(value, text, sizeof text);
    if (nbte_gps_from_cds_place(text, &s.last) && s.last.seq) nbte_gps_write(&s.last);
    return true;
}

inline bool onPosition(void*, const bmw::BasicString<unsigned short>& value) {
    char text[200];
    State& s = state();
    nbte_gps next = s.last;
    ascii(value, text, sizeof text);
    s.positions++;
    if (nbte_gps_from_cds_position(text, &next)) s.fixes++;
    bool same = next.fix == s.last.fix && next.lat_e6 == s.last.lat_e6 && next.lon_e6 == s.last.lon_e6;
    if (same && s.last.seq) return true;
    s.last = next;
    nbte_gps_write(&s.last);
    return true;
}

inline bool onExtended(void*, const bmw::BasicString<unsigned short>& value) {
    char text[240];
    State& s = state();
    nbte_gps next = s.last;
    ascii(value, text, sizeof text);
    if (!nbte_gps_from_cds_extended(text, &next)) return true;
    if (next.alt_m == s.last.alt_m && next.heading == s.last.heading && next.speed_kph == s.last.speed_kph &&
        next.quality == s.last.quality)
        return true;
    s.last = next;
    if (s.last.seq) nbte_gps_write(&s.last);   // after the first position only: no file with extras but no fix state
    return true;
}

// CDS calls only on a change: a parked car sends nothing. Call this from the plugin's poll (any period): it re-writes
// the unchanged value once a minute, so readers can tell "still here" (fresh t) from "publisher gone" (old t).
inline void refresh() {
    State& s = state();
    if (s.on && s.last.seq && (long)time(0) - s.last.t >= 60) nbte_gps_write(&s.last);
}

inline void subscribe(bmw::PluginApp* app) {
    State& s = state();
    if (s.on) return;
    bmw::BasicString<char> position("navigation.GPSPosition"), extended("navigation.GPSExtendedInfo"),
        place("navigation.currentPositionDetailedInfo");
    bmw::CdsDelegate d;
    d.object = app;
    d.stub = &onPosition;
    app->cdsAddPropertyChangedEventHandler(position, 0, d);
    d.stub = &onExtended;
    app->cdsAddPropertyChangedEventHandler(extended, 0, d);
    d.stub = &onPlace;
    app->cdsAddPropertyChangedEventHandler(place, 0, d);
    s.on = true;
}

inline void unsubscribe(bmw::PluginApp* app) {
    State& s = state();
    if (!s.on) return;
    bmw::BasicString<char> position("navigation.GPSPosition"), extended("navigation.GPSExtendedInfo"),
        place("navigation.currentPositionDetailedInfo");
    app->cdsRemovePropertyChangedEventHandler(position);
    app->cdsRemovePropertyChangedEventHandler(extended);
    app->cdsRemovePropertyChangedEventHandler(place);
    s.on = false;
}

}  // namespace gps
}  // namespace nbte

#endif
