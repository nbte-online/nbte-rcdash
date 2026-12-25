/* nbte_video.c - the unit's player (MME + Cinemo through mmecli) and the emulator's frame file. See nbte_video.h. */
#include "nbte_video.h"

#include <fcntl.h>
#include <signal.h>
#ifndef __QNXNTO__
#include <spawn.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

enum { kRgbx8888 = 9, kHeaderWords = 16, kMagic = 0x4d485356 };   /* "VSHM" */

void nbte_video_init(NbteVideo *v)
{
    memset(v, 0, sizeof *v);
    v->mme = -1;
    v->mmecli = NBTE_VIDEO_MMECLI;
    v->raw = NBTE_VIDEO_RAW;
}

#ifdef __QNXNTO__
/* QNX 6.5's own spawn() (the sysroot has no spawn.h): the child gets only the fds in the map. */
extern pid_t spawn(const char *, int, const int[], const void *, char *const[], char *const[]);

static pid_t spawn_mmecli(const char *path, char *const args[], int input)
{
    int null = open("/dev/null", O_WRONLY);
    const int map[3] = {input, null, null};
    long inherit[64] = {0};   /* struct inheritance zeroed: defaults */
    pid_t pid = spawn(path, 3, map, inherit, args, environ);
    if (null >= 0) close(null);
    return pid;
}
#else
static pid_t spawn_mmecli(const char *path, char *const args[], int input)
{
    posix_spawn_file_actions_t actions;
    pid_t pid;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, input, 0);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    int failed = posix_spawn(&pid, path, &actions, NULL, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    return failed ? -1 : pid;
}
#endif

/* mmecli -u reads commands on stdin; its output is not needed (the position is counted here). */
static int start_mmecli(NbteVideo *v)
{
    int fds[2];
    char *const args[] = {"mmecli", "-T", "3000", "-c", "/dev/mme/zone1", "-u", NULL};
    if (pipe(fds) != 0) return -1;
    signal(SIGPIPE, SIG_IGN);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);   /* the child must not hold the write end, or it never sees EOF */
    pid_t pid = spawn_mmecli(v->mmecli, args, fds[0]);
    close(fds[0]);
    if (pid < 0) {
        close(fds[1]);
        return -1;
    }
    v->mme = fds[1];
    return 0;
}

/* One command line; a player that ended is started again once. */
static int send_command(NbteVideo *v, const char *line)
{
    size_t n = strlen(line);
    for (int tries = 0; tries < 2; tries++) {
        if (v->mme < 0 && start_mmecli(v) != 0) return -1;
        if (write(v->mme, line, n) == (ssize_t)n) return 0;
        close(v->mme);
        v->mme = -1;
    }
    return -1;
}

static int64_t position_ms(const NbteVideo *v)
{
    return v->base_ms + (v->playing ? v->now_ms - v->started_ms : 0);
}

double nbte_video_time(const NbteVideo *v)
{
    double t = position_ms(v) / 1000.0;
    return v->duration > 0 && t > v->duration ? v->duration : t;
}

static void seek_to(NbteVideo *v, int64_t ms)
{
    char line[48];
    snprintf(line, sizeof line, "seektotime %lld\n", (long long)ms);
    send_command(v, line);
    v->base_ms = ms;
    v->started_ms = v->now_ms;
}

int nbte_video_play(NbteVideo *v, const char *path, double start_s, int loop)
{
    char line[400];
    if (strlen(path) >= sizeof v->path) return -1;
    /* Cinemo glues the path to the mediastore's mount path (msid 2 may be a USB stick at /fs/usb0):
     * an absolute path climbs back to the root first, which also works when the mount path is "/" */
    snprintf(line, sizeof line, "newtrksession f \"select fid from library where msid=2\"\nsettrksession %%t\n"
             "play_file 2 %s%s\n", path[0] == '/' ? "../../../../../../../.." : "", path);
    if (send_command(v, line) != 0) return -1;
    strcpy(v->path, path);
    v->loop = loop;
    v->playing = 1;
    v->duration = nbte_mp4_file_duration(path);
    v->base_ms = 0;
    v->started_ms = v->now_ms;
    v->frame_seq = 0;
    if (start_s > 0.5) seek_to(v, (int64_t)(start_s * 1000));
    return 0;
}

void nbte_video_pause(NbteVideo *v)
{
    if (!v->path[0] || !v->playing) return;
    send_command(v, "pause\n");
    v->base_ms = position_ms(v);
    v->playing = 0;
}

void nbte_video_resume(NbteVideo *v)
{
    if (!v->path[0] || v->playing) return;
    send_command(v, "resume\n");
    v->started_ms = v->now_ms;
    v->playing = 1;
}

void nbte_video_seek(NbteVideo *v, double seconds)
{
    if (v->path[0]) seek_to(v, (int64_t)(seconds * 1000));
}

