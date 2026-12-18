/* Colibri SDK -- pictures and unpacking, shared by all apps.
   PNG, JPEG (baseline + progressive, turned as the camera was held), GIF (first frame),
   BMP, Windows icons, QOI
   -> 0xAARRGGBB pixels; DEFLATE with zlib and gzip wrappers.
   (Comes from the browser's decoder; BMP from PowerBird.) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "colibri.h"
#include "image.h"

typedef struct { int w, h; uint32_t *px; int has_alpha; } Image;
typedef struct { char *data; size_t len, cap; } Buf;
static void buf_add(Buf *b, const void *p, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 256;
        char *d;
        while (cap < b->len + n + 1) cap *= 2;
        d = realloc(b->data, cap);
        if (!d) return;
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
    b->data[b->len] = 0;
}
static void buf_free(Buf *b) { free(b->data); b->data = 0; b->len = b->cap = 0; }

/* ============================== inflate ============================== */
typedef struct {
    const unsigned char *in;
    size_t len, pos;
    uint32_t bits;
    int nbits;
    unsigned char *out;
    size_t olen, ocap, most;                /* most: more output is an error (0: 512 MB) */
    int error;
} Inf;

typedef struct {
    unsigned short fast[512];       /* first 9 bits: (len << 12) | symbol, 0 = slow path */
    unsigned short count[16];
    unsigned short symbols[320];
} Huff;

static inline uint32_t getbits(Inf *s, int n) {
    while (s->nbits < n) {
        if (s->pos >= s->len) { s->error = 1; return 0; }
        s->bits |= (uint32_t)s->in[s->pos++] << s->nbits;
        s->nbits += 8;
    }
    uint32_t v = s->bits & ((1u << n) - 1);
    s->bits >>= n;
    s->nbits -= n;
    return v;
}

static int build(Huff *h, const unsigned char *lengths, int n) {
    unsigned short offs[16];
    memset(h->count, 0, sizeof(h->count));
    memset(h->fast, 0, sizeof(h->fast));
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (int i = 1; i < 15; i++) offs[i + 1] = offs[i] + h->count[i];
    for (int i = 0; i < n; i++) if (lengths[i]) h->symbols[offs[lengths[i]]++] = (unsigned short)i;
    /* fast table: canonical codes of up to 9 bits, bit-reversed */
    int code = 0, k = 0;
    for (int len = 1; len <= 9; len++) {
        for (int i = 0; i < h->count[len]; i++, k++, code++) {
            int rev = 0;
            for (int b = 0; b < len; b++) if (code & (1 << b)) rev |= 1 << (len - 1 - b);
            for (int fill = rev; fill < 512; fill += 1 << len) h->fast[fill] = (unsigned short)((len << 12) | h->symbols[k]);
        }
        code <<= 1;
    }
    return 0;
}

