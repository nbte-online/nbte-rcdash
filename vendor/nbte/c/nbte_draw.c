/* nbte_draw.c - see nbte_draw.h. Integer-only, no libc, no allocation. */
#include "nbte_draw.h"

/* ---------------------------------------------------------------- helpers */

static int min_i(int a, int b) { return a < b ? a : b; }
static int max_i(int a, int b) { return a > b ? a : b; }
static int abs_i(int a) { return a < 0 ? -a : a; }

/* x / 255 rounded, exact for 0..65535. */
static unsigned div255(unsigned x) {
    x += 128;
    return (x + (x >> 8)) >> 8;
}

static uint32_t isqrt64(uint64_t v) {
    uint64_t r = 0, bit = (uint64_t)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

/* Coverage 0..255 of a pixel whose centre lies `d` (Q8 pixels, positive = outside) from a shape edge. */
static unsigned coverage_at(int d) {
    int c = 128 - d;
    if (c <= 0) return 0;
    if (c >= 256) return 255;
    return (unsigned)c * 255u >> 8;
}

/* Pixel-centre offset from a Q8 point, in Q8. */
static int centre_q8(int pixel, int origin_q8) { return (pixel << 8) + 128 - origin_q8; }

/* ---------------------------------------------------------------- canvas */

void nbte_canvas_init(NbteCanvas *c, void *pixels, int w, int h, int stride) {
    c->px = (uint8_t *)pixels;
    c->w = w;
    c->h = h;
    c->stride = stride;
}

void nbte_clear(NbteCanvas *c, NbteColor color) {
    uint8_t r = (uint8_t)(color >> 24), g = (uint8_t)(color >> 16), b = (uint8_t)(color >> 8), a = (uint8_t)color;
    for (int y = 0; y < c->h; y++) {
        uint8_t *p = c->px + (size_t)y * (size_t)c->stride;
        for (int x = 0; x < c->w; x++, p += 4) {
            p[0] = r;
            p[1] = g;
            p[2] = b;
            p[3] = a;
        }
    }
}

/* Source-over of colour (sr, sg, sb) with effective alpha sa (coverage already applied) onto straight-alpha p. */
static void blend_px(uint8_t *p, unsigned sr, unsigned sg, unsigned sb, unsigned sa) {
    if (sa == 0) return;
    if (sa >= 255) {
        p[0] = (uint8_t)sr;
        p[1] = (uint8_t)sg;
        p[2] = (uint8_t)sb;
        p[3] = 255;
        return;
    }
    unsigned da = p[3], inv = 255 - sa;
    if (da == 255) {
        p[0] = (uint8_t)div255(p[0] * inv + sr * sa);
        p[1] = (uint8_t)div255(p[1] * inv + sg * sa);
        p[2] = (uint8_t)div255(p[2] * inv + sb * sa);
        return;
    }
    unsigned dw = div255(da * inv), oa = sa + dw;
    if (oa == 0) return;
    p[0] = (uint8_t)((sr * sa + p[0] * dw + oa / 2) / oa);
    p[1] = (uint8_t)((sg * sa + p[1] * dw + oa / 2) / oa);
    p[2] = (uint8_t)((sb * sa + p[2] * dw + oa / 2) / oa);
    p[3] = (uint8_t)oa;
}

static void plot(NbteCanvas *c, int x, int y, NbteColor color, unsigned coverage) {
    unsigned sa = color & 255u;
    if (coverage < 255) sa = div255(sa * coverage);
    blend_px(c->px + (size_t)y * (size_t)c->stride + (size_t)x * 4, color >> 24, (color >> 16) & 255u,
             (color >> 8) & 255u, sa);
}

void nbte_blend_pixel(NbteCanvas *c, int x, int y, NbteColor color, unsigned coverage) {
    if (x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    plot(c, x, y, color, coverage > 255 ? 255 : coverage);
}

void nbte_fill_rect(NbteCanvas *c, int x, int y, int w, int h, NbteColor color) {
    int x0 = max_i(x, 0), y0 = max_i(y, 0), x1 = min_i(x + w, c->w), y1 = min_i(y + h, c->h);
    unsigned sr = color >> 24, sg = (color >> 16) & 255u, sb = (color >> 8) & 255u, sa = color & 255u;
    for (int yy = y0; yy < y1; yy++) {
        uint8_t *p = c->px + (size_t)yy * (size_t)c->stride + (size_t)x0 * 4;
        for (int xx = x0; xx < x1; xx++, p += 4) blend_px(p, sr, sg, sb, sa);
    }
}

typedef struct { int x0, y0, x1, y1; } Box;   /* half-open, already clipped */

static Box clip_box(const NbteCanvas *c, int x0, int y0, int x1, int y1) {
    Box b = {max_i(x0, 0), max_i(y0, 0), min_i(x1, c->w), min_i(y1, c->h)};
    return b;
}

void nbte_fill_round_rect(NbteCanvas *c, int x, int y, int w, int h, int radius, NbteColor color) {
    if (w <= 0 || h <= 0) return;
    int r = max_i(0, min_i(radius, min_i(w, h) / 2));
    if (r == 0) {
        nbte_fill_rect(c, x, y, w, h, color);
        return;
    }
    int cxq = (2 * x + w) * 128, cyq = (2 * y + h) * 128;   /* centre, Q8 */
    int ex = w * 128 - (r << 8), ey = h * 128 - (r << 8);   /* half extent of the straight part, Q8 */
    int rq = r << 8;
    Box b = clip_box(c, x, y, x + w, y + h);
    for (int yy = b.y0; yy < b.y1; yy++) {
        int qy = abs_i(centre_q8(yy, cyq)) - ey;
        for (int xx = b.x0; xx < b.x1; xx++) {
            int qx = abs_i(centre_q8(xx, cxq)) - ex, d;
            if (qx <= 0 || qy <= 0) d = max_i(qx, qy) - rq;
            else d = (int)isqrt64((uint64_t)((int64_t)qx * qx + (int64_t)qy * qy)) - rq;
            unsigned k = coverage_at(d);
            if (k) plot(c, xx, yy, color, k);
        }
    }
}

/* ---------------------------------------------------------------- trigonometry */

static const int16_t kSinDeg[91] = {
        0,   286,   572,   857,  1143,  1428,  1713,  1997,  2280,  2563,  2845,  3126,  3406,
     3686,  3964,  4240,  4516,  4790,  5063,  5334,  5604,  5872,  6138,  6402,  6664,  6924,
     7182,  7438,  7692,  7943,  8192,  8438,  8682,  8923,  9162,  9397,  9630,  9860, 10087,
    10311, 10531, 10749, 10963, 11174, 11381, 11585, 11786, 11982, 12176, 12365, 12551, 12733,
    12911, 13085, 13255, 13421, 13583, 13741, 13894, 14044, 14189, 14330, 14466, 14598, 14726,
    14849, 14968, 15082, 15191, 15296, 15396, 15491, 15582, 15668, 15749, 15826, 15897, 15964,
    16026, 16083, 16135, 16182, 16225, 16262, 16294, 16322, 16344, 16362, 16374, 16382, 16384,
};

/* sin of 0..900 deci-degrees, linear between whole degrees. */
static int sin_quarter(int a) {
    int i = a / 10, f = a % 10;
    if (i >= 90) return kSinDeg[90];
    return kSinDeg[i] + (kSinDeg[i + 1] - kSinDeg[i]) * f / 10;
}

static int sin_dd(int a) {
    a %= NBTE_ANGLE_TURN;
    if (a < 0) a += NBTE_ANGLE_TURN;
    if (a <= 900) return sin_quarter(a);
    if (a <= 1800) return sin_quarter(1800 - a);
    if (a <= 2700) return -sin_quarter(a - 1800);
    return -sin_quarter(NBTE_ANGLE_TURN - a);
}

void nbte_sincos(int angle, int *sin_q14, int *cos_q14) {
    *sin_q14 = sin_dd(angle);
    *cos_q14 = sin_dd(angle + 900);
}

/* ---------------------------------------------------------------- round shapes */

void nbte_arc(NbteCanvas *c, int cx, int cy, int r_outer, int r_inner, int a0, int a1, NbteColor color) {
    if (r_outer <= 0 || r_inner >= r_outer || a1 <= a0) return;
    if (r_inner < 0) r_inner = 0;
    int sweep = a1 - a0, full = sweep >= NBTE_ANGLE_TURN;
    int s0, c0, s1, c1;
    nbte_sincos(a0, &s0, &c0);
    nbte_sincos(a1, &s1, &c1);
    int cxq = cx << 8, cyq = cy << 8;
    int64_t ro = (int64_t)r_outer << 8, ri = (int64_t)r_inner << 8;
    /* Squared-distance thresholds: inside these bands the coverage is 0 or 255 without a square root. */
    uint64_t out_none = (uint64_t)((ro + 128) * (ro + 128));
    uint64_t out_full = ro > 128 ? (uint64_t)((ro - 128) * (ro - 128)) : 0;
    uint64_t in_none = ri > 128 ? (uint64_t)((ri - 128) * (ri - 128)) : 0;
    uint64_t in_full = (uint64_t)((ri + 128) * (ri + 128));
    Box b = clip_box(c, cx - r_outer - 1, cy - r_outer - 1, cx + r_outer + 1, cy + r_outer + 1);
    for (int y = b.y0; y < b.y1; y++) {
        int64_t dy = centre_q8(y, cyq);
        for (int x = b.x0; x < b.x1; x++) {
            int64_t dx = centre_q8(x, cxq);
            uint64_t d2 = (uint64_t)(dx * dx + dy * dy);
            if (d2 >= out_none) continue;
            if (r_inner > 0 && d2 <= in_none) continue;
            unsigned k = 255;
            if (d2 > out_full || (r_inner > 0 && d2 < in_full)) {
                int d = (int)isqrt64(d2);
                k = coverage_at(d - (int)ro);
                if (r_inner > 0) k = (unsigned)min_i((int)k, (int)coverage_at((int)ri - d));
            }
            if (!full) {
                /* Signed distances to the start and end rays (positive = on the sweep side). */
                int e0 = (int)((c0 * dy - s0 * dx) >> 14);
                int e1 = (int)((dx * s1 - dy * c1) >> 14);
                unsigned k0 = coverage_at(-e0), k1 = coverage_at(-e1);
                unsigned ke = sweep <= 1800 ? (k0 < k1 ? k0 : k1) : (k0 > k1 ? k0 : k1);
                k = div255(k * ke);
            }
            if (k) plot(c, x, y, color, k);
        }
    }
}

void nbte_ring(NbteCanvas *c, int cx, int cy, int r_outer, int r_inner, NbteColor color) {
    nbte_arc(c, cx, cy, r_outer, r_inner, 0, NBTE_ANGLE_TURN, color);
}

void nbte_disc(NbteCanvas *c, int cx, int cy, int r, NbteColor color) {
    nbte_arc(c, cx, cy, r, 0, 0, NBTE_ANGLE_TURN, color);
}

/* ---------------------------------------------------------------- lines */

/* Round-capped segment between Q8 points, half width hw (Q8). */
static void line_q8(NbteCanvas *c, int x0, int y0, int x1, int y1, int hw, NbteColor color) {
    int dx = x1 - x0, dy = y1 - y0;
    int len = (int)isqrt64((uint64_t)((int64_t)dx * dx + (int64_t)dy * dy));
    int ux = 16384, uy = 0;                                    /* unit direction, Q14 */
    if ((len >> 4) > 0) {
        ux = (dx >> 4) * 16384 / (len >> 4);
        uy = (dy >> 4) * 16384 / (len >> 4);
    } else {
        len = 0;
    }
    int reach = hw + 256;
    Box b = clip_box(c, (min_i(x0, x1) - reach) >> 8, (min_i(y0, y1) - reach) >> 8,
                     ((max_i(x0, x1) + reach) >> 8) + 1, ((max_i(y0, y1) + reach) >> 8) + 1);
    for (int y = b.y0; y < b.y1; y++) {
        int64_t py = centre_q8(y, y0);
        for (int x = b.x0; x < b.x1; x++) {
            int64_t px = centre_q8(x, x0);
            int perp = (int)((ux * py - uy * px) >> 14);
            if (abs_i(perp) >= hw + 128) continue;             /* caps are never closer than the axis */
            int along = (int)((px * ux + py * uy) >> 14), d;
            if (along < 0) {
                d = (int)isqrt64((uint64_t)(px * px + py * py));
            } else if (along > len) {
                int64_t qx = px - dx, qy = py - dy;
                d = (int)isqrt64((uint64_t)(qx * qx + qy * qy));
            } else {
                d = abs_i(perp);
            }
            unsigned k = coverage_at(d - hw);
            if (k) plot(c, x, y, color, k);
        }
    }
}

void nbte_line(NbteCanvas *c, int x0, int y0, int x1, int y1, int width, NbteColor color) {
    if (width <= 0) return;
    line_q8(c, x0 << 8, y0 << 8, x1 << 8, y1 << 8, width * 128, color);
}

void nbte_line_q8(NbteCanvas *c, int x0, int y0, int x1, int y1, int width_q8, NbteColor color) {
    if (width_q8 <= 0) return;
    line_q8(c, x0, y0, x1, y1, width_q8 / 2, color);
}

void nbte_needle(NbteCanvas *c, int cx, int cy, int r0, int r1, int angle, int width, NbteColor color) {
    if (width <= 0) return;
    int s, k;
    nbte_sincos(angle, &s, &k);
    /* r (px) * Q14 >> 6 = Q8 */
    line_q8(c, (cx << 8) + ((r0 * k) >> 6), (cy << 8) + ((r0 * s) >> 6), (cx << 8) + ((r1 * k) >> 6),
            (cy << 8) + ((r1 * s) >> 6), width * 128, color);
}

/* ---------------------------------------------------------------- 5x7 font */

/* Rows top to bottom, bit 4 = leftmost column. Index = code - 32; the last entry is the degree sign. */
static const uint8_t kFont[96][7] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}, /*   ! */
    {0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00}, {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}, /* " # */
    {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}, {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}, /* $ % */
    {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}, {0x0C, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}, /* & ' */
    {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}, {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}, /* ( ) */
    {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}, {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}, /* * + */
    {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}, {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}, /* , - */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}, {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}, /* . / */
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, /* 0 1 */
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}, /* 2 3 */
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, /* 4 5 */
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, /* 6 7 */
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}, /* 8 9 */
    {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}, {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08}, /* : ; */
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}, {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}, /* < = */
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}, {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}, /* > ? */
    {0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E}, {0x0E, 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11}, /* @ A */
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, /* B C */
    {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}, {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, /* D E */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, /* F G */
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, /* H I */
    {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}, {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, /* J K */
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}, {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, /* L M */
    {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}, {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, /* N O */
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}, {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, /* P Q */
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}, {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, /* R S */
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, /* T U */
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}, {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}, /* V W */
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}, {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}, /* X Y */
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}, {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}, /* Z [ */
    {0x00, 0x10, 0x08, 0x04, 0x02, 0x01, 0x00}, {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}, /* \ ] */
    {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}, /* ^ _ */
    {0x08, 0x04, 0x02, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}, /* ` a */
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}, {0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E}, /* b c */
    {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}, {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}, /* d e */
    {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08}, {0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E}, /* f g */
    {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11}, {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}, /* h i */
    {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}, {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}, /* j k */
    {0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}, /* l m */
    {0x00, 0x00, 0x16, 0x19, 0x11, 0x11, 0x11}, {0x00, 0x00, 0x0E, 0x11, 0x11, 0x11, 0x0E}, /* n o */
    {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}, {0x00, 0x00, 0x0D, 0x13, 0x0F, 0x01, 0x01}, /* p q */
    {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}, {0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E}, /* r s */
    {0x08, 0x08, 0x1C, 0x08, 0x08, 0x09, 0x06}, {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}, /* t u */
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}, {0x00, 0x00, 0x11, 0x11, 0x15, 0x15, 0x0A}, /* v w */
    {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}, {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}, /* x y */
    {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}, {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02}, /* z { */
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08}, /* | } */
    {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}, {0x06, 0x09, 0x09, 0x06, 0x00, 0x00, 0x00}, /* ~ degree */
};

