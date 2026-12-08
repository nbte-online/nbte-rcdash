/* rcd_net.h - the UDP socket subset rcdash needs. QNX 6.5 io-pkt is NetBSD-derived: BSD sockaddr_in with a length
 * byte, SOL_SOCKET 0xffff. The car's libsocket.so.3 has no htons: own version. Host build: system headers.
 * (Same conventions as RCBridge/src/rcb_net.h.) */
#ifndef RCD_NET_H
#define RCD_NET_H

#include "qnxmini.h"

#ifdef QNX_TARGET
#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned socklen_t;
struct in_addr { uint32_t s_addr; };
struct sockaddr { uint8_t sa_len; uint8_t sa_family; char sa_data[14]; };
struct sockaddr_in { uint8_t sin_len; uint8_t sin_family; uint16_t sin_port; struct in_addr sin_addr; char sin_zero[8]; };

#define AF_INET       2
#define SOCK_DGRAM    2
#define SOL_SOCKET    0xffff
#define SO_REUSEADDR  0x0004
#define INADDR_ANY    0u

int socket(int domain, int type, int proto);
int bind(int fd, const struct sockaddr *a, socklen_t n);
ssize_t recvfrom(int fd, void *b, size_t n, int flags, struct sockaddr *from, socklen_t *fromlen);
int setsockopt(int fd, int level, int name, const void *v, socklen_t n);
struct pollfd { int fd; short events; short revents; };
int poll(struct pollfd *fds, unsigned nfds, int timeout_ms);
#define RCD_POLLIN 0x0005          /* QNX: RDNORM|RDBAND */
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
#define RCD_HAS_SIN_LEN 1
#define RCD_ERRNO qm_errno
#define RCD_EAGAIN 11
#define RCD_EINTR 4

#ifdef __cplusplus
}
#endif
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#define RCD_POLLIN POLLIN
#ifdef __APPLE__
#define RCD_HAS_SIN_LEN 1
#else
#define RCD_HAS_SIN_LEN 0
#endif
#define RCD_ERRNO errno
#define RCD_EAGAIN EAGAIN
#define RCD_EINTR EINTR
#endif

static inline uint16_t rcd_htons(uint16_t v) {
    const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    uint16_t r;
    memcpy(&r, b, 2);
    return r;
}

static inline void rcd_sockaddr(struct sockaddr_in *a, uint32_t addr_be, unsigned port) {
    memset(a, 0, sizeof *a);
#if RCD_HAS_SIN_LEN
    a->sin_len = sizeof *a;
#endif
    a->sin_family = AF_INET;
    a->sin_port = rcd_htons((uint16_t)port);
    a->sin_addr.s_addr = addr_be;
}

static inline void rcd_ntoa(uint32_t addr_be, char *out, size_t cap) {
    uint8_t b[4];
    memcpy(b, &addr_be, 4);
    snprintf(out, cap, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

#endif
