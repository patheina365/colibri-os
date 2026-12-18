/* PowerBird -- the full-screen slide show with transitions.
   The show is a frameless window over the whole screen. Keys still go to
   the editor window (same program), mouse clicks to the show window. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "powerbird.h"

static int ease(int t) { return (int)(c_ease(t / 256.0f) * 256.0f + 0.5f); }    /* 0..256, slow at both ends */

/* a colour made darker: k 0 (black) .. 256 (unchanged) */
static inline uint32_t dim(uint32_t c, int k) {
    return 0xFF000000u | ((((c & 0xFF00FF) * k) >> 8) & 0xFF00FF) | ((((c & 0xFF00) * k) >> 8) & 0xFF00);
}
/* two (opaque) colours mixed: t 0 (only a) .. 256 (only b), with the SDK's c_color_mix */
static inline uint32_t blend2(uint32_t a, uint32_t b, int t) {
    return c_color_mix(a, b, t >= 256 ? 255u : t <= 0 ? 0u : (uint32_t)(t * 255 + 128) >> 8) | 0xFF000000u;
}

/* a whole picture scaled around the middle (k/256) and mixed over what is there */
static void scaled_over(uint32_t *out, int os, const uint32_t *src, int w, int h, int k, int alpha) {
    int zw = (int)((long)w * k / 256), zh = (int)((long)h * k / 256), x0 = (w - zw) / 2, y0 = (h - zh) / 2;
    if (zw < 2 || zh < 2) return;
    for (int y = y0 < 0 ? 0 : y0; y < y0 + zh && y < h; y++) {
        uint32_t *o = out + (long)y * os;
        const uint32_t *r = src + (long)((long)(y - y0) * h / zh) * w;
        int xa = x0 < 0 ? 0 : x0, xb = x0 + zw > w ? w : x0 + zw;
        long step = ((long)w << 16) / zw, fx = (long)(xa - x0) * step;
        if (alpha >= 256) for (int x = xa; x < xb; x++, fx += step) o[x] = r[fx >> 16];
        else for (int x = xa; x < xb; x++, fx += step) o[x] = blend2(o[x], r[fx >> 16], alpha);
    }
}

/* a number for the direction of (dx, dy) seen from the middle, clockwise from
   12 o'clock, 0 .. 4096 (not exact degrees, but always growing - enough here) */
static int clock_angle(int dx, int dy) {
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, t;
    if (ax + ay == 0) return 0;
    t = (int)((long)ax * 1024 / (ax + ay));             /* 0 = straight up/down, 1024 = sideways */
    if (dx >= 0 && dy < 0) return t;
    if (dx >= 0) return 2048 - t;
    if (dy >= 0) return 2048 + t;
    return 4096 - t;
}

static int *colbuf;
static int colbuf_n;

/* a soft edge goes over the slide from left to right */
static void trans_wipe(uint32_t *out, int os, const uint32_t *a, const uint32_t *b, int w, int h, int p) {
    int x, y;
    int e = w / 5, pos = -e + (int)((long)(w + e) * p / 256);
    for (y = 0; y < h; y++) {
        uint32_t *o = out + (long)y * os;
        const uint32_t *ra = a + (long)y * w, *rb = b + (long)y * w;
        int l = pos < 0 ? 0 : pos > w ? w : pos, r = pos + e > w ? w : pos + e < 0 ? 0 : pos + e;
        memcpy(o, rb, (size_t)l * 4);
        for (x = l; x < r; x++) o[x] = blend2(rb[x], ra[x], (x - pos) * 256 / e);
        memcpy(o + r, ra + r, (size_t)(w - r) * 4);
    }
}

/* the new slide comes up from below over the old one, which gets darker */
static void trans_cover(uint32_t *out, int os, const uint32_t *a, const uint32_t *b, int w, int h, int p) {
    int x, y;
    int top = h - (int)((long)h * p / 256), k = 256 - p * 5 / 8;
    for (y = 0; y < h; y++) {
        uint32_t *o = out + (long)y * os;
        if (y >= top) memcpy(o, b + (long)(y - top) * w, (size_t)w * 4);
        else {
            const uint32_t *ra = a + (long)y * w;
            int kk = y >= top - 24 ? k * (top - y) / 24 + k / 3 : k;      /* a shadow above the edge */
            if (kk > k) kk = k;
            for (x = 0; x < w; x++) o[x] = dim(ra[x], kk);
        }
    }
}

