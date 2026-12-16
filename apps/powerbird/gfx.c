/* PowerBird -- pixels: shapes with smooth edges and pictures.
   Positions are in points unless a function says "real pixels". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include "powerbird.h"

/* --- Filled polygons with smooth edges (real pixels): the SDK draws them ----- */
void gfx_poly(CWindow *w, const Pt *p, const int *counts, int contours, CColor c, int even_odd) {
    c_office_polygon(w, (const float *)p, counts, contours, c, even_odd);
}

/* --- Shapes ----------------------------------------------------------------- */
static int ellipse_pts(float cx, float cy, float rx, float ry, Pt *o, int n) {
    for (int i = 0; i < n; i++) {
        float a = i * 6.2831853f / n;
        o[i].x = cx + rx * cosf(a);
        o[i].y = cy + ry * sinf(a);
    }
    return n;
}

int shape_points(int shape, float x, float y, float w, float h, Pt *o) {
    int n = 0, i;
#define P(px, py) (o[n].x = x + (px) * w, o[n].y = y + (py) * h, n++)
    switch (shape) {
    case SH_ROUND: {
        float r = (w < h ? w : h) * 0.18f;
        float cx[4] = {x + w - r, x + w - r, x + r, x + r}, cy[4] = {y + r, y + h - r, y + h - r, y + r};
        for (int q = 0; q < 4; q++)
            for (i = 0; i <= 10; i++) {
                float a = (q * 90 - 90 + i * 9) * 3.14159265f / 180;
                o[n].x = cx[q] + r * cosf(a);
                o[n].y = cy[q] + r * sinf(a);
                n++;
            }
        return n;
    }
    case SH_ELLIPSE: return ellipse_pts(x + w / 2, y + h / 2, w / 2, h / 2, o, 96);
    case SH_TRIANGLE: P(0.5f, 0); P(1, 1); P(0, 1); return n;
    case SH_RTRIANGLE: P(0, 0); P(1, 1); P(0, 1); return n;
    case SH_DIAMOND: P(0.5f, 0); P(1, 0.5f); P(0.5f, 1); P(0, 0.5f); return n;
    case SH_PENTAGON: P(0.5f, 0); P(1, 0.38f); P(0.81f, 1); P(0.19f, 1); P(0, 0.38f); return n;
    case SH_HEXAGON: P(0.25f, 0); P(0.75f, 0); P(1, 0.5f); P(0.75f, 1); P(0.25f, 1); P(0, 0.5f); return n;
    case SH_STAR:
        for (i = 0; i < 10; i++) {
            float a = (-90 + i * 36) * 3.14159265f / 180, r = (i & 1) ? 0.19f : 0.5f;
            P(0.5f + r * cosf(a), 0.53f + r * 1.06f * sinf(a));
        }
        return n;
    case SH_ARROW: P(0, 0.25f); P(0.6f, 0.25f); P(0.6f, 0); P(1, 0.5f); P(0.6f, 1); P(0.6f, 0.75f); P(0, 0.75f); return n;
    case SH_CHEVRON: P(0, 0); P(0.72f, 0); P(1, 0.5f); P(0.72f, 1); P(0, 1); P(0.28f, 0.5f); return n;
    case SH_HEART:
        for (i = 0; i < 80; i++) {
            float t = i * 6.2831853f / 80, s = sinf(t);
            float hx = 16 * s * s * s, hy = 13 * cosf(t) - 5 * cosf(2 * t) - 2 * cosf(3 * t) - cosf(4 * t);
            P(0.5f + hx / 34, 0.4f - hy / 30);
        }
        return n;
    default: P(0, 0); P(1, 0); P(1, 1); P(0, 1); return n;
    }
#undef P
}

