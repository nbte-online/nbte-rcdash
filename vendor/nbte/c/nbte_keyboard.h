/* nbte_keyboard.h - reads a USB keyboard plugged into the unit's USB port (also one behind a hub or a wireless dongle).
 *
 * The unit runs the USB server io-usb but no keyboard driver, so nothing else uses the device: this module talks to it
 * through libusbdi.so.2. It asks only for boot keyboards (HID class 3, subclass 1, protocol 1); phones, sticks and
 * adapters are never touched. The keys reach your program only, not the stock BMW screens.
 *
 * Run it in a process of its own (a child you can kill): the call blocks, and a fault in the USB library then cannot
 * take your app down. It returns when stop() says so, asked about once a second.
 *
 *   static void on_key(void *context, const struct nbte_key *key) { ... }
 *   const char *error = nbte_keyboard_run(on_key, 0, parent_is_gone, log_line);
 *
 * Checked in the emulator with QEMU's usb-kbd; not on a car yet. Link nbte_keyboard.c and nbte_keys.c. Needs root.
 */
#ifndef NBTE_KEYBOARD_H
#define NBTE_KEYBOARD_H

#include "nbte_keys.h"

/* Reads keyboards until stop() returns nonzero: waits for one, reads it, waits again after it is unplugged.
 * log gets one line when a keyboard comes, goes or cannot be used. Returns 0, or why USB is not available. */
const char *nbte_keyboard_run(nbte_key_handler handler, void *context, int (*stop)(void),
                              void (*log)(const char *line));

#endif