/* the new slide shows in a circle that grows from the middle */
static void trans_circle(uint32_t *out, int os, const uint32_t *a, const uint32_t *b, int w, int h, int p) {
    int y;
    long cx = w / 2, cy = h / 2, R = (long)(sqrtf((float)cx * cx + (float)cy * cy) * p / 256);
    for (y = 0; y < h; y++) {
        uint32_t *o = out + (long)y * os;
        const uint32_t *ra = a + (long)y * w, *rb = b + (long)y * w;
        long dy = y - cy, span = R * R - dy * dy;
        int s = span > 0 ? (int)sqrtf((float)span) : -1, l, r;
        if (s < 0) { memcpy(o, ra, (size_t)w * 4); continue; }
        l = (int)cx - s; r = (int)cx + s;
        if (l < 0) l = 0;
        if (r > w) r = w;
        memcpy(o, ra, (size_t)l * 4);
        memcpy(o + l, rb + l, (size_t)(r - l) * 4);
        memcpy(o + r, ra + r, (size_t)(w - r) * 4);
    }
}

/* the slides are two sides of a turning cube */
static void trans_cube(uint32_t *out, int os, const uint32_t *a, const uint32_t *b, int w, int h, int p) {
    int x, y;
    int bx = w - (int)((long)w * p / 256), cy = h / 2;
    if (colbuf_n < w * 3) { free(colbuf); colbuf = malloc((size_t)w * 3 * sizeof(int)); colbuf_n = colbuf ? w * 3 : 0; }
    if (!colbuf) { trans_frame(out, os, a, b, w, h, T_PUSH, p); return; }
    for (x = 0; x < w; x++) {       /* for every column: where from, how high, how bright */
        int f, sx, sh;
        if (x < bx) { sx = (int)((long)x * w / (bx > 0 ? bx : 1)); f = 256 - (p / 5) * (bx - x) / (bx > 0 ? bx : 1); sh = 256 - p / 2; }
        else { int nw = w - bx; sx = (int)((long)(x - bx) * w / (nw > 0 ? nw : 1)); f = 256 - ((256 - p) / 5) * (x - bx) / (nw > 0 ? nw : 1); sh = 128 + p / 2; sx |= 1 << 30; }
        colbuf[x] = sx; colbuf[w + x] = (int)(((long)256 << 16) / f); colbuf[2 * w + x] = sh;
    }
    for (y = 0; y < h; y++) {
        uint32_t *o = out + (long)y * os;
        for (x = 0; x < w; x++) {
            int sx = colbuf[x] & ~(1 << 30), sy = cy + (int)(((long)(y - cy) * colbuf[w + x]) >> 16);
            const uint32_t *src = (colbuf[x] & (1 << 30)) ? b : a;
            if (sx >= w) sx = w - 1;
            o[x] = sy < 0 || sy >= h ? 0xFF000000u : dim(src[(long)sy * w + sx], colbuf[2 * w + x]);
        }
    }
}

/* the slide turns over like a card */
static void trans_flip(uint32_t *out, int os, const uint32_t *a, const uint32_t *b, int w, int h, int p) {
    int x, y;
    int q = p < 128 ? p : 256 - p, ws = 256 - q * 2, cx = w / 2, cy = h / 2;
    const uint32_t *src = p < 128 ? a : b;
    int half = (int)((long)cx * ws / 256), shade = 256 - q;
    for (y = 0; y < h; y++) {
        uint32_t *o = out + (long)y * os;
        for (x = 0; x < w; x++) o[x] = 0xFF000000u;
        if (ws < 4) continue;
        for (x = cx - half; x < cx + half; x++) {
            int d = x - cx, sx = cx + d * 256 / ws, grow = 256 + (q / 3) * (d < 0 ? -d : d) / (cx > 0 ? cx : 1) * (p < 128 ? -1 : 1) / 2;
            int sy = cy + (y - cy) * 256 / (grow > 32 ? grow : 32);
            if (x < 0 || x >= w || sx < 0 || sx >= w || sy < 0 || sy >= h) continue;
            o[x] = dim(src[(long)sy * w + sx], shade);
        }
    }
}

