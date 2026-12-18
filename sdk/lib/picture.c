/* Colibri SDK -- a picture in a program: with smaller copies of itself (c_picture: smooth and fast when small,
   zoom), turned. Reading picture files is the file reader's work (reader/picture.c): c_image_decode and
   c_image_load ask it (sdk/lib/read.c); packing and unpacking are pack.c's. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "colibri.h"

uint32_t *c_image_turned(uint32_t *px, int *w, int *h, int quarters) {
    long W = *w, H = *h;
    uint32_t *out;
    quarters &= 3;
    if (!quarters) return px;
    out = malloc((size_t)W * (size_t)H * 4);
    if (out)
        for (long y = 0; y < H; y++)
            for (long x = 0; x < W; x++)
                out[quarters == 1 ? x * H + (H - 1 - y) : quarters == 2 ? (H - 1 - y) * W + (W - 1 - x) : (W - 1 - x) * H + y] = px[y * W + x];
    free(px);
    if (quarters & 1) { *w = (int)H; *h = (int)W; }
    return out;
}

/* --- A picture with smaller copies of itself --- */
int c_picture_make(CPicture *p, uint32_t *px, int w, int h) {
    memset(p, 0, sizeof(*p));
    p->w = w;
    p->h = h;
    p->px[0] = px;
    p->levels = px != 0;
    while (p->levels && p->levels < 16 && w > 1 && h > 1 && (w > 32 || h > 32)) {     /* each one half as big, 2 x 2 pixels become one */
        const uint32_t *a = p->px[p->levels - 1];
        int nw = w / 2, nh = h / 2;
        uint32_t *b = malloc((size_t)nw * nh * 4);
        if (!b) break;
        for (int y = 0; y < nh; y++)
            for (int x = 0; x < nw; x++) {
                const uint32_t *q = a + (size_t)(2 * y) * w + 2 * x;
                uint32_t c[4] = {q[0], q[1], q[w], q[w + 1]}, al = 0, r = 0, g = 0, bl = 0;
                for (int i = 0; i < 4; i++) {
                    uint32_t k = c[i] >> 24;
                    al += k; r += (c[i] >> 16 & 255) * k; g += (c[i] >> 8 & 255) * k; bl += (c[i] & 255) * k;
                }
                b[(size_t)y * nw + x] = al ? (al / 4) << 24 | (r / al) << 16 | (g / al) << 8 | bl / al : 0;
            }
        p->px[p->levels++] = b;
        w = nw;
        h = nh;
    }
    return px ? 0 : -1;
}

void c_picture_free(CPicture *p) {
    for (int i = 0; i < p->levels; i++) free(p->px[i]);
    memset(p, 0, sizeof(*p));
}

void c_picture_draw(CWindow *win, const CPicture *p, int x, int y, int w, int h) {
    int S = win->scale, l = 0, pw = p->w, ph = p->h;
    if (!p->levels || w <= 0 || h <= 0) return;
    if ((long)w * S >= 4L * pw) {                                           /* close up: every pixel is a square */
        long X = (long)x * S, Y = (long)y * S, W = (long)w * S, H = (long)h * S;
        for (int j = win->cy0 > Y ? win->cy0 : (int)Y; j < win->cy1 && j < Y + H; j++) {
            const uint32_t *r = p->px[0] + (size_t)((j - Y) * ph / H) * pw;
            uint32_t *d = win->pixels + (size_t)j * win->pw;
            for (int i = win->cx0 > X ? win->cx0 : (int)X; i < win->cx1 && i < X + W; i++) d[i] = c_mix(d[i], r[(i - X) * pw / W], 255);
        }
        return;
    }
    while (l + 1 < p->levels && pw / 2 >= w * S) { l++; pw /= 2; ph /= 2; }
    c_image_scaled(win, x, y, w, h, p->px[l], pw, ph, 0);
}
