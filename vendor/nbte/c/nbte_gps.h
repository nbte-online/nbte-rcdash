/* nbte_gps.h - the car's GPS position, shared in RAM between apps (header only, C and C++).
 *
 * One publisher (a plugin that listens to the HMI's Car Data Service, see nbte_gps_cds.hpp) writes the latest
 * position to /dev/shmem/nbte/gps; any app or daemon reads it with nbte_gps_read(). The file is RAM only, replaced
 * with a single write() (+ ftruncate), one line of key=value words, so readers never see half a line:
 *
 *     v=1 seq=42 t=1765400000 fix=1 lat=48.177100 lon=11.556200 alt=520 hdg=90 spd=40 q=1 city=Munich
 *
 *   v    format version (readers ignore keys they don't know; new keys may be added, never renamed)
 *   seq  write counter since the publisher started        t    time(NULL) of the write (the unit's clock)
 *   fix  1: lat/lon valid, 0: no position                 lat, lon  degrees, 6 decimals (as the car gives them)
 *   alt  metres, hdg  degrees 0..359, spd  km/h, q  receiver quality: only when the car sends them
 *   city the town the car's map places it in (UTF-8, may hold spaces): always the LAST field, to the end of the line
 *
 * Privacy: the position stays in RAM and is gone at power-off. Never log it or send it anywhere at full precision;
 * round to what the job needs (weather: 0.01 deg ~ 1 km) with nbte_gps_round().
 *
 * Only integer arithmetic: the unit's minimal C library has no float formatting.
 */
#ifndef NBTE_GPS_H
#define NBTE_GPS_H

#include "qnxmini.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NBTE_GPS_DIR  "/dev/shmem/nbte"
#define NBTE_GPS_PATH NBTE_GPS_DIR "/gps"
#define NBTE_GPS_NONE (-100000)          /* alt / hdg / spd / q not known */

struct nbte_gps {
    int fix;                             /* 1: lat_e6 / lon_e6 valid */
    long lat_e6, lon_e6;                 /* degrees x 1e6 */
    long alt_m, heading, speed_kph, quality;   /* NBTE_GPS_NONE when absent */
    unsigned long seq;
    long t;                              /* time(NULL) of the write */
    char city[48];                       /* "" when the map has not named it (UTF-8) */
};

static inline void nbte_gps_clear(struct nbte_gps *g)
{
    g->fix = 0;
    g->lat_e6 = g->lon_e6 = 0;
    g->alt_m = g->heading = g->speed_kph = g->quality = NBTE_GPS_NONE;
    g->seq = 0;
    g->t = 0;
    g->city[0] = 0;
}

/* Copy a city name: stops at the end, a newline or a quote; control characters dropped. Returns its length. */
static inline int nbte_gps_put_city(char *dst, size_t cap, const char *src)
{
    size_t n = 0;
    while (src && *src && *src != '\n' && *src != '"' && n + 1 < cap) {
        if ((unsigned char)*src >= 0x20)
            dst[n++] = *src;
        src++;
    }
    while (n && dst[n - 1] == ' ')
        n--;
    dst[n] = 0;
    return (int)n;
}

/* CDS navigation.currentPositionDetailedInfo: {"currentPositionDetailedInfo":{"street":..,"city":"Munich",..}}.
   Only the city is kept: never the street. 1 when the city changed. */
static inline int nbte_gps_from_cds_place(const char *json, struct nbte_gps *g)
{
    char city[sizeof g->city];
    const char *at = json ? strstr(json, "\"city\":\"") : 0;
    nbte_gps_put_city(city, sizeof city, at ? at + 8 : "");
    if (!strcmp(city, g->city))
        return 0;
    memcpy(g->city, city, sizeof city);
    return 1;
}

/* "-12.3456789" -> -12345678 (x 1e6, extra digits cut; |value| < 2000 so it fits a 32-bit long). Returns the end of
   the number, 0 if none. */
static inline const char *nbte_gps_num_e6(const char *s, long *out)
{
    long whole = 0, frac = 0;
    int neg = 0, digits = 0, fd = 0;
    while (*s == ' ' || *s == ':' || *s == '"')
        s++;
    if (*s == '-' || *s == '+')
        neg = *s++ == '-';
    while (*s >= '0' && *s <= '9') {
        if (whole < 100000L)
            whole = whole * 10 + (*s - '0');
        s++;
        digits++;
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            if (fd < 6) {
                frac = frac * 10 + (*s - '0');
                fd++;
            }
            s++;
            digits++;
        }
    }
    if (!digits)
        return 0;
    while (fd++ < 6)
        frac *= 10;
    *out = (whole * 1000000L + frac) * (neg ? -1 : 1);
    return s;
}

