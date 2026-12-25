/* nbte_hmithread.hpp - run plugin code on the HMI thread, asked for from any thread of the plugin.
 *
 * Why: a plugin Runnable (PluginApp::post) runs on a thread of the plugin framework, not on the HMI's. Model updates
 * (raDataModel and friends) work from there; HMI objects do not: a pad controller made there finds no proc unit for
 * its timer and the HMI dies in getHmiTimer. Waiting for the next screen change is the old workaround.
 *
 * How: the plugin's XML has a focusEvent whose target is a state no plugin has. triggerEvent on it makes the HMI
 * build a CFocusEvent and call its perform() on the HMI thread. hmiThreadInstall points the vtable entry of
 * CFocusEvent::perform to a dispatcher of this plugin: for that target it calls the plugin's function, for any other
 * target the stock perform (without the hook the stock code only asserts "Failed to get abstractComponent").
 *
 *   <focusEvent id="65" target="64101" />                       Plugin.xml: a free event id, a target no state has
 *
 *   void onHmi() { ... make pad controllers, set titles ... }   runs on the HMI thread
 *   if (nbte::hmiThreadInstall(64101, &onHmi, log)) app->triggerEvent(65);
 *   ...
 *   nbte::hmiThreadRemove(log);                                 in the plugin's unload, before its code goes away
 *
 * One plugin per HMI process holds the hook. hmiThreadInstall refuses while another plugin holds it and its code is
 * still mapped, and takes it over when that code is gone (a plugin unloaded without hmiThreadRemove: the entry would
 * jump into nothing on the next focus event). Only for the HmiMain3D build the addresses come from: the words are
 * checked first, through /proc/self/as (nbte_firmware.hpp), so another build gets false, never a fault.
 * Every symbol here has internal linkage: plugins export their symbols, and two plugins sharing one dispatcher state
 * through the dynamic linker would call each other's functions.
 */
#ifndef NBTE_HMITHREAD_HPP
#define NBTE_HMITHREAD_HPP

#include "nbte_firmware.hpp"
#include "nbte_tilestate.hpp"   // remapCodeWords

namespace nbte {
namespace {

/* The firmware the addresses come from (ID6 HmiMain3D, as in the emulator): CFocusEvent::perform, its vtable entry. */
const unsigned kHmiFocusPerform = 0x10cd298;
const unsigned kHmiFocusPerformSlot = 0x2d9789c;
const FirmwareWord kHmiThreadWords[] = {
    {kHmiFocusPerform, 0xe92d4ff0u},          // push {r4-r11, lr}: the first instruction of the stock perform
    {kHmiFocusPerformSlot - 4, 0x10c825cu},   // the entry before it in the CFocusEvent vtable
};

/* What to do with the vtable entry, from its word now: the stock function, this plugin's dispatcher, or a function
 * at another address, still mapped (`otherMapped`) or not. Kept apart from memory for host tests. */
enum HmiSlotAction { kHmiSlotWrite, kHmiSlotKeep, kHmiSlotRefuse };

HmiSlotAction hmiSlotAction(unsigned now, unsigned stock, unsigned mine, bool install, bool otherMapped) {
    if (install) {
        if (now == mine) return kHmiSlotKeep;
        if (now == stock || !otherMapped) return kHmiSlotWrite;
        return kHmiSlotRefuse;
    }
    return now == mine ? kHmiSlotWrite : kHmiSlotKeep;   // remove: only an own hook goes back to the stock function
}

#ifdef QNX_TARGET

typedef unsigned (*HmiFocusPerform)(unsigned* event, int arg);

unsigned g_hmiThreadTarget;
void (*g_hmiThreadRun)();

/* CFocusEvent::perform on the HMI thread: word 7 of the event is its target state. 2 is what the stock code returns
 * for an event it could not deliver. */
unsigned hmiThreadDispatch(unsigned* event, int arg) {
    void (*run)() = g_hmiThreadRun;
    if (!run || event[7] != g_hmiThreadTarget) return reinterpret_cast<HmiFocusPerform>(kHmiFocusPerform)(event, arg);
    run();
    return 2;
}

/* `text` with at most one %08x / %u for `value`. */
void hmiThreadLog(void (*log)(const char*), const char* text, unsigned value) {
    if (!log) return;
    char line[120];
    snprintf(line, sizeof line, text, value);
    log(line);
}

/* Sets the vtable entry to `value` on a copy of its page (nbte_tilestate.hpp). True when it reads back so. */
bool hmiThreadWrite(unsigned value) {
    unsigned where = kHmiFocusPerformSlot;
    remapCodeWords(where & ~0xfffu, &where, &value, 1);
    return *reinterpret_cast<const unsigned*>(kHmiFocusPerformSlot) == value;
}

/* A focus event with `target` runs `run` on the HMI thread from now on. False on other firmware or while another
 * loaded plugin holds the hook; `log` (may be 0) gets one line saying why. Call it again to change the function. */
bool hmiThreadInstall(unsigned target, void (*run)(), void (*log)(const char*)) {
    unsigned bad = 0, now = 0;
    if (!firmwareMatches(kHmiThreadWords, sizeof kHmiThreadWords / sizeof kHmiThreadWords[0], &bad)) {
        hmiThreadLog(log, "hmithread: other firmware at %08x", bad);
        return false;
    }
    MappedReader mapped;
    unsigned mine = reinterpret_cast<unsigned>(&hmiThreadDispatch), word;
    now = *reinterpret_cast<const unsigned*>(kHmiFocusPerformSlot);
    HmiSlotAction action = hmiSlotAction(now, kHmiFocusPerform, mine, true, mapped(now & ~3u, &word));
    if (action == kHmiSlotRefuse) {
        hmiThreadLog(log, "hmithread: held by another plugin (%08x)", now);
        return false;
    }
    g_hmiThreadTarget = target;
    g_hmiThreadRun = run;
    if (action == kHmiSlotKeep) return true;
    if (now != kHmiFocusPerform) hmiThreadLog(log, "hmithread: taking over from unloaded code at %08x", now);
    bool done = hmiThreadWrite(mine);
    hmiThreadLog(log, done ? "hmithread: on for target %u" : "hmithread: remap failed for target %u", target);
    return done;
}

/* Gives the entry back to the stock function if this plugin holds it. Call it before the plugin's code goes away. */
void hmiThreadRemove(void (*log)(const char*)) {
    g_hmiThreadRun = 0;
    unsigned bad = 0;
    if (!firmwareMatches(kHmiThreadWords, sizeof kHmiThreadWords / sizeof kHmiThreadWords[0], &bad)) return;
    unsigned now = *reinterpret_cast<const unsigned*>(kHmiFocusPerformSlot);
    unsigned mine = reinterpret_cast<unsigned>(&hmiThreadDispatch);
    if (hmiSlotAction(now, kHmiFocusPerform, mine, false, true) != kHmiSlotWrite) return;
    hmiThreadLog(log, hmiThreadWrite(kHmiFocusPerform) ? "hmithread: off" : "hmithread: remap back failed", 0);
}

#endif  // QNX_TARGET

}   // namespace
}   // namespace nbte

#endif  // NBTE_HMITHREAD_HPP
