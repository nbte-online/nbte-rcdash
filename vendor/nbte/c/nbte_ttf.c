/* nbte_ttf.c - see nbte_ttf.h. All reads are byte reads (QNX traps unaligned word loads). */
#include "nbte_ttf.h"

#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <string.h>
#endif

static uint32_t u8(const NbteFont *f, uint32_t o) { return o < f->len ? f->d[o] : 0; }
static uint32_t u16(const NbteFont *f, uint32_t o) { return u8(f, o) << 8 | u8(f, o + 1); }
static int32_t i16(const NbteFont *f, uint32_t o) { return (int16_t)u16(f, o); }
static uint32_t u32(const NbteFont *f, uint32_t o) { return u16(f, o) << 16 | u16(f, o + 2); }

static uint32_t find_table(const NbteFont *f, const char *tag) {
    uint32_t n = u16(f, 4);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t r = 12 + 16 * i;
        if (u8(f, r) == (uint8_t)tag[0] && u8(f, r + 1) == (uint8_t)tag[1] && u8(f, r + 2) == (uint8_t)tag[2]
            && u8(f, r + 3) == (uint8_t)tag[3])
            return u32(f, r + 8);
    }
    return 0;
}

int nbte_ttf_init(NbteFont *f, const void *data, uint32_t len, void *cache, uint32_t cache_size) {
    memset(f, 0, sizeof *f);
    f->d = (const uint8_t *)data;
    f->len = len;
    f->cache = (uint8_t *)cache;
    f->cache_size = cache_size;
    if (len < 12 || !cache || cache_size < 4096) return -1;
    uint32_t head = find_table(f, "head"), hhea = find_table(f, "hhea"), maxp = find_table(f, "maxp"),
             cmap = find_table(f, "cmap");
    f->glyf = find_table(f, "glyf");
    f->loca = find_table(f, "loca");
    f->hmtx = find_table(f, "hmtx");
    if (!head || !hhea || !maxp || !cmap || !f->glyf || !f->loca || !f->hmtx) return -1;
    f->upem = (int)u16(f, head + 18);
    f->loca_long = i16(f, head + 50) != 0;
    f->ascent = i16(f, hhea + 4);
    f->descent = -i16(f, hhea + 6);
    f->line_gap = i16(f, hhea + 8);
    f->num_hmetrics = (int)u16(f, hhea + 34);
    f->num_glyphs = (int)u16(f, maxp + 4);
    if (f->upem < 16 || f->num_hmetrics < 1) return -1;
    uint32_t nt = u16(f, cmap + 2);
    for (uint32_t i = 0; i < nt; i++) {
        uint32_t r = cmap + 4 + 8 * i, plat = u16(f, r), enc = u16(f, r + 2), sub = cmap + u32(f, r + 4);
        uint32_t fmt = u16(f, sub);
        int unicode = plat == 0 || (plat == 3 && (enc == 1 || enc == 10));
        if (!unicode) continue;
        if (fmt == 4 && !f->cmap4) f->cmap4 = sub;
        if (fmt == 12 && !f->cmap12) f->cmap12 = sub;
    }
    return f->cmap4 || f->cmap12 ? 0 : -1;
}

int nbte_ttf_glyph(const NbteFont *f, uint32_t cp) {
    if (f->cmap12) {
        uint32_t n = u32(f, f->cmap12 + 12), lo = 0, hi = n;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2, g = f->cmap12 + 16 + 12 * mid;
            if (cp < u32(f, g)) hi = mid;
            else if (cp > u32(f, g + 4)) lo = mid + 1;
            else return (int)(u32(f, g + 8) + cp - u32(f, g));
        }
        return 0;
    }
    if (!f->cmap4 || cp > 0xFFFF) return 0;
    uint32_t t = f->cmap4, seg2 = u16(f, t + 6);
    for (uint32_t s = 0; s < seg2; s += 2) {
        uint32_t end = u16(f, t + 14 + s);
        if (cp > end) continue;
        uint32_t start = u16(f, t + 16 + seg2 + s);
        if (cp < start) return 0;
        uint32_t delta = u16(f, t + 16 + 2 * seg2 + s), ro_at = t + 16 + 3 * seg2 + s, ro = u16(f, ro_at);
        if (!ro) return (int)((cp + delta) & 0xFFFF);
        uint32_t g = u16(f, ro_at + ro + 2 * (cp - start));
        return g ? (int)((g + delta) & 0xFFFF) : 0;
    }
    return 0;
}

