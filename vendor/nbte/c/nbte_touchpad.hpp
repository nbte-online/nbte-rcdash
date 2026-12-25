/* nbte_touchpad.hpp - the touch pad on top of the iDrive controller, as raw finger positions, in a plugin.
 *
 * Why: the controller's touch pad reports where fingers are through the MOST function block CentralControlSystem,
 * function AbsoluteCoordinates. HmiMain3D keeps a proxy for it (CPxyCentralControlSystem::CccsAbsoluteCoordinates)
 * and hands the values to its own handwriting and gesture code only; a plugin gets nothing. A browser cursor (or
 * any pointer) needs the positions themselves.
 *
 * What: the proxy's status decoder (vtable slot 6, at kTouchpadSlot) is pointed at our function. It calls the stock
 * decoder first, so the HMI sees every status as before, and when that one accepted the status (returns 1) it
 * reads the decoded fields back from the proxy and passes them to the handler. Static reading of the ID6 HmiMain3D
 * (the SDK's docs/touchpad.md): the status carries a leading 4-bit value, then per finger x and y (12 bits, 0..4095), a
 * 4-bit value and a 2-bit state; the second finger has no leading value. What the 4-bit values and the states mean
 * is not yet seen on a car: log them raw first.
 * Nothing is written to disk: the vtable page is copied to a RAM file and mapped over the original, as in
 * nbte_tilestate.hpp. On other firmware (the slot does not hold the stock decoder) nothing is changed. A restart of
 * the HMI drops the patch. The handler runs on the HMI's own thread: keep it short (append a line to a file).
 *
 *   void onPad(const nbte::TouchpadStatus& s) { ... s.finger[0].x ... }
 *   nbte::touchpadPatch(&onPad, log);    // 0 = patched, -1 = other firmware, -2 = remap failed; 0 handler = stock
 */
#ifndef NBTE_TOUCHPAD_HPP
#define NBTE_TOUCHPAD_HPP

#include "nbte_tilestate.hpp"

namespace nbte {

struct TouchpadFinger {
    unsigned x, y;      // 0..4095
    unsigned level;     // the 4-bit value after y (pressure or size: not confirmed)
    unsigned state;     // 0..3 (not confirmed which value means touching)
};

struct TouchpadStatus {
    unsigned lead;      // the leading 4-bit value (finger count or a counter: not confirmed)
    TouchpadFinger finger[2];
};

typedef void (*TouchpadHandler)(const TouchpadStatus& status);

/* ID6 HmiMain3D: vtable of CPxyCentralControlSystem::CccsAbsoluteCoordinates at 0x3805ee8, slot 6 = the status
 * decoder 0x2115318 (opType 0x0C). Its fields in the proxy start at kTouchpadFields. */
static const unsigned kTouchpadSlot = 0x3805ee8 + 6 * 4;
static const unsigned kTouchpadStock = 0x2115318;
static const unsigned kTouchpadFields = 0x78;

typedef int (*TouchpadDecoder)(void* proxy, void* message);

inline TouchpadHandler& touchpadHandler() {
    static TouchpadHandler handler = 0;
    return handler;
}

/* The decoded fields at proxy + 0x78 (bytes, 16-bit words and 32-bit states, as the stock decoder stores them). */
inline TouchpadStatus touchpadRead(const unsigned char* fields) {
    TouchpadStatus s;
    unsigned short word;
    unsigned state;
    s.lead = fields[0];
    memcpy(&word, fields + 2, 2), s.finger[0].x = word;
    memcpy(&word, fields + 4, 2), s.finger[0].y = word;
    s.finger[0].level = fields[6];
    memcpy(&state, fields + 8, 4), s.finger[0].state = state;
    memcpy(&word, fields + 12, 2), s.finger[1].x = word;
    memcpy(&word, fields + 14, 2), s.finger[1].y = word;
    s.finger[1].level = fields[16];
    memcpy(&state, fields + 20, 4), s.finger[1].state = state;
    return s;
}

/* Takes the place of the stock decoder in the vtable. */
inline int touchpadDecode(void* proxy, void* message) {
    int accepted = reinterpret_cast<TouchpadDecoder>(kTouchpadStock)(proxy, message);
    TouchpadHandler handler = touchpadHandler();
    if (accepted == 1 && handler)
        handler(touchpadRead(static_cast<const unsigned char*>(proxy) + kTouchpadFields));
    return accepted;
}

#ifdef QNX_TARGET

/* Routes touch pad statuses to `handler` as well (0 = stock only). See the header for the return values. */
inline int touchpadPatch(TouchpadHandler handler, void (*log)(const char*)) {
    char line[160];
    unsigned now, ours = reinterpret_cast<unsigned>(&touchpadDecode);
    memcpy(&now, reinterpret_cast<void*>(kTouchpadSlot), 4);
    if (now != kTouchpadStock && now != ours) {
        snprintf(line, sizeof line, "touchpad: slot %08x holds %08x, not the known decoder", kTouchpadSlot, now);
        if (log) log(line);
        return -1;
    }
    touchpadHandler() = handler;
    unsigned value = handler ? ours : kTouchpadStock;
    if (now == value) return 0;
    if (remapCodeWords(kTouchpadSlot & ~(kTileStatePage - 1), &kTouchpadSlot, &value, 1)) {
        snprintf(line, sizeof line, "touchpad: remapping %08x failed, errno %d", kTouchpadSlot, qm_errno);
        if (log) log(line);
        return -2;
    }
    if (log) log(handler ? "touchpad: statuses go to our handler too" : "touchpad: stock only");
    return 0;
}

#endif  // QNX_TARGET

}  // namespace nbte

#endif  // NBTE_TOUCHPAD_HPP
