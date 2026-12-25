/* nbte_deck_rows.h - the rows of App Installer's window for the HMI's own lists: written by deck-qnx, read by a plugin.
 *
 * App Installer's daemon (apps/deck, deck-qnx) keeps the state of the Add apps / Apps window. Drawn over the HMI, it
 * is the renderer's model (/dev/shmem/addapps.txt). Shown natively, in a plugin's own HMI lists, it is this file:
 * the rows of the depth the window is at, each with what a press on it sends back. The plugin only shows the rows
 * (nbte_deck_list.hpp); every decision stays in the daemon, so Deck and Apps show the same window the same way.
 *
 *   /dev/shmem/nbtdeck/aa_rows, written whole:
 *     level <TAB> N            the depth: 0 the list, 1 a card, 2 a card over a card (aa_nav says the same)
 *     focus <TAB> R            the row the daemon's selection is on
 *     K <TAB> ARG <TAB> IMAGE <TAB> TEXT     one per row. K: i = a line of text, t = "aa tap ARG", b = "aa tapb ARG";
 *                              IMAGE: the ImageID of the row's icon (0 = none); TEXT: UTF-8, no tab or newline
 *
 * Use: nbte_deck_rows_format(rows, n, level, focus, out, cap) -> bytes; nbte_deck_rows_parse(text, rows, cap, &level,
 * &focus) -> rows; nbte_deck_row_command(row, buf, cap) -> the command for a press, 0 for a line of text.
 * nbte_utf16(s, out, cap): UTF-8 -> UTF-16 for the list's text cells (a UTF-16 string is shown whole, Cyrillic too;
 * a char string only as Latin-1); nbte_latin1(s): UTF-8 -> Latin-1 in place, for char-only places. Plain C on
 * qnxmini.h, so a host test runs it. */
#ifndef NBTE_DECK_ROWS_H
#define NBTE_DECK_ROWS_H

#include "qnxmini.h"
#include "nbte_utf16.h"
#ifndef QNX_TARGET
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif

#define NBTE_DECK_ROWS_FILE "/dev/shmem/nbtdeck/aa_rows"
enum { NBTE_DECK_ROWS_MAX = 64, NBTE_DECK_ROW_TEXT = 120 };

typedef struct {
    char kind;                         /* 'i' text, 't' a tile ("aa tap ARG"), 'b' a button ("aa tapb ARG") */
    int arg, image;
    char text[NBTE_DECK_ROW_TEXT];
} NbteDeckRow;

/* -> bytes written (the text is cut at cap - 1; a tab or newline in a row's text becomes a space) */
static inline int nbte_deck_rows_format(const NbteDeckRow *rows, int n, int level, int focus, char *out, size_t cap) {
    size_t len = 0;
    int w = snprintf(out, cap, "level\t%d\nfocus\t%d\n", level, focus);
    if (w < 0 || (size_t)w >= cap) return 0;
    len = (size_t)w;
    for (int r = 0; r < n; r++) {
        char text[NBTE_DECK_ROW_TEXT];
        snprintf(text, sizeof text, "%s", rows[r].text);
        for (char *c = text; *c; c++)
            if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
        w = snprintf(out + len, cap - len, "%c\t%d\t%d\t%s\n", rows[r].kind, rows[r].arg, rows[r].image, text);
        if (w < 0 || len + (size_t)w >= cap) break;
        len += (size_t)w;
    }
    return (int)len;
}

/* -> rows read (at most cap); level / focus 0 when the file does not say */
static inline int nbte_deck_rows_parse(const char *text, NbteDeckRow *rows, int cap, int *level, int *focus) {
    int n = 0;
    *level = 0;
    *focus = 0;
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (!strncmp(line, "level\t", 6)) *level = (int)strtol(line + 6, 0, 10);
        else if (!strncmp(line, "focus\t", 6)) *focus = (int)strtol(line + 6, 0, 10);
        else if (n < cap && len > 2 && line[1] == '\t' && (line[0] == 'i' || line[0] == 't' || line[0] == 'b')) {
            NbteDeckRow *r = &rows[n];
            char *next;
            r->kind = line[0];
            r->arg = (int)strtol(line + 2, &next, 10);
            r->image = *next == '\t' ? (int)strtol(next + 1, &next, 10) : 0;
            const char *t = *next == '\t' ? next + 1 : next;
            size_t tl = (size_t)(line + len - t);
            if (tl >= sizeof r->text) tl = sizeof r->text - 1;
            memcpy(r->text, t, tl);
            r->text[tl] = 0;
            n++;
        }
        line = end ? end + 1 : 0;
    }
    return n;
}

/* the command a press on the row sends to deck-qnx; 0 = a line of text, nothing to send */
static inline const char *nbte_deck_row_command(const NbteDeckRow *row, char *buf, size_t cap) {
    if (row->kind == 't') snprintf(buf, cap, "aa tap %d", row->arg);
    else if (row->kind == 'b') snprintf(buf, cap, "aa tapb %d", row->arg);
    else return 0;
    return buf;
}

/* UTF-8 -> Latin-1 in place; a character past U+00FF becomes '?' */
static inline void nbte_latin1(char *s) {
    unsigned char *in = (unsigned char *)s, *out = in;
    while (*in) {
        unsigned c = *in;
        if (c < 0x80) { *out++ = (unsigned char)c; in++; continue; }
        int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        unsigned cp = c & (0x3fu >> extra);
        in++;
        for (int i = 0; i < extra && (*in & 0xc0) == 0x80; i++) cp = cp << 6 | (*in++ & 0x3fu);
        *out++ = (unsigned char)(extra && cp < 0x100 ? cp : '?');
    }
    *out = 0;
}

#endif
