/* rcdash.c - RaceChrono live data on the NBT Evo screen: the receiving side on the head unit.
 *
 * Phone: RaceChrono --BLE (DIY Monitor API)--> ESP32 (esp32/nbt_esp32 (nbte-esp32)) --car Wi-Fi, UDP 50010--> this server
 * (optional: any FTDI 0403:6001 USB-UART into a car USB port -> /dev/serusbN, for setups without Wi-Fi)
 * UDP 50010: the head unit's pf on uap0 lets in UDP 49512-65535 only, so lower ports never arrive over Wi-Fi.
 *
 * Serial: the head unit starts devc-serusb by itself for FTDI 0403:6001 (etc/umass-enum.cfg), default 57600 baud.
 * Either way this server only reads the ESP32's text lines (rcd_line.h) and writes the screen text that the RCDash
 * HMI plugin shows. Nothing is sent to the car.
 *
 *   rcdash-qnx serve  [--state DIR] [--conf FILE]   run (foreground; the HMI screen spawns it detached)
 *   rcdash-qnx stop   [--state DIR]
 *   rcdash-qnx status [--state DIR]                 print the screen text
 *
 * Config (key=value, optional): serial=auto | none | /dev/path   udp_port=50010 (0 = off)
 * State dir (default /dev/shmem/rcdash: RAM, so frequent updates never touch flash): rcdash.pid, screen.txt, rcdash.log
 * A file "hold" in the state dir stops the screen.txt updates: a screen review in the emulator writes its own text
 * there (tools/screen_review.py). Nothing creates it on a car.
 */
#include "rcd_net.h"
#include "rcd_line.h"

#define RCD_VERSION "1.2.0"
#define MAX_UDP 4

typedef struct {
    int fd;
    char name[48];
    char buf[256];
    int len;
} Src;

static char g_state[160] = "/dev/shmem/rcdash";
static char g_serial_conf[96] = "auto";
static unsigned g_udp_port = 50010;
static Src g_serial = {-1, "", "", 0};
static Src g_udp[MAX_UDP];
static int g_nudp;
static RcdFrame g_frame;
static int g_have_frame;
static long g_last_rx = -1;
static char g_source[48];
static unsigned g_count, g_rate;
static unsigned long g_bad, g_lines;
static char g_last_screen[1024];

/* ---- helpers ------------------------------------------------------------------------------------------------ */
static void path_in_state(char *dst, size_t n, const char *name) { snprintf(dst, n, "%s/%s", g_state, name); }

static void logf_(const char *fmt, ...) {
    char line[300], path[200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    line[n++] = '\n';
    path_in_state(path, sizeof path, "rcdash.log");
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        if (lseek(fd, 0, SEEK_END) > 64 * 1024) {
            close(fd);
            fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        }
        if (fd >= 0) { write(fd, line, (size_t)n); close(fd); }
    }
    write(2, line, (size_t)n);
}

static int read_small(const char *path, char *buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, (size_t)cap - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = 0;
    return n;
}

// Replace a small state file. tmp + rename where the filesystem has it; /dev/shmem on QNX 6.5 has no rename() (and no
// mkdir), so there: overwrite in place with one write() and cut the tail - never truncate first, so a reader polling
// the file sees the old or the new text, not an empty file.
static void write_atomic(const char *path, const char *text) {
    char tmp[220];
    size_t n = strlen(text);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        int ok = write(fd, text, n) == (ssize_t)n;
        close(fd);
        if (ok && rename(tmp, path) == 0) return;
        unlink(tmp);
    }
    fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0) return;
    write(fd, text, n);
    ftruncate(fd, (off_t)n);
    close(fd);
}

static void trim(char *s) {
    int n = (int)strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    int i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, (size_t)(n - i + 1));
}

static void conf_load(const char *path) {
    char buf[1024];
    if (read_small(path, buf, sizeof buf) < 0) return;
    char *line = buf;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (eq && line[0] != '#') {
            *eq = 0;
            char *k = line, *v = eq + 1;
            trim(k);
            trim(v);
            if (!strcmp(k, "serial") && v[0]) snprintf(g_serial_conf, sizeof g_serial_conf, "%s", v);
            else if (!strcmp(k, "udp_port")) g_udp_port = (unsigned)strtol(v, 0, 10);
        }
        line = next;
    }
}

/* ---- screen ------------------------------------------------------------------------------------------------- */
static void write_screen(void) {
    char text[1024], path[200];
    RcdLink link;
    path_in_state(path, sizeof path, "hold");
    if (access(path, 0) == 0) { g_last_screen[0] = 0; return; }             /* write again once the hold is gone */
    link.source = g_source[0] ? g_source : 0;
    link.age_s = g_last_rx < 0 ? -1 : (long)time(0) - g_last_rx;
    link.rate_hz = g_rate;
    link.bad = g_bad;
    rcd_screen(g_have_frame ? &g_frame : 0, &link, text, sizeof text);
    if (!strcmp(text, g_last_screen)) return;
    snprintf(g_last_screen, sizeof g_last_screen, "%s", text);
    path_in_state(path, sizeof path, "screen.txt");
    write_atomic(path, text);
}