uint32_t nbte_utf8_next(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (c >= 0x80 && !more) { *s = (const char *)p; return 0xFFFD; }
    if (more) c &= 0x3Fu >> more;
    for (; more; more--) {
        if ((*p & 0xC0) != 0x80) { *s = (const char *)p; return 0xFFFD; }
        c = c << 6 | (*p++ & 0x3F);
    }
    *s = (const char *)p;
    return c;
}

static int advance_units(const NbteFont *f, int gid) {
    int i = gid < f->num_hmetrics ? gid : f->num_hmetrics - 1;
    return (int)u16(f, f->hmtx + 4 * (uint32_t)i);
}

static int px_round(int units, int size, int upem) {   /* font units -> whole pixels, rounded */
    int v = units * size;
    return v >= 0 ? (v + upem / 2) / upem : -((-v + upem / 2) / upem);
}

int nbte_ttf_ascent(const NbteFont *f, int size) { return px_round(f->ascent, size, f->upem); }
int nbte_ttf_descent(const NbteFont *f, int size) { return px_round(f->descent, size, f->upem); }

/* ---- outlines -> edges, in 1/16 pixel units, y down ---- */

static int32_t sub_units(const NbteFont *f, int32_t v) {
    int32_t a = v * f->scale_num;
    return a >= 0 ? a / f->upem : -((-a + f->upem - 1) / f->upem);
}

static void add_edge(NbteFont *f, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (y0 == y1 || f->nedges >= NBTE_TTF_MAX_EDGES) return;
    NbteTtfEdge *e = &f->edges[f->nedges++];
    if (y0 < y1) { e->x0 = x0; e->y0 = y0; e->x1 = x1; e->y1 = y1; e->dir = 1; }
    else { e->x0 = x1; e->y0 = y1; e->x1 = x0; e->y1 = y0; e->dir = -1; }
}

static int32_t iabs(int32_t v) { return v < 0 ? -v : v; }

static void add_quad(NbteFont *f, int32_t x0, int32_t y0, int32_t cx, int32_t cy, int32_t x1, int32_t y1) {
    int32_t dev = iabs(x0 - 2 * cx + x1) + iabs(y0 - 2 * cy + y1);   /* 4 x the curve's bulge */
    int n = 2 + dev / 48;
    if (n > 16) n = 16;
    int32_t px = x0, py = y0, nn = n * n;
    for (int i = 1; i <= n; i++) {
        int32_t a = (n - i) * (n - i), b = 2 * i * (n - i), c = i * i;
        int32_t x = (a * x0 + b * cx + c * x1) / nn, y = (a * y0 + b * cy + c * y1) / nn;
        add_edge(f, px, py, x, y);
        px = x; py = y;
    }
}

static void add_contour(NbteFont *f, int first, int n) {
    int32_t *X = f->px + first, *Y = f->py + first;
    const uint8_t *on = f->on + first;
    if (n < 2) return;
    int s = -1;
    for (int i = 0; i < n; i++) if (on[i]) { s = i; break; }
    int32_t sx, sy;
    int k0;
    if (s < 0) { sx = (X[n - 1] + X[0]) / 2; sy = (Y[n - 1] + Y[0]) / 2; s = 0; k0 = 0; }
    else { sx = X[s]; sy = Y[s]; k0 = 1; }
    int32_t cx = 0, cy = 0, x = sx, y = sy;
    int ctrl = 0;
    for (int k = k0; k < n; k++) {
        int i = (s + k) % n;
        if (on[i]) {
            if (ctrl) add_quad(f, x, y, cx, cy, X[i], Y[i]);
            else add_edge(f, x, y, X[i], Y[i]);
            x = X[i]; y = Y[i]; ctrl = 0;
        } else {
            if (ctrl) {
                int32_t mx = (cx + X[i]) / 2, my = (cy + Y[i]) / 2;
                add_quad(f, x, y, cx, cy, mx, my);
                x = mx; y = my;
            }
            cx = X[i]; cy = Y[i]; ctrl = 1;
        }
    }
    if (ctrl) add_quad(f, x, y, cx, cy, sx, sy);
    else add_edge(f, x, y, sx, sy);
}

static void glyph_range(const NbteFont *f, int gid, uint32_t *start, uint32_t *end) {
    *start = *end = 0;
    if (gid < 0 || gid >= f->num_glyphs) return;
    if (f->loca_long) { *start = u32(f, f->loca + 4 * (uint32_t)gid); *end = u32(f, f->loca + 4 * (uint32_t)gid + 4); }
    else { *start = 2 * u16(f, f->loca + 2 * (uint32_t)gid); *end = 2 * u16(f, f->loca + 2 * (uint32_t)gid + 2); }
    *start += f->glyf; *end += f->glyf;
}

