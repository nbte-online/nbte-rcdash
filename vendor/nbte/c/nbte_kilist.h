/* nbte_kilist.h - the list a 6WB instrument cluster shows inside the rev counter (KIList), as arguments for
 * sdk/native/hudsend in host mode: hudsend -H NBTE_KILIST_HOST args[0] args[1] args[2].
 *
 *   struct nbte_kilist list = { 0 };
 *   list.title = "Queue"; list.rows[0] = "One"; list.rows[1] = "Two"; list.cursor = 2;
 *   list.view = NBTE_KILIST_LIST; list.level = NBTE_KILIST_NO_LEVEL; list.line = 4;
 *   char args[NBTE_KILIST_ARGS][NBTE_KILIST_ARG_BYTES];
 *   nbte_kilist_args(&list, args);
 *
 * NBTE_KILIST_TITLE shows title and subtitle without rows, NBTE_KILIST_OFF gives the area back to the dials.
 * Texts are UTF-8 (0 is an empty text), at most 25 UTF-16 units reach the cluster; a byte that is not UTF-8 becomes
 * U+FFFD. The C twin of nbte/kilist.py, where the fields are explained; sdk/tests/test_kilist.py compares the two.
 * Pure: no I/O. Example: sdk/examples/clusterlist. */
#ifndef NBTE_KILIST_H
#define NBTE_KILIST_H

#include "qnxmini.h"

#define NBTE_KILIST_ARGS 3             /* Info, Content, Position: the cluster takes the set on the last one */
#define NBTE_KILIST_ARG_BYTES 420      /* longest: Content with three full rows, 185 data bytes */
#define NBTE_KILIST_HOST "ca@102"      /* FBlock KombiMiscFkts hosted here, sent to the cluster's node */
#define NBTE_KILIST_ROWS 3             /* rows the cluster draws; the sender does the scrolling */
#define NBTE_KILIST_OFF 0
#define NBTE_KILIST_TITLE 2
#define NBTE_KILIST_LIST 4
#define NBTE_KILIST_NO_LEVEL 6         /* level bars beside the list: above 5 none is lit */
#define NBTE_KILIST_ID 1
#define NBTE_KILIST_TEXT 25            /* UTF-16 units the cluster reads */
#define NBTE_KILIST_REPLACEMENT 0xFFFD

struct nbte_kilist {
    const char *title, *subtitle;
    const char *rows[NBTE_KILIST_ROWS]; /* the first 0 ends them */
    int cursor;                        /* 1-3: the row with the cursor, 0 none */
    int view;                          /* NBTE_KILIST_OFF, _TITLE or _LIST */
    int level;                         /* 0-5 bars, or NBTE_KILIST_NO_LEVEL */
    int line;                          /* the lower line: 0 none, 1-4 its colour */
};

struct nbte_kilist_bytes {
    unsigned char data[NBTE_KILIST_ARG_BYTES / 2];
    int length;
};

static inline void nbte_kilist_put(struct nbte_kilist_bytes *b, unsigned value)
{
    if (b->length < (int)sizeof b->data)
        b->data[b->length++] = (unsigned char)value;
}

static inline void nbte_kilist_put16(struct nbte_kilist_bytes *b, unsigned value)
{
    nbte_kilist_put(b, value >> 8);
    nbte_kilist_put(b, value);
}

