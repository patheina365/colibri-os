/* Colibri OS -- the font engine.

   Reads real TrueType files (.ttf) from /system/fonts and draws their letters
   in any size, sharp on normal and on Retina screens. Every program can use
   every font there:

       int big = c_font("SourceSerif4-Bold", 32);
       c_text(&win, 20, 20, "Hello", big, c_theme.text);

   How a letter is made:
     1. Look up the letter's number in the font ("cmap")
     2. Read its outline: points joined by straight lines and curves ("glyf")
     3. Scale it to the size, cut the curves into short straight pieces
     4. For every pixel, work out exactly how much of it lies inside the
        outline ("coverage", 0..255) -- that gives soft, clean edges
   Letters are kept once made (cache), so each one is only drawn once. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "colibri.h"
#include "font.h"

/* --- Reading the file (TrueType numbers are big-endian) --------------------- */
typedef struct {
    char name[48];
    unsigned char *d;
    long size;
    int upem, glyphs, loca_long, hmetrics;
    int ascender, descender, line_gap;
    uint32_t loca, glyf, hmtx, cmap;            /* offsets of the tables; cmap = the chosen subtable */
    int cmap_format;
} TTF;

static unsigned u8(const TTF *f, uint32_t o) { return o < (uint32_t)f->size ? f->d[o] : 0; }
static unsigned u16(const TTF *f, uint32_t o) { return (u8(f, o) << 8) | u8(f, o + 1); }
static int s16(const TTF *f, uint32_t o) { return (int16_t)u16(f, o); }
static uint32_t u32(const TTF *f, uint32_t o) { return (u16(f, o) << 16) | u16(f, o + 2); }

static uint32_t table(const TTF *f, const char *tag) {
    int n = (int)u16(f, 4);
    for (int i = 0; i < n; i++) {
        uint32_t e = 12 + 16 * i;
        if (!memcmp(f->d + e, tag, 4)) return u32(f, e + 8);
    }
    return 0;
}

static int ttf_parse(TTF *f) {
    uint32_t head = table(f, "head"), hhea = table(f, "hhea"), maxp = table(f, "maxp"), cmap = table(f, "cmap");
    int best = -1;
    f->loca = table(f, "loca");
    f->glyf = table(f, "glyf");
    f->hmtx = table(f, "hmtx");
    if (!head || !hhea || !maxp || !cmap || !f->loca || !f->glyf || !f->hmtx) return -1;   /* not TrueType outlines */
    f->upem = (int)u16(f, head + 18);
    f->loca_long = s16(f, head + 50);
    f->glyphs = (int)u16(f, maxp + 4);
    f->ascender = s16(f, hhea + 4);
    f->descender = s16(f, hhea + 6);
    f->line_gap = s16(f, hhea + 8);
    f->hmetrics = (int)u16(f, hhea + 34);
    /* Character table: prefer full Unicode (format 12), else the basic one (format 4) */
    for (int i = 0, n = (int)u16(f, cmap + 2); i < n; i++) {
        uint32_t e = cmap + 4 + 8 * i, sub = cmap + u32(f, e + 4);
        int platform = (int)u16(f, e), enc = (int)u16(f, e + 2), format = (int)u16(f, sub);
        int score = format == 12 ? 3 : format == 4 && (platform == 3 || platform == 0) ? 2 : -1;
        (void)enc;
        if (score > best) { best = score; f->cmap = sub; f->cmap_format = format; }
    }
    return best > 0 && f->upem > 0 ? 0 : -1;
}

