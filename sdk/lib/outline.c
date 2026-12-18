/* Colibri SDK -- the letters of a font that lies in memory, as paths: TrueType and
   OpenType files, and the kinds that PDF files carry inside them (bare CFF and
   Type 1). For the fonts of the system itself there is c_font, which is faster.

   CFF and Type 1 describe a letter as a small program (a "charstring"): numbers go on
   a stack, orders take them and draw. The two dialects are read by charstring2 and
   charstring1 below. Nothing in the file is trusted: every step counts against a limit. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "ttf.h"
#include "glyphs.h"

typedef struct { const unsigned char *d; size_t n; } Bytes;
typedef struct { size_t base, data; int count, off; } Index;        /* a CFF list of byte strings */
typedef struct { Index subrs; float width, nominal; } Private;
typedef struct { char name[32]; int at, n; } Type1Glyph;

struct COutline {
    int kind;
    TTF t;                              /* the TrueType part (also of an OpenType file with CFF) */
    Bytes d;                            /* CFF: its part of the file. Type 1: the decrypted part */
    float matrix[6];
    /* CFF */
    Index strings, gsubrs, chars;
    Private *priv;
    int privs;
    unsigned short *charset;            /* glyph -> its name's number, or CID */
    unsigned char *select;              /* glyph -> which private part (CID fonts) */
    int codes[256];                     /* the font's own encoding: byte -> glyph */
    /* Type 1 */
    Type1Glyph *glyph;
    int glyphs, skip;
    Bytes *subr;
    int subrs;
    unsigned char *own;
    char code_names[256][32];
};

/* --- CFF: lists and dictionaries --------------------------------------------------- */
static unsigned b8(const Bytes *d, size_t o) { return o < d->n ? d->d[o] : 0; }
static unsigned b16(const Bytes *d, size_t o) { return b8(d, o) << 8 | b8(d, o + 1); }
static size_t off_(const Bytes *d, size_t o, int size) { size_t v = 0; while (size--) v = v << 8 | b8(d, o++); return v; }

static size_t index_read(const Bytes *d, size_t at, Index *x) {            /* -> what comes after it */
    memset(x, 0, sizeof(*x));
    x->count = (int)b16(d, at);
    if (!x->count) return at + 2;
    x->off = (int)b8(d, at + 2);
    if (x->off < 1 || x->off > 4) { x->count = 0; return at + 2; }
    x->base = at + 3;
    x->data = x->base + (size_t)(x->count + 1) * (size_t)x->off - 1;
    if (x->data > d->n) { x->count = 0; return at + 2; }
    return x->data + off_(d, x->base + (size_t)x->count * (size_t)x->off, x->off);
}
static Bytes index_get(const Bytes *d, const Index *x, int i) {
    Bytes r = {d->d, 0};
    size_t a, b;
    if (i < 0 || i >= x->count) return r;
    a = x->data + off_(d, x->base + (size_t)i * (size_t)x->off, x->off);
    b = x->data + off_(d, x->base + (size_t)(i + 1) * (size_t)x->off, x->off);
    if (a > b || b > d->n) return r;
    r.d = d->d + a;
    r.n = b - a;
    return r;
}

/* the numbers of one entry of a dictionary -> how many (0 = it is not there) */
static int dict_get(Bytes d, int op, float *v, int max) {
    float s[48];
    int n = 0;
    size_t i = 0;
    while (i < d.n) {
        int b = d.d[i++];
        if (b <= 21) {
            int o = b == 12 ? 1200 + (int)b8(&d, i++) : b;
            if (o == op) { if (n > max) n = max; memcpy(v, s, (size_t)n * sizeof(float)); return n; }
            n = 0;
        } else {
            float x = 0;
            if (b == 28) { x = (short)b16(&d, i); i += 2; }
            else if (b == 29) { x = (float)(int)(b16(&d, i) << 16 | b16(&d, i + 2)); i += 4; }
            else if (b == 30) {                                 /* a decimal number, half a byte per character */
                char t[40];
                int k = 0, end = 0;
                while (!end && i < d.n && k < 36)
                    for (int h = 0, c = d.d[i++]; h < 2 && !end; h++, c <<= 4) {
                        int q = c >> 4 & 15;
                        if (q < 10) t[k++] = (char)('0' + q); else if (q == 10) t[k++] = '.'; else if (q == 11) t[k++] = 'E'; else if (q == 12) { t[k++] = 'E'; t[k++] = '-'; }
                        else if (q == 14) t[k++] = '-'; else end = 1;
                    }
                t[k] = 0;
                x = strtof(t, 0);
            } else if (b >= 32 && b <= 246) x = (float)(b - 139);
            else if (b >= 247 && b <= 250) x = (float)((b - 247) * 256 + (int)b8(&d, i++) + 108);
            else if (b >= 251 && b <= 254) x = (float)(-(b - 251) * 256 - (int)b8(&d, i++) - 108);
            if (n < 48) s[n++] = x;
        }
    }
    return 0;
}