static void on_line(Src *s, char *line) {
    RcdFrame f;
    if (!line[0]) return;
    g_lines++;
    if (!rcd_parse(line, &f)) {
        if (++g_bad <= 5 || g_bad % 100 == 0) logf_("%s: dropped line #%lu (%lu bad)", s->name, g_lines, g_bad);
        return;
    }
    if (!g_have_frame || strcmp(g_source, s->name)) logf_("data from %s (ble=%d)", s->name, f.ble);
    g_frame = f;
    g_have_frame = 1;
    g_last_rx = (long)time(0);
    snprintf(g_source, sizeof g_source, "%s", s->name);
    g_count++;
    write_screen();
}

static void feed(Src *s, const char *data, int n) {
    for (int i = 0; i < n; i++) {
        char c = data[i];
        if (c == '\n' || c == '\r') {
            s->buf[s->len] = 0;
            on_line(s, s->buf);
            s->len = 0;
        } else if (s->len < (int)sizeof s->buf - 1) s->buf[s->len++] = c;
        else { s->len = 0; g_bad++; }            /* runaway line without newline: drop it */
    }
}

/* ---- serial ------------------------------------------------------------------------------------------------- */
static int find_serusb(char *path, size_t cap) {
    DIR *d = opendir("/dev");
    if (!d) return 0;
    void *ent;
    int found = 0;
    while (!found && (ent = readdir(d))) {
        const char *name = qm_dirent_name(ent);
        if (!strncmp(name, "serusb", 6) && name[6] >= '0' && name[6] <= '9') {
            snprintf(path, cap, "/dev/%s", name);
            found = 1;
        }
    }
    closedir(d);
    return found;
}

static void serial_try_open(void) {
    char path[96];
    if (!strcmp(g_serial_conf, "none")) return;
    if (!strcmp(g_serial_conf, "auto")) {
        if (!find_serusb(path, sizeof path)) return;
    } else snprintf(path, sizeof path, "%s", g_serial_conf);
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return;
    g_serial.fd = fd;
    g_serial.len = 0;
    const char *base = strrchr(path, '/');
    snprintf(g_serial.name, sizeof g_serial.name, "USB %s", base ? base + 1 : path);
    logf_("opened %s", path);
}

static void serial_close(const char *why) {
    logf_("%s closed: %s", g_serial.name, why);
    close(g_serial.fd);
    g_serial.fd = -1;
}

/* ---- UDP on every io-pkt instance (default + /<prefix>/dev/socket; in the emulator the network is on /idrive) -- */
static void udp_open_all(void) {
    char socks[MAX_UDP][64];
    int n = 0;
    socks[n++][0] = 0;
#ifdef QNX_TARGET
    DIR *d = opendir("/");
    if (d) {
        void *ent;
        char p[160];
        while ((ent = readdir(d)) && n < MAX_UDP) {
            const char *name = qm_dirent_name(ent);
            if (name[0] == '.' || !strcmp(name, "dev") || !strcmp(name, "proc") || !strcmp(name, "net")) continue;
            snprintf(p, sizeof p, "/%s/dev/socket", name);
            if (access(p, 0) == 0) snprintf(socks[n++], 64, "/%s", name);
        }
        closedir(d);
    }
#endif
    for (int i = 0; i < n && g_nudp < MAX_UDP; i++) {
#ifdef QNX_TARGET
        if (socks[i][0]) setenv("SOCK", socks[i], 1); else unsetenv("SOCK");
#endif
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) continue;
        int one = 1;
        struct sockaddr_in a;
        rcd_sockaddr(&a, INADDR_ANY, g_udp_port);
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
            logf_("udp %u on %s: errno %d", g_udp_port, socks[i][0] ? socks[i] : "default stack", RCD_ERRNO);
            close(fd);
            continue;
        }
        logf_("udp %u on %s", g_udp_port, socks[i][0] ? socks[i] : "default stack");
        memset(&g_udp[g_nudp], 0, sizeof g_udp[0]);
        g_udp[g_nudp++].fd = fd;
    }
#ifdef QNX_TARGET
    unsetenv("SOCK");
#endif
}