static int glyph_of(const TTF *f, int c) {
    uint32_t s = f->cmap;
    if (f->cmap_format == 12) {
        uint32_t n = u32(f, s + 12);
        for (uint32_t lo = 0, hi = n; lo < hi;) {
            uint32_t m = (lo + hi) / 2, g = s + 16 + 12 * m;
            if ((uint32_t)c < u32(f, g)) hi = m;
            else if ((uint32_t)c > u32(f, g + 4)) lo = m + 1;
            else return (int)(u32(f, g + 8) + (uint32_t)c - u32(f, g));
        }
        return 0;
    }
    if (f->cmap_format == 4 && c < 0x10000) {
        int segs = (int)u16(f, s + 6) / 2;
        uint32_t ends = s + 14, starts = ends + 2 * segs + 2, deltas = starts + 2 * segs, ranges = deltas + 2 * segs;
        for (int lo = 0, hi = segs; lo < hi;) {
            int m = (lo + hi) / 2;
            if (c > (int)u16(f, ends + 2 * m)) { lo = m + 1; continue; }
            if (c < (int)u16(f, starts + 2 * m)) { hi = m; continue; }
            {
                unsigned ro = u16(f, ranges + 2 * m);
                if (!ro) return (c + s16(f, deltas + 2 * m)) & 0xFFFF;
                unsigned g = u16(f, ranges + 2 * m + ro + 2 * (c - (int)u16(f, starts + 2 * m)));
                return g ? (int)((g + s16(f, deltas + 2 * m)) & 0xFFFF) : 0;
            }
        }
    }
    return 0;
}

static int advance_of(const TTF *f, int g) {
    if (g >= f->hmetrics) g = f->hmetrics - 1;
    return (int)u16(f, f->hmtx + 4 * g);
}

static uint32_t glyph_offset(const TTF *f, int g, uint32_t *len) {
    uint32_t a, b;
    if (g < 0 || g >= f->glyphs) { *len = 0; return 0; }
    if (f->loca_long) { a = u32(f, f->loca + 4 * g); b = u32(f, f->loca + 4 * g + 4); }
    else { a = u16(f, f->loca + 2 * g) * 2; b = u16(f, f->loca + 2 * g + 2) * 2; }
    *len = b > a ? b - a : 0;
    return f->glyf + a;
}

/* --- The outline, cut into straight pieces ----------------------------------- */
typedef struct { float x0, y0, x1, y1; } Line;
typedef struct {
    Line *l;
    int n, cap;
    float m[6];                     /* transform: x' = m0 x + m1 y + m4, y' = m2 x + m3 y + m5 */
    float scale;                    /* pixels per font unit (to choose how finely curves are cut) */
} Path;

static void path_line(Path *p, float x0, float y0, float x1, float y1) {
    if (p->n == p->cap) {
        int cap = p->cap ? p->cap * 2 : 256;
        Line *l = realloc(p->l, sizeof(Line) * cap);
        if (!l) return;
        p->l = l;
        p->cap = cap;
    }
    p->l[p->n++] = (Line){x0, y0, x1, y1};
}

static void tf(const Path *p, float x, float y, float *ox, float *oy) {
    *ox = p->m[0] * x + p->m[1] * y + p->m[4];
    *oy = p->m[2] * x + p->m[3] * y + p->m[5];
}

static void path_curve(Path *p, float x0, float y0, float cx, float cy, float x1, float y1) {
    /* quadratic curve: as many pieces as it is long (in pixels), at least 2 */
    float ax, ay, bx, by, ex, ey, px, py;
    int n;
    tf(p, x0, y0, &ax, &ay);
    tf(p, cx, cy, &bx, &by);
    tf(p, x1, y1, &ex, &ey);
    {
        float dx = ax - 2 * bx + ex, dy = ay - 2 * by + ey;
        float dd = dx * dx + dy * dy;
        n = 1 + (int)(dd > 0 ? 3 * sqrtf(sqrtf(dd)) : 0);
        if (n > 24) n = 24;
        if (n < 2) n = 2;
    }
    px = ax; py = ay;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / n, u = 1 - t;
        float qx = u * u * ax + 2 * u * t * bx + t * t * ex, qy = u * u * ay + 2 * u * t * by + t * t * ey;
        path_line(p, px, py, qx, qy);
        px = qx; py = qy;
    }
}

static void path_straight(Path *p, float x0, float y0, float x1, float y1) {
    float ax, ay, bx, by;
    tf(p, x0, y0, &ax, &ay);
    tf(p, x1, y1, &bx, &by);
    path_line(p, ax, ay, bx, by);
}

