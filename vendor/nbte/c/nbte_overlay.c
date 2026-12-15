/* nbte_overlay.c - see nbte_overlay.h. Runs LayerManagerControl through system(): a renderer process, not HmiMain3D. */
#include "nbte_overlay.h"
#include "qnxmini.h"

#ifndef QNX_TARGET
#include <sys/wait.h>
#include <unistd.h>
#endif

#define LMC_DEFAULT "LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib:/opt/hmi/lib:/opt/car/lib:/opt/core/lib " \
                    "/opt/sys/bin/LayerManagerControl"
#define GUARD_ARG "--nbte-overlay-guard"
#define LMC_OUT_MAX 8192
#define SIGNAL_TERM 15
#define SIGNAL_HANGUP 1
#define SIGNAL_INTERRUPT 2
#ifdef QNX_TARGET
#define IGNORE_SIGNAL ((qm_sighandler)1)
#else
#define IGNORE_SIGNAL SIG_IGN
#endif

static const char *lmc(void) {
    const char *v = getenv("LMC");
    return v && *v ? v : LMC_DEFAULT;
}

/* one LayerManagerControl query; its output (stdout and stderr) in out */
static int lmc_get(const NbteOverlay *o, const char *args, char *out, int cap) {
    char cmd[512], path[112];
    snprintf(path, sizeof path, "%s.out", o->restore_path);
    snprintf(cmd, sizeof cmd, "%s %s >%s 2>&1", lmc(), args, path);
    system(cmd);
    int fd = open(path, O_RDONLY), n = 0, r;
    out[0] = 0;
    if (fd < 0) return -1;
    while (n < cap - 1 && (r = (int)read(fd, out + n, (size_t)(cap - 1 - n))) > 0) n += r;
    close(fd);
    out[n] = 0;
    unlink(path);
    return n;
}

/* the argument lines (one LMC call each) as one shell line, each call quiet */
static int shell_line(const char *lines, char *out, int cap) {
    int n = 0;
    out[0] = 0;
    for (const char *p = lines; *p;) {
        int len = (int)strcspn(p, "\n");
        if (len) n += snprintf(out + n, (size_t)(cap - n), "%s%s %.*s >/dev/null 2>&1", n ? "; " : "", lmc(), len, p);
        if (n >= cap) return -1;
        p += len;
        if (*p) p++;
    }
    return 0;
}

int nbte_overlay_parse_order(const char *text, char *out, int cap) {
    const char *p = strstr(text, "surface render order:");
    if (!p) return -1;
    p += 21;
    int count = 0, n = 0;
    out[0] = 0;
    while (*p && *p != '\n') {
        while (*p == ' ' || *p == ',') p++;
        if (*p < '0' || *p > '9') break;
        long id = strtol(p, (char **)&p, 10);
        if (*p == '(') p = strchr(p, ')') ? strchr(p, ')') + 1 : p + 1;
        int k = snprintf(out + n, (size_t)(cap - n), "%s%ld", count ? "," : "", id);
        if (k < 0 || n + k >= cap) return -1;
        n += k;
        count++;
    }
    return count;
}

int nbte_overlay_parse_visibility(const char *text) {
    const char *p = strstr(text, "- visibility:");
    if (!p) return -1;
    p += 13;
    while (*p == ' ') p++;
    return *p == '1' ? 1 : *p == '0' ? 0 : -1;
}

int nbte_overlay_has_surface(const char *text, int surface) {
    char head[32];
    snprintf(head, sizeof head, "surface %d (", surface);
    return strstr(text, head) != 0 && !strstr(text, "not found");
}

int nbte_overlay_commands(const NbteOverlay *o, int show, char *out, int cap) {
    int id = o->surface, k;
    if (show)
        k = snprintf(out, (size_t)cap,
                     "set surface %d source region 0 0 %d %d\nset surface %d destination region 0 0 %d %d\n"
                     "set surface %d opacity 1.0\nset layer %s render order %d\nset surface %d visibility 0\n"
                     "set surface %d visibility 1\n",
                     id, o->w, o->h, id, o->w, o->h, id, NBTE_OVERLAY_LAYER, id, NBTE_OVERLAY_HMI_SURFACE, id);
    else
        k = snprintf(out, (size_t)cap, "set layer %s render order %s\nset surface %d visibility %d\n"
                     "set surface %d visibility 0\n",
                     NBTE_OVERLAY_LAYER, o->order, NBTE_OVERLAY_HMI_SURFACE, o->hmi_visible, id);
    return k > 0 && k < cap ? 0 : -1;
}

/* "256,300" holds id? */
static int list_has(const char *list, int id) {
    for (const char *p = list; *p;) {
        char *end;
        long v = strtol(p, &end, 10);
        if (end == p) return 0;
        if (v == id) return 1;
        p = *end == ',' ? end + 1 : end;
    }
    return 0;
}