#define GLYPH_DEGREE 95
#define GLYPH_UNKNOWN ('?' - 32)

/* Next glyph index from a UTF-8 string; advances *s. Returns -1 at the end. */
static int next_glyph(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    if (!*p) return -1;
    if (*p < 0x80) {
        *s += 1;
        return (*p >= 32 && *p < 127) ? *p - 32 : GLYPH_UNKNOWN;
    }
    int glyph = (p[0] == 0xC2 && p[1] == 0xB0) ? GLYPH_DEGREE : GLYPH_UNKNOWN;
    p++;
    while ((*p & 0xC0) == 0x80) p++;
    *s = (const char *)p;
    return glyph;
}

int nbte_text_width(const char *utf8, int scale) {
    int n = 0;
    while (next_glyph(&utf8) >= 0) n++;
    return n ? (n * (NBTE_FONT_W + 1) - 1) * scale : 0;
}

int nbte_text(NbteCanvas *c, int x, int y, const char *utf8, int scale, NbteColor color) {
    if (scale < 1) scale = 1;
    int pen = x, g;
    while ((g = next_glyph(&utf8)) >= 0) {
        for (int row = 0; row < NBTE_FONT_H; row++) {
            unsigned bits = kFont[g][row];
            for (int col = 0; col < NBTE_FONT_W; col++)
                if (bits & (0x10u >> col)) nbte_fill_rect(c, pen + col * scale, y + row * scale, scale, scale, color);
        }
        pen += (NBTE_FONT_W + 1) * scale;
    }
    return pen > x ? pen - x - scale : 0;
}