static void private_read(COutline *o, Bytes dict, Private *p) {
    float v[2], s;
    Bytes priv;
    if (dict_get(dict, 18, v, 2) < 2 || v[0] < 0 || v[1] < 0 || (size_t)v[1] > o->d.n || (size_t)v[0] > o->d.n - (size_t)v[1]) return;
    priv.d = o->d.d + (size_t)v[1];
    priv.n = (size_t)v[0];
    dict_get(priv, 20, &p->width, 1);
    dict_get(priv, 21, &p->nominal, 1);
    if (dict_get(priv, 19, &s, 1) && s > 0) index_read(&o->d, (size_t)v[1] + (size_t)s, &p->subrs);
}

static int cff_open(COutline *o) {
    Index names, tops, fonts;
    Bytes top;
    const Bytes *d = &o->d;
    float v[6];
    size_t at;
    int n;
    if (d->n < 8 || d->d[0] != 1) return -1;
    at = index_read(d, d->d[2], &names);
    at = index_read(d, at, &tops);
    at = index_read(d, at, &o->strings);
    index_read(d, at, &o->gsubrs);
    top = index_get(d, &tops, 0);
    if (!dict_get(top, 17, v, 1) || v[0] <= 0) return -1;
    index_read(d, (size_t)v[0], &o->chars);
    n = o->chars.count;
    if (!n) return -1;
    if (dict_get(top, 1207, v, 6) == 6 && v[0] != 0) memcpy(o->matrix, v, sizeof(v));
    o->charset = calloc((size_t)n, 2);
    if (!o->charset) return -1;
    o->kind = dict_get(top, 1230, v, 3) ? C_OUTLINE_CFF_CID : C_OUTLINE_CFF;
    if (!dict_get(top, 15, v, 1)) v[0] = 0;
    if (v[0] <= 2) for (int i = 0; i < n; i++) o->charset[i] = (unsigned short)i;           /* (2 special lists of expert fonts: not known here) */
    else {
        int format = (int)b8(d, (size_t)v[0]), g = 1;
        at = (size_t)v[0] + 1;
        while (g < n && at < d->n) {
            unsigned first = b16(d, at), left = 0;
            at += 2;
            if (format == 1) left = b8(d, at++);
            if (format == 2) { left = b16(d, at); at += 2; }
            for (unsigned k = 0; k <= left && g < n; k++) o->charset[g++] = (unsigned short)(first + k);
        }
    }
    if (o->kind == C_OUTLINE_CFF_CID) {
        o->select = calloc((size_t)n, 1);
        if (!o->select || !dict_get(top, 1236, v, 1) || v[0] <= 0) return -1;
        index_read(d, (size_t)v[0], &fonts);
        o->privs = fonts.count > 256 ? 256 : fonts.count;
        o->priv = calloc((size_t)o->privs + 1, sizeof(Private));
        if (!o->priv) return -1;
        for (int i = 0; i < o->privs; i++) private_read(o, index_get(d, &fonts, i), &o->priv[i]);
        if (!dict_get(top, 1207, v, 6) && o->privs) {                                       /* the scale may stand in the parts */
            float w[6];
            if (dict_get(index_get(d, &fonts, 0), 1207, w, 6) == 6 && w[0] != 0) memcpy(o->matrix, w, sizeof(w));
        }
        if (dict_get(top, 1237, v, 1) && v[0] > 0) {
            at = (size_t)v[0];
            if (b8(d, at) == 0) for (int i = 0; i < n; i++) o->select[i] = (unsigned char)b8(d, at + 1 + (size_t)i);
            else if (b8(d, at) == 3) {
                int ranges = (int)b16(d, at + 1);
                for (int r = 0; r < ranges; r++) {
                    size_t e = at + 3 + (size_t)r * 3;
                    for (unsigned g = b16(d, e), end = b16(d, e + 3); g < end && (int)g < n; g++) o->select[g] = (unsigned char)b8(d, e + 2);
                }
            }
        }
        return 0;
    }
    o->privs = 1;
    o->priv = calloc(1, sizeof(Private));
    if (!o->priv) return -1;
    private_read(o, top, &o->priv[0]);
    if (dict_get(top, 16, v, 1) && v[0] > 1) {
        int format;
        at = (size_t)v[0];
        format = (int)b8(d, at) & 127;
        n = (int)b8(d, at + 1);
        at += 2;
        if (format == 0) for (int i = 0; i < n; i++) o->codes[b8(d, at + (size_t)i)] = i + 1;
        else for (int i = 0, g = 1; i < n; i++) for (unsigned k = 0, f = b8(d, at + 2 * (size_t)i), l = b8(d, at + 2 * (size_t)i + 1); k <= l; k++) if (f + k < 256) o->codes[f + k] = g++;
    } else for (int i = 0; i < 256; i++) if (glyph_standard[i]) { const char *s = glyph_name(glyph_standard[i]); int g = s ? c_outline_named(o, s) : -1; if (g > 0) o->codes[i] = g; }
    return 0;
}

