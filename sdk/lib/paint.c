/* Colibri SDK -- painting: shapes of lines and curves with smooth edges, thick
   lines, see-through colours, colour runs, pictures turned and squeezed any way,
   and drawing only inside a shape. Everything is in real pixels of the window (or
   canvas) it draws on, after a matrix (CMatrix) if one is given.

   How a shape is filled: its curves are cut into short lines; raster.c works out
   how much of each pixel is inside; that much of the colour goes there. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <strings.h>
#include "colibri.h"
#include "raster.h"

/* --- Colours as text ------------------------------------------------------------------------------- */
int c_color_hex(const char *s, uint32_t *c) {
    const char *h = *s == '#' ? s + 1 : s;
    int n = 0, v[8];
    for (; n < 8; n++) {
        int d = h[n] >= '0' && h[n] <= '9' ? h[n] - '0' : (h[n] | 32) >= 'a' && (h[n] | 32) <= 'f' ? (h[n] | 32) - 'a' + 10 : -1;
        if (d < 0) break;
        v[n] = d;
    }
    if ((h[n] >= '0' && h[n] <= '9') || ((h[n] | 32) >= 'a' && (h[n] | 32) <= 'f')) return 0;      /* (more than 8) */
    if (n == 3 || n == 4) *c = C_RGBA(v[0] * 17, v[1] * 17, v[2] * 17, n == 4 ? v[3] * 17 : 255);
    else if (n == 6 || n == 8) *c = C_RGBA(v[0] * 16 + v[1], v[2] * 16 + v[3], v[4] * 16 + v[5], n == 8 ? v[6] * 16 + v[7] : 255);
    else return 0;
    return (int)(h - s) + n;
}

/* CSS colours: "#hex", "rgb(10, 20, 30)", "rgba(10 20 30 / 50%)", "hsl(120 50% 40%)", the 148 names, the
   system colours, "transparent". 1 = it is one (*c), 0 = not */
static const struct { const char *name; uint32_t rgb; } named_colors[] = {
    {"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"blue", 0x0000ff},
    {"yellow", 0xffff00}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xc0c0c0}, {"maroon", 0x800000},
    {"purple", 0x800080}, {"fuchsia", 0xff00ff}, {"magenta", 0xff00ff}, {"lime", 0x00ff00}, {"olive", 0x808000},
    {"navy", 0x000080}, {"teal", 0x008080}, {"aqua", 0x00ffff}, {"cyan", 0x00ffff}, {"orange", 0xffa500},
    {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff},
    {"beige", 0xf5f5dc}, {"bisque", 0xffe4c4}, {"blanchedalmond", 0xffebcd}, {"blueviolet", 0x8a2be2},
    {"brown", 0xa52a2a}, {"burlywood", 0xdeb887}, {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00},
    {"chocolate", 0xd2691e}, {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed}, {"cornsilk", 0xfff8dc},
    {"crimson", 0xdc143c}, {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
    {"darkgray", 0xa9a9a9}, {"darkgrey", 0xa9a9a9}, {"darkgreen", 0x006400}, {"darkkhaki", 0xbdb76b},
    {"darkmagenta", 0x8b008b}, {"darkolivegreen", 0x556b2f}, {"darkorange", 0xff8c00}, {"darkorchid", 0x9932cc},
    {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f}, {"darkslateblue", 0x483d8b},
    {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f}, {"darkturquoise", 0x00ced1},
    {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493}, {"deepskyblue", 0x00bfff}, {"dimgray", 0x696969},
    {"dimgrey", 0x696969}, {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222}, {"floralwhite", 0xfffaf0},
    {"forestgreen", 0x228b22}, {"gainsboro", 0xdcdcdc}, {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700},
    {"goldenrod", 0xdaa520}, {"greenyellow", 0xadff2f}, {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4},
    {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082}, {"ivory", 0xfffff0}, {"khaki", 0xf0e68c},
    {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5}, {"lawngreen", 0x7cfc00}, {"lemonchiffon", 0xfffacd},
    {"lightblue", 0xadd8e6}, {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff},
    {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3},
    {"lightgreen", 0x90ee90}, {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a}, {"lightseagreen", 0x20b2aa},
    {"lightskyblue", 0x87cefa}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0}, {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6},
    {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd}, {"mediumorchid", 0xba55d3},
    {"mediumpurple", 0x9370db}, {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc}, {"mediumvioletred", 0xc71585},
    {"midnightblue", 0x191970}, {"mintcream", 0xf5fffa}, {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5},
    {"navajowhite", 0xffdead}, {"oldlace", 0xfdf5e6}, {"olivedrab", 0x6b8e23}, {"orangered", 0xff4500},
    {"orchid", 0xda70d6}, {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98}, {"paleturquoise", 0xafeeee},
    {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9}, {"peru", 0xcd853f},
    {"pink", 0xffc0cb}, {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6}, {"rebeccapurple", 0x663399},
    {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1}, {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072},
    {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57}, {"seashell", 0xfff5ee}, {"sienna", 0xa0522d},
    {"skyblue", 0x87ceeb}, {"slateblue", 0x6a5acd}, {"slategray", 0x708090}, {"slategrey", 0x708090},
    {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4}, {"tan", 0xd2b48c},
    {"thistle", 0xd8bfd8}, {"tomato", 0xff6347}, {"turquoise", 0x40e0d0}, {"violet", 0xee82ee},
    {"wheat", 0xf5deb3}, {"whitesmoke", 0xf5f5f5}, {"yellowgreen", 0x9acd32},
    /* system colours */
    {"canvas", 0xffffff}, {"canvastext", 0x000000}, {"linktext", 0x0000ee}, {"buttonface", 0xefefef},
    {"buttontext", 0x000000}, {"field", 0xffffff}, {"fieldtext", 0x000000}, {"graytext", 0x6d6d6d},
    {"highlight", 0xb5d5ff}, {"window", 0xffffff}, {"windowtext", 0x000000},
};