/* One code point off the front of UTF-8 text; *used gets the bytes it took. Damage gives U+FFFD and one byte. */
static inline unsigned long nbte_kilist_code_point(const unsigned char *s, int *used)
{
    static const unsigned long least[] = { 0, 0, 0x80, 0x800, 0x10000 };
    int size = s[0] < 0x80 ? 1 : (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 0;
    unsigned long value;
    int i;
    *used = 1;
    if (size == 0)
        return NBTE_KILIST_REPLACEMENT;
    if (size == 1)
        return s[0];
    value = s[0] & (0xFFu >> (size + 1));
    for (i = 1; i < size; i++) {
        if ((s[i] & 0xC0) != 0x80)
            return NBTE_KILIST_REPLACEMENT;
        value = value << 6 | (s[i] & 0x3F);
    }
    if (value < least[size] || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
        return NBTE_KILIST_REPLACEMENT;
    *used = size;
    return value;
}

/* Text field: encoding byte 0 (UTF-16), the text, NUL. A character that needs two units is never cut in half. */
static inline void nbte_kilist_put_text(struct nbte_kilist_bytes *b, const char *text)
{
    const unsigned char *s = (const unsigned char *)(text ? text : "");
    int units = 0, used;
    nbte_kilist_put(b, 0);
    while (*s) {
        unsigned long value = nbte_kilist_code_point(s, &used);
        int needs = value > 0xFFFF ? 2 : 1;
        if (units + needs > NBTE_KILIST_TEXT)
            break;
        if (needs == 2) {
            value -= 0x10000;
            nbte_kilist_put16(b, 0xD800 | (unsigned)(value >> 10));
            nbte_kilist_put16(b, 0xDC00 | (unsigned)(value & 0x3FF));
        } else {
            nbte_kilist_put16(b, (unsigned)value);
        }
        units += needs;
        s += used;
    }
    nbte_kilist_put16(b, 0);
}

static inline void nbte_kilist_put_info(struct nbte_kilist_bytes *b, const char *title, const char *subtitle,
                                        int view, int level, int line)
{
    nbte_kilist_put(b, NBTE_KILIST_ID);
    nbte_kilist_put(b, 1);                      /* icon: music */
    nbte_kilist_put(b, 1);                      /* flag */
    nbte_kilist_put16(b, (unsigned)level);
    nbte_kilist_put_text(b, title);
    nbte_kilist_put_text(b, subtitle);
    nbte_kilist_put(b, (unsigned)view);
    nbte_kilist_put(b, 1);    /* upper separator */
    nbte_kilist_put(b, (unsigned)line);    /* lower line */
}

static inline void nbte_kilist_put_row(struct nbte_kilist_bytes *b, const char *text)
{
    nbte_kilist_put16(b, 0);    /* row number */
    nbte_kilist_put(b, NBTE_KILIST_ID);
    nbte_kilist_put(b, 0);    /* kind: text */
    nbte_kilist_put(b, 1);    /* dimmed like the stock lists */
    nbte_kilist_put(b, 0);
    nbte_kilist_put_text(b, text);
    nbte_kilist_put(b, 0);    /* symbol */
}

static inline void nbte_kilist_put_position(struct nbte_kilist_bytes *b, int cursor_row)
{
    nbte_kilist_put(b, NBTE_KILIST_ID);
    nbte_kilist_put16(b, 0);
    nbte_kilist_put16(b, 0);
    nbte_kilist_put16(b, (unsigned)cursor_row);
}

static inline void nbte_kilist_argument(char *out, unsigned function, const struct nbte_kilist_bytes *b)
{
    int at = snprintf(out, NBTE_KILIST_ARG_BYTES, "1:%x:c:", function), i;
    for (i = 0; i < b->length && at + 3 <= NBTE_KILIST_ARG_BYTES; i++)
        at += snprintf(out + at, 3, "%02x", b->data[i]);
}

/* Fills out with the three hudsend arguments for the list. */
static inline void nbte_kilist_args(const struct nbte_kilist *list,
                                    char out[NBTE_KILIST_ARGS][NBTE_KILIST_ARG_BYTES])
{
    struct nbte_kilist_bytes info = { { 0 }, 0 }, content = { { 0 }, 0 }, position = { { 0 }, 0 };
    int i;
    nbte_kilist_put_info(&info, list->title, list->subtitle, list->view, list->level, list->line);
    nbte_kilist_put(&content, NBTE_KILIST_ID);
    nbte_kilist_put16(&content, 0);
    nbte_kilist_put_row(&content, list->rows[0]);
    for (i = 1; i < NBTE_KILIST_ROWS && list->rows[i - 1] && list->rows[i]; i++)
        nbte_kilist_put_row(&content, list->rows[i]);
    nbte_kilist_put16(&content, 0xFFFF);        /* end of rows */
    nbte_kilist_put_position(&position, list->cursor);
    nbte_kilist_argument(out[0], 0xC01, &info);
    nbte_kilist_argument(out[1], 0xC02, &content);
    nbte_kilist_argument(out[2], 0xC03, &position);
}

#endif