/* --- Charstrings -------------------------------------------------------------------------- */
typedef struct {
    const COutline *o;
    CPath *p;
    CMatrix m;
    float s[64];
    int n, hints, open, steps, first;
    float x, y, width;
    const Private *priv;
    float ps[8]; int pn;                /* Type 1: numbers given back by "other" routines */
    int flex, flexn; float fx[16];
} Run;

static void go(Run *r, float dx, float dy) {
    float a, b;
    r->x += dx; r->y += dy;
    if (r->flex) { if (r->flexn < 14) { r->fx[r->flexn++] = r->x; r->fx[r->flexn++] = r->y; } return; }
    if (r->open) c_path_close(r->p);
    r->open = 1;
    c_matrix_point(r->m, r->x, r->y, &a, &b);
    c_path_move(r->p, a, b);
}
static void line(Run *r, float dx, float dy) {
    float a, b;
    r->x += dx; r->y += dy;
    c_matrix_point(r->m, r->x, r->y, &a, &b);
    c_path_line(r->p, a, b);
}
static void curve(Run *r, float a, float b, float c, float d, float e, float f) {
    float v[6];
    c_matrix_point(r->m, r->x + a, r->y + b, &v[0], &v[1]);
    c_matrix_point(r->m, r->x + a + c, r->y + b + d, &v[2], &v[3]);
    r->x += a + c + e; r->y += b + d + f;
    c_matrix_point(r->m, r->x, r->y, &v[4], &v[5]);
    c_path_curve(r->p, v[0], v[1], v[2], v[3], v[4], v[5]);
}

static int glyph_run(const COutline *o, int g, CPath *p, CMatrix m, float *width, int depth);
static int standard_glyph(const COutline *o, int code) {
    const char *s = code >= 0 && code < 256 && glyph_standard[code] ? glyph_name(glyph_standard[code]) : 0;
    return s ? c_outline_named(o, s) : -1;
}
static void accented(Run *r, int base, int accent, float dx, float dy, int depth) {      /* a letter made of two */
    CMatrix a = {1, 0, 0, 1, dx, dy};
    int g = standard_glyph(r->o, base), h = standard_glyph(r->o, accent);
    if (depth > 3) return;
    if (g >= 0) glyph_run(r->o, g, r->p, r->m, 0, depth + 1);
    if (h >= 0) glyph_run(r->o, h, r->p, c_matrix_mul(a, r->m), 0, depth + 1);
}