/* The same outline moved inwards by d (for borders): mitre at every corner */
static void inset(const Pt *p, int n, float d, Pt *o) {
    float area = 0;
    int i;
    for (i = 0; i < n; i++) area += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y;
    if (area < 0) d = -d;
    for (i = 0; i < n; i++) {
        const Pt *a = &p[(i + n - 1) % n], *b = &p[i], *c = &p[(i + 1) % n];
        float e1x = b->x - a->x, e1y = b->y - a->y, e2x = c->x - b->x, e2y = c->y - b->y;
        float l1 = sqrtf(e1x * e1x + e1y * e1y), l2 = sqrtf(e2x * e2x + e2y * e2y);
        float n1x, n1y, n2x, n2y, mx, my, dot, k;
        if (l1 < 1e-4f) l1 = 1e-4f;
        if (l2 < 1e-4f) l2 = 1e-4f;
        n1x = -e1y / l1; n1y = e1x / l1;           /* inward normal (for clockwise on screen) */
        n2x = -e2y / l2; n2y = e2x / l2;
        mx = n1x + n2x; my = n1y + n2y;
        dot = 1 + n1x * n2x + n1y * n2y;
        k = dot > 0.15f ? d / dot : d / 0.15f;     /* long tips are cut */
        o[i].x = b->x + mx * k;
        o[i].y = b->y + my * k;
    }
}

void gfx_shape(CWindow *w, int shape, float x, float y, float wd, float ht, CColor fill, CColor line, float lw) {
    static Pt p[400];
    int S = w->scale, n, counts[2];
    if (wd < 0) { x += wd; wd = -wd; }
    if (ht < 0) { y += ht; ht = -ht; }
    n = shape_points(shape, x * S, y * S, wd * S, ht * S, p);
    if (fill >> 24) { counts[0] = n; gfx_poly(w, p, counts, 1, fill, 0); }
    if ((line >> 24) && lw > 0) {
        float d = lw * S;
        if (d < 1) d = 1;
        if (d * 2 > wd * S) d = wd * S / 2;
        if (d * 2 > ht * S) d = ht * S / 2;
        inset(p, n, d, p + n);
        counts[0] = n; counts[1] = n;
        gfx_poly(w, p, counts, 2, line, 1);
    }
}

void gfx_ellipse(CWindow *w, float cx, float cy, float rx, float ry, CColor c) {
    static Pt p[96];
    int S = w->scale, n = ellipse_pts(cx * S, cy * S, rx * S, ry * S, p, 96);
    gfx_poly(w, p, &n, 1, c, 0);
}

/* --- Unseen pictures and copying -------------------------------------------- */
/* an unseen picture (c_canvas of the SDK), kept while its size stays the same */
void off_init(CWindow *o, int w, int h) {
    if (o->pixels && o->w == w && o->h == h) return;
    if (o->pixels) c_canvas_free(o);
    c_canvas(o, w, h);
}

void blit(CWindow *d, int x, int y, const uint32_t *src, int sw, int sh) {
    int j, sx = 0, sy = 0, w = sw, h = sh;
    if (x < d->cx0) { sx = d->cx0 - x; w -= sx; x = d->cx0; }
    if (y < d->cy0) { sy = d->cy0 - y; h -= sy; y = d->cy0; }
    if (x + w > d->cx1) w = d->cx1 - x;
    if (y + h > d->cy1) h = d->cy1 - y;
    if (w <= 0 || h <= 0) return;
    for (j = 0; j < h; j++) memcpy(d->pixels + (long)(y + j) * d->pw + x, src + (long)(sy + j) * sw + sx, (size_t)w * 4);
}

/* --- Pictures: read by the SDK (PNG, JPEG, GIF, BMP) ---------------------------- */
#define PICS 32
static Pic pics[PICS];
static int pic_next;

Pic *pic_get(const char *file) {
    Pic *p;
    for (int i = 0; i < PICS; i++) if (pics[i].path[0] && !strcmp(pics[i].path, file)) return &pics[i];
    p = &pics[pic_next];
    pic_next = (pic_next + 1) % PICS;
    free(p->px);
    memset(p, 0, sizeof(*p));
    snprintf(p->path, sizeof(p->path), "%s", file);
    p->px = c_image_load(file, &p->w, &p->h);
    p->failed = !p->px || p->w <= 0 || p->h <= 0;
    return p;
}
