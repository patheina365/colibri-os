/* Browser -- pictures. The system's file reader decodes them (PNG, JPEG, GIF, BMP: c_image_decode asks
   it, sdk/lib/read.c); inflate is the SDK's (sdk/lib/pack.c). This fills the browser's Image
   and adds .ico (site icons), which only the browser needs. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "browser.h"

static unsigned le16(const unsigned char *p) { return p[0] | p[1] << 8; }
static unsigned le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

/* an .ico picture stored as a bitmap without file header (32, 24, 8 or 4 bits) */
static uint32_t *ico_dib(const unsigned char *d, size_t n, int *W, int *H, int *alpha) {
    if (n < 40) return 0;
    unsigned hs = le32(d);
    int w = (int)le32(d + 4), h = (int)le32(d + 8) / 2, bpp = le16(d + 14);
    unsigned colors = le32(d + 32);
    if (hs < 40 || hs > n || w <= 0 || h <= 0 || w > 512 || h > 512) return 0;
    if (bpp != 32 && bpp != 24 && bpp != 8 && bpp != 4) return 0;
    const unsigned char *pal = d + hs;
    unsigned npal = bpp <= 8 ? (colors ? colors : 1u << bpp) : 0;
    const unsigned char *px = pal + npal * 4;
    size_t stride = (((size_t)w * bpp + 31) / 32) * 4, mstride = (((size_t)w + 31) / 32) * 4;
    const unsigned char *mask = px + stride * h;
    if ((size_t)(px - d) + stride * h > n) return 0;
    int has_mask = (size_t)(mask - d) + mstride * h <= n;
    uint32_t *out = malloc((size_t)w * h * 4);
    if (!out) return 0;
    int any_alpha = 0;
    for (int y = 0; y < h; y++) {
        const unsigned char *row = px + stride * (h - 1 - y);     /* bottom-up */
        for (int x = 0; x < w; x++) {
            uint32_t c;
            if (bpp == 32) { c = le32(row + x * 4); if (c >> 24) any_alpha = 1; }
            else if (bpp == 24) c = 0xFF000000u | row[x * 3] | row[x * 3 + 1] << 8 | row[x * 3 + 2] << 16;
            else {
                unsigned i = bpp == 8 ? row[x] : (row[x / 2] >> (x & 1 ? 0 : 4)) & 15;
                c = i < npal ? (0xFF000000u | le32(pal + i * 4)) : 0xFF000000u;
            }
            out[(size_t)y * w + x] = c;
        }
    }
    /* without alpha in the pixels, the 1-bit mask says what is see-through */
    if (bpp != 32 || !any_alpha) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                uint32_t *c = &out[(size_t)y * w + x];
                int clear = has_mask && (mask[mstride * (h - 1 - y) + x / 8] >> (7 - (x & 7)) & 1);
                *c = clear ? 0 : (*c | 0xFF000000u);
            }
    }
    *W = w; *H = h; *alpha = 1;
    return out;
}

/* .ico: several sizes in one file -- take the one nearest to 64 pixels */
static uint32_t *ico_decode(const unsigned char *d, size_t n, int *W, int *H, int *alpha) {
    int count = le16(d + 4), best = -1, best_score = 1 << 30;
    for (int i = 0; i < count && 6 + i * 16 + 16 <= (int)n; i++) {
        const unsigned char *e = d + 6 + i * 16;
        int w = e[0] ? e[0] : 256;
        int score = w >= 32 ? abs(w - 64) : 1000 + (32 - w);   /* big enough beats close */
        if (score < best_score) { best_score = score; best = i; }
    }
    if (best < 0) return 0;
    const unsigned char *e = d + 6 + best * 16;
    size_t size = le32(e + 8), off = le32(e + 12);
    if (off >= n || size > n - off) return 0;
    const unsigned char *p = d + off;
    if (size >= 8 && !memcmp(p, "\x89PNG", 4)) return c_image_decode(p, size, W, H, alpha);
    return ico_dib(p, size, W, H, alpha);
}

/* Pages often send huge originals (6000 x 3500 = 84 MB as pixels) and show them
   500 points wide. Keep at most this many pixels; the layout still gets the real size. */
#define KEEP_SIDE 2048
#define KEEP_PIXELS (2048 * 1536)

static uint32_t *shrink(uint32_t *px, int w, int h, int *nw, int *nh) {
    double f = 1;
    if (w > KEEP_SIDE) f = (double)w / KEEP_SIDE;
    if (h / f > KEEP_SIDE) f = (double)h / KEEP_SIDE;
    if ((double)w * h / (f * f) > KEEP_PIXELS) f = sqrt((double)w * h / KEEP_PIXELS);
    int W = (int)(w / f), H = (int)(h / f);
    if (W < 1) W = 1;
    if (H < 1) H = 1;
    uint32_t *out = malloc((size_t)W * H * 4);
    if (!out) return 0;
    /* each new pixel: the average of the source block under it */
    for (int y = 0; y < H; y++) {
        int y0 = (int)((long long)y * h / H), y1 = (int)((long long)(y + 1) * h / H);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < W; x++) {
            int x0 = (int)((long long)x * w / W), x1 = (int)((long long)(x + 1) * w / W);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned a = 0, r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1; yy++) {
                const uint32_t *row = px + (size_t)yy * w;
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t p = row[xx];
                    a += p >> 24; r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; n++;
                }
            }
            out[(size_t)y * W + x] = ((a / n) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    }
    *nw = W;
    *nh = H;
    return out;
}

int image_decode(const unsigned char *data, size_t len, Image *out) {
    int w = 0, h = 0, alpha = 0;
    uint32_t *px;
    if (len >= 6 && data[0] == 0 && data[1] == 0 && data[2] == 1 && data[3] == 0) px = ico_decode(data, len, &w, &h, &alpha);
    else px = c_image_decode(data, len, &w, &h, &alpha);
    if (!px) return -1;
    out->nat_w = w;
    out->nat_h = h;
    if (w > KEEP_SIDE || h > KEEP_SIDE || (long)w * h > KEEP_PIXELS) {
        int nw, nh;
        uint32_t *small = shrink(px, w, h, &nw, &nh);
        if (small) { free(px); px = small; w = nw; h = nh; }
    }
    out->px = px;
    out->w = w;
    out->h = h;
    out->has_alpha = alpha;
    return 0;
}

void image_free_pixels(Image *im) {
    free(im->px);
    free(im->scaled);
    im->px = 0;
    im->scaled = 0;
    im->sw = im->sh = 0;
}