static int color_numbers(const char *s, float *v, int *pct, int max) {      /* "10, 20, 30" or "10 20 30 / 50%" */
    int n = 0;
    const char *e = s + strlen(s);
    while (*s && *s != ')' && n < max) {
        const char *after;
        float f;
        while (*s && (isspace((unsigned char)*s) || *s == ',' || *s == '/')) s++;
        if (!*s || *s == ')') break;
        f = (float)c_number_read(s, e, &after);
        if (after == s) { if (!strncasecmp(s, "none", 4)) { f = 0; after = s + 4; } else return n; }
        s = after;
        pct[n] = 0;
        if (*s == '%') { pct[n] = 1; s++; }
        else if (!strncasecmp(s, "deg", 3)) s += 3;
        else if (!strncasecmp(s, "turn", 4)) { f *= 360; s += 4; }
        else if (!strncasecmp(s, "rad", 3)) { f *= 57.29578f; s += 3; }
        v[n++] = isfinite(f) ? f : 0;
    }
    return n;
}
static float hue_part(float p, float q, float t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.f / 6) return p + (q - p) * 6 * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6;
    return p;
}
static int to255(float f) { return !(f > 0) ? 0 : f > 255 ? 255 : (int)(f + 0.5f); }

int c_color_css(const char *s, uint32_t *c) {
    char word[32];
    int n = 0;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '#') return c_color_hex(s, c) > 0;
    if (!strncasecmp(s, "rgb", 3) || !strncasecmp(s, "hsl", 3)) {
        const char *p = strchr(s, '(');
        float v[4], a;
        int pct[4], k;
        if (!p || (k = color_numbers(p + 1, v, pct, 4)) < 3) return 0;
        a = k >= 4 ? (pct[3] ? v[3] / 100 : v[3]) : 1;
        if (s[0] == 'r' || s[0] == 'R') {
            for (int i = 0; i < 3; i++) if (pct[i]) v[i] *= 2.55f;
            *c = C_RGBA(to255(v[0]), to255(v[1]), to255(v[2]), to255(a * 255));
        } else {
            float h = (float)fmod(v[0], 360) / 360, sat = v[1] / 100, l = v[2] / 100, r, g, b;
            if (h < 0) h += 1;
            if (sat == 0) r = g = b = l;
            else {
                float q = l < 0.5f ? l * (1 + sat) : l + sat - l * sat, pp = 2 * l - q;
                r = hue_part(pp, q, h + 1.f / 3); g = hue_part(pp, q, h); b = hue_part(pp, q, h - 1.f / 3);
            }
            *c = C_RGBA(to255(r * 255), to255(g * 255), to255(b * 255), to255(a * 255));
        }
        return 1;
    }
    if (!strncasecmp(s, "transparent", 11)) { *c = 0; return 1; }
    while (isalpha((unsigned char)s[n]) && n < 31) { word[n] = (char)tolower((unsigned char)s[n]); n++; }
    word[n] = 0;
    for (size_t i = 0; i < sizeof(named_colors) / sizeof(named_colors[0]); i++)
        if (!strcmp(named_colors[i].name, word)) { *c = 0xFF000000u | named_colors[i].rgb; return 1; }
    return 0;
}

static float tame(float v) { return v > -1e7f && v < 1e7f ? v : v >= 1e7f ? 1e7f : v <= -1e7f ? -1e7f : 0; }    /* (a damaged file: not a number, endless ...) */

/* --- Matrices --------------------------------------------------------------------- */
const CMatrix c_matrix_none = {1, 0, 0, 1, 0, 0};
CMatrix c_matrix_mul(CMatrix m, CMatrix n) {                /* first m, then n */
    CMatrix r = {m.a * n.a + m.b * n.c, m.a * n.b + m.b * n.d, m.c * n.a + m.d * n.c, m.c * n.b + m.d * n.d,
                 m.e * n.a + m.f * n.c + n.e, m.e * n.b + m.f * n.d + n.f};
    return r;
}
int c_matrix_invert(CMatrix m, CMatrix *out) {
    double det = (double)m.a * m.d - (double)m.b * m.c;
    if (!(fabs(det) > 1e-12) || isinf(det)) return 0;
    out->a = (float)(m.d / det);
    out->b = (float)(-m.b / det);
    out->c = (float)(-m.c / det);
    out->d = (float)(m.a / det);
    out->e = (float)(((double)m.c * m.f - (double)m.d * m.e) / det);
    out->f = (float)(((double)m.b * m.e - (double)m.a * m.f) / det);
    return 1;
}
void c_matrix_point(CMatrix m, float x, float y, float *ox, float *oy) {
    *ox = tame(m.a * x + m.c * y + m.e);
    *oy = tame(m.b * x + m.d * y + m.f);
}
float c_matrix_scale(CMatrix m) { return sqrtf(fabsf(m.a * m.d - m.b * m.c)); }

/* --- Paths ---------------------------------------------------------------------------- */
enum { MOVE, LINE, CURVE, CLOSE };
#define PATH_MOST 4000000