/* small squares change in a random order */
static void trans_dissolve(uint32_t *out, int os, const uint32_t *a, const uint32_t *b, int w, int h, int p) {
    int x, y;
    int bs = h / 54 > 2 ? h / 54 : 2;
    for (y = 0; y < h; y++) {
        uint32_t *o = out + (long)y * os;
        const uint32_t *ra = a + (long)y * w, *rb = b + (long)y * w;
        int by = y / bs;
        for (x = 0; x < w; x += bs) {
            uint32_t hsh = (uint32_t)(x / bs) * 73856093u ^ (uint32_t)by * 19349663u;
            int n = w - x < bs ? w - x : bs;
            hsh ^= hsh >> 13; hsh *= 0x5bd1e995u; hsh ^= hsh >> 15;
            memcpy(o + x, (int)(hsh & 255) < p ? rb + x : ra + x, (size_t)n * 4);
        }
    }
}

/* One picture of a transition: from a to b, progress p 0..256 (real pixels) */
void trans_frame(uint32_t *out, int os, const uint32_t *a, const uint32_t *b, int w, int h, int type, int p) {
    int x, y;
    if (p >= 256) type = T_NONE;
    if (p < 0) p = 0;
    switch (type) {
    case T_FADE:
        for (y = 0; y < h; y++) {
            uint32_t *o = out + (long)y * os;
            const uint32_t *ra = a + (long)y * w, *rb = b + (long)y * w;
            for (x = 0; x < w; x++) o[x] = blend2(ra[x], rb[x], p);
        }
        return;
    case T_PUSH: {                      /* both move: the old one is pushed out to the left */
        int off = (int)((long)w * p / 256);
        for (y = 0; y < h; y++) {
            uint32_t *o = out + (long)y * os;
            memcpy(o, a + (long)y * w + off, (size_t)(w - off) * 4);
            memcpy(o + w - off, b + (long)y * w, (size_t)off * 4);
        }
        return;
    }
    case T_WIPE: trans_wipe(out, os, a, b, w, h, p); return;
    case T_SPLIT: {                     /* opens from the middle like a door */
        int half = w / 2 * p / 256, l = w / 2 - half, r = w / 2 + half;
        for (y = 0; y < h; y++) {
            uint32_t *o = out + (long)y * os;
            const uint32_t *ra = a + (long)y * w, *rb = b + (long)y * w;
            memcpy(o, ra + half, (size_t)l * 4);                         /* the two halves slide apart */
            memcpy(o + l, rb + l, (size_t)(r - l) * 4);
            memcpy(o + r, ra + w / 2, (size_t)(w - r) * 4);
        }
        return;
    }
    case T_COVER: trans_cover(out, os, a, b, w, h, p); return;
    case T_UNCOVER:                     /* "Shrink": the old slide gets smaller and fades away */
        for (y = 0; y < h; y++) memcpy(out + (long)y * os, b + (long)y * w, (size_t)w * 4);
        scaled_over(out, os, a, w, h, 256 - p * 3 / 8, 256 - p);
        return;
    case T_ZOOM:                        /* the new slide comes closer from the middle */
        for (y = 0; y < h; y++) {
            uint32_t *o = out + (long)y * os;
            const uint32_t *ra = a + (long)y * w;
            for (x = 0; x < w; x++) o[x] = dim(ra[x], 256 - p / 2);
        }
        scaled_over(out, os, b, w, h, 64 + p * 3 / 4, p < 128 ? p * 2 : 256);
        return;
    case T_CIRCLE: trans_circle(out, os, a, b, w, h, p); return;
    case T_BLINDS: {                    /* the slats turn one after the other, top first */
        int n = 8, band = (h + n - 1) / n, delay = 28;
        for (y = 0; y < h; y++) {
            int k = y / band, pk = p * (256 + (n - 1) * delay) / 256 - k * delay;
            if (pk < 0) pk = 0;
            if (pk > 256) pk = 256;
            memcpy(out + (long)y * os, (y % band) < band * pk / 256 ? b + (long)y * w : a + (long)y * w, (size_t)w * 4);
        }
        return;
    }
    case T_CUBE: trans_cube(out, os, a, b, w, h, p); return;
    case T_FLIP: trans_flip(out, os, a, b, w, h, p); return;
    case T_DISSOLVE: trans_dissolve(out, os, a, b, w, h, p); return;
    case T_BLACK: {                     /* to black, then the new slide comes out of the black */
        const uint32_t *src = p < 128 ? a : b;
        int k = p < 128 ? 256 - p * 2 : (p - 128) * 2;
        for (y = 0; y < h; y++) {
            uint32_t *o = out + (long)y * os;
            const uint32_t *r = src + (long)y * w;
            for (x = 0; x < w; x++) o[x] = dim(r[x], k);
        }
        return;
    }
    case T_CLOCK: {                     /* a hand goes around like on a clock */
        int lim = p * 16, cx = w / 2, cy = h / 2;
        for (y = 0; y < h; y++) {
            uint32_t *o = out + (long)y * os;
            const uint32_t *ra = a + (long)y * w, *rb = b + (long)y * w;
            for (x = 0; x < w; x++) o[x] = clock_angle(x - cx, y - cy) < lim ? rb[x] : ra[x];
        }
        return;
    }
    default:
        for (y = 0; y < h; y++) memcpy(out + (long)y * os, b + (long)y * w, (size_t)w * 4);
    }
}

