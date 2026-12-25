/* nbte_keys.h - turns the reports of a USB keyboard (HID boot protocol, 8 bytes) into text and named keys.
 *
 * No USB and no operating system in here, so it is tested on the computer (sdk/tests/test_keys.py); nbte_keyboard.c
 * reads the reports on the unit. Two layouts: English (US) and Ukrainian. Alt+Shift, Ctrl+Space or Win+Space
 * changes between them, as on a computer.
 *
 *   struct nbte_keys keys = {0};
 *   nbte_keys_report(&keys, report, on_key, 0);      // for every report
 *   nbte_keys_repeat(&keys, on_key, 0);              // while keys.held is set: the held key again
 */
#ifndef NBTE_KEYS_H
#define NBTE_KEYS_H

#include <stdint.h>

#define NBTE_KEYS_REPORT 8          /* bytes of one boot report: modifiers, reserved, six key codes */

struct nbte_key {
    const char *name;               /* "enter", "left", "f5"...; 0 for a key that types text */
    char text[4];                   /* UTF-8 of what the key types; for a named key empty */
    int ctrl, alt, shift;
};

struct nbte_keys {
    uint8_t before[6];              /* the codes of the last report */
    uint8_t modifiers;              /* and its modifiers */
    uint8_t held;                   /* the code that repeats while it stays down, 0: none */
    int ukrainian, caps;
};

typedef void (*nbte_key_handler)(void *context, const struct nbte_key *key);

/* One report: calls the handler for every key that went down since the last one. */
void nbte_keys_report(struct nbte_keys *keys, const uint8_t report[NBTE_KEYS_REPORT], nbte_key_handler handler,
                      void *context);

/* The held key once more. The caller decides how often. */
void nbte_keys_repeat(const struct nbte_keys *keys, nbte_key_handler handler, void *context);

#endif
