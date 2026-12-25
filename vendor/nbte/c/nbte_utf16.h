/* nbte_utf16.h - UTF-8 -> UTF-16 for the HMI's UTF-16 strings (Variant type 0x25, bmw_pluginapp.hpp).
 *
 * The HMI shows a plugin's char strings as Latin-1 and its UTF-16 strings whole, Cyrillic too (native lists:
 * nbte_deck_list.hpp; pads: nbte_pad.hpp wtext()). Plain C on qnxmini.h, so a host test runs it (sdk/tests).
 *
 * Use: unsigned short buf[N]; nbte_utf16(utf8, buf, N) -> UTF-16 units written, zero-ended. */
#ifndef NBTE_UTF16_H
#define NBTE_UTF16_H

#include "qnxmini.h"

/* UTF-8 -> UTF-16 (host order, zero-ended) into out[cap]; past U+FFFF a surrogate pair; -> characters written */
static inline int nbte_utf16(const char *s, unsigned short *out, int cap) {
    const unsigned char *in = (const unsigned char *)s;
    int n = 0;
    if (cap <= 0) return 0;
    while (*in && n < cap - 1) {
        unsigned c = *in++;
        int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        unsigned cp = c < 0x80 ? c : c & (0x3fu >> extra);
        for (int i = 0; i < extra && (*in & 0xc0) == 0x80; i++) cp = cp << 6 | (*in++ & 0x3fu);
        if (c >= 0x80 && !extra) cp = '?';
        if (cp > 0xffff) {
            if (n + 2 > cap - 1) break;
            cp -= 0x10000;
            out[n++] = (unsigned short)(0xd800 | cp >> 10);
            out[n++] = (unsigned short)(0xdc00 | (cp & 0x3ff));
        } else out[n++] = (unsigned short)cp;
    }
    out[n] = 0;
    return n;
}

#endif