/* 1 = the letter is finished */
static int charstring2(Run *r, Bytes d, int depth) {
    size_t i = 0;
    float *s = r->s;
    if (depth > 10) return 1;
#define WIDTH(odd) do { if (r->first) { if (odd) { r->width = r->priv->nominal + s[0]; memmove(s, s + 1, (size_t)--r->n * sizeof(float)); } r->first = 0; } } while (0)
    while (i < d.n) {
        int b = d.d[i++];
        if (++r->steps > 100000) return 1;
        if (b >= 32 || b == 28) {
            float v;
            if (b == 28) { v = (short)b16(&d, i); i += 2; }
            else if (b <= 246) v = (float)(b - 139);
            else if (b <= 250) v = (float)((b - 247) * 256 + (int)b8(&d, i++) + 108);
            else if (b <= 254) v = (float)(-(b - 251) * 256 - (int)b8(&d, i++) - 108);
            else { v = (float)((int)(b16(&d, i) << 16 | b16(&d, i + 2)) / 65536.0); i += 4; }
            if (r->n < 64) s[r->n++] = v;
            continue;
        }
        switch (b) {
        case 1: case 3: case 18: case 23: WIDTH(r->n & 1); r->hints += r->n / 2; r->n = 0; break;
        case 19: case 20: WIDTH(r->n & 1); r->hints += r->n / 2; r->n = 0; i += (size_t)(r->hints + 7) / 8; break;
        case 21: WIDTH(r->n > 2); if (r->n >= 2) go(r, s[r->n - 2], s[r->n - 1]); r->n = 0; break;
        case 22: WIDTH(r->n > 1); if (r->n) go(r, s[r->n - 1], 0); r->n = 0; break;
        case 4: WIDTH(r->n > 1); if (r->n) go(r, 0, s[r->n - 1]); r->n = 0; break;
        case 5: for (int k = 0; k + 1 < r->n; k += 2) line(r, s[k], s[k + 1]); r->n = 0; break;
        case 6: case 7: for (int k = 0, h = b == 6; k < r->n; k++, h = !h) line(r, h ? s[k] : 0, h ? 0 : s[k]); r->n = 0; break;
        case 8: for (int k = 0; k + 5 < r->n; k += 6) curve(r, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]); r->n = 0; break;
        case 24: { int k = 0; for (; k + 7 < r->n; k += 6) curve(r, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]); if (k + 1 < r->n) line(r, s[k], s[k + 1]); r->n = 0; break; }
        case 25: { int k = 0; for (; k + 7 < r->n; k += 2) line(r, s[k], s[k + 1]); if (k + 5 < r->n) curve(r, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]); r->n = 0; break; }
        case 26: { int k = r->n & 1; float dx = k ? s[0] : 0; for (; k + 3 < r->n; k += 4, dx = 0) curve(r, dx, s[k], s[k + 1], s[k + 2], 0, s[k + 3]); r->n = 0; break; }
        case 27: { int k = r->n & 1; float dy = k ? s[0] : 0; for (; k + 3 < r->n; k += 4, dy = 0) curve(r, s[k], dy, s[k + 1], s[k + 2], s[k + 3], 0); r->n = 0; break; }
        case 30: case 31:
            for (int k = 0, h = b == 31; k + 3 < r->n; k += 4, h = !h) {
                float last = r->n - k == 5 ? s[k + 4] : 0;
                if (h) curve(r, s[k], 0, s[k + 1], s[k + 2], last, s[k + 3]); else curve(r, 0, s[k], s[k + 1], s[k + 2], s[k + 3], last);
            }
            r->n = 0;
            break;
        case 10: case 29: {
            const Index *x = b == 10 ? &r->priv->subrs : &r->o->gsubrs;
            int bias = x->count < 1240 ? 107 : x->count < 33900 ? 1131 : 32768;
            if (r->n && charstring2(r, index_get(&r->o->d, x, (int)s[--r->n] + bias), depth + 1)) return 1;
            break;
        }
        case 11: return 0;
        case 14:
            WIDTH(r->n == 1 || r->n == 5);
            if (r->n >= 4) accented(r, (int)s[r->n - 2], (int)s[r->n - 1], s[r->n - 4], s[r->n - 3], depth);
            return 1;
        case 12: {
            int e = (int)b8(&d, i++);
            if (e == 34 && r->n >= 7) { curve(r, s[0], 0, s[1], s[2], s[3], 0); curve(r, s[4], 0, s[5], -s[2], s[6], 0); }
            else if (e == 35 && r->n >= 12) { curve(r, s[0], s[1], s[2], s[3], s[4], s[5]); curve(r, s[6], s[7], s[8], s[9], s[10], s[11]); }
            else if (e == 36 && r->n >= 9) { curve(r, s[0], s[1], s[2], s[3], s[4], 0); curve(r, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7])); }
            else if (e == 37 && r->n >= 11) {
                float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
                curve(r, s[0], s[1], s[2], s[3], s[4], s[5]);
                if (fabsf(dx) > fabsf(dy)) curve(r, s[6], s[7], s[8], s[9], s[10], -dy); else curve(r, s[6], s[7], s[8], s[9], -dx, s[10]);
            }
            r->n = 0;
            break;
        }
        default: r->n = 0;
        }
    }
    return 0;
#undef WIDTH
}

