/* nbte_bus.hpp - the C/C++ side of nbus, the one contract our apps use to talk to each other on the head unit.
 * The Python side and the full spec are sdk/nbte/bus.py. One wire frame: a 4-byte big-endian length then
 * that many bytes of UTF-8 JSON. Requests are {"m":method,"a":args}; replies are {"ok":true,"r":..} / {"ok":false,"e":..}.
 *
 *   call pattern  (request/response, the "gRPC analog"): nbus_call() opens a short-lived TCP connection to
 *                 127.0.0.1:<port>, sends one request frame, reads one reply frame. HmiMain3D runs on the network
 *                 stack named by its SOCK variable (/idrive): a daemon a plugin spawns must get SOCK=<the same>
 *                 in its environment, or it listens on another stack and every call fails with NBUS_ERR_SOCKET.
 *   state pattern (publish/subscribe of the latest value): nbus_state_write() atomically overwrites a file with one
 *                 request frame; nbus_state_read() reads it. One write() + ftruncate(), no rename (QNX 6.5 /dev/shmem
 *                 has none) - the same safe shape apps/netlink already uses for screen.txt.
 *
 *   capabilities: nbus_provide()/nbus_use() put the state pattern under the names from nbtapp.ini: capability
 *                 "internet" is the file <caps dir>/internet. A consumer that gets a negative result degrades (runs
 *                 without it or falls back to its own way); see "capabilities" below and sdk/README.md.
 *
 * Freestanding: only qnxmini.h plus a tiny AF_INET socket shim (identical ABI to NetLink's nl_net.h; declared here
 * only when nl_net.h was not already included, so an app may include both). Header-only, no libc/libstdc++ headers.
 * Host build (no QNX_TARGET) uses system headers, so the same code is testable on macOS/Linux. */
#ifndef NBTE_BUS_HPP
#define NBTE_BUS_HPP

#include "qnxmini.h"

/* ---- socket shim: reuse nl_net.h if the app already included it, else declare the same slice ------------------- */
#ifndef NL_NET_H
#ifdef QNX_TARGET
#ifdef __cplusplus
extern "C" {
#endif
typedef unsigned socklen_t;
struct in_addr { uint32_t s_addr; };
struct sockaddr { uint8_t sa_len; uint8_t sa_family; char sa_data[14]; };
struct sockaddr_in { uint8_t sin_len; uint8_t sin_family; uint16_t sin_port; struct in_addr sin_addr; char sin_zero[8]; };
#define AF_INET     2
#define SOCK_STREAM 1
int socket(int domain, int type, int proto);
int connect(int fd, const struct sockaddr *a, socklen_t n);
ssize_t send(int fd, const void *b, size_t n, int flags);
ssize_t recv(int fd, void *b, size_t n, int flags);
struct pollfd { int fd; short events; short revents; };
int poll(struct pollfd *fds, unsigned nfds, int timeout_ms);
#define NBUS_POLLIN 0x0005          /* QNX: RDNORM|RDBAND */
#ifdef __cplusplus
}
#endif
#else   /* host build */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#define NBUS_POLLIN POLLIN
#endif
#else   /* nl_net.h already gave us the socket layer */
#define NBUS_POLLIN NL_POLLIN
#endif

enum {
    NBUS_ERR_FRAME   = -1,          /* reply length out of range or body overflow                 */
    NBUS_ERR_SOCKET  = -2,          /* socket() / connect() failed                                */
    NBUS_ERR_SEND    = -3,          /* send() failed                                              */
    NBUS_ERR_RECV    = -4,          /* recv() failed, timed out, or peer closed before a full frame */
    NBUS_ERR_ARG     = -5,          /* output buffer too small for the frame being built          */
    NBUS_ERR_FILE    = -6,          /* open() / read() of a state file failed                     */
    NBUS_ERR_STALE   = -7           /* capability file is not this capability, has no "ts", or is too old */
};

#define NBUS_MAX_FRAME (1 << 20)    /* 1 MiB, matches bus.py MAX_FRAME */

/* ---- framing (pure) ------------------------------------------------------------------------------------------- */

/* Build {"m":method,"a":args_json} into out as a length-prefixed frame. args_json is raw JSON text the caller owns
 * (e.g. "{}" or "{\"chassis\":\"F36\"}"); pass 0 for an empty object. Returns total frame length or NBUS_ERR_ARG. */
static inline int nbus_build_request(char *out, int cap, const char *method, const char *args_json) {
    if (cap < 4) return NBUS_ERR_ARG;
    int n = snprintf(out + 4, (size_t)(cap - 4), "{\"m\":\"%s\",\"a\":%s}",
                     method, (args_json && args_json[0]) ? args_json : "{}");
    if (n < 0 || n >= cap - 4 || n > NBUS_MAX_FRAME) return NBUS_ERR_ARG;
    out[0] = (char)((unsigned)n >> 24);
    out[1] = (char)((unsigned)n >> 16);
    out[2] = (char)((unsigned)n >> 8);
    out[3] = (char)((unsigned)n);
    return 4 + n;
}

