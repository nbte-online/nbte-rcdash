/* nbte_touch.h - the head unit's touch screen, read alongside the HMI (it keeps getting every touch).
 *
 * The touch controller sends its reports as UDP to the HMI's network stack (port NBTE_TOUCH_PORT on the
 * interface NBTE_TOUCH_IF of the /idrive io-pkt). A third-party window over the HMI (an nbte_overlay) does not get
 * them, so this module copies them off that interface with a BPF filter: read-only, nothing is taken from the HMI,
 * which still turns the same touch into its own event (the app decides what the touch meant through it).
 *
 * Needs root (the BPF device is crw-------). Off the unit (host builds) nbte_touch_open fails and the parse
 * functions stay usable for tests.
 *
 *   NbteTouch t;
 *   if (nbte_touch_open(&t) == 0)
 *       for (;;) { NbteTouchEvent ev[8]; int n = nbte_touch_poll(&t, ev, 8); ... }
 *
 * Coordinates are the controller's, in display pixels as the emulator sends them; a car's panel may need scaling
 * to the canvas (unverified, see docs/sdk-custom-ui-routes.md).
 */
#ifndef NBTE_TOUCH_H
#define NBTE_TOUCH_H

#include <stdint.h>

#define NBTE_TOUCH_PORT 30567
#define NBTE_TOUCH_IF "ecm0"
#define NBTE_TOUCH_BPF "/idrive/dev/bpf"

enum { NBTE_TOUCH_DOWN = 1, NBTE_TOUCH_MOVE = 2, NBTE_TOUCH_UP = 3 };

typedef struct {
    int state;     /* NBTE_TOUCH_DOWN / MOVE / UP */
    int x, y;      /* panel pixels */
    int fingers;
} NbteTouchEvent;

typedef struct {
    int fd, blen;     /* blen: the BPF buffer length, what every read asks for */
    uint8_t buf[4096];
} NbteTouch;

/* 0 = reading the touch reports, -1 = not here (no BPF device, not root, no interface) */
int nbte_touch_open(NbteTouch *t);
/* the touch events that arrived since the last call, at most max; never blocks; 0 = none, -1 = closed */
int nbte_touch_poll(NbteTouch *t, NbteTouchEvent *ev, int max);
void nbte_touch_close(NbteTouch *t);

/* one touch report (the UDP payload) into ev: 1, or 0 when it is not one */
int nbte_touch_parse_report(const uint8_t *p, int n, NbteTouchEvent *ev);
/* a BPF read buffer (bpf_hdr records holding Ethernet/IPv4/UDP frames) into at most max events */
int nbte_touch_parse_bpf(const uint8_t *buf, int n, NbteTouchEvent *ev, int max);

#endif
