/* nbte_net.h - the TCP socket subset an app's daemon needs. QNX 6.5 io-pkt is NetBSD-derived: BSD sockaddr_in with a
 * length byte, SOL_SOCKET 0xffff, SO_RCVTIMEO 0x1006, 32-bit timeval. Host build: system headers.
 *
 *   struct sockaddr_in a;
 *   nbte_sockaddr(&a, NBTE_LOOPBACK, 8420);     // 127.0.0.1:8420, for bind() or connect()
 *   nbte_timeouts(fd, 500);                     // no send or recv waits longer than half a second
 *
 * socket() takes the network stack named by $SOCK (unset: the default one), so a daemon hands $SOCK on to its children.
 * htons and inet_addr are not exported by the car's libsocket.so.3: use the helpers here. UDP: nbte_udp.h. */
#ifndef NBTE_NET_H
#define NBTE_NET_H

#include "qnxmini.h"

#ifdef QNX_TARGET
#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned socklen_t;
struct in_addr { uint32_t s_addr; };
struct sockaddr { uint8_t sa_len; uint8_t sa_family; char sa_data[14]; };
struct sockaddr_in {
    uint8_t sin_len;
    uint8_t sin_family;
    uint16_t sin_port;
    struct in_addr sin_addr;
    char sin_zero[8];
};
struct timeval { long tv_sec; long tv_usec; };

#define AF_INET       2
#define SOCK_STREAM   1
#define SOL_SOCKET    0xffff
#define SO_REUSEADDR  0x0004
#define SO_KEEPALIVE  0x0008
#define SO_SNDTIMEO   0x1005
#define SO_RCVTIMEO   0x1006
#define IPPROTO_TCP   6
#define TCP_NODELAY   0x01
#define INADDR_ANY    0u

int socket(int domain, int type, int proto);
int bind(int fd, const struct sockaddr *a, socklen_t n);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *a, socklen_t *n);
int connect(int fd, const struct sockaddr *a, socklen_t n);
int setsockopt(int fd, int level, int name, const void *v, socklen_t n);
ssize_t send(int fd, const void *b, size_t n, int flags);
ssize_t recv(int fd, void *b, size_t n, int flags);
/* <poll.h> QNX values (libc.so.3): POLLIN = RDNORM|RDBAND, not Linux's 0x1 */
struct pollfd { int fd; short events; short revents; };
int poll(struct pollfd *fds, unsigned nfds, int timeout_ms);
#define NBTE_POLLIN 0x0005
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
/* htons / inet_addr / inet_ntoa are not exported by the car's libsocket.so.3: own versions below. */
#define NBTE_HAS_SIN_LEN 1

#ifdef __cplusplus
}
#endif
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#define NBTE_POLLIN POLLIN
#ifdef __APPLE__
#define NBTE_HAS_SIN_LEN 1
#else
#define NBTE_HAS_SIN_LEN 0
#endif
#endif

/* byte order without libc/libsocket (ARM and x86/arm64 hosts are all little endian,
 * but stay generic: build the network-order value byte by byte). */
#define NBTE_LOOPBACK nbte_htonl(0x7f000001u)

static inline uint16_t nbte_htons(uint16_t v) {
    const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    uint16_t r;
    memcpy(&r, b, 2);
    return r;
}

static inline uint32_t nbte_htonl(uint32_t v) {
    const uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    uint32_t r;
    memcpy(&r, b, 4);
    return r;
}

static inline void nbte_sockaddr(struct sockaddr_in *a, uint32_t addr_be, unsigned port) {
    memset(a, 0, sizeof *a);
#if NBTE_HAS_SIN_LEN
    a->sin_len = sizeof *a;
#endif
    a->sin_family = AF_INET;
    a->sin_port = nbte_htons((uint16_t)port);
    a->sin_addr.s_addr = addr_be;
}

static inline void nbte_timeouts(int fd, int ms) {
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

#endif