/* --- Animations of single objects ------------------------------------------------
   The animated objects of a slide come in groups: a group starts with a click
   ("On Click"); "With Previous" plays at the same time as the one before,
   "After Previous" right after it. Animations before the first click start by
   themselves when the slide appears (group 0). */
const char *anim_name(int a) {
    static const char *n[AN_COUNT] = {"None", "Appear", "Fade", "Fly In", "Zoom", "Wipe", "Float In"};
    return a >= 0 && a < AN_COUNT ? n[a] : "";
}

#define ANIM_MS 520
static const Slide *sk_slide;
static int sk_group[MAX_OBJS], sk_phase[MAX_OBJS], sk_limit, sk_ngroups, sk_hide_from = -1;

static int skip_obj(const Obj *o) {
    int i;
    if (!sk_slide || o < sk_slide->o || o >= sk_slide->o + sk_slide->n) return 0;
    i = (int)(o - sk_slide->o);
    if (!o->anim) return 0;
    if (sk_group[i] < sk_limit) return 0;
    if (sk_group[i] == sk_limit && sk_phase[i] < sk_hide_from) return 0;     /* earlier in the group playing now */
    return 1;
}

/* work out groups and phases of a slide; returns the number of groups (with group 0) */
static int anim_plan(const Slide *s) {
    int order[MAX_OBJS], n = 0, g = 0, ph = 0;
    for (int i = 0; i < s->n; i++) { sk_group[i] = -1; sk_phase[i] = 0; if (s->o[i].anim) order[n++] = i; }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && s->o[order[j - 1]].anim_order > s->o[order[j]].anim_order; j--) { int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t; }
    for (int k = 0; k < n; k++) {
        const Obj *o = &s->o[order[k]];
        if (o->anim_start == AS_CLICK) { g++; ph = 0; }
        else if (o->anim_start == AS_AFTER && k > 0) ph++;
        sk_group[order[k]] = g;
        sk_phase[order[k]] = ph;
    }
    sk_slide = s;
    sk_ngroups = g + 1;
    return g + 1;
}

/* the picture of slide s with groups below 'limit' shown (and, of group 'limit', phases below 'phase') */
static void picture_upto(CWindow *o, int ox, int oy, int dw, const Slide *s, int limit, int phase) {
    anim_plan(s);
    sk_limit = limit;
    sk_hide_from = phase;
    render_skip = skip_obj;
    c_fill(o, 0, 0, o->w, o->h, C_RGB(0, 0, 0));
    render_slide(o, ox, oy, dw, s, RM_SHOW);
    render_skip = 0;
}

static int phase_count(const Slide *s, int g) {
    int m = -1;
    for (int i = 0; i < s->n; i++) if (s->o[i].anim && sk_group[i] == g && sk_phase[i] > m) m = sk_phase[i];
    return m + 1;
}

