/* Colibri SDK -- TrueType files: which letter has which number ("cmap"), and the
   outline of a letter ("glyf"): points joined by straight lines and curves. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ttf.h"

const char *c_fonts_folder = "/system/fonts";

unsigned char *ttf_file(const char *name, size_t most, size_t *n) {
    char path[300];
    snprintf(path, sizeof(path), "%s/%s.ttf", c_fonts_folder, name);
    return c_file_load(path, most, n, 0);
}

uint32_t ttf_table(const TTF *f, const char *tag) {
    int n = (int)ttf_u16(f, f->first + 4);
    for (int i = 0; i < n; i++) {
        uint32_t e = f->first + 12 + 16 * i;
        if (e + 16 > (uint32_t)f->size) break;
        if (!memcmp(f->d + e, tag, 4)) return ttf_u32(f, e + 8);
    }
    return 0;
}

int ttf_parse(TTF *f, int part) {
    uint32_t head = ttf_table(f, "head"), hhea = ttf_table(f, "hhea"), maxp = ttf_table(f, "maxp"), cmap = ttf_table(f, "cmap");
    int best = -1;
    f->loca = ttf_table(f, "loca");
    f->glyf = ttf_table(f, "glyf");
    f->hmtx = ttf_table(f, "hmtx");
    if (!head || !maxp || ((!hhea || !cmap || !f->loca || !f->glyf || !f->hmtx) && !part)) return -1;   /* not TrueType outlines */
    f->upem = (int)ttf_u16(f, head + 18);
    f->loca_long = ttf_s16(f, head + 50);
    f->glyphs = (int)ttf_u16(f, maxp + 4);
    if (hhea) {
        f->ascender = ttf_s16(f, hhea + 4);
        f->descender = ttf_s16(f, hhea + 6);
        f->line_gap = ttf_s16(f, hhea + 8);
        f->hmetrics = (int)ttf_u16(f, hhea + 34);
    }
    /* Character table: prefer full Unicode (format 12), else the basic one (format 4) */
    for (int i = 0, n = cmap ? (int)ttf_u16(f, cmap + 2) : 0; i < n; i++) {
        uint32_t e = cmap + 4 + 8 * i, sub = cmap + ttf_u32(f, e + 4);
        int platform = (int)ttf_u16(f, e), format = (int)ttf_u16(f, sub);
        int score = format == 12 ? 3 : format == 4 && (platform == 3 || platform == 0) ? 2 : -1;
        if (score > best) { best = score; f->cmap = sub; f->cmap_format = format; }
    }
    return (best > 0 || part) && f->upem > 0 ? 0 : -1;
}

uint32_t ttf_map(const TTF *f, int platform, int encoding) {
    uint32_t cmap = ttf_table(f, "cmap");
    for (int i = 0, n = cmap ? (int)ttf_u16(f, cmap + 2) : 0; i < n; i++) {
        uint32_t e = cmap + 4 + 8 * i;
        if ((int)ttf_u16(f, e) == platform && (encoding < 0 || (int)ttf_u16(f, e + 2) == encoding)) return cmap + ttf_u32(f, e + 4);
    }
    return 0;
}

int ttf_map_get(const TTF *f, uint32_t s, uint32_t c) {
    int format = s ? (int)ttf_u16(f, s) : -1;
    if (format == 0) return c < 256 ? (int)ttf_u8(f, s + 6 + c) : 0;
    if (format == 6) { uint32_t first = ttf_u16(f, s + 6), n = ttf_u16(f, s + 8); return c >= first && c - first < n ? (int)ttf_u16(f, s + 10 + 2 * (c - first)) : 0; }
    if (format == 12) {
        uint32_t n = ttf_u32(f, s + 12);
        for (uint32_t lo = 0, hi = n; lo < hi;) {
            uint32_t m = lo + (hi - lo) / 2, g = s + 16 + 12 * m;
            if (c < ttf_u32(f, g)) hi = m;
            else if (c > ttf_u32(f, g + 4)) lo = m + 1;
            else return (int)(ttf_u32(f, g + 8) + c - ttf_u32(f, g));
        }
        return 0;
    }
    if (format == 4 && c < 0x10000) {
        int segs = (int)ttf_u16(f, s + 6) / 2;
        uint32_t ends = s + 14, starts = ends + 2 * segs + 2, deltas = starts + 2 * segs, ranges = deltas + 2 * segs;
        for (int lo = 0, hi = segs; lo < hi;) {
            int m = (lo + hi) / 2;
            unsigned ro, g;
            if (c > ttf_u16(f, ends + 2 * m)) { lo = m + 1; continue; }
            if (c < ttf_u16(f, starts + 2 * m)) { hi = m; continue; }
            ro = ttf_u16(f, ranges + 2 * m);
            if (!ro) return (int)((c + (unsigned)ttf_s16(f, deltas + 2 * m)) & 0xFFFF);
            g = ttf_u16(f, ranges + 2 * m + ro + 2 * (c - ttf_u16(f, starts + 2 * m)));
            return g ? (int)((g + (unsigned)ttf_s16(f, deltas + 2 * m)) & 0xFFFF) : 0;
        }
    }
    return 0;
}