static void outline(const TTF *f, int g, Path *p, int depth) {
    uint32_t len, o = glyph_offset(f, g, &len);
    int contours;
    if (!len || depth > 6) return;
    contours = s16(f, o);
    if (contours >= 0) {
        /* simple glyph: end points, instructions (skipped), flags, x, y */
        uint32_t ends = o + 10, q;
        int npts = contours ? (int)u16(f, ends + 2 * (contours - 1)) + 1 : 0;
        unsigned char *flags;
        float *xs, *ys;
        if (npts <= 0 || npts > 20000) return;
        flags = malloc(npts);
        xs = malloc(sizeof(float) * npts);
        ys = malloc(sizeof(float) * npts);
        if (!flags || !xs || !ys) { free(flags); free(xs); free(ys); return; }
        q = ends + 2 * contours;
        q += 2 + u16(f, q);
        for (int i = 0; i < npts;) {
            unsigned fl = u8(f, q++), rep = 0;
            if (fl & 8) rep = u8(f, q++);
            for (unsigned r = 0; r <= rep && i < npts; r++) flags[i++] = (unsigned char)fl;
        }
        for (int i = 0, x = 0; i < npts; i++) {
            if (flags[i] & 2) { int d = (int)u8(f, q++); x += (flags[i] & 16) ? d : -d; }
            else if (!(flags[i] & 16)) { x += s16(f, q); q += 2; }
            xs[i] = (float)x;
        }
        for (int i = 0, y = 0; i < npts; i++) {
            if (flags[i] & 4) { int d = (int)u8(f, q++); y += (flags[i] & 32) ? d : -d; }
            else if (!(flags[i] & 32)) { y += s16(f, q); q += 2; }
            ys[i] = (float)y;
        }
        /* each contour: on-curve points are corners, off-curve points pull curves;
           between two off-curve points lies an invisible on-curve point */
        for (int c = 0, start = 0; c < contours; c++) {
            int end = (int)u16(f, ends + 2 * c), n = end - start + 1;
            float sx, sy, lx, ly;
            int first = -1;
            if (n < 2 || end >= npts) { start = end + 1; continue; }
            for (int i = 0; i < n; i++) if (flags[start + i] & 1) { first = i; break; }
            if (first < 0) {            /* only off-curve points: start in the middle of the first two */
                sx = (xs[start] + xs[start + 1]) / 2;
                sy = (ys[start] + ys[start + 1]) / 2;
                first = 0;
            } else {
                sx = xs[start + first];
                sy = ys[start + first];
            }
            lx = sx; ly = sy;
            for (int k = 1; k <= n; k++) {
                int i = start + (first + k) % n;
                if (flags[i] & 1) {
                    path_straight(p, lx, ly, xs[i], ys[i]);
                    lx = xs[i]; ly = ys[i];
                } else {
                    int j = start + (first + k + 1) % n;
                    float nx, ny;
                    if (k == n) { nx = sx; ny = sy; }
                    else if (flags[j] & 1) { nx = xs[j]; ny = ys[j]; k++; }
                    else { nx = (xs[i] + xs[j]) / 2; ny = (ys[i] + ys[j]) / 2; }
                    if (k > n) { nx = sx; ny = sy; }
                    path_curve(p, lx, ly, xs[i], ys[i], nx, ny);
                    lx = nx; ly = ny;
                }
            }
            if (lx != sx || ly != sy) path_straight(p, lx, ly, sx, sy);
            start = end + 1;
        }
        free(flags); free(xs); free(ys);
        return;
    }
    /* composite glyph: made of other glyphs, each moved (and maybe scaled) */
    {
        uint32_t q = o + 10;
        unsigned fl;
        do {
            float a = 1, b = 0, c = 0, d = 1, dx, dy, old[6];
            int sub;
            fl = u16(f, q);
            sub = (int)u16(f, q + 2);
            q += 4;
            if (fl & 1) { dx = (float)s16(f, q); dy = (float)s16(f, q + 2); q += 4; }
            else { dx = (float)(int8_t)u8(f, q); dy = (float)(int8_t)u8(f, q + 1); q += 2; }
            if (fl & 8) { a = d = s16(f, q) / 16384.0f; q += 2; }
            else if (fl & 0x40) { a = s16(f, q) / 16384.0f; d = s16(f, q + 2) / 16384.0f; q += 4; }
            else if (fl & 0x80) {
                a = s16(f, q) / 16384.0f; b = s16(f, q + 2) / 16384.0f;
                c = s16(f, q + 4) / 16384.0f; d = s16(f, q + 6) / 16384.0f; q += 8;
            }
            if (!(fl & 2)) dx = dy = 0;                /* point matching: rare, not supported */
            memcpy(old, p->m, sizeof(old));
            /* new = old * [a c dx; b d dy] */
            p->m[0] = old[0] * a + old[1] * b;
            p->m[1] = old[0] * c + old[1] * d;
            p->m[2] = old[2] * a + old[3] * b;
            p->m[3] = old[2] * c + old[3] * d;
            p->m[4] = old[0] * dx + old[1] * dy + old[4];
            p->m[5] = old[2] * dx + old[3] * dy + old[5];
            outline(f, sub, p, depth + 1);
            memcpy(p->m, old, sizeof(old));
        } while (fl & 0x20);
    }
}

