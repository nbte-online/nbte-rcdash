/* nbte_touch.c - see nbte_touch.h. The BPF ioctl numbers and bpf_hdr layout are QNX 6.5's (NetBSD io-pkt). */
#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <string.h>
#endif
#include "nbte_touch.h"

#define REPORT_MAGIC 0xB0048002u
#define REPORT_HEADER 16          /* magic, length, sequence, kind: then the report */
#define REPORT_X (REPORT_HEADER + 36)   /* fingers << 16 | x */
#define REPORT_Y (REPORT_HEADER + 44)   /* y << 16 | flags, state in bits 4..5 */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static unsigned le16(const uint8_t *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t)le16(p + 2) << 16; }

int nbte_touch_parse_report(const uint8_t *p, int n, NbteTouchEvent *ev) {
    if (n < REPORT_Y + 4 || be32(p) != REPORT_MAGIC) return 0;
    uint32_t xw = be32(p + REPORT_X), yw = be32(p + REPORT_Y);
    ev->state = (int)(yw >> 4 & 3);
    ev->x = (int)(xw & 0xFFFF);
    ev->y = (int)(yw >> 16);
    ev->fingers = (int)(xw >> 16 & 0xFF);
    return ev->state >= NBTE_TOUCH_DOWN;
}

/* the UDP payload of one Ethernet frame to our port, 0 when it is something else */
static const uint8_t *udp_payload(const uint8_t *f, int n, int *len) {
    if (n < 14 + 20 + 8 || f[12] != 0x08 || f[13] != 0x00 || f[14 + 9] != 17) return 0;
    int ihl = (f[14] & 15) * 4;
    const uint8_t *udp = f + 14 + ihl;
    if (ihl < 20 || 14 + ihl + 8 > n || (unsigned)(udp[2] << 8 | udp[3]) != NBTE_TOUCH_PORT) return 0;
    *len = n - 14 - ihl - 8;
    return udp + 8;
}

int nbte_touch_parse_bpf(const uint8_t *buf, int n, NbteTouchEvent *ev, int max) {
    int count = 0;
    for (int off = 0; off + 18 <= n && count < max;) {
        const uint8_t *h = buf + off;           /* struct bpf_hdr: timeval (8), caplen, datalen, hdrlen (u16) */
        uint32_t caplen = le32(h + 8);
        unsigned hdrlen = le16(h + 16);
        if (hdrlen < 18 || caplen > (uint32_t)(n - off) || off + (int)hdrlen + (int)caplen > n) break;
        int len = 0;
        const uint8_t *p = udp_payload(h + hdrlen, (int)caplen, &len);
        if (p && nbte_touch_parse_report(p, len, &ev[count])) count++;
        off += ((int)(hdrlen + caplen) + 3) & ~3;   /* BPF_WORDALIGN */
    }
    return count;
}

#ifdef QNX_TARGET
#define BIOCGBLEN 0x40044266
#define BIOCSBLEN 0xC0044266
#define BIOCSETF 0x80084267
#define BIOCSETIF 0x8020426C
#define BIOCIMMEDIATE 0x80044270
#define BIOCSRTIMEOUT 0x8008426D
#define FIONBIO 0x8004667E

struct bpf_insn { uint16_t code; uint8_t jt, jf; uint32_t k; };
struct bpf_program { unsigned len; struct bpf_insn *insns; };

/* ip and udp dst port NBTE_TOUCH_PORT, not a later fragment; the whole frame */
static struct bpf_insn FILTER[] = {
    {0x28, 0, 0, 12}, {0x15, 0, 8, 0x0800}, {0x30, 0, 0, 23}, {0x15, 0, 6, 17}, {0x28, 0, 0, 20},
    {0x45, 4, 0, 0x1FFF}, {0xB1, 0, 0, 14}, {0x48, 0, 0, 16}, {0x15, 0, 1, NBTE_TOUCH_PORT},
    {0x06, 0, 0, 4096}, {0x06, 0, 0, 0},
};

int nbte_touch_open(NbteTouch *t) {
    char ifr[32];
    unsigned on = 1, blen = sizeof t->buf;
    struct { long sec, usec; } wait = {0, 1000};
    struct bpf_program prog = {sizeof FILTER / sizeof FILTER[0], FILTER};
    t->fd = open(NBTE_TOUCH_BPF, O_RDONLY | O_NONBLOCK);
    if (t->fd < 0) return -1;
    memset(ifr, 0, sizeof ifr);
    memcpy(ifr, NBTE_TOUCH_IF, sizeof NBTE_TOUCH_IF);
    /* the buffer length is set before the interface; a read must ask for exactly that many bytes */
    if (ioctl(t->fd, BIOCSBLEN, &blen) < 0 || ioctl(t->fd, BIOCGBLEN, &blen) < 0 || blen > sizeof t->buf ||
        ioctl(t->fd, BIOCSETIF, ifr) < 0 || ioctl(t->fd, BIOCIMMEDIATE, &on) < 0 || ioctl(t->fd, BIOCSETF, &prog) < 0) {
        nbte_touch_close(t);
        return -1;
    }
    /* io-pkt ignores O_NONBLOCK of open() on bpf: an empty read blocked the caller's draw loop for good.
       FIONBIO makes it return at once; the 1 ms read timeout is the fallback where FIONBIO is refused. */
    if (ioctl(t->fd, FIONBIO, &on) < 0) ioctl(t->fd, BIOCSRTIMEOUT, &wait);
    t->blen = (int)blen;
    return 0;
}

int nbte_touch_poll(NbteTouch *t, NbteTouchEvent *ev, int max) {
    if (t->fd < 0) return -1;
    int n = (int)read(t->fd, t->buf, (size_t)t->blen);
    return n > 0 ? nbte_touch_parse_bpf(t->buf, n, ev, max) : 0;
}

void nbte_touch_close(NbteTouch *t) {
    if (t->fd >= 0) close(t->fd);
    t->fd = -1;
}
#else
int nbte_touch_open(NbteTouch *t) { t->fd = -1; return -1; }
int nbte_touch_poll(NbteTouch *t, NbteTouchEvent *ev, int max) { (void)t; (void)ev; (void)max; return -1; }
void nbte_touch_close(NbteTouch *t) { t->fd = -1; }
#endif