int ttf_glyph(const TTF *f, int c) { return ttf_map_get(f, f->cmap, (uint32_t)c); }

int ttf_advance(const TTF *f, int g) {
    if (g >= f->hmetrics) g = f->hmetrics - 1;
    if (g < 0 || !f->hmtx) return 0;
    return (int)ttf_u16(f, f->hmtx + 4 * g);
}

uint32_t ttf_offset(const TTF *f, int g, uint32_t *len) {
    uint32_t a, b;
    if (g < 0 || g >= f->glyphs || !f->loca || !f->glyf) { *len = 0; return 0; }
    if (f->loca_long) { a = ttf_u32(f, f->loca + 4 * g); b = ttf_u32(f, f->loca + 4 * g + 4); }
    else { a = ttf_u16(f, f->loca + 2 * g) * 2; b = ttf_u16(f, f->loca + 2 * g + 2) * 2; }
    *len = b > a ? b - a : 0;
    return f->glyf + a;
}

/* --- The outline ------------------------------------------------------------------ */
static void to(CPath *p, CMatrix m, float x, float y) { float a, b; c_matrix_point(m, x, y, &a, &b); c_path_line(p, a, b); }
static void pull(CPath *p, CMatrix m, float cx, float cy, float x, float y) {
    float a, b, c, d;
    c_matrix_point(m, cx, cy, &a, &b);
    c_matrix_point(m, x, y, &c, &d);
    c_path_quad(p, a, b, c, d);
}

