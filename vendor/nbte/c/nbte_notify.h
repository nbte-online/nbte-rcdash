/* nbte_notify.h - a pop-up notification from any app or script, shown by App Installer (Deck >= 1.6.38).
 *   nbte_notify("Weather", "Storm warning for Kyiv");    // pop-up: the text and "Open Weather"
 *   unsigned seq; char text[61];
 *   nbte_notify_read("Weather", &seq, text, sizeof text);   // what Deck reads
 *
 * One file per app folder in RAM, /dev/shmem/nbte/notify/<App>.txt: "<seq>\n<text>\n". Every nbte_notify raises seq,
 * and Deck opens its pop-up once per new seq (an app that writes twice gets two pop-ups, a reboot clears all).
 * The text: one printable ASCII line, at most 60 characters (longer is cut): the pop-up's label shows char strings
 * as Latin-1 only, so Cyrillic would arrive garbled. The pop-up's button opens the app (nbte_apps.hpp openApp);
 * Back closes it. A plugin, a daemon or a shell script may write it:
 *   { echo 1; echo 'Hello'; } > /dev/shmem/nbte/notify/MyApp.txt     (nbte notify APP TEXT --print gives the line)
 * Returns 0 on success, -1 on an invalid folder name, an empty text or an I/O failure. Python: nbte.notify.
 */
#ifndef NBTE_NOTIFY_H
#define NBTE_NOTIFY_H
#include "qnxmini.h"

#ifndef NBTE_NOTIFY_DIR
#define NBTE_NOTIFY_DIR "/dev/shmem/nbte/notify"
#endif
#define NBTE_NOTIFY_TEXT 60

static inline int nbte_notify_path(const char *app, char *path, size_t cap) {
    if (!app || !*app) return -1;
    for (const char *p = app; *p; ++p) {
        char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) continue;
        if (c != '-' && c != '_') return -1;
    }
    int n = snprintf(path, cap, "%s/%s.txt", NBTE_NOTIFY_DIR, app);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

/* -> 0 and the last notification of the app (seq 0, text "" when there is none or the file is not valid) */
static inline int nbte_notify_read(const char *app, unsigned *seq, char *text, size_t cap) {
    char path[320], buf[96];
    if (text && cap) text[0] = 0;
    if (!seq) return -1;
    *seq = 0;
    if (nbte_notify_path(app, path, sizeof path)) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    int n = (int)read(fd, buf, sizeof buf);
    close(fd);
    if (n <= 0) return 0;
    int i = 0;
    unsigned v = 0;
    while (i < n && buf[i] != '\n') {
        if (buf[i] < '0' || buf[i] > '9' || i >= 9) return 0;
        v = v * 10 + (unsigned)(buf[i] - '0');
        ++i;
    }
    if (i == 0 || i == n) return 0;
    size_t k = 0;
    char line[NBTE_NOTIFY_TEXT + 1];
    for (++i; i < n && buf[i] != '\n' && k < NBTE_NOTIFY_TEXT; ++i) {
        if (buf[i] < 32 || buf[i] > 126) return 0;
        line[k++] = buf[i];
    }
    if (!k) return 0;
    line[k] = 0;
    *seq = v;
    if (text && cap) snprintf(text, cap, "%s", line);
    return 0;
}

static inline int nbte_notify(const char *app, const char *text) {
    char path[320], tmp[324], buf[NBTE_NOTIFY_TEXT + 16];
    if (nbte_notify_path(app, path, sizeof path) || !text || !*text) return -1;
    unsigned seq = 0;
    nbte_notify_read(app, &seq, 0, 0);
    seq = seq >= 999999999u ? 1 : seq + 1;
    int n = snprintf(buf, sizeof buf, "%u\n", seq);
    for (int i = 0; text[i] && i < NBTE_NOTIFY_TEXT; ++i) {
        if (text[i] < 32 || text[i] > 126) return -1;
        buf[n++] = text[i];
    }
    buf[n++] = '\n';
    mkdir("/dev/shmem/nbte", 0755);
    mkdir(NBTE_NOTIFY_DIR, 0755);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int ok = write(fd, buf, n) == n;
    if (!close(fd) && ok && !rename(tmp, path)) return 0;
    unlink(tmp);
    /* /dev/shmem renames nothing over an existing file: write it in place (a half written file reads as none) */
    fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0) return -1;
    ok = write(fd, buf, n) == n;
    ftruncate(fd, (off_t)n);
    return !close(fd) && ok ? 0 : -1;
}

#endif
