/* rcd_line.c - parse the ESP32 line, format the screen. No libc beyond qnxmini.h (snprintf/strlen/memset). */
#include "rcd_line.h"

static const char *const kKeys[RCD_NKEYS] = {"lap", "lt", "best", "bl", "prev", "dlt", "sec", "spd"};

const char *rcd_key_name(int k) { return k >= 0 && k < RCD_NKEYS ? kKeys[k] : "?"; }

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int key_index(const char *k, int n) {
    for (int i = 0; i < RCD_NKEYS; i++)
        if ((int)strlen(kKeys[i]) == n && !memcmp(kKeys[i], k, (size_t)n)) return i;
    return -1;
}

/* strict signed decimal, fits int32 */
static int parse_int(const char *s, int n, int32_t *out) {
    int i = 0, neg = 0;
    long long v = 0;
    if (i < n && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
    if (i >= n) return 0;
    for (; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10 + (s[i] - '0');
        if (v > 2147483647LL) return 0;
    }
    *out = (int32_t)(neg ? -v : v);
    return 1;
}

int rcd_parse(const char *line, RcdFrame *out) {
    int n = (int)strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
    /* the line may carry noise in front (a half line after plugging in): start at the last "RCD1 " */
    int start = -1;
    for (int i = 0; i + 4 < n; i++)
        if (!memcmp(line + i, "RCD1 ", 5)) start = i;
    if (start < 0) return 0;
    line += start;
    n -= start;
    if (n < 8 || line[n - 3] != '*') return 0;
    int h = hexval(line[n - 2]), l = hexval(line[n - 1]);
    if (h < 0 || l < 0) return 0;
    unsigned x = 0;
    for (int i = 0; i < n - 3; i++) x ^= (unsigned char)line[i];
    if (x != (unsigned)(h << 4 | l)) return 0;

    memset(out, 0, sizeof *out);
    out->ble = -1;
    int end = n - 3, i = 5;
    while (i < end) {
        while (i < end && line[i] == ' ') i++;
        int ks = i;
        while (i < end && line[i] != '=' && line[i] != ' ') i++;
        if (i >= end || line[i] != '=') { while (i < end && line[i] != ' ') i++; continue; }
        int kn = i - ks;
        int vs = ++i;
        while (i < end && line[i] != ' ') i++;
        int vn = i - vs;
        const char *k = line + ks, *v = line + vs;
        int32_t num;
        if (kn == 3 && !memcmp(k, "ble", 3)) {
            if (parse_int(v, vn, &num)) out->ble = num ? 1 : 0;
        } else if (kn == 3 && !memcmp(k, "err", 3)) {
            int m = vn < (int)sizeof out->err - 1 ? vn : (int)sizeof out->err - 1;
            memcpy(out->err, v, (size_t)m);
            out->err[m] = 0;
        } else {
            int idx = key_index(k, kn);
            if (idx >= 0 && !(vn == 1 && v[0] == '-') && parse_int(v, vn, &num)) {
                out->v[idx] = num;
                out->have |= 1u << idx;
            }
        }
    }
    return 1;
}

int rcd_format(const RcdFrame *f, char *buf, int cap) {
    int n = snprintf(buf, (size_t)cap, "RCD1 ble=%d", f->ble > 0 ? 1 : 0);
    for (int k = 0; k < RCD_NKEYS && n < cap; k++) {
        if (f->have & (1u << k)) n += snprintf(buf + n, (size_t)(cap - n), " %s=%ld", kKeys[k], (long)f->v[k]);
        else n += snprintf(buf + n, (size_t)(cap - n), " %s=-", kKeys[k]);
    }
    if (f->err[0] && n < cap) n += snprintf(buf + n, (size_t)(cap - n), " err=%s", f->err);
    if (n + 5 > cap) return 0;
    unsigned x = 0;
    for (int i = 0; i < n; i++) x ^= (unsigned char)buf[i];
    n += snprintf(buf + n, (size_t)(cap - n), "*%02X\n", x & 0xff);
    return n;
}

void rcd_fmt_time(int32_t ms, int decimals, char *buf, int cap) {
    if (ms < 0) { snprintf(buf, (size_t)cap, "-"); return; }
    long m = ms / 60000, s = (ms / 1000) % 60;
    if (decimals == 1) snprintf(buf, (size_t)cap, "%ld:%02ld.%01ld", m, s, (long)(ms % 1000) / 100);
    else snprintf(buf, (size_t)cap, "%ld:%02ld.%02ld", m, s, (long)(ms % 1000) / 10);
}

static int has(const RcdFrame *f, int k) { return f && (f->have & (1u << k)); }

/* RaceChrono error type numbers from the DIY API spec */
static const char *eq_error(int t) {
    switch (t) {
        case 1: return "no such variable";
        case 2: return "no such function";
        case 5: return "parentheses";
        case 8: return "syntax";
        default: return "equation error";
    }
}

void rcd_screen(const RcdFrame *f, const RcdLink *link, char *buf, int cap) {
    char a[24], b[24], line[RCD_SCREEN_LINES][80];
    int stale = !link || link->age_s < 0 || link->age_s >= RCD_STALE_S;
    int live = f && f->ble > 0 && !stale;

    /* 1: delta, the number that matters most on track */
    if (live && has(f, RCD_DLT)) {
        int32_t d = f->v[RCD_DLT];
        int32_t ad = d < 0 ? -d : d;
        snprintf(line[0], sizeof line[0], "Delta  %c%ld.%02ld   %s", d < 0 ? '-' : '+', (long)ad / 1000,
                 (long)(ad % 1000) / 10, d < 0 ? "faster" : d > 0 ? "slower" : "even");
    } else snprintf(line[0], sizeof line[0], "Delta  --");

    /* 2: current lap */
    if (live && has(f, RCD_LT)) rcd_fmt_time(f->v[RCD_LT], 1, a, sizeof a); else snprintf(a, sizeof a, "--");
    if (has(f, RCD_LAP)) snprintf(line[1], sizeof line[1], "Lap %ld   %s", (long)f->v[RCD_LAP], a);
    else snprintf(line[1], sizeof line[1], "Lap -   %s", a);

    /* 3: best (+ lap number) */
    if (has(f, RCD_BEST)) {
        rcd_fmt_time(f->v[RCD_BEST], 2, a, sizeof a);
        if (has(f, RCD_BL)) snprintf(line[2], sizeof line[2], "Best %s  (lap %ld)", a, (long)f->v[RCD_BL]);
        else snprintf(line[2], sizeof line[2], "Best %s", a);
    } else snprintf(line[2], sizeof line[2], "Best --");

    /* 4: last finished lap, with its gap to the best */
    if (has(f, RCD_PREV)) {
        rcd_fmt_time(f->v[RCD_PREV], 2, a, sizeof a);
        if (has(f, RCD_BEST) && f->v[RCD_PREV] >= f->v[RCD_BEST]) {
            int32_t g = f->v[RCD_PREV] - f->v[RCD_BEST];
            snprintf(b, sizeof b, "  +%ld.%02ld", (long)g / 1000, (long)(g % 1000) / 10);
        } else b[0] = 0;
        snprintf(line[3], sizeof line[3], "Last %s%s", a, b);
    } else snprintf(line[3], sizeof line[3], "Last --");

    /* 5: sector time and speed */
    if (live && has(f, RCD_SEC)) rcd_fmt_time(f->v[RCD_SEC], 2, a, sizeof a); else snprintf(a, sizeof a, "--");
    if (live && has(f, RCD_SPD) && f->v[RCD_SPD] >= 0) snprintf(b, sizeof b, "%ld km/h", (long)(f->v[RCD_SPD] + 5) / 10);
    else snprintf(b, sizeof b, "-- km/h");
    snprintf(line[4], sizeof line[4], "Sector %s   %s", a, b);

    /* 6: link / problems. The screen shows six rows without scrolling, so this is the last line; a row holds
     * about RCD_SCREEN_COLUMNS characters, the rest is cut. */
    if (!link || !link->source || link->age_s < 0)
        snprintf(line[5], sizeof line[5], "No data from ESP32 yet");
    else if (stale) {
        if (link->age_s < 100) snprintf(line[5], sizeof line[5], "%s  lost %ld s", link->source, link->age_s);
        else if (link->age_s < 100 * 60) snprintf(line[5], sizeof line[5], "%s  lost %ld min", link->source, link->age_s / 60);
        else snprintf(line[5], sizeof line[5], "%s  lost %ld h", link->source, link->age_s / 3600);
    } else if (f && f->err[0]) {
        const char *colon = strchr(f->err, ':');
        int t = colon ? (int)strtol(colon + 1, 0, 10) : 0;
        int kn = colon ? (int)(colon - f->err) : (int)strlen(f->err);
        snprintf(line[5], sizeof line[5], "Rejected %.*s: %s", kn, f->err, eq_error(t));
    } else if (f && f->ble == 0)
        snprintf(line[5], sizeof line[5], "ESP32 OK - waiting for RaceChrono");
    else
        snprintf(line[5], sizeof line[5], "%s  %u Hz  live", link->source, link->rate_hz);

    int n = 0;
    for (int i = 0; i < RCD_SCREEN_LINES && n < cap; i++)
        n += snprintf(buf + n, (size_t)(cap - n), "%s\n", line[i]);
}