static int charstring1(Run *r, Bytes d, int depth) {
    size_t i = 0;
    float *s = r->s;
    if (depth > 10) return 1;
    while (i < d.n) {
        int b = d.d[i++];
        if (++r->steps > 100000) return 1;
        if (b >= 32) {
            float v;
            if (b <= 246) v = (float)(b - 139);
            else if (b <= 250) v = (float)((b - 247) * 256 + (int)b8(&d, i++) + 108);
            else if (b <= 254) v = (float)(-(b - 251) * 256 - (int)b8(&d, i++) - 108);
            else { v = (float)(int)(b16(&d, i) << 16 | b16(&d, i + 2)); i += 4; }
            if (r->n < 64) s[r->n++] = v;
            continue;
        }
#define NEED(k) if (r->n < (k)) { r->n = 0; break; }
        switch (b) {
        case 4: NEED(1) go(r, 0, s[r->n - 1]); r->n = 0; break;
        case 5: NEED(2) line(r, s[0], s[1]); r->n = 0; break;
        case 6: NEED(1) line(r, s[0], 0); r->n = 0; break;
        case 7: NEED(1) line(r, 0, s[0]); r->n = 0; break;
        case 8: NEED(6) curve(r, s[0], s[1], s[2], s[3], s[4], s[5]); r->n = 0; break;
        case 9: if (r->open) c_path_close(r->p); r->open = 0; r->n = 0; break;
        case 10: {
            int k;
            NEED(1)
            k = (int)s[--r->n];
            if (k >= 0 && k < r->o->subrs && charstring1(r, r->o->subr[k], depth + 1)) return 1;
            break;
        }
        case 11: return 0;
        case 13: NEED(2) r->x = s[0]; r->y = 0; r->width = s[1]; r->n = 0; break;
        case 14: return 1;
        case 21: NEED(2) go(r, s[r->n - 2], s[r->n - 1]); r->n = 0; break;
        case 22: NEED(1) go(r, s[r->n - 1], 0); r->n = 0; break;
        case 30: NEED(4) curve(r, 0, s[0], s[1], s[2], s[3], 0); r->n = 0; break;
        case 31: NEED(4) curve(r, s[0], 0, s[1], s[2], 0, s[3]); r->n = 0; break;
        case 12: {
            int e = (int)b8(&d, i++);
            if (e == 6) { NEED(5) accented(r, (int)s[3], (int)s[4], s[1] + r->x - s[0], s[2], depth); return 1; }
            if (e == 7) { NEED(4) r->x = s[0]; r->y = s[1]; r->width = s[2]; r->n = 0; }
            else if (e == 12) { NEED(2) r->n--; s[r->n - 1] = s[r->n] ? s[r->n - 1] / s[r->n] : 0; }
            else if (e == 16) {                                     /* "other" routines: bends (flex) and hints */
                int what, k;
                NEED(2)
                what = (int)s[--r->n];
                k = (int)s[--r->n];
                if (k < 0 || k > r->n) k = r->n;
                r->pn = 0;
                for (int q = 0; q < k && q < 8; q++) r->ps[r->pn++] = s[r->n - 1 - q];      /* pop gives them back, the first one first */
                r->n -= k;
                if (what == 1) { r->flex = 1; r->flexn = 0; }
                else if (what == 0 && r->flex) {
                    float *f = r->fx;
                    r->flex = 0;
                    if (r->flexn == 14) {
                        float v[12];
                        for (int q = 0; q < 6; q++) c_matrix_point(r->m, f[2 + 2 * q], f[3 + 2 * q], &v[2 * q], &v[2 * q + 1]);
                        c_path_curve(r->p, v[0], v[1], v[2], v[3], v[4], v[5]);
                        c_path_curve(r->p, v[6], v[7], v[8], v[9], v[10], v[11]);
                        r->x = f[12]; r->y = f[13];
                    }
                    r->pn = 2; r->ps[0] = r->y; r->ps[1] = r->x;        /* (given back as x, y for setcurrentpoint) */
                } else if (what == 3) { r->pn = 1; r->ps[0] = 3; }
            }
            else if (e == 17) { if (r->n < 64) s[r->n++] = r->pn ? r->ps[--r->pn] : 0; }
            else r->n = 0;
            break;
        }
        default: r->n = 0;
        }
#undef NEED
    }
    return 0;
}

static int glyph_run(const COutline *o, int g, CPath *p, CMatrix m, float *width, int depth) {
    Run r;
    memset(&r, 0, sizeof(r));
    r.o = o;
    r.p = p;
    r.m = m;
    if (o->kind == C_OUTLINE_TYPE1) {
        Bytes b;
        if (g < 0 || g >= o->glyphs) return -1;
        b.d = o->d.d + o->glyph[g].at;
        b.n = (size_t)o->glyph[g].n;
        charstring1(&r, b, depth);
    } else {
        int k = o->select && g >= 0 && g < o->chars.count ? o->select[g] : 0;
        if (g < 0 || g >= o->chars.count || k >= o->privs) return -1;
        r.priv = &o->priv[k];
        r.first = 1;
        r.width = r.priv->width;
        charstring2(&r, index_get(&o->d, &o->chars, g), depth);
    }
    if (r.open) c_path_close(p);
    if (width) *width = r.width;
    return 0;
}