/* one object: its box in real pixels (a little bigger, for lines and shadows) */
static void obj_box(const Obj *o, int ox, int oy, int dw, int S, int *x0, int *y0, int *x1, int *y1) {
    float k = (float)dw / SLIDE_W;
    int ax = o->w < 0 ? o->x + o->w : o->x, ay = o->h < 0 ? o->y + o->h : o->y, pad = o->line_w + 4;
    *x0 = (int)((ox + (ax - pad) * k) * S); *y0 = (int)((oy + (ay - pad) * k) * S);
    *x1 = (int)((ox + (ax + abs(o->w) + pad) * k) * S) + 1; *y1 = (int)((oy + (ay + abs(o->h) + pad) * k) * S) + 1;
}

/* Play one phase of a group: the objects come in over 'base' (pictures in real pixels, W x H).
   Returns 1 when a key or click asked to finish at once. */
static int play_phase(CWindow *out_win, uint32_t *out, int os, const uint32_t *base, CWindow *layer,
                      int ox, int oy, int dw, const Slide *s, int g, int ph, void (*show)(void)) {
    int W = layer->pw, H = layer->ph, S = layer->scale, idx[MAX_OBJS], n = 0, stop = 0;
    unsigned long long t0;
    CEvent e;
    (void)out_win;
    memset(layer->pixels, 0, (size_t)W * H * 4);
    for (int i = 0; i < s->n; i++)
        if (s->o[i].anim && sk_group[i] == g && sk_phase[i] == ph) {
            idx[n++] = i;
            render_part(layer, ox, oy, dw, s, RM_SHOW, 0, i, i + 1);
        }
    if (!n) return 0;
    t0 = c_millis();
    for (;;) {
        int t = (int)((c_millis() - t0) * 256 / ANIM_MS), e8;
        if (t >= 256) break;
        e8 = ease(t);
        for (int y = 0; y < H; y++) memcpy(out + (long)y * os, base + (long)y * W, (size_t)W * 4);
        for (int k = 0; k < n; k++) {
            const Obj *o = &s->o[idx[k]];
            int x0, y0, x1, y1, dy = 0, alpha = 255, zk = 256, wipe;
            obj_box(o, ox, oy, dw, S, &x0, &y0, &x1, &y1);
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > W) x1 = W;
            if (y1 > H) y1 = H;
            wipe = x1;
            switch (o->anim) {
            case AN_FADE: alpha = e8 * 255 / 256; break;
            case AN_FLY: dy = (H - y0) * (256 - e8) / 256; break;
            case AN_ZOOM: zk = 64 + e8 * 3 / 4; alpha = t < 128 ? t * 2 : 255; break;
            case AN_WIPE: wipe = x0 + (x1 - x0) * e8 / 256; break;
            case AN_FLOAT: dy = 60 * S * (256 - e8) / 256; alpha = e8 * 255 / 256; break;
            default: alpha = 255; break;                    /* Appear */
            }
            if (o->anim == AN_APPEAR) continue;
            if (zk != 256) {                                /* grows from its middle */
                int cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hw = (x1 - x0) * zk / 512 + 1, hh = (y1 - y0) * zk / 512 + 1;
                for (int y = cy - hh; y < cy + hh; y++) {
                    if (y < 0 || y >= H) continue;
                    for (int x = cx - hw; x < cx + hw; x++) {
                        int sx = cx + (x - cx) * 256 / zk, sy = cy + (y - cy) * 256 / zk;
                        uint32_t c;
                        if (x < 0 || x >= W || sx < x0 || sx >= x1 || sy < y0 || sy >= y1) continue;
                        c = layer->pixels[(long)sy * W + sx];
                        if (c >> 24) out[(long)y * os + x] = c_mix(out[(long)y * os + x], c, alpha);
                    }
                }
                continue;
            }
            for (int y = y0; y < y1; y++) {
                int ty = y + dy;
                const uint32_t *src = layer->pixels + (long)y * W;
                uint32_t *o2;
                if (ty < 0 || ty >= H) continue;
                o2 = out + (long)ty * os;
                for (int x = x0; x < wipe; x++) {
                    uint32_t c = src[x];
                    if (c >> 24) o2[x] = c_mix(o2[x], c, alpha);
                }
            }
        }
        show();
        if (c_event(&e, 0) && (e.type == EV_KEY || e.type == EV_MOUSE_DOWN || e.type == EV_RIGHT_CLICK)) { stop = 1; break; }
    }
    return stop;
}

