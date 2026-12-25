/* nbte_ttf.h - freestanding TrueType text for NbteCanvas (no floats, no libc beyond memset/memcpy).
 *
 * Reads a TrueType font from memory (glyf outlines, cmap formats 4 and 12, simple and composite glyphs, hmtx
 * advances; no hinting, no kerning) and draws antialiased UTF-8 text with nonzero winding, 16 x 16 subsamples per
 * pixel. Integer math only: the unit's libc has no soft-float helpers.
 *
 * The font bytes are the caller's (load a font that is on the unit at run time; never ship one in the repo) and
 * must stay valid while the NbteFont is used. Rasterized glyphs are cached in the caller's cache memory; when it is
 * full the cache starts over. NbteFont is large (about 90 KB): make it static or allocate it.
 *
 *   static NbteFont font;  static uint8_t cache[1 << 20];
 *   if (nbte_ttf_init(&font, bytes, len, cache, sizeof cache) == 0)
 *       nbte_ttf_text(&canvas, &font, 40, 100, "Add apps", 32, NBTE_RGB(255, 255, 255));
 */
#ifndef NBTE_TTF_H
#define NBTE_TTF_H

#include "nbte_draw.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NBTE_TTF_MAX_POINTS 1500
#define NBTE_TTF_MAX_EDGES 4096
#define NBTE_TTF_SLOTS 512

typedef struct { int32_t x0, y0, x1, y1, dir; } NbteTtfEdge;

typedef struct {
    uint16_t gid, size;
    int16_t left, top;          /* bitmap origin relative to the pen and baseline, pixels */
    uint16_t w, h, used;
    uint32_t off;               /* in cache */
} NbteTtfSlot;

typedef struct {
    const uint8_t *d;
    uint32_t len;
    uint32_t glyf, loca, hmtx, cmap4, cmap12;
    int upem, loca_long, num_hmetrics, num_glyphs, ascent, descent, line_gap;
    uint8_t *cache;
    uint32_t cache_size, cache_used;
    NbteTtfSlot slots[NBTE_TTF_SLOTS];
    int npts;
    int32_t px[NBTE_TTF_MAX_POINTS], py[NBTE_TTF_MAX_POINTS];
    uint8_t on[NBTE_TTF_MAX_POINTS];
    int nedges;
    NbteTtfEdge edges[NBTE_TTF_MAX_EDGES];
    int scale_num;              /* size * 16 (subsample units per em) while a glyph is built */
} NbteFont;

/* 0 on success, -1 when the bytes are not a TrueType font with glyf outlines and a Unicode cmap. */
int nbte_ttf_init(NbteFont *f, const void *data, uint32_t len, void *cache, uint32_t cache_size);
/* Draws text with its baseline at y, size = em height in pixels (1..400). Returns the advance in pixels. */
int nbte_ttf_text(NbteCanvas *c, NbteFont *f, int x, int y, const char *utf8, int size, NbteColor color);
int nbte_ttf_width(NbteFont *f, const char *utf8, int size);
int nbte_ttf_ascent(const NbteFont *f, int size);    /* above the baseline, pixels */
int nbte_ttf_descent(const NbteFont *f, int size);   /* below the baseline, pixels, positive */
/* Glyph id for a code point, 0 when the font has none. */
int nbte_ttf_glyph(const NbteFont *f, uint32_t cp);
/* Next code point of a UTF-8 string; advances *s. Invalid bytes give U+FFFD. */
uint32_t nbte_utf8_next(const char **s);

#ifdef __cplusplus
}
#endif

#endif