void ttf_outline(const TTF *f, int g, CPath *p, CMatrix m, int depth) {
    uint32_t len, o = ttf_offset(f, g, &len);
    int contours;
    static int left;                                /* a damaged font could build a letter out of millions of others */
    if (!depth) left = 400;
    if (!len || depth > 4 || --left < 0) return;
    contours = ttf_s16(f, o);
    if (contours >= 0) {
        /* simple glyph: end points, instructions (skipped), flags, x, y */
        uint32_t ends = o + 10, q;
        int npts = contours ? (int)ttf_u16(f, ends + 2 * (contours - 1)) + 1 : 0;
        unsigned char *flags;
        float *xs, *ys;
        if (npts <= 0 || npts > 20000 || p->ops > 200000) return;
        flags = malloc(npts);
        xs = malloc(sizeof(float) * npts);
        ys = malloc(sizeof(float) * npts);
        if (!flags || !xs || !ys) { free(flags); free(xs); free(ys); return; }
        q = ends + 2 * contours;
        q += 2 + ttf_u16(f, q);
        for (int i = 0; i < npts;) {
            unsigned fl = ttf_u8(f, q++), rep = 0;
            if (fl & 8) rep = ttf_u8(f, q++);
            for (unsigned r = 0; r <= rep && i < npts; r++) flags[i++] = (unsigned char)fl;
        }
        for (int i = 0, x = 0; i < npts; i++) {
            if (flags[i] & 2) { int d = (int)ttf_u8(f, q++); x += (flags[i] & 16) ? d : -d; }
            else if (!(flags[i] & 16)) { x += ttf_s16(f, q); q += 2; }
            xs[i] = (float)x;
        }
        for (int i = 0, y = 0; i < npts; i++) {
            if (flags[i] & 4) { int d = (int)ttf_u8(f, q++); y += (flags[i] & 32) ? d : -d; }
            else if (!(flags[i] & 32)) { y += ttf_s16(f, q); q += 2; }
            ys[i] = (float)y;
        }
        /* each contour: on-curve points are corners, off-curve points pull curves;
           between two off-curve points lies an invisible on-curve point */
        for (int c = 0, start = 0; c < contours; c++) {
            int end = (int)ttf_u16(f, ends + 2 * c), n = end - start + 1;
            float sx, sy;
            int first = -1;
            if (end < start - 1 || end >= npts) break;          /* damaged: the parts must follow each other */
            if (n < 2) { start = end + 1; continue; }
            for (int i = 0; i < n; i++) if (flags[start + i] & 1) { first = i; break; }
            if (first < 0) {            /* only off-curve points: start in the middle of the first two */
                sx = (xs[start] + xs[start + 1]) / 2;
                sy = (ys[start] + ys[start + 1]) / 2;
                first = 0;
            } else {
                sx = xs[start + first];
                sy = ys[start + first];
            }
            { float a, b; c_matrix_point(m, sx, sy, &a, &b); c_path_move(p, a, b); }
            for (int k = 1; k <= n; k++) {
                int i = start + (first + k) % n;
                if (flags[i] & 1) {
                    to(p, m, xs[i], ys[i]);
                } else {
                    int j = start + (first + k + 1) % n;
                    float nx, ny;
                    if (k == n) { nx = sx; ny = sy; }
                    else if (flags[j] & 1) { nx = xs[j]; ny = ys[j]; k++; }
                    else { nx = (xs[i] + xs[j]) / 2; ny = (ys[i] + ys[j]) / 2; }
                    if (k > n) { nx = sx; ny = sy; }
                    pull(p, m, xs[i], ys[i], nx, ny);
                }
            }
            c_path_close(p);
            start = end + 1;
        }
        free(flags); free(xs); free(ys);
        return;
    }
    /* composite glyph: made of other glyphs, each moved (and maybe scaled) */
    {
        uint32_t q = o + 10;
        unsigned fl;
        int parts = 0;
        do {
            float a = 1, b = 0, c = 0, d = 1, dx, dy;
            int sub;
            fl = ttf_u16(f, q);
            sub = (int)ttf_u16(f, q + 2);
            q += 4;
            if (fl & 1) { dx = (float)ttf_s16(f, q); dy = (float)ttf_s16(f, q + 2); q += 4; }
            else { dx = (float)(int8_t)ttf_u8(f, q); dy = (float)(int8_t)ttf_u8(f, q + 1); q += 2; }
            if (fl & 8) { a = d = ttf_s16(f, q) / 16384.0f; q += 2; }
            else if (fl & 0x40) { a = ttf_s16(f, q) / 16384.0f; d = ttf_s16(f, q + 2) / 16384.0f; q += 4; }
            else if (fl & 0x80) {
                a = ttf_s16(f, q) / 16384.0f; b = ttf_s16(f, q + 2) / 16384.0f;
                c = ttf_s16(f, q + 4) / 16384.0f; d = ttf_s16(f, q + 6) / 16384.0f; q += 8;
            }
            if (!(fl & 2)) dx = dy = 0;                /* point matching: rare, not supported */
            { CMatrix part = {a, b, c, d, dx, dy}; ttf_outline(f, sub, p, c_matrix_mul(part, m), depth + 1); }
        } while (fl & 0x20 && q < (uint32_t)f->size && ++parts < 24);
    }
}

/* One of its names ("name" table): 1 family, 2 style, 4 full name, 5 version. The best one: Windows in
   English, then Mac, then Unicode. UTF-8 in out -> its length, 0 = none */
int ttf_name(const TTF *t, int which, char *out, int max) {
    uint32_t at = ttf_table(t, "name"), strings;
    int count, best = -1, best_score = 0, k = 0;
    if (max <= 0) return 0;
    out[0] = 0;
    if (!at) return 0;
    count = (int)ttf_u16(t, at + 2);
    strings = at + ttf_u16(t, at + 4);
    for (int i = 0; i < count && i < 1000; i++) {
        uint32_t r = at + 6 + (uint32_t)i * 12;
        unsigned platform = ttf_u16(t, r), lang = ttf_u16(t, r + 4), id = ttf_u16(t, r + 6);
        int score = id != (unsigned)which ? 0 : platform == 3 ? (lang == 0x409 ? 4 : 3) : platform == 1 ? 2 : platform == 0 ? 1 : 0;
        if (score > best_score) { best_score = score; best = i; }
    }
    if (best >= 0) {
        uint32_t r = at + 6 + (uint32_t)best * 12, len = ttf_u16(t, r + 8), off = strings + ttf_u16(t, r + 10);
        if (ttf_u16(t, r) == 1) for (uint32_t i = 0; i < len && k < max - 4; i++) { unsigned c = ttf_u8(t, off + i); k += c_utf8_encode(out + k, c < 128 ? (int)c : '?'); }
        else for (uint32_t i = 0; i + 1 < len && k < max - 4; i += 2) { unsigned c = ttf_u16(t, off + i); if (c >= 0xD800 && c < 0xE000) c = 0xFFFD; k += c_utf8_encode(out + k, c ? (int)c : ' '); }
        out[k] = 0;
    }
    return k;
}