/* --- The show ----------------------------------------------------------------- */
/* A: what is shown, B: what comes next, N: the following slide, drawn ahead
   while the audience looks at A (so the next click starts at once), L: one
   layer for objects that come in */
static CWindow sw, A, B, N, L;
static int ox, oy, dw, n_index = -2, step;

/* slide i with its first 'limit' animation groups shown (-1: all of them) */
static void picture(CWindow *o, int i, int limit) {
    if (i >= 0 && i < nslides) picture_upto(o, ox, oy, dw, slides[i], limit < 0 ? 1 << 20 : limit, -1);
    else {
        c_fill(o, 0, 0, o->w, o->h, C_RGB(0, 0, 0));
        if (i == nslides) {
            const char *t = "End of slide show, click to exit.";
            c_text(o, (o->w - c_text_width(t, C_FONT_NORMAL)) / 2, 24, t, C_FONT_NORMAL, C_RGB(200, 200, 200));
        }
    }
}

/* the picture of slide i (nothing animated shown yet) into B: ready made if it was drawn ahead */
static void picture_b(int i, int limit) {
    if (n_index == i && limit == 0 && N.pixels) {
        CWindow t = B; B = N; N = t;
        n_index = -2;
    } else picture(&B, i, limit);
}

static void show_picture(CWindow *o) {
    memcpy(sw.pixels, o->pixels, (size_t)sw.pw * sw.ph * 4);
    c_present(&sw);
}

static void present_sw(void) { c_present(&sw); }

/* Play the transition from A to B; any key or click finishes it at once */
static void play(int type, int ms) {
    unsigned long long t0 = c_millis();
    CEvent e;
    if (type != T_NONE) {
        for (;;) {
            int t = (int)((c_millis() - t0) * 256 / (ms > 0 ? ms : 1));
            if (t >= 256) break;
            trans_frame(sw.pixels, sw.pw, A.pixels, B.pixels, sw.pw, sw.ph, type, ease(t));
            c_present(&sw);
            if (c_event(&e, 0) && (e.type == EV_KEY || e.type == EV_MOUSE_DOWN || e.type == EV_RIGHT_CLICK)) break;
        }
    }
    show_picture(&B);
}

/* group g of slide i comes in; afterwards A shows the slide with groups 0..g */
static void play_group(int i, int g) {
    const Slide *s = slides[i];
    int phases;
    anim_plan(s);
    phases = phase_count(s, g);
    if (L.pixels)
        for (int ph = 0; ph < phases; ph++) {
            picture_upto(&B, ox, oy, dw, s, g, ph);                 /* everything before this phase */
            anim_plan(s);
            if (play_phase(&sw, sw.pixels, sw.pw, B.pixels, &L, ox, oy, dw, s, g, ph, present_sw)) break;
        }
    picture(&A, i, g + 1);
    show_picture(&A);
}

static int groups_of(int i) { return i >= 0 && i < nslides ? anim_plan(slides[i]) : 1; }

static void go(int *i, int to, int animate) {
    if (to < 0) to = 0;
    if (to > nslides) to = nslides;
    if (to == *i) return;
    picture_b(to, animate ? 0 : -1);
    if (animate && to < nslides) play(slides[to]->trans, slides[to]->trans_ms);
    else show_picture(&B);
    *i = to;
    { CWindow t = A; A = B; B = t; }        /* what is shown is "A" again */
    step = animate ? 0 : groups_of(to);
    if (animate && to < nslides) {          /* what starts by itself */
        anim_plan(slides[to]);
        if (phase_count(slides[to], 0)) play_group(to, 0);
        step = 1;
    }
}

/* one step on: the next group of animations, or the next slide */
static void forward(int *i) {
    if (*i < nslides && step < groups_of(*i)) { play_group(*i, step); step++; }
    else go(i, *i + 1, 1);
}