/* ---------------------------------------------------------------- PNG: checksums */

static const uint32_t kCrcNibble[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
};

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n) {
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ kCrcNibble[crc & 15];
        crc = (crc >> 4) ^ kCrcNibble[crc & 15];
    }
    return crc;
}

static uint32_t adler32_update(uint32_t adler, const uint8_t *p, size_t n) {
    uint32_t a = adler & 0xFFFF, b = adler >> 16;
    while (n) {
        size_t k = n < 5552 ? n : 5552;      /* largest run before b can overflow 32 bits */
        n -= k;
        while (k--) {
            a += *p++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return b << 16 | a;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* ---------------------------------------------------------------- PNG: row filters */

static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs_i(p - a), pb = abs_i(p - b), pc = abs_i(p - c);
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
}

/* Predictor of byte i for filter f (1 Sub, 2 Up, 4 Paeth; 0 None). up == NULL means the row above is all zero. */
static int predict(int f, const uint8_t *row, const uint8_t *up, int i) {
    int a = i >= 4 ? row[i - 4] : 0, b = up ? up[i] : 0;
    switch (f) {
    case 1: return a;
    case 2: return b;
    case 4: return paeth(a, b, (up && i >= 4) ? up[i - 4] : 0);
    default: return 0;
    }
}

/* Writes the filter byte and the filtered row to out (1 + n bytes); picks the filter with the smallest sum of
 * absolute signed residuals, the usual libpng heuristic. */
static void filter_row(uint8_t *out, const uint8_t *row, const uint8_t *up, int n) {
    static const int kFilters[4] = {0, 1, 2, 4};
    int best = 0;
    uint32_t best_cost = 0xFFFFFFFFu;
    for (int k = 0; k < 4; k++) {
        uint32_t cost = 0;
        for (int i = 0; i < n && cost < best_cost; i++) {
            int r = (int8_t)(uint8_t)(row[i] - predict(kFilters[k], row, up, i));
            cost += (uint32_t)abs_i(r);
        }
        if (cost < best_cost) {
            best_cost = cost;
            best = kFilters[k];
        }
    }
    out[0] = (uint8_t)best;
    for (int i = 0; i < n; i++) out[1 + i] = (uint8_t)(row[i] - predict(best, row, up, i));
}

/* ---------------------------------------------------------------- PNG: deflate output */

typedef struct {
    uint8_t *p, *end;
    uint32_t bits;
    int nbits;
    int overflow;
} BitOut;

static void put_bits(BitOut *o, uint32_t value, int n) {
    o->bits |= value << o->nbits;
    o->nbits += n;
    while (o->nbits >= 8) {
        if (o->p >= o->end) {
            o->overflow = 1;
            o->nbits = 0;
            o->bits = 0;
            return;
        }
        *o->p++ = (uint8_t)o->bits;
        o->bits >>= 8;
        o->nbits -= 8;
    }
}

static void flush_bits(BitOut *o) {
    if (o->nbits > 0) put_bits(o, 0, 8 - o->nbits);
}

/* Huffman codes go out most significant bit first. */
static uint32_t reverse_bits(uint32_t code, int n) {
    uint32_t r = 0;
    while (n--) {
        r = r << 1 | (code & 1);
        code >>= 1;
    }
    return r;
}

static void put_litlen(BitOut *o, unsigned sym) {
    if (sym < 144) put_bits(o, reverse_bits(0x30 + sym, 8), 8);
    else if (sym < 256) put_bits(o, reverse_bits(0x190 + sym - 144, 9), 9);
    else if (sym < 280) put_bits(o, reverse_bits(sym - 256, 7), 7);
    else put_bits(o, reverse_bits(0xC0 + sym - 280, 8), 8);
}

static const uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                      31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
                                       33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
                                       1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static void put_match(BitOut *o, int len, int dist) {
    int i = 28;
    while (kLenBase[i] > len) i--;
    put_litlen(o, 257u + (unsigned)i);
    if (kLenExtra[i]) put_bits(o, (uint32_t)(len - kLenBase[i]), kLenExtra[i]);
    int j = 29;
    while (kDistBase[j] > dist) j--;
    put_bits(o, reverse_bits((uint32_t)j, 5), 5);
    if (kDistExtra[j]) put_bits(o, (uint32_t)(dist - kDistBase[j]), kDistExtra[j]);
}

/* ---------------------------------------------------------------- PNG: IDAT payload */

#define HASH_BITS 12
#define HASH_SIZE (1 << HASH_BITS)
#define MAX_MATCH 258
#define MAX_DIST 32768

static uint32_t hash3(const uint8_t *p) {
    return ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16) * 2654435761u >> (32 - HASH_BITS);
}

/* zlib stream with one fixed-Huffman block. Window = previous + current filtered row. Returns bytes or 0. */
static size_t zlib_fixed(const NbteCanvas *c, uint8_t *out, size_t cap, void *work) {
    int sf = 1 + 4 * c->w;
    int32_t *head = (int32_t *)work;
    uint8_t *win = (uint8_t *)(head + HASH_SIZE), *cur = win + sf;
    for (int i = 0; i < HASH_SIZE; i++) head[i] = -1;
    if (cap < 6) return 0;
    out[0] = 0x78;
    out[1] = 0x01;
    BitOut o = {out + 2, out + cap - 4, 0, 0, 0};
    uint32_t adler = 1;
    put_bits(&o, 3, 3);                                         /* BFINAL = 1, BTYPE = 01 (fixed Huffman) */
    for (int r = 0; r < c->h && !o.overflow; r++) {
        const uint8_t *row = c->px + (size_t)r * (size_t)c->stride;
        filter_row(cur, row, r ? row - c->stride : 0, 4 * c->w);
        adler = adler32_update(adler, cur, (size_t)sf);
        int32_t row_abs = r * sf, base = row_abs - sf;          /* absolute position of win[0] */
        int32_t lowest = r ? base : row_abs;
        int i = 0;
        while (i < sf) {
            int32_t at = row_abs + i;
            int avail = sf - i, best_len = 0, best_dist = 0;
            if (avail >= 3) {
                uint32_t h = hash3(cur + i);
                int32_t cand[3] = {head[h], at - 1, at - 4};
                int max_len = avail < MAX_MATCH ? avail : MAX_MATCH;
                for (int k = 0; k < 3; k++) {
                    int32_t p = cand[k];
                    if (p < lowest || p >= at || at - p > MAX_DIST) continue;
                    const uint8_t *a = win + (p - base), *b = cur + i;
                    int len = 0;
                    while (len < max_len && a[len] == b[len]) len++;
                    if (len > best_len) {
                        best_len = len;
                        best_dist = (int)(at - p);
                    }
                }
                head[h] = at;
            }
            if (best_len >= 3) {
                put_match(&o, best_len, best_dist);
                for (int k = 1; k < best_len; k++)
                    if (sf - (i + k) >= 3) head[hash3(cur + i + k)] = at + k;
                i += best_len;
            } else {
                put_litlen(&o, cur[i]);
                i++;
            }
        }
        for (int k = 0; k < sf; k++) win[k] = cur[k];
    }
    put_litlen(&o, 256);
    flush_bits(&o);
    if (o.overflow) return 0;
    put_be32(o.p, adler);
    return (size_t)(o.p + 4 - out);
}

/* zlib stream of stored blocks (filter None). Returns bytes or 0. */
static size_t zlib_stored(const NbteCanvas *c, uint8_t *out, size_t cap) {
    uint32_t sf = 1u + 4u * (uint32_t)c->w, total = sf * (uint32_t)c->h;
    uint32_t blocks = (total + 65534u) / 65535u;
    size_t need = 2 + (size_t)total + 5u * blocks + 4;
    if (cap < need) return 0;
    uint8_t *p = out;
    *p++ = 0x78;
    *p++ = 0x01;
    static const uint8_t kFilterNone = 0;
    uint32_t done = 0, left = 0, adler = 1;
    for (int r = 0; r < c->h; r++) {
        const uint8_t *row = c->px + (size_t)r * (size_t)c->stride;
        adler = adler32_update(adler, &kFilterNone, 1);
        adler = adler32_update(adler, row, sf - 1);
        for (uint32_t i = 0; i < sf; i++) {
            if (left == 0) {
                uint32_t len = total - done < 65535u ? total - done : 65535u;
                *p++ = (uint8_t)(done + len == total);         /* BFINAL on the last block, BTYPE = 00 */
                *p++ = (uint8_t)len;
                *p++ = (uint8_t)(len >> 8);
                *p++ = (uint8_t)~len;
                *p++ = (uint8_t)(~len >> 8);
                left = len;
            }
            *p++ = i ? row[i - 1] : 0;
            left--;
            done++;
        }
    }
    put_be32(p, adler);
    return (size_t)(p + 4 - out);
}

/* ---------------------------------------------------------------- PNG: file */

#define PNG_FIXED_BYTES (8 + 25 + 12 + 12)   /* signature + IHDR + IDAT framing + IEND */

size_t nbte_png_max_size(int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    size_t total = (size_t)h * (1u + 4u * (size_t)w);
    return PNG_FIXED_BYTES + 2 + total + 5u * ((total + 65534u) / 65535u) + 4;
}

size_t nbte_png_work_size(int w) {
    return w > 0 ? HASH_SIZE * sizeof(int32_t) + 2u * (1u + 4u * (size_t)w) : 0;
}

size_t nbte_png_encode(const NbteCanvas *c, uint8_t *out, size_t cap, void *work, size_t work_size) {
    static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (!c || c->w <= 0 || c->h <= 0 || cap < PNG_FIXED_BYTES + 6) return 0;
    uint8_t *p = out;
    for (int i = 0; i < 8; i++) *p++ = kSignature[i];

    put_be32(p, 13);
    uint8_t *ihdr = p + 4;
    ihdr[0] = 'I', ihdr[1] = 'H', ihdr[2] = 'D', ihdr[3] = 'R';
    put_be32(ihdr + 4, (uint32_t)c->w);
    put_be32(ihdr + 8, (uint32_t)c->h);
    ihdr[12] = 8;      /* bit depth */
    ihdr[13] = 6;      /* RGBA */
    ihdr[14] = ihdr[15] = ihdr[16] = 0;
    put_be32(ihdr + 17, crc32_update(0xFFFFFFFFu, ihdr, 17) ^ 0xFFFFFFFFu);
    p += 25;

    uint8_t *idat = p + 4, *data = idat + 4;
    idat[0] = 'I', idat[1] = 'D', idat[2] = 'A', idat[3] = 'T';
    size_t room = cap - (size_t)(data - out) - 4 - 12;          /* keep the IDAT CRC and IEND */
    size_t n = 0;
    if (work && work_size >= nbte_png_work_size(c->w) && ((uintptr_t)work & 3u) == 0)
        n = zlib_fixed(c, data, room, work);
    if (n == 0) n = zlib_stored(c, data, room);
    if (n == 0) return 0;
    put_be32(p, (uint32_t)n);
    put_be32(data + n, crc32_update(0xFFFFFFFFu, idat, n + 4) ^ 0xFFFFFFFFu);
    p = data + n + 4;

    static const uint8_t kEnd[12] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82};
    for (int i = 0; i < 12; i++) *p++ = kEnd[i];
    return (size_t)(p - out);
}
