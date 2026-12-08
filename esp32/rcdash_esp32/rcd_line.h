/* rcd_line.h - the text line the ESP32 sends to the head unit, and the screen text made from it.
 *
 * One line per update, ASCII, NMEA-like checksum (XOR of every byte before '*', two upper-case hex digits):
 *
 *   RCD1 ble=1 lap=5 lt=83450 best=81900 bl=3 prev=82300 dlt=-420 sec=28100 spd=1423*4F\n
 *
 *   ble   0 = ESP32 alive, RaceChrono not connected; 1 = RaceChrono connected and monitoring
 *   lap   current lap number              lt    current lap time, ms (running)
 *   best  best lap time, ms               bl    best lap number
 *   prev  previous (last finished) lap, ms
 *   dlt   delta to the comparison lap, ms (negative = faster)
 *   sec   current sector time, ms         spd   speed, 0.1 km/h
 *   err   text, e.g. "dlt:1" = RaceChrono rejected that equation (1 = no such variable)
 *
 * A value of "-" (or a missing key) means "no value" (RaceChrono sends 0x7fffffff before the first lap etc.).
 * Unknown keys are ignored, so newer ESP32 firmware can add fields.
 */
#ifndef RCD_LINE_H
#define RCD_LINE_H

#ifdef ARDUINO                    /* the ESP32 sketch carries a copy of rcd_line.[ch] (build.sh keeps it in sync) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#else
#include "qnxmini.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum { RCD_LAP, RCD_LT, RCD_BEST, RCD_BL, RCD_PREV, RCD_DLT, RCD_SEC, RCD_SPD, RCD_NKEYS };

typedef struct {
    int ble;                      /* -1 = not sent */
    int32_t v[RCD_NKEYS];
    unsigned have;                /* bit per key */
    char err[48];
} RcdFrame;

/* link state shown in the last screen line */
typedef struct {
    const char *source;           /* "USB serusb1", "UDP 192.168.1.5", 0 = nothing seen yet */
    long age_s;                   /* seconds since the last good line (-1 = never) */
    unsigned rate_hz;             /* good lines in the last full second */
    unsigned long bad;            /* lines dropped (checksum / format) */
} RcdLink;

#define RCD_SCREEN_LINES 6
#define RCD_SCREEN_COLUMNS 33          /* measured in the emulator (tools/screen_review.py): longer rows are cut */
#define RCD_STALE_S 3             /* no line for this long: values are shown as stale */

const char *rcd_key_name(int k);

/* Parse one line (without or with the trailing CR/LF). 1 = ok (frame filled), 0 = not ours / bad checksum. */
int rcd_parse(const char *line, RcdFrame *out);

/* Build a line from a frame (what the ESP32 firmware and the simulator send). Returns the length. */
int rcd_format(const RcdFrame *f, char *buf, int cap);

/* "1:23.45" (decimals 2) / "1:23.4" (1). Negative -> "-". */
void rcd_fmt_time(int32_t ms, int decimals, char *buf, int cap);

/* The screen: RCD_SCREEN_LINES lines separated by '\n'. f may be 0 (nothing received yet). */
void rcd_screen(const RcdFrame *f, const RcdLink *link, char *buf, int cap);

#ifdef __cplusplus
}
#endif
#endif