static int decode(Inf *s, const Huff *h) {
    while (s->nbits < 9 && s->pos < s->len) { s->bits |= (uint32_t)s->in[s->pos++] << s->nbits; s->nbits += 8; }
    if (s->nbits >= 9 || s->nbits > 0) {
        unsigned short f = h->fast[s->bits & 511];
        int fl = f >> 12;
        if (f && fl <= s->nbits) { s->bits >>= fl; s->nbits -= fl; return f & 0xFFF; }
    }
    /* slow: bit by bit */
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= (int)getbits(s, 1);
        if (s->error) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbols[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s->error = 1;
    return -1;
}

static int out_reserve(Inf *s, size_t n) {
    size_t most = s->most ? s->most : (size_t)512 * 1024 * 1024;
    if (s->olen + n <= s->ocap) return 1;
    if (s->olen + n > most) return 0;
    size_t cap = s->ocap ? s->ocap : 65536;
    while (cap < s->olen + n) cap *= 2;
    if (cap > most) cap = most;
    unsigned char *o = realloc(s->out, cap);
    if (!o) return 0;
    s->out = o;
    s->ocap = cap;
    return 1;
}

static const unsigned short len_base[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                          67, 83, 99, 115, 131, 163, 195, 227, 258};
static const unsigned char len_extra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const unsigned short dist_base[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                           1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const unsigned char dist_extra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11,
                                           12, 12, 13, 13};

static int codes(Inf *s, const Huff *lit, const Huff *dist) {
    for (;;) {
        int sym = decode(s, lit);
        if (sym < 0 || s->error) return -1;
        if (sym < 256) {
            if (!out_reserve(s, 1)) return -1;
            s->out[s->olen++] = (unsigned char)sym;
        } else if (sym == 256) return 0;
        else {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = len_base[sym] + (int)getbits(s, len_extra[sym]);
            int ds = decode(s, dist);
            if (ds < 0 || ds >= 30) return -1;
            size_t d = dist_base[ds] + getbits(s, dist_extra[ds]);
            if (s->error || d > s->olen) return -1;
            if (!out_reserve(s, len)) return -1;
            unsigned char *o = s->out + s->olen;
            const unsigned char *from = o - d;
            if (d >= (size_t)len) memcpy(o, from, len);
            else for (int i = 0; i < len; i++) o[i] = from[i];
            s->olen += len;
        }
    }
}

static int inflate_run(Inf *s) {
    static Huff fixed_lit, fixed_dist;
    static int fixed_ready;
    int last;
    do {
        last = (int)getbits(s, 1);
        int type = (int)getbits(s, 2);
        if (s->error) return -1;
        if (type == 0) {
            s->bits = 0;
            s->nbits = 0;
            if (s->pos + 4 > s->len) return -1;
            unsigned len = s->in[s->pos] | (s->in[s->pos + 1] << 8);
            s->pos += 4;
            if (s->pos + len > s->len) return -1;
            if (!out_reserve(s, len)) return -1;
            memcpy(s->out + s->olen, s->in + s->pos, len);
            s->olen += len;
            s->pos += len;
        } else if (type == 1) {
            if (!fixed_ready) {
                unsigned char l[288];
                int i = 0;
                for (; i < 144; i++) l[i] = 8;
                for (; i < 256; i++) l[i] = 9;
                for (; i < 280; i++) l[i] = 7;
                for (; i < 288; i++) l[i] = 8;
                build(&fixed_lit, l, 288);
                for (i = 0; i < 30; i++) l[i] = 5;
                build(&fixed_dist, l, 30);
                fixed_ready = 1;
            }
            if (codes(s, &fixed_lit, &fixed_dist) < 0) return -1;
        } else if (type == 2) {
            static const unsigned char order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            int hlit = (int)getbits(s, 5) + 257, hdist = (int)getbits(s, 5) + 1, hclen = (int)getbits(s, 4) + 4;
            unsigned char lens[320];
            memset(lens, 0, sizeof(lens));
            for (int i = 0; i < hclen; i++) lens[order[i]] = (unsigned char)getbits(s, 3);
            Huff lh, lit, dist;
            build(&lh, lens, 19);
            int n = 0;
            unsigned char all[320];
            while (n < hlit + hdist) {
                int sym = decode(s, &lh);
                if (sym < 0 || s->error) return -1;
                if (sym < 16) all[n++] = (unsigned char)sym;
                else {
                    int rep, val = 0;
                    if (sym == 16) { if (!n) return -1; val = all[n - 1]; rep = 3 + (int)getbits(s, 2); }
                    else if (sym == 17) rep = 3 + (int)getbits(s, 3);
                    else rep = 11 + (int)getbits(s, 7);
                    if (n + rep > hlit + hdist) return -1;
                    while (rep--) all[n++] = (unsigned char)val;
                }
            }
            build(&lit, all, hlit);
            build(&dist, all + hlit, hdist);
            if (codes(s, &lit, &dist) < 0) return -1;
        } else return -1;
    } while (!last);
    return 0;
}

static unsigned char *inflate_most(const unsigned char *in, size_t len, size_t *out_len, size_t *used, size_t most, int strict) {
    Inf s;
    memset(&s, 0, sizeof(s));
    s.in = in;
    s.len = len;
    s.most = most;
    if (most && most < 65536) { s.out = malloc(most ? most : 1); s.ocap = s.out ? most : 0; }
    if (inflate_run(&s) < 0 && (s.olen == 0 || strict)) { free(s.out); return 0; }
    *out_len = s.olen;
    if (used) *used = s.pos;
    if (!s.out) s.out = malloc(1);
    return s.out;
}
static unsigned char *inflate_raw(const unsigned char *in, size_t len, size_t *out_len, size_t *used) { return inflate_most(in, len, out_len, used, 0, 0); }

static unsigned char *inflate_zlib(const unsigned char *in, size_t len, size_t *out_len) {
    if (len < 2) return 0;
    if ((in[0] & 15) != 8 || ((in[0] << 8) | in[1]) % 31) {
        return inflate_raw(in, len, out_len, 0);        /* some servers send raw deflate as "deflate" */
    }
    return inflate_raw(in + 2, len - 2, out_len, 0);
}

static unsigned char *inflate_gzip(const unsigned char *in, size_t len, size_t *out_len) {
    if (len < 18 || in[0] != 0x1F || in[1] != 0x8B || in[2] != 8) return 0;
    int flags = in[3];
    size_t p = 10;
    if (flags & 4) { if (p + 2 > len) return 0; p += 2 + (in[p] | (in[p + 1] << 8)); }
    if (flags & 8) { while (p < len && in[p]) p++; p++; }
    if (flags & 16) { while (p < len && in[p]) p++; p++; }
    if (flags & 2) p += 2;
    if (p >= len) return 0;
    return inflate_raw(in + p, len - p, out_len, 0);
}


/* ============================== pictures ============================== */
#define MAX_PIXELS (9000 * 7000)


/* --- PNG --------------------------------------------------------------------------------- */
static uint32_t be32(const unsigned char *p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
}

void image_unfilter_row(unsigned char *cur, const unsigned char *prev, size_t n, int bpp, int f) {
    for (size_t i = 0; i < n; i++) {
        int a = i >= (size_t)bpp ? cur[i - bpp] : 0;
        int b = prev ? prev[i] : 0;
        int c = (prev && i >= (size_t)bpp) ? prev[i - bpp] : 0;
        switch (f) {
        case 1: cur[i] = (unsigned char)(cur[i] + a); break;
        case 2: cur[i] = (unsigned char)(cur[i] + b); break;
        case 3: cur[i] = (unsigned char)(cur[i] + ((a + b) >> 1)); break;
        case 4: cur[i] = (unsigned char)(cur[i] + paeth(a, b, c)); break;
        }
    }
}

/* undo the filters of one (sub)image; raw has h rows of 1 + stride bytes */
static int png_unfilter(unsigned char *raw, size_t rawlen, int w, int h, int bpp_bits, unsigned char *out) {
    size_t stride = ((size_t)w * bpp_bits + 7) / 8;
    int bpp = (bpp_bits + 7) / 8;
    unsigned char *prev = 0;
    if (rawlen < (stride + 1) * h) return -1;
    for (int y = 0; y < h; y++) {
        unsigned char *cur = raw + y * (stride + 1) + 1;
        image_unfilter_row(cur, prev, stride, bpp, cur[-1]);
        memcpy(out + y * stride, cur, stride);
        prev = cur;
    }
    return 0;
}

static uint32_t png_pixel(const unsigned char *row, int x, int ct, int depth, const uint32_t *pal, int trns_set,
                          int tr, int tg, int tb) {
    int v, r, g, b, a = 255;
    if (depth < 8) {
        int per = 8 / depth;
        int byte = row[x / per];
        int shift = (per - 1 - x % per) * depth;
        v = (byte >> shift) & ((1 << depth) - 1);
        if (ct == 3) return pal[v];
        int g8 = v * 255 / ((1 << depth) - 1);
        if (trns_set && v == tr) a = 0;
        return ((uint32_t)a << 24) | (g8 << 16) | (g8 << 8) | g8;
    }
    int bytes = depth / 8;
#define S(i) (row[(x * chans + (i)) * bytes])
    int chans = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : 4;
    switch (ct) {
    case 0:
        v = S(0);
        if (trns_set && (depth == 16 ? ((S(0) << 8) | row[x * 2 + 1]) : v) == tr) a = 0;
        return ((uint32_t)a << 24) | (v << 16) | (v << 8) | v;
    case 2:
        r = S(0); g = S(1); b = S(2);
        if (trns_set && depth == 8 && r == tr && g == tg && b == tb) a = 0;
        return ((uint32_t)a << 24) | (r << 16) | (g << 8) | b;
    case 3: return pal[row[x]];
    case 4: v = S(0); a = S(1); return ((uint32_t)a << 24) | (v << 16) | (v << 8) | v;
    case 6: r = S(0); g = S(1); b = S(2); a = S(3); return ((uint32_t)a << 24) | (r << 16) | (g << 8) | b;
    }
#undef S
    return 0;
}

static int decode_png(const unsigned char *d, size_t n, Image *out) {
    if (n < 8 || memcmp(d, "\x89PNG\r\n\x1a\n", 8)) return -1;
    size_t p = 8;
    int w = 0, h = 0, depth = 0, ct = 0, interlace = 0;
    uint32_t pal[256];
    for (int i = 0; i < 256; i++) pal[i] = 0xFF000000u;
    int trns_set = 0, tr = -1, tg = -1, tb = -1, has_alpha = 0;
    Buf idat = {0};
    while (p + 8 <= n) {
        uint32_t len = be32(d + p);
        const unsigned char *type = d + p + 4, *data = d + p + 8;
        if (p + 12 + len > n) break;
        if (!memcmp(type, "IHDR", 4) && len >= 13) {
            w = (int)be32(data); h = (int)be32(data + 4);
            depth = data[8]; ct = data[9]; interlace = data[12];
            if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16) { buf_free(&idat); return -1; }
        } else if (!memcmp(type, "PLTE", 4)) {
            for (uint32_t i = 0; i < len / 3 && i < 256; i++)
                pal[i] = 0xFF000000u | (data[i * 3] << 16) | (data[i * 3 + 1] << 8) | data[i * 3 + 2];
        } else if (!memcmp(type, "tRNS", 4)) {
            if (ct == 3) { for (uint32_t i = 0; i < len && i < 256; i++) pal[i] = (pal[i] & 0xFFFFFF) | ((uint32_t)data[i] << 24); has_alpha = 1; }
            else if (ct == 0 && len >= 2) { tr = (data[0] << 8) | data[1]; if (depth < 16) tr &= (1 << depth) - 1; trns_set = 1; has_alpha = 1; }
            else if (ct == 2 && len >= 6) { tr = data[1]; tg = data[3]; tb = data[5]; trns_set = 1; has_alpha = 1; }
        } else if (!memcmp(type, "IDAT", 4)) buf_add(&idat, data, len);
        else if (!memcmp(type, "IEND", 4)) break;
        p += 12 + len;
    }
    if (w <= 0 || h <= 0 || (long)w * h > MAX_PIXELS || !idat.len) { buf_free(&idat); return -1; }
    if (ct == 4 || ct == 6) has_alpha = 1;
    int chans = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
    if (!chans) { buf_free(&idat); return -1; }
    int bpp_bits = chans * depth;
    size_t rawlen;
    unsigned char *raw = inflate_zlib((unsigned char *)idat.data, idat.len, &rawlen);
    buf_free(&idat);
    if (!raw) return -1;
    uint32_t *px = malloc((size_t)w * h * 4);
    if (!px) { free(raw); return -1; }
    if (!interlace) {
        size_t stride = ((size_t)w * bpp_bits + 7) / 8;
        unsigned char *rows = malloc(stride * h);
        if (!rows || png_unfilter(raw, rawlen, w, h, bpp_bits, rows) < 0) { free(rows); free(raw); free(px); return -1; }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) px[(size_t)y * w + x] = png_pixel(rows + y * stride, x, ct, depth, pal, trns_set, tr, tg, tb);
        free(rows);
    } else {
        /* Adam7: seven smaller pictures */
        static const int xs[7] = {0, 4, 0, 2, 0, 1, 0}, ys[7] = {0, 0, 4, 0, 2, 0, 1};
        static const int dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
        size_t off = 0;
        for (int pass = 0; pass < 7; pass++) {
            int pw = (w - xs[pass] + dx[pass] - 1) / dx[pass], ph = (h - ys[pass] + dy[pass] - 1) / dy[pass];
            if (pw <= 0 || ph <= 0) continue;
            size_t stride = ((size_t)pw * bpp_bits + 7) / 8;
            unsigned char *rows = malloc(stride * ph);
            if (!rows || off > rawlen || png_unfilter(raw + off, rawlen - off, pw, ph, bpp_bits, rows) < 0) { free(rows); free(raw); free(px); return -1; }
            for (int y = 0; y < ph; y++)
                for (int x = 0; x < pw; x++)
                    px[(size_t)(ys[pass] + y * dy[pass]) * w + xs[pass] + x * dx[pass]] =
                        png_pixel(rows + y * stride, x, ct, depth, pal, trns_set, tr, tg, tb);
            off += (stride + 1) * ph;
            free(rows);
        }
    }
    free(raw);
    out->w = w;
    out->h = h;
    out->px = px;
    out->has_alpha = has_alpha;
    return 0;
}