static void build_glyph(NbteFont *f, int gid, int32_t dx, int32_t dy, int depth) {
    uint32_t g, gend;
    glyph_range(f, gid, &g, &gend);
    if (gend <= g || depth > 4) return;
    int nc = i16(f, g);
    if (nc < 0) {   /* composite: components placed by x/y offsets (point matching and scales ignored) */
        uint32_t p = g + 10, flags;
        do {
            flags = u16(f, p);
            int sub = (int)u16(f, p + 2);
            int32_t a, b;
            p += 4;
            if (flags & 1) { a = i16(f, p); b = i16(f, p + 2); p += 4; }
            else { a = (int8_t)u8(f, p); b = (int8_t)u8(f, p + 1); p += 2; }
            if (!(flags & 2)) a = b = 0;
            if (flags & 8) p += 2; else if (flags & 0x40) p += 4; else if (flags & 0x80) p += 8;
            build_glyph(f, sub, dx + a, dy + b, depth + 1);
        } while (flags & 0x20);
        return;
    }
    uint32_t ends = g + 10;
    int npts = nc ? (int)u16(f, ends + 2 * (uint32_t)(nc - 1)) + 1 : 0;
    if (npts <= 0 || f->npts + npts > NBTE_TTF_MAX_POINTS) return;
    uint32_t p = ends + 2 * (uint32_t)nc;
    p += 2 + u16(f, p);   /* instructions */
    int base = f->npts;
    uint8_t *fl = f->on + base;
    for (int i = 0; i < npts;) {
        uint8_t v = (uint8_t)u8(f, p++);
        int rep = v & 8 ? (int)u8(f, p++) : 0;
        for (int r = 0; r <= rep && i < npts; r++) fl[i++] = v;
    }
    int32_t v = 0;
    for (int i = 0; i < npts; i++) {
        uint8_t q = fl[i];
        if (q & 2) { int32_t d = (int32_t)u8(f, p++); v += q & 16 ? d : -d; }
        else if (!(q & 16)) { v += i16(f, p); p += 2; }
        f->px[base + i] = v;
    }
    v = 0;
    for (int i = 0; i < npts; i++) {
        uint8_t q = fl[i];
        if (q & 4) { int32_t d = (int32_t)u8(f, p++); v += q & 32 ? d : -d; }
        else if (!(q & 32)) { v += i16(f, p); p += 2; }
        f->py[base + i] = v;
    }
    for (int i = 0; i < npts; i++) {
        f->px[base + i] = sub_units(f, f->px[base + i] + dx);
        f->py[base + i] = -sub_units(f, f->py[base + i] + dy);
        fl[i] &= 1;
    }
    f->npts += npts;
    int first = 0;
    for (int c = 0; c < nc; c++) {
        int last = (int)u16(f, ends + 2 * (uint32_t)c);
        if (last >= npts || last < first) break;
        add_contour(f, base + first, last - first + 1);
        first = last + 1;
    }
}

/* ---- edges -> alpha bitmap in the cache ---- */

static int floor16(int32_t v) { return v >= 0 ? v / 16 : -((-v + 15) / 16); }