/* one step back: without animation */
static void backward(int *i) {
    if (*i < nslides && step > 1 && groups_of(*i) > 1) {
        step--;
        picture(&A, *i, step);
        show_picture(&A);
    } else if (*i > 0) go(i, *i - 1, 0);
}

/* Bring the glass look back for the editor (the SDK remembers the look of the
   last window that was opened, and the show window has none). */
static void restore_look(CWindow *editor) {
    CWindow t;
    if (!(editor->flags & WINDOW_TRANSPARENT)) return;
    memset(&t, 0, sizeof(t));
    if (c_window_open(&t, 8, 8, "", WINDOW_PANEL | WINDOW_TRANSPARENT) == 0) {
        c_window_close(&t);
        if (t.pixels != t.shown) free(t.pixels);
    }
}

int show_run(CWindow *editor, int start) {
    CSysInfo info;
    CEvent e;
    int i = -1, W, H, number = 0, blank = 0, done = 0;
    c_sysinfo(&info);
    W = info.screen_w; H = info.screen_h;
    memset(&sw, 0, sizeof(sw));
    /* the system's full screen: the keys come here, and the person can always get out (mouse at the top, Win, F11) */
    if (c_window_open(&sw, W, H, "Slide Show", WINDOW_FULLSCREEN) < 0) return start;
    dw = W;
    if (W * 9 / 16 > H) dw = H * 16 / 9;
    ox = (W - dw) / 2;
    oy = (H - dw * 9 / 16) / 2;
    off_init(&A, W, H);
    off_init(&B, W, H);
    off_init(&N, W, H);
    off_init(&L, W, H);
    n_index = -2;                           /* the slides may have changed since the last show */
    picture(&A, -1, 0);                     /* start from black */
    show_picture(&A);
    go(&i, start, 1);
    while (!done) {
        int next = 0, prev = 0;
        if (!c_event(&e, 0)) {
            /* nothing to do: draw the next slide ahead, then wait */
            if (i < nslides && n_index != i + 1 && N.pixels) { picture(&N, i + 1, 0); n_index = i + 1; continue; }
            if (!c_event(&e, -1)) continue;
        }
        if (e.type == EV_CLOSE) break;
        if (e.type == EV_RESIZE && e.window == sw.id && (e.x != W || e.y != H)) break;     /* full screen left (title bar, F11) */
        if (e.type == EV_RIGHT_CLICK && e.window == sw.id) {   /* right button: one slide back */
            if (blank) { blank = 0; show_picture(&A); continue; }
            prev = 1;
        } else if (e.type == EV_MOUSE_DOWN && e.window == sw.id) {
            if (blank) { blank = 0; show_picture(&A); continue; }
            if (e.buttons & 2) prev = 1; else next = 1;
        } else if (e.type == EV_WHEEL) {
            if (e.wheel < 0) next = 1; else prev = 1;
        } else if (e.type == EV_KEY) {
            int k = e.key;
            if (k >= '0' && k <= '9') { number = number * 10 + (k - '0'); continue; }
            if (blank && k != K_ESC) {      /* any key brings the slide back */
                blank = 0;
                show_picture(&A);
                continue;
            }
            if (k == K_ENTER && number) { go(&i, number - 1, 0); number = 0; continue; }
            number = 0;
            if (k == K_ESC || k == '-') done = 1;
            else if (k == K_RIGHT || k == K_DOWN || k == K_PAGE_DOWN || k == ' ' || k == K_ENTER || k == 'n' || k == 'N') next = 1;
            else if (k == K_LEFT || k == K_UP || k == K_PAGE_UP || k == K_BACKSPACE || k == 'p' || k == 'P') prev = 1;
            else if (k == K_HOME) go(&i, 0, 0);
            else if (k == K_END) go(&i, nslides - 1, 0);
            else if (k == 'b' || k == 'B' || k == '.' || k == 'w' || k == 'W' || k == ',') {
                CColor c = (k == 'w' || k == 'W' || k == ',') ? C_RGB(255, 255, 255) : C_RGB(0, 0, 0);
                for (long q = 0; q < (long)sw.pw * sw.ph; q++) sw.pixels[q] = c;
                c_present(&sw);
                blank = 1;
            }
        }
        if (next) { if (i >= nslides) done = 1; else forward(&i); }
        if (prev) backward(&i);
    }
    c_window_close(&sw);
    if (sw.pixels != sw.shown) free(sw.pixels);
    restore_look(editor);
    return i >= nslides ? nslides - 1 : i < 0 ? 0 : i;
}