/* --- GIF (first frame) ------------------------------------------------------------------------ */
static int decode_gif(const unsigned char *d, size_t n, Image *out) {
    if (n < 13 || memcmp(d, "GIF", 3)) return -1;
    int W = d[6] | (d[7] << 8), H = d[8] | (d[9] << 8);
    int flags = d[10];
    size_t p = 13;
    uint32_t gpal[256], lpal[256];
    int gsize = 0;
    if (flags & 0x80) {
        gsize = 2 << (flags & 7);
        if (p + gsize * 3 > n) return -1;
        for (int i = 0; i < gsize; i++) gpal[i] = 0xFF000000u | (d[p + i * 3] << 16) | (d[p + i * 3 + 1] << 8) | d[p + i * 3 + 2];
        p += gsize * 3;
    }
    if (W <= 0 || H <= 0 || (long)W * H > MAX_PIXELS) return -1;
    int transparent = -1;
    while (p < n) {
        int b = d[p++];
        if (b == 0x21) {                          /* extension */
            if (p >= n) return -1;
            int label = d[p++];
            if (label == 0xF9 && p + 5 < n && d[p] >= 4) { if (d[p + 1] & 1) transparent = d[p + 4]; }
            while (p < n && d[p]) p += d[p] + 1;
            p++;
        } else if (b == 0x2C) {                   /* image */
            if (p + 9 > n) return -1;
            int ix = d[p] | (d[p + 1] << 8), iy = d[p + 2] | (d[p + 3] << 8);
            int iw = d[p + 4] | (d[p + 5] << 8), ih = d[p + 6] | (d[p + 7] << 8);
            int f = d[p + 8];
            p += 9;
            uint32_t *pal = gpal;
            int psize = gsize;
            if (f & 0x80) {
                psize = 2 << (f & 7);
                if (p + psize * 3 > n) return -1;
                for (int i = 0; i < psize; i++) lpal[i] = 0xFF000000u | (d[p + i * 3] << 16) | (d[p + i * 3 + 1] << 8) | d[p + i * 3 + 2];
                p += psize * 3;
                pal = lpal;
            }
            int interlaced = (f & 0x40) != 0;
            if (p >= n) return -1;
            int min_code = d[p++];
            if (min_code < 2 || min_code > 11) return -1;
            /* the sub-blocks into one stream */
            Buf data = {0};
            while (p < n && d[p]) { size_t L = d[p]; if (p + 1 + L > n) break; buf_add(&data, d + p + 1, L); p += L + 1; }
            p++;
            uint32_t *px = calloc((size_t)W * H, 4);
            unsigned short *prefix = malloc(4096 * 2);
            unsigned char *suffix = malloc(4096), *stack = malloc(4097);
            if (!px || !prefix || !suffix || !stack) { free(px); free(prefix); free(suffix); free(stack); buf_free(&data); return -1; }
            int clear = 1 << min_code, eoi = clear + 1, size = min_code + 1, next = eoi + 1, old = -1;
            int first = 0;
            for (int i = 0; i < clear; i++) { prefix[i] = 0xFFFF; suffix[i] = (unsigned char)i; }
            uint32_t bits = 0;
            int nbits = 0;
            size_t q = 0;
            long count = 0, total = (long)iw * ih;
            int row = 0, col = 0, pass = 0;
            static const int start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
            while (count < total) {
                while (nbits < size && q < data.len) { bits |= (uint32_t)(unsigned char)data.data[q++] << nbits; nbits += 8; }
                if (nbits < size) break;
                int code = bits & ((1 << size) - 1);
                bits >>= size;
                nbits -= size;
                if (code == clear) { size = min_code + 1; next = eoi + 1; old = -1; continue; }
                if (code == eoi) break;
                int sp = 0, c = code;
                if (old < 0) {
                    if (code >= clear) break;
                    stack[sp++] = (unsigned char)code;
                    first = code;
                } else {
                    if (code > next) break;                /* damaged: that one does not exist yet */
                    if (code >= next) { stack[sp++] = (unsigned char)first; c = old; }
                    while (c >= clear && sp < 4096) { stack[sp++] = suffix[c]; c = prefix[c]; }
                    if (c >= clear) break;
                    stack[sp++] = (unsigned char)c;
                    first = c;
                    if (next < 4096) { prefix[next] = (unsigned short)old; suffix[next] = (unsigned char)first; next++; }
                    if (next == (1 << size) && size < 12) size++;
                }
                old = code;
                while (sp > 0 && count < total) {
                    int v = stack[--sp];
                    int yy = iy + row, xx = ix + col;
                    if (xx < W && yy < H && v < psize && v != transparent) px[(size_t)yy * W + xx] = pal[v];
                    count++;
                    if (++col >= iw) {
                        col = 0;
                        if (interlaced) {
                            row += step[pass];
                            while (row >= ih && pass < 3) { pass++; row = start[pass]; }
                        } else row++;
                    }
                }
            }
            free(prefix); free(suffix); free(stack);
            buf_free(&data);
            out->w = W;
            out->h = H;
            out->px = px;
            out->has_alpha = 1;
            return 0;
        } else if (b == 0x3B) break;
        else return -1;
    }
    return -1;
}