/* True if a reply body carries "ok":true. Shallow: the bus never nests an "ok" key, so a substring scan is enough. */
static inline int nbus_reply_ok(const char *body, int len) {
    for (int i = 0; i + 8 <= len; i++)
        if (body[i] == '"' && body[i+1] == 'o' && body[i+2] == 'k' && body[i+3] == '"' &&
            body[i+4] == ':' && body[i+5] == 't' && body[i+6] == 'r' && body[i+7] == 'u')
            return 1;
    return 0;
}

/* ---- call pattern: one request, one reply, over a short-lived TCP connection ---------------------------------- */

/* recv() exactly n bytes into buf, waiting up to timeout_ms total for each read. Returns 0 or NBUS_ERR_RECV. */
static inline int nbus__recv_all(int fd, char *buf, int n, int timeout_ms) {
    int got = 0;
    while (got < n) {
        struct pollfd pf;
        pf.fd = fd; pf.events = NBUS_POLLIN; pf.revents = 0;
        if (poll(&pf, 1, timeout_ms) <= 0) return NBUS_ERR_RECV;
        ssize_t r = recv(fd, buf + got, (size_t)(n - got), 0);
        if (r <= 0) return NBUS_ERR_RECV;
        got += (int)r;
    }
    return 0;
}

/* Send one request to 127.0.0.1:port (addr_be is the IP in network byte order; 0x0100007f for 127.0.0.1) and read
 * the reply body into out. Returns the reply body length (>=0) or a negative NBUS_ERR_*. */
static inline int nbus_call(uint32_t addr_be, unsigned port, const char *method, const char *args_json,
                            char *out, int cap, int timeout_ms) {
    char req[2048];
    int reqlen = nbus_build_request(req, (int)sizeof req, method, args_json);
    if (reqlen < 0) return reqlen;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return NBUS_ERR_SOCKET;

    struct sockaddr_in a;
    for (unsigned i = 0; i < sizeof a; i++) ((char *)&a)[i] = 0;
#ifdef NL_HAS_SIN_LEN
#if NL_HAS_SIN_LEN
    a.sin_len = sizeof a;
#endif
#elif !defined(QNX_TARGET) && defined(__APPLE__)
    a.sin_len = sizeof a;
#endif
    a.sin_family = AF_INET;
    a.sin_port = (uint16_t)((port >> 8) | (port << 8));   /* host->network, 16-bit */
    a.sin_addr.s_addr = addr_be;

    int rc = connect(fd, (const struct sockaddr *)&a, (socklen_t)sizeof a);
    if (rc != 0) { close(fd); return NBUS_ERR_SOCKET; }
    if (send(fd, req, (size_t)reqlen, 0) != reqlen) { close(fd); return NBUS_ERR_SEND; }

    char hdr[4];
    if (nbus__recv_all(fd, hdr, 4, timeout_ms) != 0) { close(fd); return NBUS_ERR_RECV; }
    unsigned n = ((unsigned)(unsigned char)hdr[0] << 24) | ((unsigned)(unsigned char)hdr[1] << 16) |
                 ((unsigned)(unsigned char)hdr[2] << 8)  |  (unsigned)(unsigned char)hdr[3];
    if (n > NBUS_MAX_FRAME || (int)n > cap) { close(fd); return NBUS_ERR_FRAME; }
    if (nbus__recv_all(fd, out, (int)n, timeout_ms) != 0) { close(fd); return NBUS_ERR_RECV; }
    close(fd);
    return (int)n;
}

/* ---- state pattern: atomically publish the latest value; read it back ----------------------------------------- */

/* Overwrite path with one request frame: single write() then ftruncate() of any old tail, no rename (see file head).
 * Returns the frame length written or a negative NBUS_ERR_*. */
static inline int nbus_state_write(const char *path, const char *method, const char *args_json) {
    char frame[NBUS_MAX_FRAME < 4096 ? NBUS_MAX_FRAME : 4096];
    int n = nbus_build_request(frame, (int)sizeof frame, method, args_json);
    if (n < 0) return n;
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0) return NBUS_ERR_FILE;
    int ok = (write(fd, frame, (size_t)n) == n);
    if (ok) ftruncate(fd, n);
    close(fd);
    return ok ? n : NBUS_ERR_FILE;
}

