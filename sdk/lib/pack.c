/* Colibri OS SDK -- packing and unpacking: DEFLATE both ways (with the zlib and gzip wrappers when unpacking:
   web pages, ZIPs, PNG in the file reader) and saving PNG files. Packing finds what was there before (up to
   32 KB back) and writes it with the fixed codes of the standard (RFC 1951): simple, fast, and small enough for
   pictures of a screen. What does not get smaller (noise) is stored as it is.
   Unpacking forgives: a cut or damaged end gives what could be read, and the check sum of zlib and gzip is
   not compared, because PDFs and web pages often have such ends. c_inflate_most is strict. */
#include <colibri.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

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
    if (o.n - 2 > len + 5 * (len / 65535 + 1)) {            /* packing made it bigger (noise): stored as it is */
        size_t at = 0;
        o.n = 2;
        do {
            size_t n = len - at < 65535 ? len - at : 65535;
            o.b[o.n++] = at + n == len;                     /* "the last block", kind 0 (stored) */
            o.b[o.n++] = (unsigned char)n; o.b[o.n++] = (unsigned char)(n >> 8);
            o.b[o.n++] = (unsigned char)~n; o.b[o.n++] = (unsigned char)(~n >> 8);
            memcpy(o.b + o.n, in + at, n);
            o.n += n;
            at += n;
        } while (at < len);
    }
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

/* ============================== inflate ============================== */
typedef struct {
    const unsigned char *in;
    size_t len, pos;
    uint32_t bits;
    int nbits;
    unsigned char *out;
    size_t olen, ocap, most;                /* most: more output is an error (0: 512 MB) */
    int error, too_big;                     /* too_big: it went past most (never "what could be read") */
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
    if (s->olen + n > most) { s->too_big = 1; return 0; }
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
    if (inflate_run(&s) < 0 && (s.olen == 0 || strict || s.too_big)) { free(s.out); return 0; }
    *out_len = s.olen;
    if (used) *used = s.pos;
    if (!s.out) s.out = malloc(1);
    return s.out;
}
static unsigned char *inflate_raw(const unsigned char *in, size_t len, size_t *out_len, size_t *used) { return inflate_most(in, len, out_len, used, 0, 0); }

static unsigned char *inflate_zlib(const unsigned char *in, size_t len, size_t *out_len, size_t most) {
    if (len < 2) return 0;
    if ((in[0] & 15) != 8 || ((in[0] << 8) | in[1]) % 31) {
        return inflate_most(in, len, out_len, 0, most, 0);   /* some servers send raw deflate as "deflate" */
    }
    return inflate_most(in + 2, len - 2, out_len, 0, most, 0);
}

static unsigned char *inflate_gzip(const unsigned char *in, size_t len, size_t *out_len, size_t most) {
    if (len < 18 || in[0] != 0x1F || in[1] != 0x8B || in[2] != 8) return 0;
    int flags = in[3];
    size_t p = 10;
    if (flags & 4) { if (p + 2 > len) return 0; p += 2 + (in[p] | (in[p + 1] << 8)); }
    if (flags & 8) { while (p < len && in[p]) p++; p++; }
    if (flags & 16) { while (p < len && in[p]) p++; p++; }
    if (flags & 2) p += 2;
    if (p >= len) return 0;
    return inflate_most(in + p, len - p, out_len, 0, most, 0);
}

/* ============================== the public part ============================== */
unsigned char *c_inflate_raw(const unsigned char *in, size_t len, size_t *out_len) { return inflate_raw(in, len, out_len, 0); }
unsigned char *c_inflate_most(const unsigned char *in, size_t len, size_t *out_len, size_t most) { return inflate_most(in, len, out_len, 0, most, 1); }
unsigned char *c_inflate_zlib(const unsigned char *in, size_t len, size_t *out_len) { return inflate_zlib(in, len, out_len, 0); }
unsigned char *c_inflate_gzip(const unsigned char *in, size_t len, size_t *out_len) { return inflate_gzip(in, len, out_len, 0); }
unsigned char *c_inflate_zlib_most(const unsigned char *in, size_t len, size_t *out_len, size_t most) { return inflate_zlib(in, len, out_len, most); }
unsigned char *c_inflate_gzip_most(const unsigned char *in, size_t len, size_t *out_len, size_t most) { return inflate_gzip(in, len, out_len, most); }