static NbteTtfSlot *render_glyph(NbteFont *f, int gid, int size) {
    unsigned h = ((unsigned)gid * 2654435761u ^ (unsigned)size * 40503u) % NBTE_TTF_SLOTS;
    NbteTtfSlot *s = &f->slots[h];
    if (s->used && s->gid == gid && s->size == size) return s;
    f->npts = f->nedges = 0;
    f->scale_num = size * 16;
    build_glyph(f, gid, 0, 0, 0);
    s->used = 1; s->gid = (uint16_t)gid; s->size = (uint16_t)size; s->w = s->h = 0; s->left = s->top = 0; s->off = 0;
    if (!f->nedges) return s;
    int32_t minx = f->edges[0].x0, maxx = minx, miny = f->edges[0].y0, maxy = f->edges[0].y1;
    for (int i = 0; i < f->nedges; i++) {
        NbteTtfEdge *e = &f->edges[i];
        if (e->x0 < minx) minx = e->x0; if (e->x1 < minx) minx = e->x1;
        if (e->x0 > maxx) maxx = e->x0; if (e->x1 > maxx) maxx = e->x1;
        if (e->y0 < miny) miny = e->y0; if (e->y1 > maxy) maxy = e->y1;
    }
    int ox = floor16(minx), oy = floor16(miny), w = floor16(maxx + 15) - ox, hgt = floor16(maxy + 15) - oy;
    if (w <= 0 || hgt <= 0 || w > 1024 || hgt > 1024) return s;
    uint32_t need = (uint32_t)(w * hgt), acc_bytes = (uint32_t)w * 2;
    if (need + acc_bytes > f->cache_size) return s;
    if (f->cache_used + need + acc_bytes > f->cache_size) {   /* full: start over */
        memset(f->slots, 0, sizeof f->slots);
        f->cache_used = 0;
        s->used = 1; s->gid = (uint16_t)gid; s->size = (uint16_t)size;
    }
    uint8_t *bm = f->cache + f->cache_used;
    uint8_t *accb = bm + need;   /* scratch after the bitmap, not kept */
    int32_t xs[128];
    for (int row = 0; row < hgt; row++) {
        memset(accb, 0, acc_bytes);
        for (int sr = 0; sr < 16; sr++) {
            int32_t yc2 = 2 * ((oy + row) * 16 + sr) + 1;   /* sample at the middle of the sub-row, doubled */
            int nx = 0;
            int32_t dirs[128];
            for (int i = 0; i < f->nedges && nx < 128; i++) {
                NbteTtfEdge *e = &f->edges[i];
                if (yc2 < 2 * e->y0 || yc2 >= 2 * e->y1) continue;
                int32_t x = e->x0 + (e->x1 - e->x0) * (yc2 - 2 * e->y0) / (2 * (e->y1 - e->y0)) - ox * 16;
                int j = nx++;
                while (j > 0 && xs[j - 1] > x) { xs[j] = xs[j - 1]; dirs[j] = dirs[j - 1]; j--; }
                xs[j] = x; dirs[j] = e->dir;
            }
            int wind = 0;
            for (int i = 0; i + 1 < nx; i++) {
                wind += dirs[i];
                if (!wind) continue;
                int32_t a = xs[i], b = xs[i + 1];
                if (a < 0) a = 0;
                if (b > w * 16) b = w * 16;
                if (b <= a) continue;
                int pa = a >> 4, pb = b >> 4;
                #define ACC_ADD(px_, v_) do { int q_ = (px_) * 2; unsigned t_ = accb[q_] | accb[q_ + 1] << 8; t_ += (v_); \
                    accb[q_] = (uint8_t)t_; accb[q_ + 1] = (uint8_t)(t_ >> 8); } while (0)
                if (pa == pb) ACC_ADD(pa, (unsigned)(b - a));
                else {
                    ACC_ADD(pa, (unsigned)(16 - (a & 15)));
                    for (int q = pa + 1; q < pb; q++) ACC_ADD(q, 16u);
                    if (pb < w) ACC_ADD(pb, (unsigned)(b & 15));
                }
                #undef ACC_ADD
            }
        }
        for (int x = 0; x < w; x++) {
            unsigned t = accb[2 * x] | accb[2 * x + 1] << 8;
            bm[row * w + x] = (uint8_t)(t > 255 ? 255 : t);
        }
    }
    s->off = f->cache_used;
    s->w = (uint16_t)w; s->h = (uint16_t)hgt; s->left = (int16_t)ox; s->top = (int16_t)oy;
    f->cache_used += need;
    return s;
}

int nbte_ttf_width(NbteFont *f, const char *utf8, int size) {
    int32_t pen = 0;   /* font units * size, rounded once at the end */
    while (*utf8) pen += advance_units(f, nbte_ttf_glyph(f, nbte_utf8_next(&utf8))) * size;
    return (pen + f->upem / 2) / f->upem;
}

int nbte_ttf_text(NbteCanvas *c, NbteFont *f, int x, int y, const char *utf8, int size, NbteColor color) {
    if (size < 1 || size > 400) return 0;
    unsigned ca = color & 255u;
    int32_t pen = 0;
    while (*utf8) {
        int gid = nbte_ttf_glyph(f, nbte_utf8_next(&utf8));
        int gx = x + (pen + f->upem / 2) / f->upem;
        NbteTtfSlot *s = render_glyph(f, gid, size);
        if (s->w) {
            const uint8_t *bm = f->cache + s->off;
            for (int r = 0; r < s->h; r++)
                for (int q = 0; q < s->w; q++) {
                    unsigned a = bm[r * s->w + q];
                    if (a) nbte_blend_pixel(c, gx + s->left + q, y + s->top + r, color | 255u, a * ca / 255u);
                }
        }
        pen += advance_units(f, gid) * size;
    }
    return (pen + f->upem / 2) / f->upem;
}