/* Read a published state file's frame body into out. Returns body length (>=0) or a negative NBUS_ERR_*. */
static inline int nbus_state_read(const char *path, char *out, int cap) {
    int fd = open(path, O_RDONLY, 0);
    if (fd < 0) return NBUS_ERR_FILE;
    char hdr[4];
    if (read(fd, hdr, 4) != 4) { close(fd); return NBUS_ERR_FRAME; }
    unsigned n = ((unsigned)(unsigned char)hdr[0] << 24) | ((unsigned)(unsigned char)hdr[1] << 16) |
                 ((unsigned)(unsigned char)hdr[2] << 8)  |  (unsigned)(unsigned char)hdr[3];
    if (n > NBUS_MAX_FRAME || (int)n > cap) { close(fd); return NBUS_ERR_FRAME; }
    ssize_t got = read(fd, out, n);
    close(fd);
    return (got == (ssize_t)n) ? (int)n : NBUS_ERR_FRAME;
}

/* ---- capabilities: the runtime side of nbtapp.ini provides= / requires= / optional= --------------------------- */

#define NBUS_CAPS_DIR       "/dev/shmem/nbte"   /* RAM on the head unit; env NBTE_CAPS overrides (tests, emulator) */
#define NBUS_DEFAULT_MAX_AGE 120                /* seconds; providers refresh far more often */

static inline const char *nbus_caps_dir(void) {
    const char *d = getenv("NBTE_CAPS");
    return (d && d[0]) ? d : NBUS_CAPS_DIR;
}

static inline void nbus_cap_path(char *out, int cap, const char *name) {
    snprintf(out, (size_t)cap, "%s/%s", nbus_caps_dir(), name);
}

/* Publish the latest value of capability name. args_json is a JSON object ("{...}"); "ts" (epoch seconds) is added
 * in front so consumers can tell a live provider from a dead one. Returns frame length or a negative NBUS_ERR_*. */
static inline int nbus_provide(const char *name, const char *args_json) {
    char path[200], args[3072];
    const char *rest = (args_json && args_json[0] == '{') ? args_json + 1 : "}";
    while (*rest == ' ') rest++;
    int n = snprintf(args, sizeof args, "{\"ts\":%ld%s%s", (long)time(0), *rest == '}' ? "" : ",", rest);
    if (n < 0 || n >= (int)sizeof args) return NBUS_ERR_ARG;
    mkdir(nbus_caps_dir(), 0775);                    /* EEXIST is fine */
    nbus_cap_path(path, (int)sizeof path, name);
    return nbus_state_write(path, name, args);
}

/* Value of "key" in a flat JSON body (our providers never nest these keys). Pointer just past "key":, or 0. */
static inline const char *nbus__json_at(const char *body, const char *key) {
    char pat[48];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(body, pat);
    return p ? p + strlen(pat) : 0;
}

static inline int nbus_json_bool(const char *body, const char *key) {
    const char *v = nbus__json_at(body, key);
    return v && !strncmp(v, "true", 4);
}

static inline int nbus_json_long(const char *body, const char *key, long *out) {
    const char *v = nbus__json_at(body, key);
    char *end;
    if (!v) return 0;
    long x = strtol(v, &end, 10);
    if (end == v) return 0;
    *out = x;
    return 1;
}

/* Copy a string value (no escapes expected) into out. Returns 1 if found. */
static inline int nbus_json_str(const char *body, const char *key, char *out, int cap) {
    const char *v = nbus__json_at(body, key);
    int i = 0;
    if (!v || *v != '"' || cap < 1) return 0;
    for (v++; *v && *v != '"' && i < cap - 1; v++) out[i++] = *v;
    out[i] = 0;
    return 1;
}

/* Read capability name into out (NUL-terminated body {"m":name,"a":{...}}). Returns body length, NBUS_ERR_FILE when
 * no provider has published, NBUS_ERR_STALE when it is not that capability, has no "ts" or is older than max_age. */
static inline int nbus_use(const char *name, char *out, int cap, int max_age) {
    char path[200], want[64];
    long ts;
    nbus_cap_path(path, (int)sizeof path, name);
    int n = nbus_state_read(path, out, cap - 1);
    if (n < 0) return n;
    out[n] = 0;
    snprintf(want, sizeof want, "{\"m\":\"%s\",", name);
    if (strncmp(out, want, strlen(want)) || !nbus_json_long(out, "ts", &ts)) return NBUS_ERR_STALE;
    long age = (long)time(0) - ts;
    if (age > max_age || age < -max_age) return NBUS_ERR_STALE;
    return n;
}

/* Capability "internet" (provider: NetLink): the io-pkt stack that currently reaches the internet. Writes the SOCK
 * prefix into stack ("" = default /dev/socket, "/idrive" ...) and returns 1 when a live provider says online;
 * otherwise 0 and the caller walks the stacks itself. */
static inline int nbus_internet_stack(char *stack, int cap) {
    char body[1024];
    if (nbus_use("internet", body, (int)sizeof body, NBUS_DEFAULT_MAX_AGE) < 0) return 0;
    if (!nbus_json_bool(body, "online") || !nbus_json_str(body, "stack", stack, cap)) return 0;
    if (!strcmp(stack, "default")) stack[0] = 0;
    return 1;
}

#endif /* NBTE_BUS_HPP */