/* --- Type 1: text, then an encrypted part ---------------------------------------------------- */
static void decrypt(unsigned char *d, size_t n, unsigned key) {
    unsigned r = key;
    for (size_t i = 0; i < n; i++) { unsigned c = d[i]; d[i] = (unsigned char)(c ^ r >> 8); r = (c + r) * 52845 + 22719 & 0xFFFF; }
}
static int hex_(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static const char *find(const char *s, const char *end, const char *what) {
    size_t l = strlen(what);
    for (; s + l <= end; s++) if (*s == *what && !memcmp(s, what, l)) return s;
    return 0;
}
static const char *space(const char *s, const char *end) { while (s < end && (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t')) s++; return s; }

/* the font's bytes into d (n + 1 bytes): a .pfb file is in parts with a small head each. -> how many */
static size_t type1_join(const unsigned char *in, size_t n, unsigned char *d) {
    size_t k = 0;
    if (n > 6 && in[0] == 0x80) {
        for (size_t i = 0; i + 6 <= n && in[i] == 0x80 && in[i + 1] != 3;) {
            size_t l = in[i + 2] | (size_t)in[i + 3] << 8 | (size_t)in[i + 4] << 16 | (size_t)in[i + 5] << 24;
            if (l > n - i - 6) l = n - i - 6;
            memcpy(d + k, in + i + 6, l);
            k += l;
            i += 6 + l;
        }
    } else { memcpy(d, in, n); k = n; }
    return k;
}

/* the open part, s up to p ("eexec"): scale and encoding */
static void type1_head(COutline *o, const char *s, const char *p) {
    const char *q = find(s, p, "/FontMatrix"), *t;
    if (q && (q = find(q, p, "["))) {
        char *r = (char *)q + 1;
        float v[6];
        int i;
        for (i = 0; i < 6; i++) { char *was = r; v[i] = strtof(r, &r); if (r == was) break; }
        if (i == 6 && v[0] != 0) memcpy(o->matrix, v, sizeof(v));
    }
    q = find(s, p, "/Encoding");
    t = q ? find(q, p, "def") : 0;
    if (q && t && find(q, t, "StandardEncoding")) { for (int i = 0; i < 256; i++) if (glyph_standard[i] && glyph_name(glyph_standard[i])) snprintf(o->code_names[i], 32, "%s", glyph_name(glyph_standard[i])); }
    else if (q)
        for (q = find(q, p, "dup "); q && q < p; q = find(q + 4, p, "dup ")) {
            char *r;
            long c = strtol(q + 4, &r, 10);
            const char *name = space(r, p);
            int l = 0;
            if (c < 0 || c > 255 || name >= p || *name != '/') { if (find(s, q, "readonly def")) break; continue; }
            while (name + 1 + l < p && l < 31 && !strchr(" \r\n\t/", name[1 + l])) { o->code_names[c][l] = name[1 + l]; l++; }
            o->code_names[c][l] = 0;
        }
}

/* the encrypted part written as hexadecimal text: into bytes, in place. -> how many */
static size_t type1_unhex(unsigned char *e, size_t en) {
    size_t w = 0;
    int half = -1;
    for (size_t i = 0; i < en; i++) {
        int h = hex_(e[i]);
        if (h < 0) continue;
        if (half < 0) half = h; else { e[w++] = (unsigned char)(half << 4 | h); half = -1; }
    }
    return w;
}

/* /Subrs: "dup i length RD bytes" each, decrypted in place */
static void type1_subrs(COutline *o, const char *s, const char *end, int lenIV) {
    char *p = (char *)find(s, end, "/Subrs");
    if (!p) return;
    int count = atoi(p + 6);
    const char *stop = find(s, end, "/CharStrings"), *q;
    if (count > 0 && count < 100000 && (o->subr = calloc((size_t)count, sizeof(Bytes)))) {
        o->subrs = count;
        for (q = find(p, end, "dup "); q && (!stop || q < stop); q = find(q, end, "dup ")) {
            char *r;
            long i = strtol(q + 4, &r, 10), l = strtol(r, &r, 10);
            r = (char *)space(r, end);
            while (r < end && *r != ' ') r++;                   /* "RD" or "-|" */
            r++;
            if (i < 0 || i >= count || l < lenIV || l > end - r) { q += 4; continue; }
            decrypt((unsigned char *)r, (size_t)l, 4330);
            o->subr[i].d = (unsigned char *)r + lenIV;
            o->subr[i].n = (size_t)(l - lenIV);
            q = r + l;
        }
    }
}

static int name_end(int c) { return strchr(" \r\n\t/{", c) != 0; }      /* (0 too) */

/* /CharStrings, from p on: "/name length RD bytes" each, decrypted in place */
static void type1_glyphs(COutline *o, const char *p, const char *end, int lenIV) {
    int cap = 0;
    const char *q = p + 12;
    while ((q = find(q, end, "/"))) {
        const char *name = q + 1, *r = name;
        char *t;
        long l;
        while (r < end && !name_end(*r)) r++;
        if (r >= end) break;
        l = strtol(r, &t, 10);
        if (t == r) { q = r; continue; }
        t = (char *)space(t, end);
        while (t < end && *t != ' ') t++;
        t++;
        if (l < lenIV || l > end - t) { q = r; continue; }
        if (o->glyphs == cap) {
            Type1Glyph *g = cap > 60000 ? 0 : realloc(o->glyph, (size_t)(cap = cap * 2 + 64) * sizeof(Type1Glyph));
            if (!g) break;
            o->glyph = g;
        }
        decrypt((unsigned char *)t, (size_t)l, 4330);
        snprintf(o->glyph[o->glyphs].name, 32, "%.*s", (int)(r - name > 31 ? 31 : r - name), name);
        o->glyph[o->glyphs].at = (int)((unsigned char *)t - o->d.d) + lenIV;
        o->glyph[o->glyphs++].n = (int)l - lenIV;
        q = t + l;
    }
}

static int type1_open(COutline *o, const unsigned char *in, size_t n) {
    unsigned char *d = malloc(n + 1), *e;
    char *s, *end, *p;
    size_t k, en;
    int lenIV = 4;
    if (!d) return -1;
    o->own = d;
    k = type1_join(in, n, d);
    d[k] = 0;
    s = (char *)d;
    end = s + k;
    if (!(p = (char *)find(s, end, "eexec"))) return -1;
    type1_head(o, s, p);
    e = (unsigned char *)p + 5;
    while ((char *)e < end && (*e == ' ' || *e == '\t' || *e == '\r' || *e == '\n')) e++;
    en = (size_t)((unsigned char *)end - e);
    if (en < 8) return -1;
    if (hex_(e[0]) >= 0 && hex_(e[1]) >= 0 && hex_(e[2]) >= 0 && hex_(e[3]) >= 0) en = type1_unhex(e, en);      /* written as hexadecimal text */
    decrypt(e, en, 55665);
    o->d.d = e;
    o->d.n = en;
    s = (char *)e;
    end = s + en;
    if ((p = (char *)find(s, end, "/lenIV"))) lenIV = atoi(p + 6);
    if (lenIV < 0 || lenIV > 16) lenIV = 0;
    type1_subrs(o, s, end, lenIV);
    p = (char *)find(s, end, "/CharStrings");
    if (!p) return -1;
    type1_glyphs(o, p, end, lenIV);
    if (!o->glyphs) return -1;
    o->kind = C_OUTLINE_TYPE1;
    for (int i = 0; i < 256; i++) { o->codes[i] = o->code_names[i][0] ? c_outline_named(o, o->code_names[i]) : -1; }
    return 0;
}

/* --- The public part ---------------------------------------------------------------------------- */
COutline *c_outline_open(const void *data, size_t n) {
    const unsigned char *d = data;
    COutline *o = calloc(1, sizeof(*o));
    int bad = -1;
    if (!o || n < 12) { free(o); return 0; }
    o->matrix[0] = o->matrix[3] = 0.001f;
    o->t.d = (unsigned char *)d;
    o->t.size = (long)(n > 0x7FFFFFFF ? 0x7FFFFFFF : n);
    if (!memcmp(d, "\0\1\0\0", 4) || !memcmp(d, "true", 4) || !memcmp(d, "OTTO", 4) || !memcmp(d, "ttcf", 4)) {
        uint32_t cff;
        if (!memcmp(d, "ttcf", 4)) {                            /* several fonts in one file: the first */
            uint32_t at = ttf_u32(&o->t, 12);
            if (at >= n) { free(o); return 0; }
            o->t.first = at;
        }
        cff = ttf_table(&o->t, "CFF ");
        bad = ttf_parse(&o->t, 1);
        if (cff && cff < n) {
            o->d.d = d + cff;
            o->d.n = n - cff;
            bad = cff_open(o);
        } else if (!bad) { o->kind = C_OUTLINE_TRUETYPE; bad = o->t.glyf && o->t.loca ? 0 : -1; }
    } else if (d[0] == 1 && d[1] < 4 && d[2] >= 4 && d[2] < 64) { o->d.d = d; o->d.n = n; bad = cff_open(o); }
    else if (d[0] == 0x80 || d[0] == '%') bad = type1_open(o, d, n);
    if (bad) { c_outline_free(o); return 0; }
    return o;
}
void c_outline_free(COutline *o) {
    if (!o) return;
    free(o->priv); free(o->charset); free(o->select); free(o->glyph); free(o->subr); free(o->own);
    free(o);
}
int c_outline_kind(const COutline *o) { return o->kind; }
int c_outline_count(const COutline *o) { return o->kind == C_OUTLINE_TRUETYPE ? o->t.glyphs : o->kind == C_OUTLINE_TYPE1 ? o->glyphs : o->chars.count; }
int c_outline_code(const COutline *o, int code) { return code >= 0 && code < 256 ? o->codes[code] : -1; }

static int same_name(Bytes b, const char *name) { return b.n == strlen(name) && !memcmp(b.d, name, b.n); }
int c_outline_named(const COutline *o, const char *name) {
    if (o->kind == C_OUTLINE_TYPE1) { for (int i = 0; i < o->glyphs; i++) if (!strcmp(o->glyph[i].name, name)) return i; return -1; }
    if (o->kind == C_OUTLINE_TRUETYPE) {
        uint32_t post = ttf_table(&o->t, "post"), p;
        int n, k = 0;
        if (!post || ttf_u32(&o->t, post) != 0x20000) return -1;
        n = (int)ttf_u16(&o->t, post + 32);
        p = post + 34 + 2 * (uint32_t)n;
        for (; p < (uint32_t)o->t.size; k++) {                  /* the list of names; which glyph uses number 258 + k? */
            uint32_t l = ttf_u8(&o->t, p);
            if (l == strlen(name) && p + 1 + l <= (uint32_t)o->t.size && !memcmp(o->t.d + p + 1, name, l)) {
                for (int g = 0; g < n; g++) if ((int)ttf_u16(&o->t, post + 34 + 2 * (uint32_t)g) == 258 + k) return g;
                return -1;
            }
            p += 1 + l;
        }
        return -1;
    }
    for (int g = 0; g < o->chars.count && o->kind != C_OUTLINE_CFF_CID; g++) {
        int id = o->charset[g];
        if (id < 229 ? !strcmp(glyph_cff_names[id], name) : id >= 391 && same_name(index_get(&o->d, &o->strings, id - 391), name)) return g;
    }
    return -1;
}
int c_outline_cid(const COutline *o, int cid) {
    if (o->kind != C_OUTLINE_CFF_CID) return cid;
    if (cid < o->chars.count && o->charset[cid] == cid) return cid;
    for (int g = 0; g < o->chars.count; g++) if (o->charset[g] == cid) return g;
    return 0;
}
int c_outline_char(const COutline *o, int unicode) {
    const char *s;
    int g;
    if (o->t.cmap) return ttf_glyph(&o->t, unicode);
    s = glyph_name(unicode);
    g = s ? c_outline_named(o, s) : -1;
    return g < 0 ? 0 : g;
}
int c_outline_mapped(const COutline *o, int platform, int encoding, int code) { return ttf_map_get(&o->t, ttf_map(&o->t, platform, encoding), (uint32_t)code); }

float c_outline_advance(const COutline *o, int g) {
    float w = 0;
    CPath p = {0};
    if (o->t.hmtx && o->t.upem) return (float)ttf_advance(&o->t, g) / o->t.upem;
    if (o->kind == C_OUTLINE_TRUETYPE || glyph_run(o, g, &p, c_matrix_none, &w, 0) < 0) w = 0;
    c_path_free(&p);
    return w * o->matrix[0];
}
int c_outline_glyph(const COutline *o, int g, CPath *p, CMatrix m) {
    if (o->kind == C_OUTLINE_TRUETYPE) {
        CMatrix em = {1.0f / o->t.upem, 0, 0, 1.0f / o->t.upem, 0, 0};
        ttf_outline(&o->t, g, p, c_matrix_mul(em, m), 0);
        return g >= 0 && g < o->t.glyphs ? 0 : -1;
    } else {
        CMatrix em = {o->matrix[0], o->matrix[1], o->matrix[2], o->matrix[3], o->matrix[4], o->matrix[5]};
        return glyph_run(o, g, p, c_matrix_mul(em, m), 0, 0);
    }
}
void c_outline_lines(const COutline *o, float *up, float *down) {
    *up = o->t.upem && o->t.ascender ? (float)o->t.ascender / o->t.upem : 0.8f;
    *down = o->t.upem && o->t.descender ? (float)o->t.descender / o->t.upem : -0.2f;
}

/* --- Its names (ttf.c) ------------------------------------------------------------------------------ */
int c_outline_name(const COutline *o, int which, char *out, int max) { return o->t.d ? ttf_name(&o->t, which, out, max) : (max > 0 ? (out[0] = 0) : 0); }
