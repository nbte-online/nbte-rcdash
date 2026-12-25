/* nbte_config.h - call nbte_config with the old plugin path, owner directory and Deck data directory.
 * Pass 2 * NBTE_CONF_SIZE bytes for normalized lines. Returns the owner section.
 * Repeated keys (Diag roots) form one ordered setting. */
#ifndef NBTE_CONFIG_H
#define NBTE_CONFIG_H
#include "qnxmini.h"

#define NBTE_CONF_SIZE 8192
#define NBTE_DECK_DATA "/var/opt/nbtdeck"

/* Only complete files can be migration sources. Distinguish missing from unreadable. */
static inline int nc_read(const char *path, char *buf) {
    buf[0] = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return qm_errno == 2 ? 0 : -1;  /* ENOENT on QNX and host */
    int used = 0;
    while (used < NBTE_CONF_SIZE) {
        int n = (int)read(fd, buf + used, NBTE_CONF_SIZE - used);
        if (n <= 0) {
            if (n < 0) used = NBTE_CONF_SIZE;
            break;
        }
        used += n;
    }
    close(fd);
    if (used >= NBTE_CONF_SIZE - 1) { buf[0] = 0; return -1; }
    buf[used] = 0;
    char *out = buf;
    for (char *p = buf, *next; *p; p = next) {
        next = strchr(p, '\n');
        if (next) *next++ = 0;
        else next = p + strlen(p);
        while (*p == ' ' || *p == '\t') p++;
        char *eq = strchr(p, '=');
        if (!eq || eq == p || *p == '#' || *p == ';') continue;
        char *end = p + strlen(p);
        while (end > eq && (end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t')) end--;
        char *key = eq;
        while (key > p && (key[-1] == ' ' || key[-1] == '\t')) key--;
        if (key == p) continue;
        memmove(out, p, key - p);
        out += key - p;
        *out++ = '=';
        eq++;
        while (eq < end && (*eq == ' ' || *eq == '\t')) eq++;
        memmove(out, eq, end - eq);
        out += end - eq;
        *out++ = '\n';
        if (next == buf + used) break;
    }
    *out = 0;
    return 1;
}

static inline const char *nc_find(const char *text, const char *key, size_t len) {
    while (*text && strncmp(text, key, len)) text = strchr(text, '\n') + 1;
    return text;
}

static inline int nc_same(const char *a, const char *b, const char *key, size_t len) {
    for (;;) {
        a = nc_find(a, key, len);
        b = nc_find(b, key, len);
        if (!*a || !*b) return *a == *b;
        size_t n = strchr(a, '\n') + 1 - a;
        if (strncmp(a, b, n)) return 0;
        a += n;
        b += n;
    }
}

/* Copy changed groups during migration, or groups absent from the owner file during overlay. */
static inline void nc_copy(char *out, const char *src, const char *other, int migrate) {
    out += strlen(out);
    for (const char *p = src, *next; *p; p = next) {
        next = strchr(p, '\n') + 1;
        size_t len = strchr(p, '=') + 1 - p;
        if (migrate ? nc_same(src, other, p, len) : *nc_find(other, p, len)) continue;
        memcpy(out, p, next - p);
        out += next - p;
    }
    *out = 0;
}

static inline void nc_backup(char *buf, const char *data, const char *app, const char *name) {
    char path[512];
    snprintf(path, sizeof path, "%s/backup", data);
    DIR *dir = opendir(path);
    if (!dir) return;
    size_t len = strlen(app);
    long latest = 0;
    void *entry;
    while ((entry = readdir(dir))) {
        const char *s = qm_dirent_name(entry);
        if (strncmp(s, app, len) || s[len] != '.') continue;
        char *end;
        long stamp = strtol(s + len + 1, &end, 10);
        if (*end || stamp <= latest) continue;
        snprintf(path, sizeof path, "%s/backup/%s/%s", data, s, name);
        if (access(path, F_OK) == 0) latest = stamp;
    }
    closedir(dir);
    if (latest) {
        snprintf(path, sizeof path, "%s/backup/%s.%ld/%s", data, app, latest, name);
        nc_read(path, buf);
    }
}

static inline void nc_save(const char *dir, const char *path, const char *text) {
    char tmp[560];
    mkdir(dir, 0700);
    snprintf(tmp, sizeof tmp, "%s.%d.tmp", path, (int)getpid());
    unlink(tmp);
    int fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return;
    size_t n = strlen(text);
    int ok = write(fd, text, n) == (ssize_t)n;
    if (close(fd) || !ok || access(path, F_OK) == 0 || rename(tmp, path)) unlink(tmp);
}

static inline const char *nbte_config(char *out, const char *legacy, const char *app,
                               const char *dir, const char *data) {
    char path[512];
    const char *name = strrchr(legacy, '/');
    out[0] = 0;
    if (!name || strlen(legacy) > 450 || strlen(name) > 100 || strlen(dir) > 400) return out;
    name++;
    char *defaults = (char *)malloc(3 * NBTE_CONF_SIZE);
    if (!defaults) return out;
    char *owner = defaults + NBTE_CONF_SIZE, *old = owner + NBTE_CONF_SIZE;
    snprintf(path, sizeof path, "%.*s.defaults.conf", (int)strlen(legacy) - 5, legacy);
    int shipped = nc_read(path, defaults);
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (nc_read(path, owner) == 0) {
        int live = nc_read(legacy, old);
        nc_copy(owner, old, defaults, 1);
        if (!owner[0]) {
            nc_backup(old, data, app, name);
            nc_copy(owner, old, defaults, 1);
        }
        if (shipped > 0 && live >= 0) nc_save(dir, path, owner);
    }
    nc_copy(out, defaults, owner, 0);
    out += strlen(out);
    memcpy(out, owner, strlen(owner) + 1);
    free(defaults);
    return out;
}
#endif