/* --- JPEG ----------------------------------------------------------------------------------------- */
typedef struct {
    unsigned char bits[17];
    unsigned char vals[256];
    unsigned short code[256];
    unsigned char size[256];
    int maxcode[18], valptr[17];
    unsigned char fast[512];        /* 9-bit lookup: index into vals, 255 = slow */
} JHuff;

typedef struct {
    int id, h, v, tq;
    int hd, ha;                     /* huffman tables */
    int bw, bh;                     /* blocks wide/high (padded to the MCU) */
    short *coef;                    /* progressive / all: bw*bh*64 coefficients */
    unsigned char *pix;             /* bw*8 x bh*8 samples */
    int dc_pred;
    int eobrun;
} JComp;

typedef struct {
    const unsigned char *d;
    size_t n, p;
    uint32_t bits;
    int nbits;
    int marker_hit;
    JHuff hdc[4], hac[4];
    unsigned short q[4][64];
    JComp comp[4];
    int ncomp;
    int w, h, progressive;
    int hmax, vmax, mcux, mcuy;
    int restart;
    int ss, se, ah, al;
    int scomp[4], nscomp;
    int adobe, transform;
    unsigned char part[65536 + 600];    /* the part of the file being read, with zeros behind it: a damaged length reads those */
} Jpg;

static const unsigned char zigzag[64 + 15] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47,
    55, 62, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63};

/* 0 = fine, -1 = more codes than fit (damaged) */
static int jhuff_build(JHuff *h) {
    int k = 0, code = 0;
    for (int i = 1; i <= 16; i++) {
        h->valptr[i] = k;
        for (int j = 0; j < h->bits[i]; j++) { h->code[k] = (unsigned short)code++; h->size[k] = (unsigned char)i; k++; }
        if (code > 1 << i) return -1;
        h->maxcode[i] = h->bits[i] ? code - 1 : -1;
        code <<= 1;
    }
    h->maxcode[17] = 0x7FFFFFFF;
    memset(h->fast, 255, sizeof(h->fast));
    for (int i = 0; i < k; i++) {
        int s = h->size[i];
        if (s <= 9) {
            int c = h->code[i] << (9 - s);
            for (int j = 0; j < (1 << (9 - s)); j++) h->fast[c + j] = (unsigned char)i;
        }
    }
    return 0;
}

static void jfill(Jpg *j) {
    while (j->nbits <= 24) {
        int b = 0;
        if (!j->marker_hit && j->p < j->n) {
            b = j->d[j->p++];
            if (b == 0xFF) {
                int c = j->p < j->n ? j->d[j->p] : 0;
                while (c == 0xFF && j->p + 1 < j->n) { j->p++; c = j->d[j->p]; }
                if (c == 0) j->p++;
                else { j->marker_hit = 1; j->p--; b = 0; }
            }
        }
        j->bits |= (uint32_t)b << (24 - j->nbits);
        j->nbits += 8;
    }
}

static int jdecode(Jpg *j, const JHuff *h) {
    if (j->nbits < 16) jfill(j);
    int k = h->fast[j->bits >> 23];
    if (k < 255) {
        int s = h->size[k];
        j->bits <<= s;
        j->nbits -= s;
        return h->vals[k];
    }
    for (int len = 10; len <= 16; len++) {
        int code = (int)(j->bits >> (32 - len));
        if (code <= h->maxcode[len]) {
            int idx = h->valptr[len] + code - h->code[h->valptr[len]];
            j->bits <<= len;
            j->nbits -= len;
            if (idx < 0 || idx > 255) return 0;
            return h->vals[idx];
        }
    }
    j->bits <<= 16;
    j->nbits -= 16;
    return 0;
}

static int jreceive(Jpg *j, int s) {            /* s bits, sign-extended JPEG style */
    if (!s) return 0;
    if (s > 16) s = 16;                         /* (damaged: there are no longer ones) */
    if (j->nbits < s) jfill(j);
    int v = (int)(j->bits >> (32 - s));
    j->bits <<= s;
    j->nbits -= s;
    if (v < (1 << (s - 1))) v -= (1 << s) - 1;
    return v;
}

static int jbit(Jpg *j) {
    if (j->nbits < 1) jfill(j);
    int v = (int)(j->bits >> 31);
    j->bits <<= 1;
    j->nbits--;
    return v;
}

static void jreset(Jpg *j) {
    j->bits = 0;
    j->nbits = 0;
    j->marker_hit = 0;
    for (int i = 0; i < j->ncomp; i++) { j->comp[i].dc_pred = 0; j->comp[i].eobrun = 0; }
}

static void jblock_ac_first(Jpg *j, JComp *c, short *blk);

