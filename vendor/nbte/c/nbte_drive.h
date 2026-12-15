/* nbte_drive.h - the driving experience switch (COMFORT / SPORT / ECO PRO ...), shared in RAM between apps
 * (header only, C and C++).
 *
 * One publisher (a plugin that listens to the HMI's Car Data Service, see nbte_drive_cds.hpp) writes the mode to
 * /dev/shmem/nbte/drive; any app or daemon reads it with nbte_drive_read(). One line, replaced with one write():
 *
 *     v=1 seq=7 t=1765400000 mode=4 name=sport
 *
 *   mode  the raw value of CDS driving.mode ({"mode":N}); -1 while the car has sent none
 *   name  nbte_drive_name(mode): traction, comfort_plus, comfort, sport, sport_plus, dsc_off, eco, or "unknown"
 *
 * The names assume the numbering the instrument cluster is coded with (1 traction ... 7 ECO PRO). NOT yet checked
 * on a car: the emulator feeds the switch to the cluster only, the head unit's CDS value comes over MOST. HudTach logs
 * every new value ("driving.mode = N") so one drive through the modes settles it. The raw number is always in the
 * file, so an app keeps working if a car family numbers them differently.
 * Integer arithmetic only, no float formatting (the unit's minimal C library).
 */
#ifndef NBTE_DRIVE_H
#define NBTE_DRIVE_H

#include "qnxmini.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NBTE_DRIVE_DIR  "/dev/shmem/nbte"
#define NBTE_DRIVE_PATH NBTE_DRIVE_DIR "/drive"

enum {
    NBTE_DRIVE_NONE = -1,
    NBTE_DRIVE_TRACTION = 1,
    NBTE_DRIVE_COMFORT_PLUS = 2,
    NBTE_DRIVE_COMFORT = 3,
    NBTE_DRIVE_SPORT = 4,
    NBTE_DRIVE_SPORT_PLUS = 5,
    NBTE_DRIVE_DSC_OFF = 6,
    NBTE_DRIVE_ECO = 7
};

struct nbte_drive {
    int mode;                            /* raw driving.mode, NBTE_DRIVE_NONE when not known */
    unsigned long seq;
    long t;                              /* time(NULL) of the write */
};

static inline const char *nbte_drive_name(int mode)
{
    static const char *const names[] = {"none", "traction", "comfort_plus", "comfort", "sport", "sport_plus",
                                        "dsc_off", "eco"};
    if (mode == NBTE_DRIVE_NONE)
        return names[0];
    return mode >= 1 && mode <= 7 ? names[mode] : "unknown";
}

/* SPORT, SPORT+ and DSC OFF: the modes a driver picks to drive hard (shift lights, a tachometer on the HUD). */
static inline int nbte_drive_is_sport(int mode)
{
    return mode == NBTE_DRIVE_SPORT || mode == NBTE_DRIVE_SPORT_PLUS || mode == NBTE_DRIVE_DSC_OFF;
}

/* The whole number after `key` in JSON ("\"mode\"") or key=value text ("mode="); 1 if found. */
static inline int nbte_drive_find_int(const char *text, const char *key, long *out)
{
    const char *at = text;
    size_t n = strlen(key);
    while (text && (at = strstr(at, key)) != 0) {
        const char *s = at + n;
        int word_start = at == text || at[-1] == ' ' || at[-1] == '{' || at[-1] == ',';
        while (*s == ' ' || *s == ':' || *s == '"')
            s++;
        if (word_start && ((*s >= '0' && *s <= '9') || (*s == '-' && s[1] >= '0' && s[1] <= '9'))) {
            int neg = *s == '-';
            long v = 0;
            if (neg)
                s++;
            for (; *s >= '0' && *s <= '9'; s++)
                if (v < 200000000L)      /* a 32-bit long holds t (10 digits) up to 1999999999 */
                    v = v * 10 + (*s - '0');
            *out = neg ? -v : v;
            return 1;
        }
        at += n;
    }
    return 0;
}

/* CDS driving.mode / driving.mode35up: {"mode":4}. 1 when a value was found. */
static inline int nbte_drive_from_cds(const char *json, struct nbte_drive *d)
{
    long v;
    if (!nbte_drive_find_int(json, "\"mode\"", &v) || v < 0 || v > 255)
        return 0;
    d->mode = (int)v;
    return 1;
}

static inline int nbte_drive_format(const struct nbte_drive *d, char *out, size_t cap)
{
    int n = snprintf(out, cap, "v=1 seq=%lu t=%ld mode=%d name=%s", d->seq, d->t, d->mode, nbte_drive_name(d->mode));
    return n > 0 && (size_t)n < cap ? n : -1;
}

/* One line of the file; 1 when it is a v=1 line. */
static inline int nbte_drive_parse(const char *text, struct nbte_drive *d)
{
    long v;
    d->mode = NBTE_DRIVE_NONE;
    d->seq = 0;
    d->t = 0;
    if (!text || strncmp(text, "v=1", 3) || (text[3] != ' ' && text[3] != '\n' && text[3]))
        return 0;
    if (nbte_drive_find_int(text, "seq=", &v)) d->seq = (unsigned long)v;
    if (nbte_drive_find_int(text, "t=", &v)) d->t = v;
    if (nbte_drive_find_int(text, "mode=", &v)) d->mode = (int)v;
    return 1;
}

/* Publish to `path` (0: NBTE_DRIVE_PATH); seq and t are filled in. One write() + ftruncate(): /dev/shmem on QNX 6.5
   can't rename over a file. 0: ok. */
static inline int nbte_drive_write_to(const char *path, struct nbte_drive *d)
{
    char line[96];
    int fd, n, ok;
    if (!path) {
        path = NBTE_DRIVE_PATH;
        mkdir(NBTE_DRIVE_DIR, 0775);
    }
    d->seq++;
    d->t = (long)time(0);
    n = nbte_drive_format(d, line, sizeof line - 1);
    if (n < 0)
        return -1;
    line[n++] = '\n';
    fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0)
        return -1;
    ok = write(fd, line, (size_t)n) == n && ftruncate(fd, n) == 0;
    close(fd);
    return ok ? 0 : -1;
}

static inline int nbte_drive_write(struct nbte_drive *d)
{
    return nbte_drive_write_to(0, d);
}

/* Read `path` (0: NBTE_DRIVE_PATH): the mode, or NBTE_DRIVE_NONE when there is no file or it is older than
   max_age_s seconds (max_age_s <= 0: any age). The publisher rewrites it once a minute while it runs. */
static inline int nbte_drive_read_from(const char *path, long max_age_s)
{
    char text[128];
    struct nbte_drive d;
    long age;
    int fd = open(path ? path : NBTE_DRIVE_PATH, O_RDONLY), n;
    if (fd < 0)
        return NBTE_DRIVE_NONE;
    n = (int)read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0)
        return NBTE_DRIVE_NONE;
    text[n] = 0;
    if (!nbte_drive_parse(text, &d))
        return NBTE_DRIVE_NONE;
    age = (long)time(0) - d.t;
    return max_age_s <= 0 || (age >= -5 && age <= max_age_s) ? d.mode : NBTE_DRIVE_NONE;
}

static inline int nbte_drive_read(long max_age_s)
{
    return nbte_drive_read_from(0, max_age_s);
}

#ifdef __cplusplus
}
#endif

#endif
