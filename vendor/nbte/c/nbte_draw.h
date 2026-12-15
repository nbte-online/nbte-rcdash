/* nbte_draw.h - freestanding 2D drawing on an RGBA canvas plus a PNG encoder.
 *
 * Builds unchanged inside a QNX plugin / executable (apps/sdk/qnx-build.sh: -ffreestanding, soft float) and with a
 * host cc. No libc calls, no floating point, no allocation: the caller owns every buffer.
 *
 * Canvas: 8-bit RGBA, straight (non-premultiplied) alpha, rows `stride` bytes apart.
 * Colours: 0xRRGGBBAA (NBTE_RGBA). Every primitive except nbte_clear blends source-over.
 * Coordinates: integer pixels; pixel (x, y) is sampled at its centre (x + 0.5, y + 0.5), so a disc centred at (cx, cy)
 * is symmetric around the corner shared by pixels cx-1 and cx. Edges are anti-aliased (1 px coverage ramp).
 * Angles: deci-degrees (3600 = full turn), 0 = 3 o'clock, growing clockwise on screen (y points down).
 *
 * PNG: colour type 6 (RGBA8). With a work buffer the IDAT is compressed with a fixed-Huffman deflate (per-row
 * filter choice, LZ77 over the previous and the current row); without one, stored deflate blocks are written.
 * Output is always a valid PNG that zlib / libpng / the HMI decoder read.
 */
#ifndef NBTE_DRAW_H
#define NBTE_DRAW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t NbteColor;

#define NBTE_RGBA(r, g, b, a) \
    ((NbteColor)(((uint32_t)(r) & 255u) << 24 | ((uint32_t)(g) & 255u) << 16 | ((uint32_t)(b) & 255u) << 8 | \
                 ((uint32_t)(a) & 255u)))
#define NBTE_RGB(r, g, b) NBTE_RGBA(r, g, b, 255)

#define NBTE_ANGLE_TURN 3600

typedef struct {
    uint8_t *px;    /* first byte of row 0 */
    int w, h;       /* size in pixels */
    int stride;     /* bytes per row, >= 4 * w */
} NbteCanvas;

/* Canvas setup and plain fills. */
void nbte_canvas_init(NbteCanvas *c, void *pixels, int w, int h, int stride);
void nbte_clear(NbteCanvas *c, NbteColor color);                                   /* replaces, no blending */
void nbte_blend_pixel(NbteCanvas *c, int x, int y, NbteColor color, unsigned coverage);   /* coverage 0..255 */
void nbte_fill_rect(NbteCanvas *c, int x, int y, int w, int h, NbteColor color);
void nbte_fill_round_rect(NbteCanvas *c, int x, int y, int w, int h, int radius, NbteColor color);

/* Strokes and round shapes. Widths and radii in pixels. */
void nbte_line(NbteCanvas *c, int x0, int y0, int x1, int y1, int width, NbteColor color);  /* round caps */
/* The same with coordinates and width in 1/256 px: smooth small shapes (icons) made of many short segments. */
void nbte_line_q8(NbteCanvas *c, int x0, int y0, int x1, int y1, int width_q8, NbteColor color);
void nbte_disc(NbteCanvas *c, int cx, int cy, int r, NbteColor color);
void nbte_ring(NbteCanvas *c, int cx, int cy, int r_outer, int r_inner, NbteColor color);
/* Ring segment from angle a0 clockwise to a1 (butt ends). a1 - a0 >= 3600 draws the full ring. */
void nbte_arc(NbteCanvas *c, int cx, int cy, int r_outer, int r_inner, int a0, int a1, NbteColor color);
/* Gauge needle / tick: a round-capped line along `angle` from radius r0 to r1 around (cx, cy). */
void nbte_needle(NbteCanvas *c, int cx, int cy, int r0, int r1, int angle, int width, NbteColor color);

/* Sine / cosine of an angle in deci-degrees, Q14 (16384 = 1.0). */
void nbte_sincos(int angle, int *sin_q14, int *cos_q14);

/* Built-in 5x7 bitmap font: ASCII 32..126 plus the degree sign (UTF-8 U+00B0); anything else draws '?'.
 * Each glyph is scaled by an integer factor; the advance is 6 * scale. Returns the drawn width in pixels. */
#define NBTE_FONT_W 5
#define NBTE_FONT_H 7
int nbte_text(NbteCanvas *c, int x, int y, const char *utf8, int scale, NbteColor color);
int nbte_text_width(const char *utf8, int scale);

/* PNG encoding.
 * nbte_png_max_size: output capacity that always suffices (stored worst case).
 * nbte_png_work_size: bytes of work memory that enable compression for a canvas this wide (4-byte aligned).
 * nbte_png_encode: writes the PNG to out and returns its length, or 0 when cap is too small. With work == NULL (or
 * too small) the image is stored uncompressed; if compression would not fit in cap it falls back to stored. */
size_t nbte_png_max_size(int w, int h);
size_t nbte_png_work_size(int w);
size_t nbte_png_encode(const NbteCanvas *c, uint8_t *out, size_t cap, void *work, size_t work_size);

#ifdef __cplusplus
}
#endif

#endif