static void add(CPath *p, int op, const float *xy, int n) {
    if (p->ops >= PATH_MOST) return;
    if (p->ops == p->op_cap) {
        int cap = p->op_cap * 2 + 64;
        unsigned char *o = realloc(p->op, (size_t)cap);
        if (!o) return;
        p->op = o;
        p->op_cap = cap;
    }
    if (p->n + n > p->cap) {
        int cap = p->cap * 2 + 256;
        float *f = realloc(p->xy, (size_t)cap * sizeof(float));
        if (!f) return;
        p->xy = f;
        p->cap = cap;
    }
    p->op[p->ops++] = (unsigned char)op;
    for (int i = 0; i < n; i++) p->xy[p->n++] = tame(xy[i]);
}
void c_path_move(CPath *p, float x, float y) { float v[2] = {x, y}; add(p, MOVE, v, 2); p->sx = p->x = tame(x); p->sy = p->y = tame(y); }
void c_path_line(CPath *p, float x, float y) {
    float v[2] = {x, y};
    if (!p->ops) { c_path_move(p, x, y); return; }
    if (p->op[p->ops - 1] == CLOSE) c_path_move(p, p->sx, p->sy);
    add(p, LINE, v, 2);
    p->x = tame(x); p->y = tame(y);
}
void c_path_curve(CPath *p, float x1, float y1, float x2, float y2, float x3, float y3) {
    float v[6] = {x1, y1, x2, y2, x3, y3};
    if (!p->ops) c_path_move(p, x1, y1);
    if (p->op[p->ops - 1] == CLOSE) c_path_move(p, p->sx, p->sy);
    add(p, CURVE, v, 6);
    p->x = tame(x3); p->y = tame(y3);
}
void c_path_quad(CPath *p, float x1, float y1, float x2, float y2) {        /* one pull point, as in TrueType */
    c_path_curve(p, p->x + (x1 - p->x) * 2 / 3, p->y + (y1 - p->y) * 2 / 3, x2 + (x1 - x2) * 2 / 3, y2 + (y1 - y2) * 2 / 3, x2, y2);
}
void c_path_close(CPath *p) {
    if (!p->ops || p->op[p->ops - 1] == CLOSE) return;
    add(p, CLOSE, 0, 0);
    p->x = p->sx; p->y = p->sy;
}
void c_path_rect(CPath *p, float x, float y, float w, float h) {
    c_path_move(p, x, y);
    c_path_line(p, x + w, y);
    c_path_line(p, x + w, y + h);
    c_path_line(p, x, y + h);
    c_path_close(p);
}
void c_path_circle(CPath *p, float cx, float cy, float rx, float ry) {
    float k = 0.5522848f, kx = rx * k, ky = ry * k;
    c_path_move(p, cx + rx, cy);
    c_path_curve(p, cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    c_path_curve(p, cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    c_path_curve(p, cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    c_path_curve(p, cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    c_path_close(p);
}
void c_path_add(CPath *p, const CPath *q, CMatrix m) {
    const float *v = q->xy;
    for (int i = 0; i < q->ops; i++) {
        float t[6];
        int n = q->op[i] == CURVE ? 3 : q->op[i] == CLOSE ? 0 : 1;
        for (int k = 0; k < n; k++, v += 2) c_matrix_point(m, v[0], v[1], &t[2 * k], &t[2 * k + 1]);
        if (q->op[i] == MOVE) c_path_move(p, t[0], t[1]);
        else if (q->op[i] == LINE) c_path_line(p, t[0], t[1]);
        else if (q->op[i] == CURVE) c_path_curve(p, t[0], t[1], t[2], t[3], t[4], t[5]);
        else c_path_close(p);
    }
}
void c_path_clear(CPath *p) { p->n = p->ops = 0; p->x = p->y = p->sx = p->sy = 0; }
void c_path_free(CPath *p) { free(p->op); free(p->xy); memset(p, 0, sizeof(*p)); }
int c_path_box(const CPath *p, CMatrix m, float *x0, float *y0, float *x1, float *y1) {
    *x0 = *y0 = 1e30f; *x1 = *y1 = -1e30f;
    for (int i = 0; i + 1 < p->n; i += 2) {
        float x, y;
        c_matrix_point(m, p->xy[i], p->xy[i + 1], &x, &y);
        if (x < *x0) *x0 = x;
        if (x > *x1) *x1 = x;
        if (y < *y0) *y0 = y;
        if (y > *y1) *y1 = y;
    }
    return p->n > 0;
}

/* --- Curves to lines -------------------------------------------------------------------- */
typedef struct { Line *l; int n, cap; } Lines;
static void line_add(Lines *s, float x0, float y0, float x1, float y1) {
    if (s->n == s->cap) {
        int cap = s->cap * 2 + 256;
        Line *l = cap > 16 * PATH_MOST ? 0 : realloc(s->l, (size_t)cap * sizeof(Line));
        if (!l) return;
        s->l = l;
        s->cap = cap;
    }
    s->l[s->n++] = (Line){x0, y0, x1, y1};
}

static int curve_steps(const float *v, float x0, float y0, float size) {    /* size: pixels per unit */
    float a = fabsf(x0 - 2 * v[0] + v[2]) + fabsf(y0 - 2 * v[1] + v[3]), b = fabsf(v[0] - 2 * v[2] + v[4]) + fabsf(v[1] - 2 * v[3] + v[5]);
    float d = tame((a > b ? a : b) * size);
    int n = 1 + (int)(1.8f * sqrtf(d));
    return n > 100 ? 100 : n < 2 ? 2 : n;
}

/* every piece of the path as lines. each(): x0 y0 -> x1 y1; start = 1 at the start of a part, end = 1 / 2: its end, open / closed */
typedef void (*Each)(void *who, float x0, float y0, float x1, float y1);
typedef void (*Part)(void *who, int what);
static void flatten(const CPath *p, CMatrix m, float size, int close, Each each, Part part, void *who) {
    const float *v = p->xy;
    float x = 0, y = 0, sx = 0, sy = 0;
    int open = 0;
    for (int i = 0; i <= p->ops; i++) {
        int op = i < p->ops ? p->op[i] : MOVE;
        if (op == MOVE || op == CLOSE) {
            if (open) {
                if ((close || op == CLOSE) && (x != sx || y != sy)) each(who, x, y, sx, sy);
                if (part) part(who, op == CLOSE ? 2 : 1);
            }
            open = 0;
            x = sx; y = sy;
            if (i < p->ops && op == MOVE) { c_matrix_point(m, v[0], v[1], &x, &y); v += 2; sx = x; sy = y; open = 1; if (part) part(who, 0); }
        } else if (op == LINE) {
            float nx, ny;
            c_matrix_point(m, v[0], v[1], &nx, &ny);
            each(who, x, y, nx, ny);
            x = nx; y = ny;
            v += 2;
        } else {
            float t[6], x0 = x, y0 = y;
            int n;
            for (int k = 0; k < 3; k++) c_matrix_point(m, v[2 * k], v[2 * k + 1], &t[2 * k], &t[2 * k + 1]);
            n = curve_steps(t, x, y, size);
            for (int k = 1; k <= n; k++) {
                float s = (float)k / n, u = 1 - s, a = u * u * u, b = 3 * u * u * s, c = 3 * u * s * s, d = s * s * s;
                float nx = a * x0 + b * t[0] + c * t[2] + d * t[4], ny = a * y0 + b * t[1] + c * t[3] + d * t[5];
                each(who, x, y, nx, ny);
                x = nx; y = ny;
            }
            v += 6;
        }
    }
}

/* --- Filling ------------------------------------------------------------------------------- */
#define BAND 32                         /* so many rows at a time */
typedef void (*Row)(void *who, int y, int x0, int n, const unsigned char *cov);     /* what becomes of a row: n coverage values 0..255 from x0 on */
typedef struct { float y; int i; } Order;
static int by_top(const void *a, const void *b) { float p = ((const Order *)a)->y, q = ((const Order *)b)->y; return p < q ? -1 : p > q; }

/* A line into the box: moved to its corner, what is left of it counts at its left edge, what is right of it not at all */
static void into_box(Lines *in, Line l, int X0, int Y0, float w, float h) {
    l.x0 -= X0; l.x1 -= X0; l.y0 -= Y0; l.y1 -= Y0;
    if (l.y0 == l.y1 || (l.y0 <= 0 && l.y1 <= 0) || (l.y0 >= h && l.y1 >= h)) return;
    if (l.x0 < 0 && l.x1 < 0) l.x0 = l.x1 = 0;
    else if (l.x0 < 0 || l.x1 < 0) {
        float y = l.y0 - l.x0 * (l.y1 - l.y0) / (l.x1 - l.x0);
        if (l.x0 < 0) { line_add(in, 0, l.y0, 0, y); l.x0 = 0; l.y0 = y; } else { line_add(in, 0, y, 0, l.y1); l.x1 = 0; l.y1 = y; }
    }
    if (l.x0 >= w && l.x1 >= w) return;
    if (l.x0 > w || l.x1 > w) {
        float y = l.y0 + (w - l.x0) * (l.y1 - l.y0) / (l.x1 - l.x0);
        if (l.x0 > w) { l.x0 = w; l.y0 = y; } else { l.x1 = w; l.y1 = y; }
    }
    if (l.y0 != l.y1) line_add(in, l.x0, l.y0, l.x1, l.y1);
}

/* Lines in pixels -> rows inside the box X0..X1, Y0..Y1 */
static void scan(const Lines *s, int X0, int Y0, int X1, int Y1, int even_odd, Row row, void *who) {
    int w = X1 - X0, h = Y1 - Y0, from = 0, active = 0, *act = 0;
    float *acc = 0, top, bottom = 0;
    unsigned char *cov = 0;
    Order *order = 0;
    Lines in = {0};
    if (w <= 0 || h <= 0) return;
    for (int i = 0; i < s->n; i++) into_box(&in, s->l[i], X0, Y0, (float)w, (float)h);
    acc = calloc((size_t)(w + 2) * BAND, sizeof(float));
    cov = malloc((size_t)w);
    act = malloc((size_t)(in.n + 1) * sizeof(int));
    order = malloc((size_t)(in.n + 1) * sizeof(Order));
    if (!in.n || !acc || !cov || !act || !order) goto out;
    for (int i = 0; i < in.n; i++) {
        order[i].y = in.l[i].y0 < in.l[i].y1 ? in.l[i].y0 : in.l[i].y1;
        order[i].i = i;
        if (in.l[i].y0 > bottom) bottom = in.l[i].y0;
        if (in.l[i].y1 > bottom) bottom = in.l[i].y1;
    }
    qsort(order, (size_t)in.n, sizeof(Order), by_top);
    top = order[0].y < 0 ? 0 : order[0].y;
    if (bottom > h) bottom = (float)h;
    for (int y = (int)top / BAND * BAND; y < bottom; y += BAND) {
        int rows = h - y < BAND ? h - y : BAND, k = 0, lo[BAND], hi[BAND];
        for (int r = 0; r < rows; r++) { lo[r] = w; hi[r] = -1; }
        while (from < in.n && order[from].y < y + rows) act[active++] = order[from++].i;
        for (int i = 0; i < active; i++) {
            Line l = in.l[act[i]];
            float a = l.y0 < l.y1 ? l.y0 : l.y1, b = l.y0 < l.y1 ? l.y1 : l.y0, xa = l.x0 < l.x1 ? l.x0 : l.x1, xb = l.x0 < l.x1 ? l.x1 : l.x0;
            float slope = (l.x1 - l.x0) / (l.y1 - l.y0);
            int r0 = a > y ? (int)a - y : 0, r1 = b < y + rows ? (int)b - y : rows - 1;
            if (b <= y) continue;                           /* done with it */
            act[k++] = act[i];
            if (r1 > rows - 1) r1 = rows - 1;
            for (int r = r0; r <= r1; r++) {                /* which pixels it touches in each row */
                float p = l.x0 + (y + r - l.y0) * slope, q = p + slope, m0 = p < q ? p : q, m1 = p < q ? q : p;
                if (!(m0 > xa)) m0 = xa;
                if (!(m1 < xb)) m1 = xb;
                if (m0 > xb) m0 = xb;
                if (m1 < xa) m1 = xa;
                if ((int)m0 - 1 < lo[r]) lo[r] = (int)m0 - 1;
                if ((int)m1 + 3 > hi[r]) hi[r] = (int)m1 + 3;
            }
            l.y0 -= y; l.y1 -= y;
            raster_line(acc, w, rows, l);
        }
        active = k;
        for (int r = 0; r < rows; r++) {
            float *a = acc + (size_t)r * (w + 2), sum = 0;
            int x0 = lo[r] < 0 ? 0 : lo[r], x1 = hi[r] > w ? w : hi[r], any = 0, x;
            if (hi[r] < 0) continue;
            for (x = x0; x < w; x++) {
                float c;
                int v;
                if (x < x1) sum += a[x];
                c = fabsf(sum);
                if (x >= x1 && c < 0.004f) break;           /* behind the last line: the rest is the same */
                if (even_odd && c > 1) { c -= 2 * (int)(c / 2); if (c > 1) c = 2 - c; }
                v = (int)(c * 255 + 0.5f);
                cov[x - x0] = (unsigned char)(v > 255 ? 255 : v);
                any |= v;
                if (x >= x1) { memset(cov + x - x0, cov[x - x0], (size_t)(w - x)); x = w; break; }
            }
            if (any) row(who, Y0 + y + r, X0 + x0, x - x0, cov);
            memset(a, 0, (size_t)(w + 2) * sizeof(float));
        }
    }
out:
    free(acc); free(cov); free(act); free(order); free(in.l);
}

/* --- What a pixel gets ------------------------------------------------------------------------- */
struct CMask { int refs, x0, y0, x1, y1; unsigned char a[]; };

static int blend1(int mode, int b, int s) {                 /* b: what is there, s: what comes, 0..255 */
    switch (mode) {
    case C_BLEND_MULTIPLY: return b * s / 255;
    case C_BLEND_SCREEN: return b + s - b * s / 255;
    case C_BLEND_OVERLAY: return blend1(C_BLEND_HARD_LIGHT, s, b);
    case C_BLEND_DARKEN: return b < s ? b : s;
    case C_BLEND_LIGHTEN: return b > s ? b : s;
    case C_BLEND_DODGE: return !b ? 0 : s >= 255 || b * 255 / (255 - s) > 255 ? 255 : b * 255 / (255 - s);
    case C_BLEND_BURN: return b >= 255 ? 255 : !s || (255 - b) * 255 / s > 255 ? 0 : 255 - (255 - b) * 255 / s;
    case C_BLEND_HARD_LIGHT: return s < 128 ? b * 2 * s / 255 : b + (2 * s - 255) - b * (2 * s - 255) / 255;
    case C_BLEND_SOFT_LIGHT: {
        float x = b / 255.0f, y = s / 255.0f, d = x <= 0.25f ? ((16 * x - 12) * x + 4) * x : sqrtf(x);
        float r = y <= 0.5f ? x - (1 - 2 * y) * x * (1 - x) : x + (2 * y - 1) * (d - x);
        return (int)(r * 255 + 0.5f);
    }
    case C_BLEND_DIFFERENCE: return b > s ? b - s : s - b;
    case C_BLEND_EXCLUSION: return b + s - 2 * b * s / 255;
    }
    return s;
}
static uint32_t blended(int mode, uint32_t under, uint32_t c) {
    uint32_t out = c & 0xFF000000u, ab = under >> 24;
    for (int k = 0; k < 24; k += 8) {
        int b = under >> k & 255, s = c >> k & 255, m = blend1(mode, b, s);
        out |= (uint32_t)(((255 - (int)ab) * s + (int)ab * m) / 255) << k;
    }
    return out;
}

typedef struct { const CPaint *p; CColor color; CShade shade; void *who; uint32_t *line; } Brush;
static void brush_row(void *who, int y, int x0, int n, const unsigned char *cov) {
    Brush *b = who;
    const CPaint *p = b->p;
    uint32_t *d = p->win->pixels + (size_t)y * p->win->pw + x0;
    const unsigned char *m = p->mask ? p->mask->a + (size_t)(y - p->mask->y0) * (p->mask->x1 - p->mask->x0) + (x0 - p->mask->x0) : 0;
    uint32_t c = b->color;
    int solid = !b->shade && c >> 24 == 255 && p->opacity == 255 && !p->blend;
    if (b->shade) b->shade(b->who, x0, y, n, b->line);
    for (int i = 0; i < n; i++) {
        uint32_t a = cov[i];
        if (!a) continue;
        if (m) { a = a * m[i] / 255; if (!a) continue; }
        if (solid && a == 255) { d[i] = c; continue; }
        if (b->shade) c = b->line[i];
        if (p->opacity != 255) a = a * (uint32_t)p->opacity / 255;
        d[i] = c_mix(d[i], p->blend ? blended(p->blend, d[i], c) : c, a);
    }
}

static void mask_row(void *who, int y, int x0, int n, const unsigned char *cov) {
    CMask *m = who;
    memcpy(m->a + (size_t)(y - m->y0) * (m->x1 - m->x0) + (x0 - m->x0), cov, (size_t)n);
}

static void mask_drop(CMask *m) { if (m && !--m->refs) free(m); }

void c_paint_start(CPaint *p, CWindow *win) {
    memset(p, 0, sizeof(*p));
    p->win = win;
    p->x0 = win->cx0; p->y0 = win->cy0; p->x1 = win->cx1; p->y1 = win->cy1;
    p->opacity = 255;
}
void c_paint_keep(CPaint *to, const CPaint *from) { *to = *from; if (to->mask) to->mask->refs++; }
void c_paint_end(CPaint *p) { mask_drop(p->mask); p->mask = 0; }

static void collect(void *who, float x0, float y0, float x1, float y1) { line_add(who, tame(x0), tame(y0), tame(x1), tame(y1)); }

/* the smallest box of whole pixels around the lines, inside the painter's box. 0 = nothing to see */
static int box_of(const CPaint *p, const Lines *s, int *x0, int *y0, int *x1, int *y1) {
    float a = 1e30f, b = 1e30f, c = -1e30f, d = -1e30f;
    for (int i = 0; i < s->n; i++) {
        const Line *l = &s->l[i];
        if (l->x0 < a) a = l->x0;
        if (l->x0 > c) c = l->x0;
        if (l->x1 < a) a = l->x1;
        if (l->x1 > c) c = l->x1;
        if (l->y0 < b) b = l->y0;
        if (l->y0 > d) d = l->y0;
        if (l->y1 < b) b = l->y1;
        if (l->y1 > d) d = l->y1;
    }
    *x0 = a <= p->x0 ? p->x0 : a >= p->x1 ? p->x1 : (int)floorf(a);
    *y0 = b <= p->y0 ? p->y0 : b >= p->y1 ? p->y1 : (int)floorf(b);
    *x1 = c >= p->x1 ? p->x1 : c <= p->x0 ? p->x0 : (int)ceilf(c);
    *y1 = d >= p->y1 ? p->y1 : d <= p->y0 ? p->y0 : (int)ceilf(d);
    return *x1 > *x0 && *y1 > *y0;
}

static void paint_lines(const CPaint *p, const Lines *s, int even_odd, CColor color, CShade shade, void *who) {
    Brush b = {p, color, shade, who, 0};
    int x0, y0, x1, y1;
    if ((!shade && !(color >> 24)) || !p->opacity || !box_of(p, s, &x0, &y0, &x1, &y1)) return;
    if (shade && !(b.line = malloc((size_t)(x1 - x0) * 4))) return;
    scan(s, x0, y0, x1, y1, even_odd, brush_row, &b);
    free(b.line);
}

void c_paint_fill_with(const CPaint *p, const CPath *path, CMatrix m, int even_odd, CColor color, CShade shade, void *who) {
    Lines s = {0};
    flatten(path, m, 1, 1, collect, 0, &s);
    paint_lines(p, &s, even_odd, color, shade, who);
    free(s.l);
}
void c_paint_fill(const CPaint *p, const CPath *path, CMatrix m, int even_odd, CColor color) { c_paint_fill_with(p, path, m, even_odd, color, 0, 0); }

static int straight_box(const CPath *p, CMatrix m, float *x0, float *y0, float *x1, float *y1) {      /* just a rectangle, not turned? */
    float v[10];
    int n = 0, i;
    if (!((m.b == 0 && m.c == 0) || (m.a == 0 && m.d == 0))) return 0;
    for (i = 0; i < p->ops; i++) {
        if (p->op[i] == CURVE || (p->op[i] == MOVE && i) || n > 8) return 0;
        if (p->op[i] == CLOSE) { if (i != p->ops - 1) return 0; break; }
        v[n] = p->xy[n]; v[n + 1] = p->xy[n + 1];
        n += 2;
    }
    if (n == 10) { if (v[8] != v[0] || v[9] != v[1]) return 0; }
    else if (n != 8) return 0;
    if (!((v[0] == v[2] && v[3] == v[5] && v[4] == v[6] && v[7] == v[1]) || (v[1] == v[3] && v[2] == v[4] && v[5] == v[7] && v[6] == v[0]))) return 0;
    return c_path_box(p, m, x0, y0, x1, y1);
}

void c_paint_clip(CPaint *p, const CPath *path, CMatrix m, int even_odd) {
    Lines s = {0};
    float a, b, c, d;
    int x0, y0, x1, y1;
    CMask *k;
    if (straight_box(path, m, &a, &b, &c, &d)) {                /* the usual case: a box, to whole pixels */
        if (a > p->x0) p->x0 = a < p->x1 ? (int)floorf(a + 0.01f) : p->x1;
        if (b > p->y0) p->y0 = b < p->y1 ? (int)floorf(b + 0.01f) : p->y1;
        if (c < p->x1) p->x1 = c > p->x0 ? (int)ceilf(c - 0.01f) : p->x0;
        if (d < p->y1) p->y1 = d > p->y0 ? (int)ceilf(d - 0.01f) : p->y0;
        return;
    }
    flatten(path, m, 1, 1, collect, 0, &s);
    if (!box_of(p, &s, &x0, &y0, &x1, &y1)) { p->x1 = p->x0; free(s.l); return; }
    k = calloc(1, sizeof(CMask) + (size_t)(x1 - x0) * (size_t)(y1 - y0));
    if (!k) { free(s.l); return; }
    k->refs = 1;
    k->x0 = x0; k->y0 = y0; k->x1 = x1; k->y1 = y1;
    scan(&s, x0, y0, x1, y1, even_odd, mask_row, k);
    free(s.l);
    if (p->mask)
        for (int y = y0; y < y1; y++) {
            const unsigned char *q = p->mask->a + (size_t)(y - p->mask->y0) * (p->mask->x1 - p->mask->x0) + (x0 - p->mask->x0);
            unsigned char *r = k->a + (size_t)(y - y0) * (x1 - x0);
            for (int x = 0; x < x1 - x0; x++) r[x] = (unsigned char)(r[x] * q[x] / 255);
        }
    mask_drop(p->mask);
    p->mask = k;
    p->x0 = x0; p->y0 = y0; p->x1 = x1; p->y1 = y1;
}

/* Only where this picture is opaque (its alpha, pw x ph like the window), times what was before */
void c_paint_clip_alpha(CPaint *p, const CWindow *alpha) {
    int w = p->x1 - p->x0, h = p->y1 - p->y0;
    CMask *k;
    if (w <= 0 || h <= 0 || alpha->pw < p->x1 || alpha->ph < p->y1) return;
    k = calloc(1, sizeof(CMask) + (size_t)w * (size_t)h);
    if (!k) return;
    k->refs = 1;
    k->x0 = p->x0; k->y0 = p->y0; k->x1 = p->x1; k->y1 = p->y1;
    for (int y = 0; y < h; y++) {
        const uint32_t *s = alpha->pixels + (size_t)(p->y0 + y) * alpha->pw + p->x0;
        const unsigned char *q = p->mask ? p->mask->a + (size_t)(p->y0 + y - p->mask->y0) * (p->mask->x1 - p->mask->x0) + (p->x0 - p->mask->x0) : 0;
        for (int x = 0; x < w; x++) k->a[(size_t)y * w + x] = (unsigned char)(q ? (s[x] >> 24) * q[x] / 255 : s[x] >> 24);
    }
    mask_drop(p->mask);
    p->mask = k;
}

/* --- Thick lines ---------------------------------------------------------------------------------
   Every piece of the line becomes a small shape (a box, a corner, a round end), all the same way
   round, so that where they overlap nothing cancels out. */
typedef struct {
    const CStroke *s;
    CMatrix m;                          /* the path's units -> pixels */
    Lines *out;
    float half;                         /* half the width */
    float size;
    float fx, fy, fdx, fdy;             /* the first piece: where it starts, and its direction */
    float lx, ly, ldx, ldy;             /* the last point and direction */
    int any, dot;
    float dash_at; int dash_i, dash_on; /* where in the pattern we are */
    int total;                          /* dashes made so far (a damaged file could ask for billions) */
} Pen;

static void shape(Pen *p, const float *v, int n) {              /* a convex shape, in the path's units */
    float t[64], area = 0;
    for (int i = 0; i < n; i++) c_matrix_point(p->m, v[2 * i], v[2 * i + 1], &t[2 * i], &t[2 * i + 1]);
    for (int i = 0; i < n; i++) { int j = (i + 1) % n; area += t[2 * i] * t[2 * j + 1] - t[2 * j] * t[2 * i + 1]; }
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        if (area >= 0) line_add(p->out, t[2 * i], t[2 * i + 1], t[2 * j], t[2 * j + 1]);
        else line_add(p->out, t[2 * j], t[2 * j + 1], t[2 * i], t[2 * i + 1]);
    }
}
static void disc(Pen *p, float x, float y) {
    float v[64], r = p->half;
    int n = (int)(4 + 2.5f * sqrtf(tame(r * p->size)));
    if (n > 32) n = 32;
    for (int i = 0; i < n; i++) { float a = 6.2831853f * i / n; v[2 * i] = x + r * cosf(a); v[2 * i + 1] = y + r * sinf(a); }
    shape(p, v, n);
}
static void corner(Pen *p, float x, float y, float ax, float ay, float bx, float by) {       /* from direction a to direction b */
    float cross = ax * by - ay * bx, dot = ax * bx + ay * by, h = cross > 0 ? -p->half : p->half, v[8];
    if (fabsf(cross) < 1e-4f && dot > 0) return;
    if (p->s->join == 1) { disc(p, x, y); return; }
    v[0] = x; v[1] = y;
    v[2] = x - ay * h; v[3] = y + ax * h;
    v[4] = x - by * h; v[5] = y + bx * h;
    if (p->s->join == 0 && dot > -0.9999f) {                    /* a pointed one, when it is not too long */
        float k = 2 / (1 + dot);                                /* = (length of the point / half width) squared */
        if (k <= p->s->miter * p->s->miter) {
            float mx = -(ay + by) * h / (1 + dot), my = (ax + bx) * h / (1 + dot);
            float q[8] = {x, y, v[2], v[3], x + mx, y + my, v[4], v[5]};
            shape(p, q, 4);
            return;
        }
    }
    shape(p, v, 3);
}
static void cap(Pen *p, float x, float y, float dx, float dy) {      /* dx, dy: away from the line */
    if (p->s->cap == 1) disc(p, x, y);
    if (p->s->cap == 2) {
        float h = p->half, v[8] = {x - dy * h, y + dx * h, x - dy * h + dx * h, y + dx * h + dy * h, x + dy * h + dx * h, y - dx * h + dy * h, x + dy * h, y - dx * h};
        shape(p, v, 4);
    }
}
static void piece(Pen *p, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy), h = p->half;
    if (l < 1e-9f) { p->dot = 1; if (!p->any) { p->lx = x0; p->ly = y0; } return; }
    dx /= l; dy /= l;
    {
        float v[8] = {x0 - dy * h, y0 + dx * h, x1 - dy * h, y1 + dx * h, x1 + dy * h, y1 - dx * h, x0 + dy * h, y0 - dx * h};
        shape(p, v, 4);
    }
    if (p->any) corner(p, x0, y0, p->ldx, p->ldy, dx, dy);
    else { p->fx = x0; p->fy = y0; p->fdx = dx; p->fdy = dy; }
    p->any = 1;
    p->lx = x1; p->ly = y1; p->ldx = dx; p->ldy = dy;
}
static void finish(Pen *p, int closed) {
    if (p->any && closed) corner(p, p->lx, p->ly, p->ldx, p->ldy, p->fdx, p->fdy);
    else if (p->any) { cap(p, p->fx, p->fy, -p->fdx, -p->fdy); cap(p, p->lx, p->ly, p->ldx, p->ldy); }
    else if (p->dot && p->s->cap) { cap(p, p->lx, p->ly, 1, 0); cap(p, p->lx, p->ly, -1, 0); }
    p->any = p->dot = 0;
}
static void pen_line(void *who, float x0, float y0, float x1, float y1) {
    Pen *p = who;
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy), at = 0;
    if (!p->s->dashes) { piece(p, x0, y0, x1, y1); return; }
    while (at < l && p->total < 200000) {
        float left = p->s->dash[p->dash_i] - p->dash_at, go = left < l - at ? left : l - at;
        if (p->dash_on) piece(p, x0 + dx * at / l, y0 + dy * at / l, x0 + dx * (at + go) / l, y0 + dy * (at + go) / l);
        at += go;
        p->dash_at += go;
        if (p->dash_at >= p->s->dash[p->dash_i] - 1e-6f) {
            if (p->dash_on) finish(p, 0);
            p->dash_on = !p->dash_on;
            p->dash_i = (p->dash_i + 1) % p->s->dashes;
            p->dash_at = 0;
            p->total++;
        }
    }
}
static void pen_part(void *who, int what) {
    Pen *p = who;
    if (what == 0) {
        p->dash_i = 0;
        p->dash_at = 0;
        p->dash_on = 1;
        if (p->s->dashes) {
            float at = p->s->dash_start;
            for (int i = 0; i < 1000 && at >= p->s->dash[p->dash_i]; i++) { at -= p->s->dash[p->dash_i]; p->dash_i = (p->dash_i + 1) % p->s->dashes; p->dash_on = !p->dash_on; }
            p->dash_at = at > 0 ? at : 0;
        }
    } else finish(p, what == 2 && !p->s->dashes);
}

static void stroke_lines(const CPath *path, CMatrix m, const CStroke *s, Lines *out) {
    Pen pen;
    CStroke fine = *s;
    float sum = 0;
    memset(&pen, 0, sizeof(pen));
    pen.size = tame(c_matrix_scale(m));
    if (!(pen.size > 1e-9f)) return;
    for (int i = 0; i < fine.dashes; i++) { if (!(fine.dash[i] >= 0)) fine.dash[i] = 0; sum += fine.dash[i]; }
    if (sum * pen.size < 0.2f) fine.dashes = 0;
    if (fine.dashes & 1 && fine.dashes <= C_DASHES / 2) { for (int i = 0; i < fine.dashes; i++) fine.dash[fine.dashes + i] = fine.dash[i]; fine.dashes *= 2; }
    if (fine.width * pen.size < 1) fine.width = 1 / pen.size;       /* never thinner than a pixel */
    if (fine.miter < 1) fine.miter = 10;
    pen.s = &fine;
    pen.m = m;
    pen.out = out;
    pen.half = fine.width / 2;
    flatten(path, c_matrix_none, pen.size, 0, pen_line, pen_part, &pen);
}

void c_paint_stroke_with(const CPaint *p, const CPath *path, CMatrix m, const CStroke *s, CColor color, CShade shade, void *who) {
    Lines l = {0};
    stroke_lines(path, m, s, &l);
    paint_lines(p, &l, 0, color, shade, who);
    free(l.l);
}
void c_paint_stroke(const CPaint *p, const CPath *path, CMatrix m, const CStroke *s, CColor color) { c_paint_stroke_with(p, path, m, s, color, 0, 0); }

/* --- Pictures ------------------------------------------------------------------------------------- */
typedef struct { const uint32_t *px; int w, h; CMatrix back; int near; CColor tint; } Sample;

static void picture_shade(void *who, int x, int y, int n, uint32_t *out) {
    const Sample *s = who;
    float u0, v0, du = s->back.a * 65536, dv = s->back.b * 65536;
    c_matrix_point(s->back, x + 0.5f, y + 0.5f, &u0, &v0);
    if (!s->near) { u0 -= 0.5f; v0 -= 0.5f; }
    for (int i = 0; i < n; i++) {
        double uu = u0 * 65536.0 + (double)du * i, vv = v0 * 65536.0 + (double)dv * i;
        int u, v, tx, ty, x1, y1;
        uint32_t a, b, c, d, r = 0;
        uu = uu < 0 ? 0 : uu > (s->w - 1) * 65536.0 + 65535 ? (s->w - 1) * 65536.0 + 65535 : uu;
        vv = vv < 0 ? 0 : vv > (s->h - 1) * 65536.0 + 65535 ? (s->h - 1) * 65536.0 + 65535 : vv;
        u = (int)uu; v = (int)vv;
        tx = u >> 8 & 255; ty = v >> 8 & 255;
        u >>= 16; v >>= 16;
        a = s->px[(size_t)v * s->w + u];
        if (!s->near) {
            uint32_t aa, rr = 0, gg = 0, bb = 0, w[4];
            x1 = u + 1 < s->w ? u + 1 : u;
            y1 = v + 1 < s->h ? v + 1 : v;
            b = s->px[(size_t)v * s->w + x1];
            c = s->px[(size_t)y1 * s->w + u];
            d = s->px[(size_t)y1 * s->w + x1];
            if (a != b || a != c || a != d) {
                if ((a & b & c & d) >> 24 == 255) {
                    for (int k = 0; k < 24; k += 8) {
                        int p = (int)(a >> k & 255) * (256 - tx) + (int)(b >> k & 255) * tx, q = (int)(c >> k & 255) * (256 - tx) + (int)(d >> k & 255) * tx;
                        r |= (uint32_t)((p * (256 - ty) + q * ty + 32768) >> 16) << k;
                    }
                    a = r | 0xFF000000u;
                } else {                                    /* see-through pixels count less for the colour */
                    w[0] = (uint32_t)((256 - tx) * (256 - ty) >> 4) * (a >> 24) >> 8; w[1] = (uint32_t)(tx * (256 - ty) >> 4) * (b >> 24) >> 8;
                    w[2] = (uint32_t)((256 - tx) * ty >> 4) * (c >> 24) >> 8; w[3] = (uint32_t)(tx * ty >> 4) * (d >> 24) >> 8;
                    aa = w[0] + w[1] + w[2] + w[3];
                    if (aa) {
                        uint32_t px[4] = {a, b, c, d};
                        for (int k = 0; k < 4; k++) { rr += (px[k] >> 16 & 255) * w[k]; gg += (px[k] >> 8 & 255) * w[k]; bb += (px[k] & 255) * w[k]; }
                        r = aa >> 4;
                        a = (r > 255 ? 255 : r) << 24 | rr / aa << 16 | gg / aa << 8 | bb / aa;
                    } else a = 0;
                }
            }
        }
        out[i] = s->tint ? ((a >> 24) * (s->tint >> 24) / 255) << 24 | (s->tint & 0xFFFFFF) : a;
    }
}

void c_paint_picture(const CPaint *p, const CPicture *pic, CMatrix m, CColor tint) {
    Sample s;
    CPath box = {0};
    int l = 0, w = pic->w, h = pic->h;
    float sx = sqrtf(m.a * m.a + m.b * m.b), sy = sqrtf(m.c * m.c + m.d * m.d), small = sx > sy ? sx : sy;      /* pixels on the screen for one of the picture */
    if (!pic->levels) return;
    if ((m.b == 0 && m.c == 0) || (m.a == 0 && m.d == 0)) {         /* not turned: whole pixels, so that strips of one picture fit together */
        float x0, y0, x1, y1, nx0, ny0, nx1, ny1;
        c_matrix_point(m, 0, 0, &x0, &y0);
        c_matrix_point(m, (float)w, (float)h, &x1, &y1);
        nx0 = x0 < x1 ? floorf(x0 + 0.05f) : ceilf(x0 - 0.05f); nx1 = x0 < x1 ? ceilf(x1 - 0.05f) : floorf(x1 + 0.05f);
        ny0 = y0 < y1 ? floorf(y0 + 0.05f) : ceilf(y0 - 0.05f); ny1 = y0 < y1 ? ceilf(y1 - 0.05f) : floorf(y1 + 0.05f);
        if (nx0 != nx1 && ny0 != ny1) {
            m.e = nx0; m.f = ny0;
            if (m.b == 0) { m.a = (nx1 - nx0) / w; m.d = (ny1 - ny0) / h; } else { m.c = (nx1 - nx0) / h; m.b = (ny1 - ny0) / w; }
        }
    }
    while (l + 1 < pic->levels && small * (float)(2 << l) <= 1.0f) l++;     /* the smaller copy that still has enough pixels */
    for (int i = 0; i < l; i++) { w /= 2; h /= 2; }
    s.px = pic->px[l];
    s.w = w;
    s.h = h;
    s.near = small >= 4;
    s.tint = tint;
    c_path_rect(&box, 0, 0, (float)pic->w, (float)pic->h);
    {
        CMatrix k = {(float)w / pic->w, 0, 0, (float)h / pic->h, 0, 0}, back;
        if (c_matrix_invert(m, &back)) {
            s.back = c_matrix_mul(back, k);
            c_paint_fill_with(p, &box, m, 0, 0, picture_shade, &s);
        }
    }
    c_path_free(&box);
}

/* For font.c: the coverage (0..255) of a path in a table of w x h */
typedef struct { unsigned char *a; int w; } Table;
static void table_row(void *who, int y, int x0, int n, const unsigned char *cov) { const Table *t = who; memcpy(t->a + (size_t)y * t->w + x0, cov, (size_t)n); }
void raster_path(const CPath *p, CMatrix m, int w, int h, unsigned char *out) {
    Lines s = {0};
    Table t = {out, w};
    flatten(p, m, 1, 1, collect, 0, &s);
    scan(&s, 0, 0, w, h, 0, table_row, &t);
    free(s.l);
}

/* --- Numbers in text (CSS, SVG, JSON ...) ---------------------------------------------------------------------------------------- */
double c_number_read(const char *s, const char *end, const char **after) {
    const char *p = s, *digits;
    double v = 0, f = 1;
    int neg = 0, ex = 0, exneg = 0;
    if (p < end && (*p == '-' || *p == '+')) neg = *p++ == '-';
    digits = p;
    while (p < end && *p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    if (p < end && *p == '.') { p++; while (p < end && *p >= '0' && *p <= '9') { f /= 10; v += (*p++ - '0') * f; } }
    if (p == digits || (p == digits + 1 && *digits == '.')) { if (after) *after = s; return 0; }
    if (p < end && (*p == 'e' || *p == 'E')) {
        const char *e = p + 1;
        if (e < end && (*e == '-' || *e == '+')) exneg = *e++ == '-';
        if (e < end && *e >= '0' && *e <= '9') {
            while (e < end && *e >= '0' && *e <= '9') { if (ex < 400) ex = ex * 10 + (*e - '0'); e++; }
            p = e;
            if (ex > 400) ex = 400;
            for (double m = 10; ex; ex >>= 1, m *= m) if (ex & 1) v = exneg ? v / m : v * m;
        }
    }
    if (after) *after = p;
    return neg ? -v : v;
}
