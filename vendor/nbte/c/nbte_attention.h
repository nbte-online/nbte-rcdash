/* nbte_attention.h - actions waiting for the driver, one writer per app folder.
 *   nbte_attention_set("Weather", 2, "Choose a city");
 *   int count; char reason[41];
 *   nbte_attention_read("Weather", &count, reason, sizeof reason);
 *   nbte_attention_clear("Weather");
 * Returns 0 on success, -1 on invalid input or I/O failure. Missing files read as zero.
 */
#ifndef NBTE_ATTENTION_H
#define NBTE_ATTENTION_H
#include "qnxmini.h"

#ifndef NBTE_ATTENTION_DIR
#define NBTE_ATTENTION_DEFAULT_DIR
#define NBTE_ATTENTION_DIR "/var/opt/nbte/attention"
#endif

static inline int nbte_attention_path(const char *app, char *path, size_t cap) {
    if (!app || !*app) return -1;
    for (const char *p = app; *p; ++p) {
        char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) continue;
        if (c != '-' && c != '_') return -1;
    }
    int n = snprintf(path, cap, "%s/%s.txt", NBTE_ATTENTION_DIR, app);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

static inline int nbte_attention_set(const char *app, int count, const char *reason) {
    char path[320], tmp[324], buf[48];
    if (nbte_attention_path(app, path, sizeof path)) return -1;
    if (count < 0) count = 0;
    if (count > 99) count = 99;
    int n = snprintf(buf, sizeof buf, "%d\n", count);
    if (count && reason && *reason) {
        for (int i = 0; reason[i] && i < 40; ++i) {
            if (reason[i] < 32 || reason[i] > 126) return -1;
            buf[n++] = reason[i];
        }
        buf[n++] = '\n';
    }
#ifdef NBTE_ATTENTION_DEFAULT_DIR
    mkdir("/var/opt/nbte", 0755);
#endif
    mkdir(NBTE_ATTENTION_DIR, 0755);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int ok = write(fd, buf, n) == n;
    if (!close(fd) && ok && !rename(tmp, path)) return 0;
    unlink(tmp);
    return -1;
}

static inline int nbte_attention_clear(const char *app) {
    return nbte_attention_set(app, 0, 0);
}

static inline int nbte_attention_read(const char *app, int *count, char *reason, size_t cap) {
    char path[320], buf[128];
    if (reason && cap) reason[0] = 0;
    if (!count) return -1;
    *count = 0;
    if (nbte_attention_path(app, path, sizeof path)) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int n = (int)read(fd, buf, sizeof buf);
    close(fd);
    if (n < 0) return -1;
    int i = 0, v = 0;
    while (i < n && buf[i] != '\n') {
        if (buf[i] < '0' || buf[i] > '9') return 0;
        if (v < 99) v = v * 10 + buf[i] - '0';
        ++i;
    }
    if (!v || (i == n && n == (int)sizeof buf)) return 0;
    *count = v > 99 ? 99 : v;
    if (!reason || !cap) return 0;
    size_t k = 0;
    for (++i; i < n && buf[i] != '\n' && k < 40; ++i) {
        if (buf[i] < 32 || buf[i] > 126) { reason[0] = 0; return 0; }
        if (k + 1 < cap) reason[k] = buf[i];
        ++k;
    }
    reason[k < cap ? k : cap - 1] = 0;
    return 0;
}
#endif