/* decode one block for a scan */
static void jblock(Jpg *j, JComp *c, short *blk) {
    if (!j->progressive) {
        memset(blk, 0, 64 * 2);
        int t = jdecode(j, &j->hdc[c->hd]);
        int diff = jreceive(j, t);
        c->dc_pred = (int)((unsigned)c->dc_pred + (unsigned)diff);
        blk[0] = (short)c->dc_pred;
        for (int k = 1; k < 64;) {
            int rs = jdecode(j, &j->hac[c->ha]);
            int r = rs >> 4, s = rs & 15;
            if (!s) { if (r != 15) break; k += 16; continue; }
            k += r;
            if (k > 63) break;
            blk[zigzag[k]] = (short)jreceive(j, s);
            k++;
        }
        return;
    }
    if (j->ss > 0 && j->ah == 0) { jblock_ac_first(j, c, blk); return; }
    if (j->ss == 0) {                           /* DC scan */
        if (j->ah == 0) {
            int t = jdecode(j, &j->hdc[c->hd]);
            c->dc_pred = (int)((unsigned)c->dc_pred + (unsigned)jreceive(j, t));
            blk[0] = (short)((unsigned)c->dc_pred << j->al);
        } else if (jbit(j)) blk[0] |= (short)(1 << j->al);
        return;
    }
    /* AC scans: the first pass is jblock_ac_first */
    /* refinement */
    int bit = 1 << j->al;
    int k = j->ss;
    if (c->eobrun <= 0) {
        for (; k <= j->se;) {
            int rs = jdecode(j, &j->hac[c->ha]);
            int r = rs >> 4, s = rs & 15, val = 0;
            if (s == 0) {
                if (r < 15) {
                    c->eobrun = (1 << r);
                    if (r) {
                        if (j->nbits < r) jfill(j);
                        c->eobrun += (int)(j->bits >> (32 - r));
                        j->bits <<= r;
                        j->nbits -= r;
                    }
                    break;
                }
            } else val = jbit(j) ? bit : -bit;
            while (k <= j->se) {
                short *p = &blk[zigzag[k]];
                if (*p) {
                    if (jbit(j) && !(*p & bit)) *p = (short)(*p >= 0 ? *p + bit : *p - bit);
                } else {
                    if (r == 0) { if (val) *p = (short)val; k++; break; }
                    r--;
                }
                k++;
            }
        }
    }
    if (c->eobrun > 0) {
        for (; k <= j->se; k++) {
            short *p = &blk[zigzag[k]];
            if (*p && jbit(j) && !(*p & bit)) *p = (short)(*p >= 0 ? *p + bit : *p - bit);
        }
        c->eobrun--;
    }
}

/* the first-AC-scan EOB run needs the extra bits read properly */
static void jblock_ac_first(Jpg *j, JComp *c, short *blk) {
    if (c->eobrun > 0) { c->eobrun--; return; }
    for (int k = j->ss; k <= j->se;) {
        int rs = jdecode(j, &j->hac[c->ha]);
        int r = rs >> 4, s = rs & 15;
        if (!s) {
            if (r < 15) {
                c->eobrun = 1 << r;
                if (r) {
                    if (j->nbits < r) jfill(j);
                    c->eobrun += (int)(j->bits >> (32 - r));
                    j->bits <<= r;
                    j->nbits -= r;
                }
                c->eobrun--;
                break;
            }
            k += 16;
            continue;
        }
        k += r;
        if (k > 63) break;
        blk[zigzag[k]] = (short)(jreceive(j, s) * (1 << j->al));
        k++;
    }
}

static inline unsigned char clamp8(long v) { return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v); }

/* inverse DCT (integer, like the classic "jidctint") */
static void jidct(const short *in, const unsigned short *q, unsigned char *out, int stride) {
    long tmp[64];                                           /* (64 bits: a damaged file has any numbers in it) */
#define F(x) ((long)((x) * 4096 + 0.5))
    for (int i = 0; i < 8; i++) {
        const short *s = in + i;
        long d[8];
        for (int k = 0; k < 8; k++) d[k] = (long)s[k * 8] * q[k * 8 + i];
        if (!d[1] && !d[2] && !d[3] && !d[4] && !d[5] && !d[6] && !d[7]) {
            long dc = d[0] * 4;
            for (int k = 0; k < 8; k++) tmp[k * 8 + i] = dc;
            continue;
        }
        long p2 = d[2], p3 = d[6];
        long p1 = (p2 + p3) * F(0.5411961f);
        long t2 = p1 + p3 * F(-1.847759065f), t3 = p1 + p2 * F(0.765366865f);
        p2 = d[0]; p3 = d[4];
        long t0 = (p2 + p3) * 4096, t1 = (p2 - p3) * 4096;
        long x0 = t0 + t3, x3 = t0 - t3, x1 = t1 + t2, x2 = t1 - t2;
        t0 = d[7]; t1 = d[5]; t2 = d[3]; t3 = d[1];
        p3 = t0 + t2; long p4 = t1 + t3; p1 = t0 + t3; p2 = t1 + t2;
        long p5 = (p3 + p4) * F(1.175875602f);
        t0 *= F(0.298631336f); t1 *= F(2.053119869f); t2 *= F(3.072711026f); t3 *= F(1.501321110f);
        p1 = p5 + p1 * F(-0.899976223f); p2 = p5 + p2 * F(-2.562915447f);
        p3 *= F(-1.961570560f); p4 *= F(-0.390180644f);
        t3 += p1 + p4; t2 += p2 + p3; t1 += p2 + p4; t0 += p1 + p3;
        x0 += 512; x1 += 512; x2 += 512; x3 += 512;
        tmp[0 * 8 + i] = (x0 + t3) >> 10; tmp[7 * 8 + i] = (x0 - t3) >> 10;
        tmp[1 * 8 + i] = (x1 + t2) >> 10; tmp[6 * 8 + i] = (x1 - t2) >> 10;
        tmp[2 * 8 + i] = (x2 + t1) >> 10; tmp[5 * 8 + i] = (x2 - t1) >> 10;
        tmp[3 * 8 + i] = (x3 + t0) >> 10; tmp[4 * 8 + i] = (x3 - t0) >> 10;
    }
    for (int i = 0; i < 8; i++) {
        long *d = tmp + i * 8;
        long p2 = d[2], p3 = d[6];
        long p1 = (p2 + p3) * F(0.5411961f);
        long t2 = p1 + p3 * F(-1.847759065f), t3 = p1 + p2 * F(0.765366865f);
        p2 = d[0]; p3 = d[4];
        long t0 = (p2 + p3) * 4096, t1 = (p2 - p3) * 4096;
        long x0 = t0 + t3, x3 = t0 - t3, x1 = t1 + t2, x2 = t1 - t2;
        t0 = d[7]; t1 = d[5]; t2 = d[3]; t3 = d[1];
        p3 = t0 + t2; long p4 = t1 + t3; p1 = t0 + t3; p2 = t1 + t2;
        long p5 = (p3 + p4) * F(1.175875602f);
        t0 *= F(0.298631336f); t1 *= F(2.053119869f); t2 *= F(3.072711026f); t3 *= F(1.501321110f);
        p1 = p5 + p1 * F(-0.899976223f); p2 = p5 + p2 * F(-2.562915447f);
        p3 *= F(-1.961570560f); p4 *= F(-0.390180644f);
        t3 += p1 + p4; t2 += p2 + p3; t1 += p2 + p4; t0 += p1 + p3;
        /* +128 level shift and rounding, in the scale (1 << 17) */
        x0 += 65536 + (128 << 17); x1 += 65536 + (128 << 17); x2 += 65536 + (128 << 17); x3 += 65536 + (128 << 17);
        unsigned char *o = out + i * stride;
        o[0] = clamp8((x0 + t3) >> 17); o[7] = clamp8((x0 - t3) >> 17);
        o[1] = clamp8((x1 + t2) >> 17); o[6] = clamp8((x1 - t2) >> 17);
        o[2] = clamp8((x2 + t1) >> 17); o[5] = clamp8((x2 - t1) >> 17);
        o[3] = clamp8((x3 + t0) >> 17); o[4] = clamp8((x3 - t0) >> 17);
    }
#undef F
}