/* The value after `key` in JSON (`"latitude"`) or key=value text (`lat=`), x 1e6. 1 if found. */
static inline int nbte_gps_find_e6(const char *text, const char *key, long *out)
{
    const char *at = text;
    size_t n = strlen(key);
    while ((at = strstr(at, key)) != 0) {
        int word_start = at == text || at[-1] == ' ' || at[-1] == '{' || at[-1] == ',' || at[-1] == '\n';
        if (word_start && nbte_gps_num_e6(at + n, out))
            return 1;
        at += n;
    }
    return 0;
}

/* Whole number after `key` (fraction dropped), for t / seq / alt / hdg / spd / q: no x 1e6, no 32-bit overflow. */
static inline int nbte_gps_find_long(const char *text, const char *key, long *out)
{
    const char *at = text;
    size_t n = strlen(key);
    while ((at = strstr(at, key)) != 0) {
        int word_start = at == text || at[-1] == ' ' || at[-1] == '{' || at[-1] == ',' || at[-1] == '\n';
        const char *s = at + n;
        while (*s == ' ' || *s == ':' || *s == '"')
            s++;
        if (word_start && ((*s >= '0' && *s <= '9') || ((*s == '-' || *s == '+') && s[1] >= '0' && s[1] <= '9'))) {
            int neg = *s == '-';
            long v = 0;
            if (*s == '-' || *s == '+')
                s++;
            while (*s >= '0' && *s <= '9')
                v = v * 10 + (*s++ - '0');
            *out = neg ? -v : v;
            return 1;
        }
        at += n;
    }
    return 0;
}

static inline int nbte_gps_valid(long lat_e6, long lon_e6)
{
    return lat_e6 >= -90000000L && lat_e6 <= 90000000L && lon_e6 >= -180000000L && lon_e6 <= 180000000L &&
           (lat_e6 || lon_e6);
}

/* CDS navigation.GPSPosition: {"GPSPosition":{"latitude":48.1771,"longitude":11.5562}}. No fix comes as an
   out-of-range value (~596 deg): fix stays 0. Returns 1 when the position is valid. */
static inline int nbte_gps_from_cds_position(const char *json, struct nbte_gps *g)
{
    long la, lo;
    if (!json || !nbte_gps_find_e6(json, "\"latitude\"", &la) || !nbte_gps_find_e6(json, "\"longitude\"", &lo) ||
        !nbte_gps_valid(la, lo)) {
        g->fix = 0;
        return 0;
    }
    g->fix = 1;
    g->lat_e6 = la;
    g->lon_e6 = lo;
    return 1;
}

/* CDS navigation.GPSExtendedInfo: altitude / heading / speed / quality, whichever is present. 1 if any. */
static inline int nbte_gps_from_cds_extended(const char *json, struct nbte_gps *g)
{
    long v;
    int any = 0;
    if (!json)
        return 0;
    if (nbte_gps_find_long(json, "\"altitude\"", &v)) { g->alt_m = v; any = 1; }
    if (nbte_gps_find_long(json, "\"heading\"", &v)) { g->heading = (v % 360 + 360) % 360; any = 1; }
    if (nbte_gps_find_long(json, "\"speed\"", &v)) { g->speed_kph = v; any = 1; }
    if (nbte_gps_find_long(json, "\"quality\"", &v)) { g->quality = v; any = 1; }
    return any;
}

static inline int nbte_gps_put_e6(char *out, size_t cap, long v)
{
    unsigned long a = v < 0 ? (unsigned long)-v : (unsigned long)v;
    return snprintf(out, cap, "%s%lu.%06lu", v < 0 ? "-" : "", a / 1000000UL, a % 1000000UL);
}

/* One optional field (skipped when NBTE_GPS_NONE) appended at out + n; returns the new length, -1 once full. */
static inline int nbte_gps_put_extra(char *out, size_t cap, int n, const char *fmt, long v)
{
    if (n < 0 || (size_t)n >= cap)
        return -1;
    return v == NBTE_GPS_NONE ? n : n + snprintf(out + n, cap - n, fmt, v);
}

