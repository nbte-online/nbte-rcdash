/* nbte_theme.h - the accent colour of the theme installed on the head unit, so an app's own drawing follows it.
 *
 *     NbteColor accent = nbte_theme_accent(NBTE_RGB(255, 140, 20));   // the app's own colour as the fallback
 *
 * The colour comes from the HMI's colour registry (entry Highlighted_Active, see nbte/theme.py): the same file the
 * HMI reads, so undoing a theme needs nothing from the apps. The stock colour, a missing file or an unknown layout
 * give the fallback: without a theme an app looks as its author drew it. Read once per process: the HMI also takes a
 * theme only when it starts.
 */
#ifndef NBTE_THEME_H
#define NBTE_THEME_H
#include "nbte_draw.h"
#include "qnxmini.h"

#define NBTE_THEME_REGISTRY "/opt/hmi/ID5/data/ro/common/widget/colorregistry.pbc"
#define NBTE_THEME_STOCK_ACCENT NBTE_RGB(255, 157, 0)

/* The colour of entry NAME in registry DATA of SIZE bytes, or FALLBACK. After the name come field 2 of the key
 * (10 xx) and the colour (1d, then alpha, blue, green, red). */
static inline NbteColor nbte_theme_colour(const unsigned char *data, int size, const char *name, NbteColor fallback)
{
    int length = (int)strlen(name);
    for (int i = 1; i + length + 7 <= size; i++) {
        const unsigned char *after = data + i + length;
        if (data[i - 1] == length && !memcmp(data + i, name, length) && after[0] == 0x10 && after[2] == 0x1d)
            return NBTE_RGBA(after[6], after[5], after[4], after[3]);
    }
    return fallback;
}

/* The accent of the registry at PATH, or FALLBACK when it is the stock one or cannot be read. */
static inline NbteColor nbte_theme_accent_from(const char *path, NbteColor fallback)
{
    static unsigned char data[16384];
    int fd = open(path, O_RDONLY), size = 0, n;
    if (fd < 0)
        return fallback;
    while (size < (int)sizeof data && (n = (int)read(fd, data + size, sizeof data - size)) > 0)
        size += n;
    close(fd);
    NbteColor accent = nbte_theme_colour(data, size, "Highlighted_Active", fallback);
    return accent == NBTE_THEME_STOCK_ACCENT ? fallback : accent;
}

/* The accent of the installed theme, or FALLBACK. */
static inline NbteColor nbte_theme_accent(NbteColor fallback)
{
    static int known;
    static NbteColor accent;
    if (!known) {
        accent = nbte_theme_accent_from(NBTE_THEME_REGISTRY, 0);
        known = 1;
    }
    return accent ? accent : fallback;
}

#endif