static int jscan(Jpg *j) {
    jreset(j);
    int restart_left = j->restart;
    int single = j->nscomp == 1;
    if (single) {
        JComp *c = &j->comp[j->scomp[0]];
        int bw = (j->w * c->h / j->hmax + 7) / 8, bh = (j->h * c->v / j->vmax + 7) / 8;
        for (int by = 0; by < bh; by++)
            for (int bx = 0; bx < bw; bx++) {
                if (j->restart && restart_left-- == 0) {
                    /* skip to the RSTn marker */
                    while (j->p + 1 < j->n && !(j->d[j->p] == 0xFF && j->d[j->p + 1] >= 0xD0 && j->d[j->p + 1] <= 0xD7)) j->p++;
                    if (j->p + 1 < j->n) j->p += 2;
                    jreset(j);
                    restart_left = j->restart - 1;
                }
                short *blk = c->coef + ((size_t)by * c->bw + bx) * 64;
                if (j->progressive && j->ss > 0 && j->ah == 0) jblock_ac_first(j, c, blk);
                else jblock(j, c, blk);
            }
        return 0;
    }
    for (int my = 0; my < j->mcuy; my++)
        for (int mx = 0; mx < j->mcux; mx++) {
            if (j->restart && restart_left-- == 0) {
                while (j->p + 1 < j->n && !(j->d[j->p] == 0xFF && j->d[j->p + 1] >= 0xD0 && j->d[j->p + 1] <= 0xD7)) j->p++;
                if (j->p + 1 < j->n) j->p += 2;
                jreset(j);
                restart_left = j->restart - 1;
            }
            for (int s = 0; s < j->nscomp; s++) {
                JComp *c = &j->comp[j->scomp[s]];
                for (int y = 0; y < c->v; y++)
                    for (int x = 0; x < c->h; x++) {
                        int bx = mx * c->h + x, by = my * c->v + y;
                        short *blk = c->coef + ((size_t)by * c->bw + bx) * 64;
                        jblock(j, c, blk);
                    }
            }
        }
    return 0;
}

static int decode_jpeg(const unsigned char *d, size_t n, Image *out) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return -1;
    Jpg *j = calloc(1, sizeof(Jpg));
    if (!j) return -1;
    j->d = d;
    j->n = n;
    j->p = 2;
    int ok = 0, frame = 0, fail = 0;                  /* fail: the tables are damaged, stop reading (what came before is shown) */
    while (j->p + 4 <= n) {
        if (d[j->p] != 0xFF) { j->p++; continue; }
        int m = d[j->p + 1];
        if (m == 0xFF) { j->p++; continue; }
        j->p += 2;
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) continue;
        if (m == 0xD9) break;
        if (j->p + 2 > n) break;
        int len = (d[j->p] << 8) | d[j->p + 1];
        const unsigned char *s = j->part, *e = j->part + len - 2;
        if (len < 2 || j->p + len > n) break;
        size_t seg_end = j->p + len;
        memcpy(j->part, d + j->p + 2, len - 2);
        memset(j->part + len - 2, 0, 600);
        if (m == 0xDB) {
            while (s < e) {
                int pq = *s >> 4, tq = *s & 3;
                s++;
                for (int i = 0; i < 64; i++) {
                    int v = pq ? (s[i * 2] << 8) | s[i * 2 + 1] : s[i];
                    j->q[tq][zigzag[i]] = (unsigned short)v;
                }
                s += pq ? 128 : 64;
            }
        } else if (m == 0xC4) {
            while (s < e) {
                int tc = *s >> 4, th = *s & 3;
                s++;
                JHuff *h = tc ? &j->hac[th] : &j->hdc[th];
                int total = 0;
                h->bits[0] = 0;
                for (int i = 1; i <= 16; i++) { h->bits[i] = s[i - 1]; total += s[i - 1]; }
                s += 16;
                if (total > 256) { fail = 1; break; }
                memcpy(h->vals, s, total);
                s += total;
                if (jhuff_build(h) < 0) { fail = 1; break; }
            }
            if (fail) break;
        } else if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (frame) break;                           /* there is only one */
            j->progressive = m == 0xC2;
            j->h = (s[1] << 8) | s[2];
            j->w = (s[3] << 8) | s[4];
            j->ncomp = s[5];
            if (j->ncomp != 1 && j->ncomp != 3 && j->ncomp != 4) { free(j); return -1; }
            if (j->w <= 0 || j->h <= 0 || (long)j->w * j->h > MAX_PIXELS) { free(j); return -1; }
            j->hmax = j->vmax = 1;
            for (int i = 0; i < j->ncomp; i++) {
                JComp *c = &j->comp[i];
                c->id = s[6 + i * 3];
                c->h = s[7 + i * 3] >> 4;
                c->v = s[7 + i * 3] & 15;
                c->tq = s[8 + i * 3] & 3;
                if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4) { free(j); return -1; }
                if (c->h > j->hmax) j->hmax = c->h;
                if (c->v > j->vmax) j->vmax = c->v;
            }
            j->mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
            j->mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
            for (int i = 0; i < j->ncomp; i++) {
                JComp *c = &j->comp[i];
                c->bw = j->mcux * c->h;
                c->bh = j->mcuy * c->v;
                c->coef = calloc((size_t)c->bw * c->bh * 64, 2);
                if (!c->coef) { for (int k = 0; k <= i; k++) free(j->comp[k].coef); free(j); return -1; }
            }
            frame = 1;
        } else if (m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            if (frame) break;
            free(j);                               /* lossless / arithmetic: not supported */
            return -1;
        } else if (m == 0xDD) {
            j->restart = (s[0] << 8) | s[1];
        } else if (m == 0xEE && len >= 12 && !memcmp(s, "Adobe", 5)) {
            j->adobe = 1;
            j->transform = s[11];
        } else if (m == 0xDA) {
            if (!frame) break;
            j->nscomp = s[0];
            if (j->nscomp < 1 || j->nscomp > 4) break;
            for (int i = 0; i < j->nscomp; i++) {
                int id = s[1 + i * 2], tables = s[2 + i * 2];
                int k = 0;
                while (k < j->ncomp && j->comp[k].id != id) k++;
                if (k == j->ncomp) k = 0;
                j->scomp[i] = k;
                j->comp[k].hd = tables >> 4 & 3;
                j->comp[k].ha = tables & 3;
            }
            const unsigned char *t = s + 1 + j->nscomp * 2;
            j->ss = t[0];
            j->se = t[1];
            j->ah = t[2] >> 4;
            j->al = t[2] & 15;
            if (!j->progressive) { j->ss = 0; j->se = 63; j->ah = j->al = 0; }
            if (j->se > 63 || j->ss > j->se || j->al > 13) break;
            j->p = seg_end;
            jscan(j);
            ok = 1;
            /* continue after the entropy data: find the next marker */
            while (j->p + 1 < n) {
                if (d[j->p] == 0xFF && d[j->p + 1] != 0 && !(d[j->p + 1] >= 0xD0 && d[j->p + 1] <= 0xD7)) break;
                j->p++;
            }
            continue;
        }
        j->p = seg_end;
    }
    if (!ok) { for (int i = 0; i < j->ncomp; i++) free(j->comp[i].coef); free(j); return -1; }
    /* dequantize + IDCT into sample planes */
    for (int i = 0; i < j->ncomp; i++) {
        JComp *c = &j->comp[i];
        c->pix = malloc((size_t)c->bw * 8 * c->bh * 8);
        if (!c->pix) continue;
        int stride = c->bw * 8;
        for (int by = 0; by < c->bh; by++)
            for (int bx = 0; bx < c->bw; bx++)
                jidct(c->coef + ((size_t)by * c->bw + bx) * 64, j->q[c->tq], c->pix + (size_t)by * 8 * stride + bx * 8, stride);
        free(c->coef);
        c->coef = 0;
    }
    uint32_t *px = malloc((size_t)j->w * j->h * 4);
    fail = !px;
    for (int i = 0; i < j->ncomp; i++) if (!j->comp[i].pix) fail = 1;
    if (!fail) {
        for (int y = 0; y < j->h; y++) {
            for (int x = 0; x < j->w; x++) {
                int v[4];
                for (int i = 0; i < j->ncomp; i++) {
                    JComp *c = &j->comp[i];
                    int sx = x * c->h / j->hmax, sy = y * c->v / j->vmax;
                    v[i] = c->pix[(size_t)sy * c->bw * 8 + sx];
                }
                uint32_t o;
                if (j->ncomp == 1) o = 0xFF000000u | (v[0] << 16) | (v[0] << 8) | v[0];
                else {
                    int Y = v[0], cb = v[1] - 128, cr = v[2] - 128;
                    int r, g, b;
                    if (j->adobe && j->transform == 0 && j->ncomp == 3) { r = v[0]; g = v[1]; b = v[2]; }
                    else {
                        r = Y + ((91881 * cr) >> 16);
                        g = Y - ((22554 * cb + 46802 * cr) >> 16);
                        b = Y + ((116130 * cb) >> 16);
                    }
                    if (j->ncomp == 4) {             /* CMYK (Adobe: inverted) */
                        int k = v[3];
                        r = clamp8(r) * k / 255; g = clamp8(g) * k / 255; b = clamp8(b) * k / 255;
                    }
                    o = 0xFF000000u | (clamp8(r) << 16) | (clamp8(g) << 8) | clamp8(b);
                }
                px[(size_t)y * j->w + x] = o;
            }
        }
    }
    for (int i = 0; i < j->ncomp; i++) { free(j->comp[i].pix); free(j->comp[i].coef); }
    if (fail) { free(px); free(j); return -1; }
    out->w = j->w;
    out->h = j->h;
    out->px = px;
    out->has_alpha = 0;
    free(j);
    return 0;
}