void nbte_video_stop(NbteVideo *v)
{
    if (v->path[0]) send_command(v, "stop\n");
    v->path[0] = 0;
    v->playing = 0;
    v->base_ms = 0;
}

int nbte_video_tick(NbteVideo *v, int64_t now_ms)
{
    if (!v->path[0]) {
        v->now_ms = now_ms;
        return 0;
    }
    v->now_ms = now_ms;
    if (!v->playing || v->duration <= 0 || position_ms(v) < (int64_t)(v->duration * 1000)) return 0;
    if (v->loop) {
        char path[sizeof v->path];
        strcpy(path, v->path);
        nbte_video_play(v, path, 0, 1);   /* the file ended: MME starts it again from the top */
        return 0;
    }
    v->base_ms = (int64_t)(v->duration * 1000);
    v->playing = 0;
    return 1;
}

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

double nbte_mp4_duration(const uint8_t *head, size_t len)
{
    for (size_t i = 4; i + 32 <= len; i++) {
        if (memcmp(head + i, "mvhd", 4) != 0) continue;
        const uint8_t *b = head + i + 4;
        if (b[0] == 1) {
            if (i + 4 + 32 > len) return 0;
            uint32_t scale = be32(b + 20);
            return scale ? ((double)be32(b + 24) * 4294967296.0 + be32(b + 28)) / scale : 0;
        }
        uint32_t scale = be32(b + 12);
        return scale ? (double)be32(b + 16) / scale : 0;
    }
    return 0;
}

double nbte_mp4_file_duration(const char *path)
{
    static uint8_t head[256 * 1024];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, head, sizeof head);
    close(fd);
    return n > 0 ? nbte_mp4_duration(head, (size_t)n) : 0;
}

/* RGBX8888 is a 0xXXRRGGBB word: bytes B, G, R, X. Fit inside the rectangle, centred, black around it. */
static void blit_fit(NbteCanvas *dst, int x, int y, int w, int h, const uint8_t *src, int stride, int sw, int sh)
{
    int fw = w, fh = (int)((int64_t)w * sh / sw);
    if (fh > h) fh = h, fw = (int)((int64_t)h * sw / sh);
    int ox = x + (w - fw) / 2, oy = y + (h - fh) / 2;
    nbte_fill_rect(dst, x, y, w, h, NBTE_RGB(0, 0, 0));
    for (int row = 0; row < fh; row++) {
        int dy = oy + row;
        if (dy < 0 || dy >= dst->h) continue;
        const uint8_t *line = src + (size_t)(row * sh / fh) * stride;
        uint8_t *out = dst->px + (size_t)dy * dst->stride;
        for (int col = 0; col < fw; col++) {
            int dx = ox + col;
            if (dx < 0 || dx >= dst->w) continue;
            const uint8_t *p = line + (size_t)(col * sw / fw) * 4;
            uint8_t *q = out + (size_t)dx * 4;
            q[0] = p[2], q[1] = p[1], q[2] = p[0], q[3] = 255;
        }
    }
}

/* Reads the newest complete frame; 0 when none, a torn one or the same as last time. */
static int read_frame(NbteVideo *v, uint32_t *header, uint8_t **pixels)
{
    static uint8_t *buffer;
    static size_t capacity;
    int fd = open(v->raw, O_RDONLY);
    if (fd < 0) return 0;
    int ok = read(fd, header, 64) == 64 && header[0] == kMagic && !(header[1] & 1) && header[8]
             && header[5] == kRgbx8888 && header[4] >= header[2] * 4 && header[6] <= 8u << 20;
    if (ok && header[6] > capacity) {
        uint8_t *grown = realloc(buffer, header[6]);
        ok = grown != NULL;
        if (ok) buffer = grown, capacity = header[6];
    }
    ok = ok && read(fd, buffer, header[6]) == (ssize_t)header[6];
    uint32_t again = 0;
    ok = ok && lseek(fd, 4, SEEK_SET) == 4 && read(fd, &again, 4) == 4 && again == header[1];
    close(fd);
    *pixels = buffer;
    return ok;
}

int nbte_video_frame(NbteVideo *v, NbteCanvas *dst, int x, int y, int w, int h)
{
    uint32_t header[kHeaderWords];
    uint8_t *pixels;
    if (!v->path[0] || w <= 0 || h <= 0 || !read_frame(v, header, &pixels)) return 0;
    int sw = header[9] && header[9] <= header[2] ? (int)header[9] : (int)header[2];
    int sh = header[10] && header[10] <= header[3] ? (int)header[10] : (int)header[3];
    if (sw <= 0 || sh <= 0) return 0;
    blit_fit(dst, x, y, w, h, pixels, (int)header[4], sw, sh);
    v->frame_seq = header[1];
    return 1;
}
