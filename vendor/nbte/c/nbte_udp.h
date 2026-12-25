/* nbte_udp.h - one UDP port on every network stack (io-pkt) of the head unit, surviving a restart of a stack.
 *
 * The unit runs several io-pkt instances: the default one and named ones (/idrive, ...), and a phone or an ESP32 may
 * reach any of them. When an instance goes away, its sockets stay "ready" for poll() with an error for ever: a loop
 * that only skips the failed recvfrom() takes a whole CPU. So: on a receive error call nbte_udp_failed(), and call
 * nbte_udp_retry() in every round; it opens the lost sockets again once their stack is back.
 *
 *   #define NBTE_UDP_LOG  logf_          printf-like log function of the program
 *   #define NBTE_UDP_ADDR ndk_sockaddr   void (struct sockaddr_in *, address, port)
 *   #define NBTE_UDP_ERRNO NDK_ERRNO
 *   #include "nbte_udp.h"                after the socket declarations (the app's *_net.h)
 *
 *   static NbteUdp udp;
 *   nbte_udp_open(&udp, port);                      slots 0..udp.count-1; .fd is -1 while a socket is lost
 *   for (;;) { nbte_udp_retry(&udp, now_seconds); poll the slots with fd >= 0;
 *              if (recvfrom(...) < 0) nbte_udp_failed(&udp, slot, now_seconds); }                                   */
#ifndef NBTE_UDP_H
#define NBTE_UDP_H

#define NBTE_UDP_MAX 6
#define NBTE_UDP_RETRY_S 5
#define NBTE_UDP_TRY_AGAIN 11          /* EAGAIN on QNX and Linux */
#define NBTE_UDP_TRY_AGAIN_BSD 35      /* EAGAIN on macOS (host tests) */
#define NBTE_UDP_INTERRUPTED 4         /* EINTR everywhere */

typedef struct { int fd; char stack[64]; } NbteUdpSlot;      /* stack: "" = the default one, "/idrive", ... */
typedef struct { NbteUdpSlot slot[NBTE_UDP_MAX]; int count; unsigned port; long retry_at; } NbteUdp;

/* A bound socket on one stack, or -1. */
static int nbte_udp_bind(const char *stack, unsigned port) {
#ifdef QNX_TARGET
    if (stack[0]) setenv("SOCK", stack, 1); else unsetenv("SOCK");
#endif
    int one = 1, fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        struct sockaddr_in address;
        NBTE_UDP_ADDR(&address, INADDR_ANY, port);
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        if (bind(fd, (struct sockaddr *)&address, sizeof address) != 0) {
            NBTE_UDP_LOG("udp %u on %s: errno %d", port, stack[0] ? stack : "default stack", NBTE_UDP_ERRNO);
            close(fd);
            fd = -1;
        }
    }
#ifdef QNX_TARGET
    unsetenv("SOCK");
#endif
    if (fd >= 0) NBTE_UDP_LOG("udp %u on %s", port, stack[0] ? stack : "default stack");
    return fd;
}

static void nbte_udp_add(NbteUdp *udp, const char *stack) {
    if (udp->count >= NBTE_UDP_MAX) return;
    int fd = nbte_udp_bind(stack, udp->port);
    if (fd < 0) return;
    NbteUdpSlot *slot = &udp->slot[udp->count++];
    slot->fd = fd;
    snprintf(slot->stack, sizeof slot->stack, "%s", stack);
}

/* Opens the port on every stack there is now; returns how many sockets were opened. */
static int nbte_udp_open(NbteUdp *udp, unsigned port) {
    udp->count = 0;
    udp->port = port;
    udp->retry_at = 0;
    nbte_udp_add(udp, "");
#ifdef QNX_TARGET
    DIR *root = opendir("/");
    void *entry;
    while (root && (entry = readdir(root))) {
        const char *name = qm_dirent_name(entry);
        char stack[64], path[160];
        if (name[0] == '.' || !strcmp(name, "dev") || !strcmp(name, "proc") || !strcmp(name, "net")) continue;
        snprintf(path, sizeof path, "/%s/dev/socket", name);
        snprintf(stack, sizeof stack, "/%s", name);
        if (access(path, 0) == 0) nbte_udp_add(udp, stack);
    }
    if (root) closedir(root);
#endif
    return udp->count;
}

/* After a failed recvfrom(): closes the socket unless the error is a passing one. */
static void nbte_udp_failed(NbteUdp *udp, int index, long now) {
    int error = NBTE_UDP_ERRNO;
    if (error == NBTE_UDP_TRY_AGAIN || error == NBTE_UDP_TRY_AGAIN_BSD || error == NBTE_UDP_INTERRUPTED) return;
    NbteUdpSlot *slot = &udp->slot[index];
    NBTE_UDP_LOG("udp %u on %s lost: errno %d", udp->port, slot->stack[0] ? slot->stack : "default stack", error);
    close(slot->fd);
    slot->fd = -1;
    udp->retry_at = now + NBTE_UDP_RETRY_S;
}

/* Opens the lost sockets again, at most once in NBTE_UDP_RETRY_S seconds. */
static void nbte_udp_retry(NbteUdp *udp, long now) {
    if (!udp->retry_at || now < udp->retry_at) return;
    udp->retry_at = 0;
    for (int i = 0; i < udp->count; i++) {
        NbteUdpSlot *slot = &udp->slot[i];
        if (slot->fd >= 0) continue;
        slot->fd = nbte_udp_bind(slot->stack, udp->port);
        if (slot->fd < 0) udp->retry_at = now + NBTE_UDP_RETRY_S;
    }
}

#endif
