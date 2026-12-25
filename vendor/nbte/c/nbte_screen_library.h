/* nbte_screen_library.h - which Screen library a program of ours opens (used by nbte_screen.c and nbte_overlay.c).
 *
 * BDFS_SCREEN_LIB when it is set; else the emulator's window wrapper when its file is there (tools/emu.py puts it into
 * the guest, a car never has it), so every app's window shows in the emulator without a word in its plugin; else 0:
 * the head unit's own libscreen.
 * Include after qnxmini.h (getenv, access).
 */
#ifndef NBTE_SCREEN_LIBRARY_H
#define NBTE_SCREEN_LIBRARY_H

#define NBTE_EMU_SCREEN_LIBRARY "/var/opt/hmi/data/ID5/Plugins/_emu/sidecar-wrap.so"

static inline const char *nbte_screen_library(void) {
    const char *path = getenv("BDFS_SCREEN_LIB");
    if (path && *path) return path;
    return access(NBTE_EMU_SCREEN_LIBRARY, 4 /* R_OK */) == 0 ? NBTE_EMU_SCREEN_LIBRARY : 0;
}

#endif
