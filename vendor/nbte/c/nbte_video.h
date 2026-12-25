/* nbte_video.h - play a video file through the unit's own player (MME + Cinemo, hardware H.264 on a car).
 *
 * The unit plays local MP4 files itself: no decoder in the app, no CPU load. Commands go to one `mmecli -u` process
 * (spawned on the first command, restarted once if it ended). Shared by Browser and Telegram.
 *
 *   NbteVideo v;
 *   nbte_video_init(&v);
 *   nbte_video_play(&v, "/ramdisk/mm/app/clip.mp4", 0, 1);   // from 0 s, looping (a GIF)
 *   each frame: nbte_video_tick(&v, now_ms);                  // the loop restart and the end
 *               if (nbte_video_frame(&v, &canvas, x, y, w, h)) the picture was drawn (emulator)
 *   nbte_video_stop(&v);
 *
 * Where the picture is: on a car Cinemo shows its own window, which LayerManager composes; the emulator shows only
 * the HMI buffer, so a libscreen shim in front of Cinemo copies each frame to NBTE_VIDEO_RAW (64-byte header
 * { "VSHM", seq (odd while writing), w, h, stride, format, bytes, pid, visible, source w, source h } + pixels) and
 * nbte_video_frame draws it scaled into a rectangle. Video is only for a parked car: the caller checks that.
 */
#ifndef NBTE_VIDEO_H
#define NBTE_VIDEO_H

#include <stddef.h>
#include <stdint.h>

#include "nbte_draw.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NBTE_VIDEO_RAW "/dev/shmem/browser/video.raw"
#define NBTE_VIDEO_MMECLI "/opt/mm/bin/mmecli"

typedef struct {
    int mme;              /* write end of the pipe to mmecli's stdin, -1 before the first command */
    char path[256];       /* what plays now, "" when stopped */
    int loop;             /* start again at the end (GIFs) */
    int playing;
    double duration;      /* seconds from the MP4 header, 0 when unknown */
    int64_t started_ms;   /* the tick clock when the position was `base_ms` */
    int64_t base_ms;
    int64_t now_ms;       /* the last tick */
    uint32_t frame_seq;   /* the last frame drawn from NBTE_VIDEO_RAW */
    const char *mmecli;   /* the player program (tests point it elsewhere) */
    const char *raw;      /* the frame file */
} NbteVideo;

void nbte_video_init(NbteVideo *v);
/* Starts `path` at `start_s` seconds; loop: start again at the end. 0 on success, -1 when mmecli cannot start. */
int nbte_video_play(NbteVideo *v, const char *path, double start_s, int loop);
void nbte_video_pause(NbteVideo *v);
void nbte_video_resume(NbteVideo *v);
void nbte_video_seek(NbteVideo *v, double seconds);
void nbte_video_stop(NbteVideo *v);
/* Position in seconds (counted by the tick clock, MME has no cheap position query). */
double nbte_video_time(const NbteVideo *v);
/* Advances the clock; at the end restarts a looping video or marks it stopped. Returns 1 when it just ended. */
int nbte_video_tick(NbteVideo *v, int64_t now_ms);
/* Emulator frames: draws the newest frame from v->raw scaled into the rectangle (cover, centred, clipped).
 * Returns 1 when a picture was drawn, 0 when there is none (a car, nothing playing, a torn frame). */
int nbte_video_frame(NbteVideo *v, NbteCanvas *dst, int x, int y, int w, int h);
/* Duration in seconds from an MP4's movie header (mvhd) found in the first `len` bytes, 0 when absent. */
double nbte_mp4_duration(const uint8_t *head, size_t len);
/* The same from a file (reads its first 256 KB, enough for a fast-start MP4). */
double nbte_mp4_file_duration(const char *path);

#ifdef __cplusplus
}
#endif
#endif