int nbte_overlay_open(NbteOverlay *o, int surface, int w, int h, const char *self) {
    static char text[LMC_OUT_MAX];
    char args[64];
    memset(o, 0, sizeof *o);
    o->surface = surface; o->w = w; o->h = h;
    snprintf(o->self, sizeof o->self, "%s", self ? self : "");
    snprintf(o->restore_path, sizeof o->restore_path, "/dev/shmem/nbte-overlay-%d.restore", surface);
    const char *wrapper = getenv("BDFS_SCREEN_LIB");
    if (wrapper && *wrapper) {
        printf("nbte_overlay: %s shows the window itself (emulator): LayerManager left alone\n", wrapper);
        return -1;
    }
    lmc_get(o, "get layer " NBTE_OVERLAY_LAYER, text, sizeof text);
    int count = nbte_overlay_parse_order(text, o->order, sizeof o->order);
    int has_hmi = count > 0 && list_has(o->order, NBTE_OVERLAY_HMI_SURFACE);
    snprintf(args, sizeof args, "get surface %d", NBTE_OVERLAY_HMI_SURFACE);
    lmc_get(o, args, text, sizeof text);
    o->hmi_visible = nbte_overlay_parse_visibility(text);
    if (!has_hmi || o->hmi_visible != 1) {
        printf("nbte_overlay: the HMI is not on layer %s the usual way (order \"%s\", 256 visible %d): not shown\n",
               NBTE_OVERLAY_LAYER, o->order, o->hmi_visible);
        return -1;
    }
    return 0;
}

static int start_guard(const NbteOverlay *o) {
    char pid[16];
    snprintf(pid, sizeof pid, "%d", (int)getpid());
    char *argv[] = {(char *)o->self, (char *)GUARD_ARG, pid, (char *)o->restore_path, 0};
#ifdef QNX_TARGET
    struct qm_inheritance inh;
    memset(&inh, 0, sizeof inh);
    inh.flags = QM_SPAWN_SETGROUP | QM_SPAWN_SETSIGDEF;
    inh.pgroup = QM_SPAWN_NEWPGROUP;
    inh.sigdefault[0] = inh.sigdefault[1] = ~0ul;
    return spawn(o->self, 0, 0, &inh, argv, 0) > 0 ? 0 : -1;
#else
    pid_t child = fork();
    if (child == 0) { setsid(); execv(o->self, argv); _exit(127); }
    return child > 0 ? 0 : -1;
#endif
}

/* waits up to 8 s for LayerManager to register our window as the surface, then shows it in place of the HMI */
int nbte_overlay_show(NbteOverlay *o) {
    static char text[LMC_OUT_MAX];
    char lines[600], line[2048], args[48];
    if (o->shown) return 0;
    snprintf(args, sizeof args, "get surface %d", o->surface);
    int found = 0;
    for (int i = 0; i < 32 && !found; i++) {
        lmc_get(o, args, text, sizeof text);
        found = nbte_overlay_has_surface(text, o->surface);
        if (!found) usleep(250000);
    }
    if (!found) { printf("nbte_overlay: LayerManager made no surface %d: not shown\n", o->surface); return -1; }
    if (nbte_overlay_commands(o, 0, lines, sizeof lines) || shell_line(lines, line, sizeof line)) return -1;
    int fd = open(o->restore_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int ok = fd >= 0 && write(fd, line, strlen(line)) == (ssize_t)strlen(line);
    if (fd >= 0) close(fd);
    if (!ok || !o->self[0] || start_guard(o)) {
        unlink(o->restore_path);
        printf("nbte_overlay: no restore file or guard: not shown\n");
        return -1;
    }
    if (nbte_overlay_commands(o, 1, lines, sizeof lines) || shell_line(lines, line, sizeof line)) return -1;
    system(line);
    o->shown = 1;
    printf("nbte_overlay: surface %d shown, HMI hidden\n", o->surface);
    return 0;
}

void nbte_overlay_restore(NbteOverlay *o) {
    char lines[600], line[2048];
    if (!o->shown) return;
    o->shown = 0;
    if (nbte_overlay_commands(o, 0, lines, sizeof lines) == 0 && shell_line(lines, line, sizeof line) == 0)
        system(line);
    unlink(o->restore_path);       /* the guard has nothing left to do; it ends with this process */
    printf("nbte_overlay: HMI restored\n");
}

/* the guard: polls the app's process; once it is gone, runs the restore file if one is left, then ends */
int nbte_overlay_guard_main(int argc, char **argv) {
    static char line[2048];
    if (argc < 4 || strcmp(argv[1], GUARD_ARG)) return 0;
    int pid = (int)strtol(argv[2], 0, 10);
    signal(SIGNAL_TERM, IGNORE_SIGNAL);       /* ignored: a slay of the app's group leaves the guard */
    signal(SIGNAL_HANGUP, IGNORE_SIGNAL);
    signal(SIGNAL_INTERRUPT, IGNORE_SIGNAL);
    while (pid > 0 && kill(pid, 0) == 0) usleep(250000);
    int fd = open(argv[3], O_RDONLY), n = fd >= 0 ? (int)read(fd, line, sizeof line - 1) : 0;
    if (fd >= 0) close(fd);
    if (n > 0) {
        line[n] = 0;
        system(line);
        unlink(argv[3]);
    }
    return 1;
}