/* The line nbte_gps_write() stores (without the newline). */
static inline int nbte_gps_format(const struct nbte_gps *g, char *out, size_t cap)
{
    int n = snprintf(out, cap, "v=1 seq=%lu t=%ld fix=%d", g->seq, g->t, g->fix ? 1 : 0);
    if (g->fix && n > 0 && (size_t)n < cap) {
        n += snprintf(out + n, cap - n, " lat=");
        n += nbte_gps_put_e6(out + n, cap - n, g->lat_e6);
        n += snprintf(out + n, cap - n, " lon=");
        n += nbte_gps_put_e6(out + n, cap - n, g->lon_e6);
    }
    n = nbte_gps_put_extra(out, cap, n, " alt=%ld", g->alt_m);
    n = nbte_gps_put_extra(out, cap, n, " hdg=%ld", g->heading);
    n = nbte_gps_put_extra(out, cap, n, " spd=%ld", g->speed_kph);
    n = nbte_gps_put_extra(out, cap, n, " q=%ld", g->quality);
    if (g->city[0] && n >= 0 && (size_t)n < cap)
        n += snprintf(out + n, cap - n, " city=%s", g->city);
    return n > 0 && (size_t)n < cap ? n : -1;
}

/* Parse one line of the file. 1 when it is a v=1 line (fix may still be 0). */
static inline int nbte_gps_parse(const char *text, struct nbte_gps *g)
{
    long v;
    nbte_gps_clear(g);
    if (!text || strncmp(text, "v=1", 3) || (text[3] != ' ' && text[3] != '\n' && text[3]))
        return 0;
    if (nbte_gps_find_long(text, "seq=", &v)) g->seq = (unsigned long)v;
    if (nbte_gps_find_long(text, "t=", &v)) g->t = v;
    if (nbte_gps_find_long(text, "fix=", &v) && v == 1 && nbte_gps_find_e6(text, "lat=", &g->lat_e6) &&
        nbte_gps_find_e6(text, "lon=", &g->lon_e6) && nbte_gps_valid(g->lat_e6, g->lon_e6))
        g->fix = 1;
    if (nbte_gps_find_long(text, "alt=", &v)) g->alt_m = v;
    if (nbte_gps_find_long(text, "hdg=", &v)) g->heading = v;
    if (nbte_gps_find_long(text, "spd=", &v)) g->speed_kph = v;
    if (nbte_gps_find_long(text, "q=", &v)) g->quality = v;
    if (strstr(text, " city="))
        nbte_gps_put_city(g->city, sizeof g->city, strstr(text, " city=") + 6);
    return 1;
}

/* Publish: seq and t are filled in here. Writes `path` (0: NBTE_GPS_PATH) with one write() + ftruncate(): QNX 6.5
   /dev/shmem can't rename over an existing file (ENOSYS), and one small write() is never seen half done. 0: ok. */
static inline int nbte_gps_write_to(const char *path, struct nbte_gps *g)
{
    char line[240];
    int fd, n, ok;
    if (!path) {
        path = NBTE_GPS_PATH;
        mkdir(NBTE_GPS_DIR, 0775);
    }
    g->seq++;
    g->t = (long)time(0);
    n = nbte_gps_format(g, line, sizeof line - 1);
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

static inline int nbte_gps_write(struct nbte_gps *g)
{
    return nbte_gps_write_to(0, g);
}

/* Read `path` (0: NBTE_GPS_PATH). 1: a fix written at most max_age_s seconds ago (max_age_s <= 0: any age);
   0: no file, no fix or too old (g still holds what was read). */
static inline int nbte_gps_read_from(const char *path, struct nbte_gps *g, long max_age_s)
{
    char text[256];
    int fd = open(path ? path : NBTE_GPS_PATH, O_RDONLY), n;
    long age;
    nbte_gps_clear(g);
    if (fd < 0)
        return 0;
    n = (int)read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0)
        return 0;
    text[n] = 0;
    if (!nbte_gps_parse(text, g) || !g->fix)
        return 0;
    age = (long)time(0) - g->t;
    return max_age_s <= 0 || (age >= -5 && age <= max_age_s);   /* a few seconds of clock step are fine */
}

static inline int nbte_gps_read(struct nbte_gps *g, long max_age_s)
{
    return nbte_gps_read_from(0, g, max_age_s);
}

/* Degrees x 1e6 -> x 10^-decimals, rounded half away from zero (decimals 0..6): 48177100, 2 -> 4818. */
static inline long nbte_gps_round(long e6, int decimals)
{
    long div = 1;
    int i;
    for (i = decimals; i < 6; i++)
        div *= 10;
    return e6 < 0 ? -((-e6 + div / 2) / div) : (e6 + div / 2) / div;
}

#ifdef __cplusplus
}
#endif

#endif
