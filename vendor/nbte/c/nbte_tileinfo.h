/* nbte_tileinfo.h - the live line of an app's Home tile, shared in RAM (header only, C and C++).
 *
 * An app (its plugin or its daemon) says in one short line what its tile on App Installer's Home shows besides the
 * name: the temperature, the next turn, the track. App Installer (deck-qnx) reads the line of every tile when Home is
 * up and puts it after the name: the text of the native row, the second line of a wide or big tile.
 *
 *     nbte_tile_info_write("Weather", "12 C, Cloudy", 3600);   // shown for at most an hour
 *     nbte_tile_info_clear("Weather");                         // nothing to say any more (the daemon stops)
 *
 * The file is /dev/shmem/nbte/tile/<App> (RAM, gone at power-off), replaced with one write() + ftruncate() as
 * nbte_gps.h does: QNX 6.5 /dev/shmem has no rename (ENOSYS) and no mkdir (its names may hold '/'), and one small
 * write() is never seen half done. One line: "<until> <text>\n", until = time(NULL) + ttl of the write.
 * A reader drops a line whose until has passed, so a publisher that died does not leave an old temperature on Home for
 * good. The text is UTF-8,
 * at most NBTE_TILE_INFO_TEXT - 1 bytes (a longer one is cut between characters), no newline (control characters
 * become spaces).
 *
 * <App> is the app's name as its tile is called on Home (the plugin's folder name: "Weather", "PlayNav").
 */
#ifndef NBTE_TILEINFO_H
#define NBTE_TILEINFO_H

#include "qnxmini.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef NBTE_TILE_INFO_DIR                       /* host tests point it at a temporary folder */
#define NBTE_TILE_INFO_DIR  "/dev/shmem/nbte/tile"
#endif
#define NBTE_TILE_INFO_TEXT 64

/* the file of an app: 0 when the name is empty, too long or holds a '/' or a leading '.' */
static inline int nbte_tile_info_path(char *path, size_t cap, const char *app)
{
    if (!app || !*app || *app == '.' || strchr(app, '/') || strlen(app) > 32)
        return 0;
    int n = snprintf(path, cap, "%s/%s", NBTE_TILE_INFO_DIR, app);
    return n > 0 && (size_t)n < cap;
}

/* Publish the line for ttl seconds (ttl <= 0: a day). 1 when written. */
static inline int nbte_tile_info_write(const char *app, const char *text, long ttl)
{
    char path[96], line[NBTE_TILE_INFO_TEXT + 24];
    if (!nbte_tile_info_path(path, sizeof path, app))
        return 0;
    int n = snprintf(line, sizeof line, "%ld ", (long)time(0) + (ttl > 0 ? ttl : 86400));
    const char *src = text ? text : "";
    size_t len = strlen(src);
    if (len > NBTE_TILE_INFO_TEXT - 1) {            /* cut before the character the limit falls into */
        len = NBTE_TILE_INFO_TEXT - 1;
        while (len && ((unsigned char)src[len] & 0xc0) == 0x80)
            len--;
    }
    for (size_t i = 0; i < len; i++)
        line[n++] = (unsigned char)src[i] < 0x20 ? ' ' : src[i];
    line[n++] = '\n';
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0)
        return 0;
    int ok = write(fd, line, (size_t)n) == n && ftruncate(fd, n) == 0;
    close(fd);
    return ok;
}

/* Nothing to show any more. */
static inline void nbte_tile_info_clear(const char *app)
{
    char path[96];
    if (nbte_tile_info_path(path, sizeof path, app))
        unlink(path);
}

/* Parse one file's bytes: the text into out (cap bytes), "" when it has expired by now or is malformed.
 * Returns the text's length. Kept apart from the reading so host tests can run it. */
static inline int nbte_tile_info_parse(const char *data, long now, char *out, size_t cap)
{
    char *end = 0;
    out[0] = 0;
    if (!data || cap < 1)
        return 0;
    long until = strtol(data, &end, 10);
    if (!end || end == data || *end != ' ' || until < now)
        return 0;
    size_t n = 0;
    for (const char *s = end + 1; *s && *s != '\n' && n + 1 < cap; s++)
        out[n++] = *s;
    out[n] = 0;
    return (int)n;
}

/* The app's live line now: its length, 0 when there is none. */
static inline int nbte_tile_info_read(const char *app, char *out, size_t cap)
{
    char path[96], data[NBTE_TILE_INFO_TEXT + 32];
    out[0] = 0;
    if (!nbte_tile_info_path(path, sizeof path, app))
        return 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    long n = read(fd, data, sizeof data - 1);
    close(fd);
    if (n <= 0)
        return 0;
    data[n] = 0;
    return nbte_tile_info_parse(data, (long)time(0), out, cap);
}

#ifdef __cplusplus
}
#endif

#endif