static int image_decode(const unsigned char *data, size_t len, Image *out) {
    if (len >= 8 && !memcmp(data, "\x89PNG", 4)) return decode_png(data, len, out);
    if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8) return decode_jpeg(data, len, out);
    if (len >= 6 && !memcmp(data, "GIF8", 4)) return decode_gif(data, len, out);
    return -1;
}


static unsigned le16(const unsigned char *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned le32(const unsigned char *p) { return le16(p) | le16(p + 2) << 16; }

/* The part of a BMP after its 14-byte file header (n bytes from there). pixels: where they start,
   0 = right behind the colours; half = 1: inside an icon (twice as high, a mask of 1 bit below) */
static uint32_t *load_dib(const unsigned char *d, size_t n, size_t pixels, int half, int *W, int *H, int *alpha) {
    unsigned head, bits_, colors, pack;
    const unsigned char *pal;
    long w, h, flip = 1;
    size_t stride;
    uint32_t *px;
    int any = 0;
    if (n < 40) return 0;
    head = le32(d);
    if (head < 40 || head > n) return 0;
    w = (int)le32(d + 4);
    h = (int)le32(d + 8);
    bits_ = le16(d + 14);
    pack = le32(d + 16);
    colors = le32(d + 32);
    if (h < 0) { h = -h; flip = 0; }
    if (half) h /= 2;
    if (w <= 0 || h <= 0 || w > 16000 || h > 16000 || w * h > MAX_PIXELS) return 0;
    if (bits_ != 1 && bits_ != 4 && bits_ != 8 && bits_ != 24 && bits_ != 32) return 0;
    if (pack != 0 && !(pack == 3 && bits_ == 32)) return 0;                 /* (packed ones are rare) */
    pal = d + head + (pack == 3 && head == 40 ? 12 : 0);
    if (bits_ <= 8 && (!colors || colors > 1u << bits_)) colors = 1u << bits_;
    if (bits_ > 8) colors = 0;
    if ((size_t)(pal - d) + colors * 4 > n) return 0;
    if (!pixels) pixels = (size_t)(pal - d) + colors * 4;
    stride = ((size_t)w * bits_ + 31) / 32 * 4;
    if (pixels > n || stride * (size_t)h > n - pixels) return 0;
    px = malloc((size_t)w * (size_t)h * 4);
    if (!px) return 0;
    for (long y = 0; y < h; y++) {
        const unsigned char *r = d + pixels + (size_t)(flip ? h - 1 - y : y) * stride;
        for (long x = 0; x < w; x++) {
            const unsigned char *q;
            uint32_t c;
            if (bits_ <= 8) {
                unsigned i = r[x * bits_ / 8] >> (8 - bits_ - x * bits_ % 8) & ((1u << bits_) - 1);
                q = pal + (i < colors ? i : 0) * 4;
                c = 0xFF000000u;
            } else {
                q = r + x * (bits_ / 8);
                c = bits_ == 32 ? (uint32_t)q[3] << 24 : 0xFF000000u;
                if (c) any = 1;
            }
            px[y * w + x] = c | (uint32_t)q[2] << 16 | (uint32_t)q[1] << 8 | q[0];
        }
    }
    if (bits_ == 32 && !any) for (long i = 0; i < w * h; i++) px[i] |= 0xFF000000u;    /* the fourth byte was not meant as opacity */
    if (half && bits_ != 32) {                                              /* the icon's mask */
        size_t at = pixels + stride * (size_t)h, ms = ((size_t)w + 31) / 32 * 4;
        if (at + ms * (size_t)h <= n)
            for (long y = 0; y < h; y++)
                for (long x = 0; x < w; x++) if (d[at + (size_t)(h - 1 - y) * ms + x / 8] >> (7 - x % 8) & 1) px[y * w + x] = 0;
        any = 1;
    }
    *alpha = any && (bits_ == 32 || half);
    *W = (int)w; *H = (int)h;
    return px;
}

static uint32_t *load_bmp(const unsigned char *d, size_t n, int *W, int *H, int *alpha) {
    size_t off;
    if (n < 54) return 0;
    off = le32(d + 10);
    return off > 14 ? load_dib(d + 14, n - 14, off - 14, 0, W, H, alpha) : 0;
}

/* Windows icon: several sizes, each a PNG or a BMP without its first header. The biggest one */
static uint32_t *load_ico(const unsigned char *d, size_t n, int *W, int *H, int *alpha) {
    unsigned count = n >= 6 ? le16(d + 4) : 0, best = 0, best_w = 0;
    size_t at, len;
    for (unsigned i = 0; i < count && 6 + (i + 1) * 16 <= n; i++) {
        unsigned w = d[6 + i * 16] ? d[6 + i * 16] : 256;
        if (w > best_w || (w == best_w && le16(d + 6 + i * 16 + 6) > le16(d + 6 + best * 16 + 6))) { best = i; best_w = w; }
    }
    if (!best_w) return 0;
    len = le32(d + 6 + best * 16 + 8);
    at = le32(d + 6 + best * 16 + 12);
    if (at >= n || len > n - at) return 0;
    if (len > 8 && !memcmp(d + at, "\x89PNG", 4)) return c_image_decode(d + at, len, W, H, alpha);
    return load_dib(d + at, len, 0, 1, W, H, alpha);
}

/* QOI: small and simple (Colibri's wallpapers use it) */
static uint32_t *load_qoi(const unsigned char *d, size_t n, int *W, int *H, int *alpha) {
    uint32_t seen[64] = {0}, c = 0xFF000000u, *px;
    size_t w, h, i = 14, k, all;
    int run = 0;
    if (n < 22) return 0;
    w = be32(d + 4);
    h = be32(d + 8);
    if (!w || !h || w > 16000 || h > 16000 || w * h > MAX_PIXELS) return 0;
    all = w * h;
    if (!(px = malloc(all * 4))) return 0;
    for (k = 0; k < all; k++) {
        if (run) run--;
        else if (i < n) {
            unsigned b = d[i++], r = c >> 16 & 255, g = c >> 8 & 255, bl = c & 255, a = c >> 24;
            if (b == 254 && i + 3 <= n) { r = d[i]; g = d[i + 1]; bl = d[i + 2]; i += 3; }
            else if (b == 255 && i + 4 <= n) { r = d[i]; g = d[i + 1]; bl = d[i + 2]; a = d[i + 3]; i += 4; }
            else if (b >> 6 == 0) { uint32_t s = seen[b]; r = s >> 16 & 255; g = s >> 8 & 255; bl = s & 255; a = s >> 24; }
            else if (b >> 6 == 1) { r += (b >> 4 & 3) - 2; g += (b >> 2 & 3) - 2; bl += (b & 3) - 2; }
            else if (b >> 6 == 2 && i < n) {
                int dg = (int)(b & 63) - 32, b2 = d[i++];
                g += (unsigned)dg;
                r += (unsigned)(dg - 8 + (b2 >> 4));
                bl += (unsigned)(dg - 8 + (b2 & 15));
            } else if (b >> 6 == 3) run = b & 63;
            r &= 255; g &= 255; bl &= 255;
            c = a << 24 | r << 16 | g << 8 | bl;
            seen[(r * 3 + g * 5 + bl * 7 + a * 11) % 64] = c;
        }
        px[k] = c;
    }
    *W = (int)w; *H = (int)h;
    *alpha = d[12] == 4;
    return px;
}

/* A photo says in its EXIF part how the camera was held: 1 = upright, 3, 6, 8 = turned */
static int jpeg_held(const unsigned char *d, size_t n) {
    size_t i = 2;
    while (i + 4 <= n && d[i] == 0xFF && d[i + 1] != 0xDA) {
        size_t len = (size_t)d[i + 2] << 8 | d[i + 3];
        if (d[i + 1] == 0xE1 && len >= 16 && i + 2 + len <= n && !memcmp(d + i + 4, "Exif\0", 6)) {
            const unsigned char *t = d + i + 10;
            size_t tn = len - 8, at;
            int big = t[0] == 'M';
#define W16(p) (big ? (unsigned)(p)[0] << 8 | (p)[1] : le16(p))
            at = big ? be32(t + 4) : le32(t + 4);
            if (at + 2 > tn) return 1;
            for (unsigned k = 0, m = W16(t + at); k < m && at + 2 + (k + 1) * 12 <= tn; k++)
                if (W16(t + at + 2 + k * 12) == 0x112) return (int)W16(t + at + 2 + k * 12 + 8);
#undef W16
            return 1;
        }
        i += 2 + len;
    }
    return 1;
}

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


/* ============================== the public part ============================== */
unsigned char *c_inflate_raw(const unsigned char *in, size_t len, size_t *out_len) { return inflate_raw(in, len, out_len, 0); }
unsigned char *c_inflate_most(const unsigned char *in, size_t len, size_t *out_len, size_t most) { return inflate_most(in, len, out_len, 0, most, 1); }
unsigned char *c_inflate_zlib(const unsigned char *in, size_t len, size_t *out_len) { return inflate_zlib(in, len, out_len); }
unsigned char *c_inflate_gzip(const unsigned char *in, size_t len, size_t *out_len) { return inflate_gzip(in, len, out_len); }

uint32_t *c_image_decode(const unsigned char *data, size_t len, int *w, int *h, int *has_alpha) {
    Image im = {0};
    uint32_t *px;
    if (len >= 2 && data[0] == 'B' && data[1] == 'M') {
        px = load_bmp(data, len, w, h, has_alpha ? has_alpha : &im.has_alpha);
        return px;
    }
    if (len >= 4 && !data[0] && !data[1] && (data[2] == 1 || data[2] == 2) && !data[3]) return load_ico(data, len, w, h, has_alpha ? has_alpha : &im.has_alpha);
    if (len >= 4 && !memcmp(data, "qoif", 4)) return load_qoi(data, len, w, h, has_alpha ? has_alpha : &im.has_alpha);
    if (image_decode(data, len, &im) != 0 || !im.px) { free(im.px); return 0; }
    *w = im.w; *h = im.h;
    if (has_alpha) *has_alpha = im.has_alpha;
    if (data[0] == 0xFF) {
        int held = jpeg_held(data, len);
        return c_image_turned(im.px, w, h, held == 6 ? 1 : held == 3 ? 2 : held == 8 ? 3 : 0);
    }
    return im.px;
}

uint32_t *c_image_load(const char *path, int *w, int *h) {
    size_t n;
    unsigned char *d = c_file_load(path, 64u << 20, &n, 0);
    uint32_t *px = d ? c_image_decode(d, n, w, h, 0) : 0;
    free(d);
    return px;
}
