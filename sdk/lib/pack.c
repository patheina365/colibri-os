/* Colibri OS SDK -- packing (DEFLATE, the other way round from c_inflate) and PNG files.
   Finds what was there before (up to 32 KB back) and writes it with the fixed codes of the
   standard (RFC 1951): simple, fast, and small enough for pictures of a screen. */
#include <colibri.h>
#include <stdlib.h>
#include <string.h>

typedef struct { unsigned char *b; size_t n; uint32_t bits; int count; } Out;
static void put(Out *o, uint32_t v, int n) {                /* lowest bit first */
    o->bits |= v << o->count;
    o->count += n;
    while (o->count >= 8) { o->b[o->n++] = (unsigned char)o->bits; o->bits >>= 8; o->count -= 8; }
}
static uint32_t turned(uint32_t v, int n) { uint32_t r = 0; while (n--) { r = r << 1 | (v & 1); v >>= 1; } return r; }
static void symbol(Out *o, int s) {                         /* the fixed codes */
    if (s < 144) put(o, turned(0x30 + (uint32_t)s, 8), 8);
    else if (s < 256) put(o, turned(0x190 + (uint32_t)s - 144, 9), 9);
    else if (s < 280) put(o, turned((uint32_t)s - 256, 7), 7);
    else put(o, turned(0xC0 + (uint32_t)s - 280, 8), 8);
}
static void again(Out *o, int len, int dist) {              /* "len bytes from dist back" */
    int l = len - 3, d = dist - 1, e;
    if (len == 258) symbol(o, 285);
    else if (l < 8) symbol(o, 257 + l);
    else { e = 29 - __builtin_clz((uint32_t)l); symbol(o, 257 + 4 * e + (l >> e)); put(o, (uint32_t)l & ((1u << e) - 1), e); }
    if (d < 4) put(o, turned((uint32_t)d, 5), 5);
    else { e = 30 - __builtin_clz((uint32_t)d); put(o, turned((uint32_t)(2 * e + (d >> e)), 5), 5); put(o, (uint32_t)d & ((1u << e) - 1), e); }
}

#define TRIES 24
unsigned char *c_deflate_zlib(const unsigned char *in, size_t len, size_t *out_len) {
    Out o = {malloc(len + len / 8 + 64), 0, 0, 0};
    int *last = malloc(65536 * sizeof(int)), *before = malloc(32768 * sizeof(int));
    uint32_t a = 1, b = 0;
    size_t i = 0;
    if (!o.b || !last || !before || len > 0x7FFFFFFF) { free(o.b); free(last); free(before); return 0; }
    for (int k = 0; k < 65536; k++) last[k] = -40000;
    o.b[o.n++] = 0x78; o.b[o.n++] = 0x5E;
    put(&o, 1, 1); put(&o, 1, 2);                           /* one block, fixed codes */
#define HASH(p) (((uint32_t)(p)[0] << 8 ^ (uint32_t)(p)[1] << 4 ^ (uint32_t)(p)[2] ^ (uint32_t)(p)[3] << 9) & 65535)
#define KEEP(i) do { if ((i) + 4 <= len) { uint32_t h = HASH(in + (i)); before[(i) & 32767] = last[h]; last[h] = (int)(i); } } while (0)
    while (i < len) {
        int best = 0, dist = 0;
        if (i + 4 <= len) {
            int at = last[HASH(in + i)], max = len - i < 258 ? (int)(len - i) : 258;
            for (int t = 0; t < TRIES && at >= 0 && (int)i - at <= 32768; t++) {
                int k = 0, next;
                if (!best || in[at + best] == in[i + (size_t)best]) while (k < max && in[at + k] == in[i + (size_t)k]) k++;
                if (k > best) { best = k; dist = (int)i - at; if (k == max) break; }
                next = before[at & 32767];
                if (next >= at) break;                      /* (overwritten meanwhile) */
                at = next;
            }
        }
        if (best >= 4) {
            again(&o, best, dist);
            if (best < 64) for (int k = 0; k < best; k++) KEEP(i + (size_t)k);
            else { KEEP(i); KEEP(i + (size_t)best - 1); }   /* long ones: not every place */
            i += (size_t)best;
        } else { symbol(&o, in[i]); KEEP(i); i++; }
    }
    symbol(&o, 256);
    if (o.count) put(&o, 0, 8 - o.count);
    for (i = 0; i < len; ) { size_t n = len - i < 5552 ? len - i : 5552; while (n--) { a += in[i++]; b += a; } a %= 65521; b %= 65521; }
    o.b[o.n++] = (unsigned char)(b >> 8); o.b[o.n++] = (unsigned char)b; o.b[o.n++] = (unsigned char)(a >> 8); o.b[o.n++] = (unsigned char)a;
    free(last); free(before);
    *out_len = o.n;
    return o.b;
}

static size_t chunk(unsigned char *o, const char *name, const void *d, size_t n) {
    uint32_t c;
    for (int k = 0; k < 4; k++) o[k] = (unsigned char)(n >> (24 - 8 * k));
    memcpy(o + 4, name, 4);
    if (n) memmove(o + 8, d, n);
    c = c_crc32(o + 4, n + 4);
    for (int k = 0; k < 4; k++) o[8 + n + (size_t)k] = (unsigned char)(c >> (24 - 8 * k));
    return n + 12;
}

int c_image_save(const char *path, const uint32_t *px, int w, int h) {
    size_t row = (size_t)w * 3 + 1, n = 0, packed = 0;
    unsigned char *raw, *z, *file, head[13] = {0};
    int r;
    if (w < 1 || h < 1 || w > 16384 || h > 16384 || !(raw = malloc(row * (size_t)h))) return -C_ENOMEM;
    for (int y = 0; y < h; y++) {                           /* every line: the difference to the one above (or to the left) */
        const uint32_t *p = px + (size_t)y * (size_t)w, *u = y ? p - w : 0;
        unsigned char *o = raw + (size_t)y * row;
        *o++ = u ? 2 : 1;
        for (int x = 0; x < w; x++) {
            uint32_t c = p[x], b = u ? u[x] : x ? p[x - 1] : 0;
            *o++ = (unsigned char)((c >> 16) - (b >> 16)); *o++ = (unsigned char)((c >> 8) - (b >> 8)); *o++ = (unsigned char)(c - b);
        }
    }
    z = c_deflate_zlib(raw, row * (size_t)h, &packed);
    free(raw);
    if (!z) return -C_ENOMEM;
    if (!(file = malloc(packed + 100))) { free(z); return -C_ENOMEM; }
    memcpy(file, "\x89PNG\r\n\x1A\n", 8);
    n = 8;
    head[2] = (unsigned char)(w >> 8); head[3] = (unsigned char)w; head[6] = (unsigned char)(h >> 8); head[7] = (unsigned char)h;
    head[8] = 8; head[9] = 2;                               /* 8 bits each, red green blue */
    n += chunk(file + n, "IHDR", head, 13);
    n += chunk(file + n, "sRGB", "", 1);
    n += chunk(file + n, "IDAT", z, packed);
    n += chunk(file + n, "IEND", 0, 0);
    free(z);
    r = c_save_file(path, file, n);
    free(file);
    return r;
}