/* Play the transition of the current slide on the canvas (Transitions tab) */
void show_preview(CWindow *win, int x, int y, int w) {
    static CWindow pa, pb;
    static uint32_t *frame;
    int h = w * 9 / 16, S = win->scale, type = slides[cur]->trans, ms = slides[cur]->trans_ms;
    unsigned long long t0;
    CEvent e;
    off_init(&pa, w, h);
    off_init(&pb, w, h);
    frame = realloc(frame, (size_t)pa.pw * pa.ph * 4);
    if (!frame || !pa.pixels || !pb.pixels) return;
    c_fill(&pa, 0, 0, w, h, C_RGB(0, 0, 0));
    if (cur > 0) render_slide(&pa, 0, 0, w, slides[cur - 1], RM_SHOW);
    c_fill(&pb, 0, 0, w, h, C_RGB(0, 0, 0));
    render_slide(&pb, 0, 0, w, slides[cur], RM_SHOW);
    if (type == T_NONE) type = T_FADE;
    t0 = c_millis();
    for (;;) {
        int t = (int)((c_millis() - t0) * 256 / (ms > 0 ? ms : 1));
        trans_frame(frame, pa.pw, pa.pixels, pb.pixels, pa.pw, pa.ph, type, t >= 256 ? 256 : ease(t));
        c_clip(win, 0, 0, 0, 0);
        blit(win, x * S, y * S, frame, pa.pw, pa.ph);
        c_present_rect(win, x, y, w, h);
        if (t >= 256) break;
        if (c_event(&e, 0) && (e.type == EV_KEY || e.type == EV_MOUSE_DOWN)) break;
    }
}

/* Play the animations of the current slide on the canvas (Animations tab) */
static CWindow *pv_win;
static uint32_t *pv_frame;
static int pv_x, pv_y, pv_w, pv_h, pv_pw, pv_ph;

static void pv_show(void) {
    int S = pv_win->scale;
    c_clip(pv_win, 0, 0, 0, 0);
    blit(pv_win, pv_x * S, pv_y * S, pv_frame, pv_pw, pv_ph);
    c_present_rect(pv_win, pv_x, pv_y, pv_w, pv_h);
}

void anim_preview(CWindow *win, int x, int y, int w) {
    static CWindow pa, pl;
    const Slide *s = slides[cur];
    int h = w * 9 / 16, groups;
    off_init(&pa, w, h);
    off_init(&pl, w, h);
    pv_frame = realloc(pv_frame, (size_t)pa.pw * pa.ph * 4);
    if (!pv_frame || !pa.pixels || !pl.pixels) return;
    pv_win = win; pv_x = x; pv_y = y; pv_w = w; pv_h = h; pv_pw = pa.pw; pv_ph = pa.ph;
    groups = anim_plan(s);
    picture_upto(&pa, 0, 0, w, s, 0, -1);
    memcpy(pv_frame, pa.pixels, (size_t)pa.pw * pa.ph * 4);
    pv_show();
    for (int g = 0; g < groups; g++) {
        int phases;
        unsigned long long t0 = c_millis();
        anim_plan(s);
        phases = phase_count(s, g);
        if (g > 0) while (c_millis() - t0 < 350) { CEvent e; if (c_event(&e, 20) && (e.type == EV_KEY || e.type == EV_MOUSE_DOWN)) return; }
        for (int ph = 0; ph < phases; ph++) {
            picture_upto(&pa, 0, 0, w, s, g, ph);
            anim_plan(s);
            if (play_phase(win, pv_frame, pa.pw, pa.pixels, &pl, 0, 0, w, s, g, ph, pv_show)) return;
        }
    }
    picture_upto(&pa, 0, 0, w, s, 1 << 20, -1);
    memcpy(pv_frame, pa.pixels, (size_t)pa.pw * pa.ph * 4);
    pv_show();
}