/* ---- commands ----------------------------------------------------------------------------------------------- */
static int pid_running(int *pid_out) {
    char path[200], buf[32];
    path_in_state(path, sizeof path, "rcdash.pid");
    if (read_small(path, buf, sizeof buf) <= 0) return 0;
    int pid = (int)strtol(buf, 0, 10);
    if (pid_out) *pid_out = pid;
    return pid > 0 && kill(pid, 0) == 0;
}

static int cmd_stop(void) {
    int pid = 0;
    char path[200];
    if (!pid_running(&pid)) { printf("not running\n"); return 0; }
    kill(pid, 15);
    for (int i = 0; i < 30 && kill(pid, 0) == 0; i++) usleep(100000);
    path_in_state(path, sizeof path, "rcdash.pid");
    unlink(path);
    printf("stopped %d\n", pid);
    return 0;
}

static int cmd_status(void) {
    char path[200], buf[1024];
    path_in_state(path, sizeof path, "screen.txt");
    int running = pid_running(0);
    if (read_small(path, buf, sizeof buf) < 0) snprintf(buf, sizeof buf, "never started\n");
    printf("%s%s", running ? "" : "(not running)\n", buf);
    return running ? 0 : 1;
}

static int cmd_serve(const char *conf) {
    char path[200], buf[32];
    mkdir(g_state, 0775);
    int other = 0;
    if (pid_running(&other) && other != (int)getpid()) { printf("already running (pid %d)\n", other); return 0; }
    path_in_state(path, sizeof path, "rcdash.pid");
    snprintf(buf, sizeof buf, "%d\n", (int)getpid());
    write_atomic(path, buf);
    conf_load(conf);
    logf_("rcdash " RCD_VERSION " start: serial=%s udp_port=%u", g_serial_conf, g_udp_port);
    if (g_udp_port) udp_open_all();
    write_screen();

    long last_scan = 0, last_sec = (long)time(0);
    for (;;) {
        long now = (long)time(0);
        if (g_serial.fd < 0 && now != last_scan) { last_scan = now; serial_try_open(); }

        struct pollfd pfd[1 + MAX_UDP];
        Src *who[1 + MAX_UDP];
        unsigned n = 0;
        if (g_serial.fd >= 0) { pfd[n].fd = g_serial.fd; who[n] = &g_serial; n++; }
        for (int i = 0; i < g_nudp; i++) { pfd[n].fd = g_udp[i].fd; who[n] = &g_udp[i]; n++; }
        for (unsigned i = 0; i < n; i++) { pfd[i].events = RCD_POLLIN; pfd[i].revents = 0; }
        int r = n ? poll(pfd, n, 250) : (usleep(250000), 0);
        if (r < 0 && RCD_ERRNO != RCD_EINTR) usleep(100000);
        for (unsigned i = 0; r > 0 && i < n; i++) {
            if (!pfd[i].revents) continue;
            char data[512];
            Src *s = who[i];
            if (s == &g_serial) {
                ssize_t k = read(s->fd, data, sizeof data);
                if (k > 0) feed(s, data, (int)k);
                else if (k == 0 || (RCD_ERRNO != RCD_EAGAIN && RCD_ERRNO != RCD_EINTR)) serial_close(k == 0 ? "end of file" : "read error");
            } else {
                struct sockaddr_in from;
                socklen_t fl = sizeof from;
                ssize_t k = recvfrom(s->fd, data, sizeof data, 0, (struct sockaddr *)&from, &fl);
                if (k > 0) {
                    char ip[20];
                    rcd_ntoa(from.sin_addr.s_addr, ip, sizeof ip);
                    snprintf(s->name, sizeof s->name, "UDP %s", ip);
                    s->len = 0;                                  /* a datagram holds whole lines */
                    feed(s, data, (int)k);
                    feed(s, "\n", 1);
                }
            }
        }
        now = (long)time(0);
        if (now != last_sec) {                                   /* once a second: rate and "no data for N s" */
            g_rate = now - last_sec == 1 ? g_count : 0;
            g_count = 0;
            last_sec = now;
            write_screen();
        }
    }
}

int main(int argc, char **argv) {
    const char *cmd = argc > 1 ? argv[1] : "status";
    char conf[200] = "";
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--state") && i + 1 < argc) snprintf(g_state, sizeof g_state, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--conf") && i + 1 < argc) snprintf(conf, sizeof conf, "%s", argv[++i]);
        else { printf("unknown option %s\n", argv[i]); return 64; }
    }
    if (!conf[0]) path_in_state(conf, sizeof conf, "rcdash.conf");
    if (!strcmp(cmd, "serve")) return cmd_serve(conf);
    if (!strcmp(cmd, "stop")) return cmd_stop();
    if (!strcmp(cmd, "status")) return cmd_status();
    printf("rcdash " RCD_VERSION "\nusage: rcdash-qnx serve|stop|status [--state DIR] [--conf FILE]\n");
    return 64;
}