/* --- Coverage: how much of each pixel is inside --------------------------------
   Every line adds its signed area to the pixels right of it; adding up along a
   row then gives exactly how much of each pixel is covered. */
static void raster_line(float *acc, int w, int h, Line l) {
    float x0 = l.x0, y0 = l.y0, x1 = l.x1, y1 = l.y1, dir = 1, dxdy, x;
    if (y0 == y1) return;
    if (y0 > y1) { float t; dir = -1; t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    dxdy = (x1 - x0) / (y1 - y0);
    x = x0;
    if (y0 < 0) { x -= y0 * dxdy; y0 = 0; }
    if (y1 > h) y1 = (float)h;
    for (int y = (int)y0; y < h && y < y1; y++) {
        float top = y > y0 ? (float)y : y0, bottom = y + 1 < y1 ? (float)(y + 1) : y1;
        float dy = bottom - top, xn = x + dxdy * dy, d = dy * dir;
        float xa = x < xn ? x : xn, xb = x < xn ? xn : x;
        float *row = acc + (long)y * (w + 2);
        int ia, ib;
        if (xa < 0) xa = 0;
        if (xb > w) xb = (float)w;
        ia = (int)xa;
        ib = (int)xb + ((float)(int)xb < xb);
        if (ib <= ia + 1) {
            float mid = (x + xn) * 0.5f - ia;
            row[ia] += d - d * mid;
            row[ia + 1] += d * mid;
        } else {
            float s = 1.0f / (xb - xa), fa = xa - ia, fb = xb - ib + 1;
            float a0 = 0.5f * s * (1 - fa) * (1 - fa), am = 0.5f * s * fb * fb;
            row[ia] += d * a0;
            if (ib == ia + 2) row[ia + 1] += d * (1 - a0 - am);
            else {
                float a1 = s * (1.5f - fa), a2;
                row[ia + 1] += d * (a1 - a0);
                for (int i = ia + 2; i < ib - 1; i++) row[i] += d * s;
                a2 = a1 + (ib - ia - 3) * s;
                row[ib - 1] += d * (1 - a2 - am);
            }
            row[ib] += d * am;
        }
        x = xn;
    }
}

/* --- Fonts in sizes, with their letters kept --------------------------------- */
#define MAX_FILES 48
#define MAX_FONTS 64
#define CACHE 512

typedef struct { int code; CGlyph g; } Slot;
typedef struct {
    int file, px, used, boost;          /* file, size in pixels, edge boost */
    int ascent, height;
    CGlyph ascii[128];
    char ascii_done[128];
    Slot *more;                         /* other characters: small hash table */
} SizedFont;

static TTF files[MAX_FILES];
static int file_count;
static SizedFont fonts_[MAX_FONTS];
static int fallback_file = -2;          /* DejaVuSans: has the symbols the others miss */

static int load_file(const char *name) {
    char path[160];
    FILE *fp;
    TTF *f;
    for (int i = 0; i < file_count; i++) if (!strcmp(files[i].name, name)) return files[i].d ? i : -1;
    if (file_count == MAX_FILES) return -1;
    f = &files[file_count];
    memset(f, 0, sizeof(*f));
    snprintf(f->name, sizeof(f->name), "%s", name);
    snprintf(path, sizeof(path), "/system/fonts/%s.ttf", name);
    if ((fp = fopen(path, "r"))) {
        fseek(fp, 0, SEEK_END);
        f->size = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        f->d = f->size > 12 ? malloc(f->size) : 0;
        if (f->d && (long)fread(f->d, 1, f->size, fp) != f->size) { free(f->d); f->d = 0; }
        fclose(fp);
        if (f->d && ttf_parse(f) < 0) { free(f->d); f->d = 0; }
    }
    file_count++;
    return f->d ? file_count - 1 : -1;
}

/* Below this many pixels a font may bring a simpler cut for small sizes:
   /system/fonts/small/<name>.ttf (fine details would only turn into specks) */
#define SMALL_CUT_PX 44

int c_font_px(const char *name, int px) {
    int file = -1, free_slot = -1;
    if (px < SMALL_CUT_PX && strlen(name) < 40) {
        char small[48];
        snprintf(small, sizeof(small), "small/%s", name);
        file = load_file(small);
    }
    if (file < 0) file = load_file(name);
    if (file < 0 || px < 4 || px > 400) return -1;
    for (int i = 0; i < MAX_FONTS; i++) {
        if (fonts_[i].used && fonts_[i].file == file && fonts_[i].px == px) return i;
        if (!fonts_[i].used && free_slot < 0 && i >= C_FONT_FIRST_FREE) free_slot = i;
    }
    if (free_slot < 0) return -1;
    return font_setup(free_slot, file, px) ? free_slot : -1;
}

int font_setup(int slot, int file, int px) {
    SizedFont *s = &fonts_[slot];
    TTF *f = &files[file];
    float sc = (float)px / f->upem;
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->file = file;
    s->px = px;
    s->ascent = (int)(f->ascender * sc + 0.5f);
    s->height = s->ascent + (int)(-f->descender * sc + 0.5f);
    return 1;
}

int font_setup_named(int slot, const char *name, int px) {
    int file = load_file(name);
    if (file < 0) return 0;
    return font_setup(slot, file, px);
}

void font_set_boost(int slot, int boost) { fonts_[slot].boost = boost; }
int font_ready(int slot) { return slot >= 0 && slot < MAX_FONTS && fonts_[slot].used; }
int font_ascent(int slot) { return fonts_[slot].ascent; }
int font_height(int slot) { return fonts_[slot].height; }

static void make_glyph(SizedFont *s, int code, CGlyph *out) {
    TTF *f = &files[s->file];
    int g = glyph_of(f, code);
    float sc;
    Path p;
    memset(out, 0, sizeof(*out));
    if (!g && code > 32) {                  /* not in this font: take it from the fallback */
        if (fallback_file == -2) fallback_file = load_file("DejaVuSans");
        if (fallback_file >= 0 && fallback_file != s->file && glyph_of(&files[fallback_file], code)) {
            f = &files[fallback_file];
            g = glyph_of(f, code);
        }
    }
    sc = (float)s->px / f->upem;
    out->adv = (int)(advance_of(f, g) * sc + 0.5f);
    {
        uint32_t len, o = glyph_offset(f, g, &len);
        int xmin, ymin, xmax, ymax, w, h;
        float *acc;
        if (!len) return;                   /* empty (space) */
        xmin = (int)floorf(s16(f, o + 2) * sc) - 1;
        ymin = (int)floorf(s16(f, o + 4) * sc) - 1;
        xmax = (int)ceilf(s16(f, o + 6) * sc) + 1;
        ymax = (int)ceilf(s16(f, o + 8) * sc) + 1;
        w = xmax - xmin;
        h = ymax - ymin;
        if (w <= 0 || h <= 0 || w > 1000 || h > 1000) return;
        memset(&p, 0, sizeof(p));
        p.m[0] = sc; p.m[3] = -sc;          /* y goes down on screen */
        p.m[4] = (float)-xmin; p.m[5] = (float)ymax;
        p.scale = sc;
        outline(f, g, &p, 0);
        acc = calloc((size_t)(w + 2) * h, sizeof(float));
        out->a = malloc((size_t)w * h);
        if (!acc || !out->a) { free(acc); free(out->a); out->a = 0; free(p.l); return; }
        for (int i = 0; i < p.n; i++) raster_line(acc, w, h, p.l[i]);
        for (int y = 0; y < h; y++) {
            float sum = 0;
            for (int x = 0; x < w; x++) {
                int v;
                sum += acc[(long)y * (w + 2) + x];
                v = (int)((sum < 0 ? -sum : sum) * 255 + 0.5f);
                if (v > 255) v = 255;
                if (s->boost) v += v * (255 - v) * s->boost / (255 * 100);   /* thin edges a bit stronger */
                out->a[y * w + x] = (unsigned char)(v > 255 ? 255 : v);
            }
        }
        free(acc);
        free(p.l);
        out->x0 = xmin;
        out->y0 = -ymax;
        out->w = w;
        out->h = h;
    }
}

const CGlyph *font_glyph(int slot, int code) {
    SizedFont *s = &fonts_[slot];
    if (code >= 0 && code < 128) {
        if (!s->ascii_done[code]) { make_glyph(s, code, &s->ascii[code]); s->ascii_done[code] = 1; }
        return &s->ascii[code];
    }
    if (!s->more && !(s->more = calloc(CACHE, sizeof(Slot)))) return &s->ascii['?'];
    for (int i = 0, k = (code * 2654435761u) % CACHE; i < CACHE; i++, k = (k + 1) % CACHE) {
        if (s->more[k].code == code) return &s->more[k].g;
        if (!s->more[k].code) {
            s->more[k].code = code;
            make_glyph(s, code, &s->more[k].g);
            return &s->more[k].g;
        }
    }
    return font_glyph(slot, '?');
}

/* --- Which fonts are there ----------------------------------------------------- */
/* The font's own full name (e.g. "Source Serif 4 Bold") from its "name" table */
int c_font_name(int font, char *out, int max) {
    TTF *f;
    uint32_t t;
    int best = -1;
    out[0] = 0;
    if (!font_ready(font) || max < 2) return 0;
    f = &files[fonts_[font].file];
    if (!(t = table(f, "name"))) return 0;
    for (int i = 0, n = (int)u16(f, t + 2); i < n; i++) {
        uint32_t e = t + 6 + 12 * i, str = t + u16(f, t + 4) + u16(f, e + 10);
        int platform = (int)u16(f, e), id = (int)u16(f, e + 6), len = (int)u16(f, e + 8), k = 0;
        int score = (id == 4 ? 2 : id == 1 ? 1 : 0) * 2 + (platform == 3);
        if (!score || score <= best) continue;
        best = score;
        if (platform == 3 || platform == 0)              /* UTF-16: keep the plain letters */
            for (int j = 0; j + 1 < len && k < max - 1; j += 2) { unsigned c = u16(f, str + j); out[k++] = c < 128 ? (char)c : '?'; }
        else
            for (int j = 0; j < len && k < max - 1; j++) out[k++] = (char)u8(f, str + j);
        out[k] = 0;
    }
    return (int)strlen(out);
}

int c_font_list(char names[][48], int max) {
    DIR *d = opendir("/system/fonts");
    struct dirent *e;
    int n = 0;
    if (!d) return 0;
    while ((e = readdir(d)) && n < max) {
        int l = (int)strlen(e->d_name);
        if (l < 5 || l > 50 || strcasecmp(e->d_name + l - 4, ".ttf")) continue;
        memcpy(names[n], e->d_name, l - 4);
        names[n][l - 4] = 0;
        n++;
    }
    closedir(d);
    /* sorted by name */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) {
            char t[48];
            memcpy(t, names[j], 48); memcpy(names[j], names[j - 1], 48); memcpy(names[j - 1], t, 48);
        }
    return n;
}
