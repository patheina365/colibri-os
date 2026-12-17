/* Colibri OS SDK -- pictures to H.264 video, made for screens (see colibri.h, "Video").
   Constrained baseline profile, CAVLC, one slice and one reference picture, no loop filter:
   everything that plays H.264 plays it, and no picture has to wait for a later one.
     - a block that did not change is skipped: it costs (almost) nothing
     - a block that moved up or down (scrolling) is taken from its old place
     - the rest is predicted from the old picture or from its neighbours; what is left over is
       transformed, rounded (the quality) and packed
   Names in capitals in the comments are those of the standard (ITU-T H.264). */
#include <colibri.h>
#include <stdlib.h>
#include <string.h>

/* --- Writing bits --------------------------------------------------------------------- */
typedef struct { uint8_t *b; size_t n, max; uint64_t bits; int count, bad; } Bits;

static int room(Bits *o, size_t more) {
    size_t max;
    uint8_t *b;
    if (o->n + more <= o->max) return 1;
    max = (o->max + more) * 3 / 2 + 4096;
    if (!(b = realloc(o->b, max))) { o->bad = 1; return 0; }
    o->b = b;
    o->max = max;
    return 1;
}
static inline void put(Bits *o, int n, uint32_t v) {       /* n <= 32 */
    o->bits = o->bits << n | v;
    o->count += n;
    while (o->count >= 8) { o->count -= 8; if (o->n < o->max || room(o, 1)) o->b[o->n++] = (uint8_t)(o->bits >> o->count); }
}
static inline void put_ue(Bits *o, uint32_t v) {            /* ue(v) */
    int n = 32 - __builtin_clz(++v);
    put(o, n - 1, 0);
    put(o, n, v);
}
static inline void put_se(Bits *o, int v) { put_ue(o, v > 0 ? (uint32_t)(2 * v - 1) : (uint32_t)(-2 * v)); }
static void put_end(Bits *o) { put(o, 1, 1); if (o->count) put(o, 8 - o->count, 0); }

/* --- Tables ------------------------------------------------------------------------------ */
static const uint8_t token_len[4][68] = {      /* COEFF_TOKEN by context; [coefficients * 4 + trailing ones] */
    {1,0,0,0, 6,2,0,0, 8,6,3,0, 9,8,7,5, 10,9,8,6, 11,10,9,7, 13,11,10,8, 13,13,11,9, 13,13,13,10, 14,14,13,11, 14,14,14,13,
     15,15,14,14, 15,15,15,14, 16,15,15,15, 16,16,16,15, 16,16,16,16, 16,16,16,16},
    {2,0,0,0, 6,2,0,0, 6,5,3,0, 7,6,6,4, 8,6,6,4, 8,7,7,5, 9,8,8,6, 11,9,9,6, 11,11,11,7, 12,11,11,9, 12,12,12,11,
     12,12,12,11, 13,13,13,12, 13,13,13,13, 13,14,13,13, 14,14,14,13, 14,14,14,14},
    {4,0,0,0, 6,4,0,0, 6,5,4,0, 6,5,5,4, 7,5,5,4, 7,5,5,4, 7,6,6,4, 7,6,6,4, 8,7,7,5, 8,8,7,6, 9,8,8,7,
     9,9,8,8, 9,9,9,8, 10,9,9,9, 10,10,10,10, 10,10,10,10, 10,10,10,10},
    {6,0,0,0, 6,6,0,0, 6,6,6,0, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6,
     6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6, 6,6,6,6}};
static const uint8_t token_bits[4][68] = {
    {1,0,0,0, 5,1,0,0, 7,4,1,0, 7,6,5,3, 7,6,5,3, 7,6,5,4, 15,6,5,4, 11,14,5,4, 8,10,13,4, 15,14,9,4, 11,10,13,12,
     15,14,9,12, 11,10,13,8, 15,1,9,12, 11,14,13,8, 7,10,9,12, 4,6,5,8},
    {3,0,0,0, 11,2,0,0, 7,7,3,0, 7,10,9,5, 7,6,5,4, 4,6,5,6, 7,6,5,8, 15,6,5,4, 11,14,13,4, 15,10,9,4, 11,14,13,12,
     8,10,9,8, 15,14,13,12, 11,10,9,12, 7,11,6,8, 9,8,10,1, 7,6,5,4},
    {15,0,0,0, 15,14,0,0, 11,15,13,0, 8,12,14,12, 15,10,11,11, 11,8,9,10, 9,14,13,9, 8,10,9,8, 15,14,13,13, 11,14,10,12,
     15,10,13,12, 11,14,9,12, 8,10,13,8, 13,7,9,12, 9,12,11,10, 5,8,7,6, 1,4,3,2},
    {3,0,0,0, 0,1,0,0, 4,5,6,0, 8,9,10,11, 12,13,14,15, 16,17,18,19, 20,21,22,23, 24,25,26,27, 28,29,30,31, 32,33,34,35,
     36,37,38,39, 40,41,42,43, 44,45,46,47, 48,49,50,51, 52,53,54,55, 56,57,58,59, 60,61,62,63}};
static const uint8_t token_dc_len[20] = {2,0,0,0, 6,1,0,0, 6,6,3,0, 6,7,7,6, 6,8,8,7}, token_dc_bits[20] = {1,0,0,0, 7,1,0,0, 4,6,1,0, 3,3,2,5, 2,3,2,0};
static const uint8_t zeros_len[15][16] = {     /* TOTAL_ZEROS by number of coefficients */
    {1,3,3,4,4,5,5,6,6,7,7,8,8,9,9,9}, {3,3,3,3,3,4,4,4,4,5,5,6,6,6,6}, {4,3,3,3,4,4,3,3,4,5,5,6,5,6}, {5,3,4,4,3,3,3,4,3,4,5,5,5},
    {4,4,4,3,3,3,3,3,4,5,4,5}, {6,5,3,3,3,3,3,3,4,3,6}, {6,5,3,3,3,2,3,4,3,6}, {6,4,5,3,2,2,3,3,6}, {6,6,4,2,2,3,2,5},
    {5,5,3,2,2,2,4}, {4,4,3,3,1,3}, {4,4,2,1,3}, {3,3,1,2}, {2,2,1}, {1,1}};
static const uint8_t zeros_bits[15][16] = {
    {1,3,2,3,2,3,2,3,2,3,2,3,2,3,2,1}, {7,6,5,4,3,5,4,3,2,3,2,3,2,1,0}, {5,7,6,5,4,3,4,3,2,3,2,1,1,0}, {3,7,5,4,6,5,4,3,3,2,2,1,0},
    {5,4,3,7,6,5,4,3,2,1,1,0}, {1,1,7,6,5,4,3,2,1,1,0}, {1,1,5,4,3,3,2,1,1,0}, {1,1,1,3,3,2,2,1,0}, {1,0,1,3,2,1,1,1},
    {1,0,1,3,2,1,1}, {0,1,1,2,1,3}, {0,1,1,1,1}, {0,1,1,1}, {0,1,1}, {0,1}};
static const uint8_t zeros_dc_len[3][4] = {{1,2,3,3}, {1,2,2,0}, {1,1,0,0}}, zeros_dc_bits[3][4] = {{1,1,1,0}, {1,1,0,0}, {1,0,0,0}};
static const uint8_t run_len[7][15] = {        /* RUN_BEFORE by zeros left */
    {1,1}, {1,2,2}, {2,2,2,2}, {2,2,2,3,3}, {2,2,3,3,3,3}, {2,3,3,3,3,3,3}, {3,3,3,3,3,3,3,4,5,6,7,8,9,10,11}};
static const uint8_t run_bits[7][15] = {
    {1,0}, {1,1,0}, {3,2,1,0}, {3,2,1,1,0}, {3,2,3,2,1,0}, {3,0,1,3,2,5,4}, {7,6,5,4,3,2,1,1,1,1,1,1,1,1,1}};
static const uint8_t cbp_list[2][48] = {       /* CODED_BLOCK_PATTERN: code number -> pattern, intra 4x4 / inter */
    {47,31,15,0,23,27,29,30,7,11,13,14,39,43,45,46,16,3,5,10,12,19,21,26,28,35,37,42,44,1,2,4,8,17,18,20,24,6,9,22,25,32,33,34,36,40,38,41},
    {0,16,1,2,4,8,32,3,5,10,12,15,47,7,11,13,14,6,9,31,35,37,42,44,33,34,36,40,39,43,45,46,17,18,20,24,19,21,26,28,23,27,29,30,22,25,38,41}};
static uint8_t cbp_code[2][48];
static const uint8_t zigzag[16] = {0,1,4,8, 5,2,3,6, 9,12,13,10, 7,11,14,15};
static const uint8_t bx[16] = {0,1,0,1, 2,3,2,3, 0,1,0,1, 2,3,2,3}, by[16] = {0,0,1,1, 0,0,1,1, 2,2,3,3, 2,2,3,3};
static const uint16_t quant[6][3] = {{13107,5243,8066}, {11916,4660,7490}, {10082,4194,6554}, {9362,3647,5825}, {8192,3355,5243}, {7282,2893,4559}};
static const uint8_t dequant[6][3] = {{10,16,13}, {11,18,14}, {13,20,16}, {14,23,18}, {16,25,20}, {18,29,23}};
static const uint8_t kind[16] = {0,2,0,2, 2,1,2,1, 0,2,0,2, 2,1,2,1};      /* which of the three a place uses */
static const uint8_t qp_chroma[52] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,
                                      29,30,31,32,32,33,34,34,35,35,36,36,37,37,37,38,38,38,39,39,39,39};

/* --- The encoder ---------------------------------------------------------------------------- */
enum { SKIP, INTER, INTRA16, INTRA4 };
typedef struct {
    uint8_t type, changed;
    uint8_t qp;                 /* how roughly it was rounded the last time it was compared with the original */
    uint8_t still;              /* skipped in the last picture, too: both kept pictures have it already */
    uint8_t nnz[24];            /* coefficients per 4x4 block: 16 luma, 4 + 4 chroma (for the contexts) */
    uint8_t mode[16];           /* INTRA4: how each block is predicted */
    short mx, my;               /* INTER: from where, in quarter pixels */
} Block;

struct CVideo {
    int w, h, mw, mh;           /* pixels; blocks of 16 x 16 */
    int stride, cstride;
    uint8_t *mem;
    uint8_t *cur[3], *old[3], *rec[3], *ref[3];        /* this picture, the one before; what the viewer sees of them */
    Block *mb;
    int qp, next_qp, pictures, frame_num, idr;
    Bits out, nal;
};

static int pick_qp(int quality) { return quality < 1 ? 46 : quality > 100 ? 12 : 46 - quality * 34 / 100; }

CVideo *c_video_new(int w, int h, int quality) {
    CVideo *v;
    size_t y, c, at = 0;
    if (w < 2 || h < 2 || w > 4096 || h > 4096 || (w | h) & 1 || !(v = calloc(1, sizeof(CVideo)))) return 0;
    v->w = w; v->h = h;
    v->mw = (w + 15) / 16; v->mh = (h + 15) / 16;
    v->stride = v->mw * 16; v->cstride = v->mw * 8;
    y = (size_t)v->stride * (size_t)v->mh * 16;
    c = y / 4;
    v->mem = calloc(4, y + 2 * c);
    v->mb = calloc((size_t)(v->mw * v->mh), sizeof(Block));
    if (!v->mem || !v->mb) { c_video_free(v); return 0; }
    for (int i = 0; i < 4; i++) {
        uint8_t **p = i == 0 ? v->cur : i == 1 ? v->old : i == 2 ? v->rec : v->ref;
        for (int k = 0; k < 3; k++) { p[k] = v->mem + at; at += k ? c : y; }
    }
    v->qp = v->next_qp = pick_qp(quality);
    if (!cbp_code[1][47]) for (int i = 0; i < 48; i++) { cbp_code[0][cbp_list[0][i]] = (uint8_t)i; cbp_code[1][cbp_list[1][i]] = (uint8_t)i; }
    return v;
}
void c_video_free(CVideo *v) {
    if (!v) return;
    free(v->mem); free(v->mb); free(v->out.b); free(v->nal.b); free(v);
}
void c_video_quality(CVideo *v, int quality) { v->next_qp = pick_qp(quality); }

/* --- Colours: RGB -> Y Cb Cr (BT.709, 16..235), only where something is new ---------------------- */
static void take_block(CVideo *v, const uint32_t *px, int mx, int my) {
    Block *b = &v->mb[my * v->mw + mx];
    uint8_t Y[256], U[64], V[64];
    uint8_t *cy = v->cur[0] + my * 16 * v->stride + mx * 16, *cu = v->cur[1] + my * 8 * v->cstride + mx * 8, *cv = v->cur[2] + my * 8 * v->cstride + mx * 8;
    int x0 = mx * 16, y0 = my * 16, diff = 0;
    for (int y = 0; y < 16; y += 2) {
        const uint32_t *a, *c;
        int ya = y0 + y < v->h ? y0 + y : v->h - 2, whole = x0 + 16 <= v->w;
        uint32_t row[2][16];
        a = px + (size_t)ya * (size_t)v->w + x0;
        c = a + v->w;
        if (!whole) {                                   /* beyond the edge: the last pixels again */
            for (int x = 0; x < 16; x++) { int k = x0 + x < v->w ? x : v->w - 1 - x0; row[0][x] = a[k]; row[1][x] = c[k]; }
            a = row[0]; c = row[1];
        }
        for (int x = 0; x < 16; x += 2) {
            int r = 0, g = 0, l = 0;
            const uint32_t p[4] = {a[x], a[x + 1], c[x], c[x + 1]};
            for (int k = 0; k < 4; k++) {
                int R = p[k] >> 16 & 255, G = p[k] >> 8 & 255, B = p[k] & 255;
                Y[(y + (k >> 1)) * 16 + x + (k & 1)] = (uint8_t)((47 * R + 157 * G + 16 * B + 4224) >> 8);
                r += R; g += G; l += B;
            }
            U[y * 4 + x / 2] = (uint8_t)((-26 * r - 86 * g + 112 * l + 131584) >> 10);
            V[y * 4 + x / 2] = (uint8_t)((112 * r - 102 * g - 10 * l + 131584) >> 10);
        }
    }
    for (int y = 0; y < 16 && !diff; y++) diff = memcmp(cy + y * v->stride, Y + y * 16, 16);
    for (int y = 0; y < 8 && !diff; y++) diff = memcmp(cu + y * v->cstride, U + y * 8, 8) || memcmp(cv + y * v->cstride, V + y * 8, 8);
    if (!diff) return;
    b->changed = 1;
    for (int y = 0; y < 16; y++) memcpy(cy + y * v->stride, Y + y * 16, 16);
    for (int y = 0; y < 8; y++) { memcpy(cu + y * v->cstride, U + y * 8, 8); memcpy(cv + y * v->cstride, V + y * 8, 8); }
}

/* --- Transform and rounding ------------------------------------------------------------------------ */
static void forward(const uint8_t *s, int ss, const uint8_t *p, int ps, int d[16]) {
    int t[16];
    for (int i = 0; i < 4; i++) {
        int a = s[0] - p[0], b = s[1] - p[1], c = s[2] - p[2], e = s[3] - p[3], m = a + e, n = b + c, o = b - c, q = a - e;
        t[i * 4] = m + n; t[i * 4 + 1] = 2 * q + o; t[i * 4 + 2] = m - n; t[i * 4 + 3] = q - 2 * o;
        s += ss; p += ps;
    }
    for (int i = 0; i < 4; i++) {
        int a = t[i], b = t[4 + i], c = t[8 + i], e = t[12 + i], m = a + e, n = b + c, o = b - c, q = a - e;
        d[i] = m + n; d[4 + i] = 2 * q + o; d[8 + i] = m - n; d[12 + i] = q - 2 * o;
    }
}
static inline uint8_t clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }
static void backward(int d[16], const uint8_t *p, int ps, uint8_t *o, int os) {      /* prediction + rest -> picture */
    for (int i = 0; i < 16; i += 4) {
        int a = d[i] + d[i + 2], b = d[i] - d[i + 2], c = (d[i + 1] >> 1) - d[i + 3], e = d[i + 1] + (d[i + 3] >> 1);
        d[i] = a + e; d[i + 1] = b + c; d[i + 2] = b - c; d[i + 3] = a - e;
    }
    for (int i = 0; i < 4; i++) {
        int a = d[i] + d[8 + i], b = d[i] - d[8 + i], c = (d[4 + i] >> 1) - d[12 + i], e = d[4 + i] + (d[12 + i] >> 1);
        o[i] = clip(p[i] + ((a + e + 32) >> 6));
        o[os + i] = clip(p[ps + i] + ((b + c + 32) >> 6));
        o[2 * os + i] = clip(p[2 * ps + i] + ((b - c + 32) >> 6));
        o[3 * os + i] = clip(p[3 * ps + i] + ((a - e + 32) >> 6));
    }
}
/* d -> levels in zigzag order (from place "first" on) and d as the viewer will have it. -> how many are not 0 */
static int round4(int d[16], short l[16], int first, int qp, int intra) {
    int bits = 15 + qp / 6, f = (1 << bits) / (intra ? 3 : 6), n = 0;
    const uint16_t *q = quant[qp % 6];
    const uint8_t *dq = dequant[qp % 6];
    for (int i = first; i < 16; i++) {
        int k = zigzag[i], c = d[k], a = ((c < 0 ? -c : c) * q[kind[k]] + f) >> bits;
        if (a > 2000) a = 2000;                         /* (baseline: no longer codes) */
        l[i] = (short)(c < 0 ? -a : a);
        d[k] = (l[i] * dq[kind[k]]) * (1 << (qp / 6));
        n += a != 0;
    }
    return n;
}

/* --- Levels -> bits (CAVLC) ----------------------------------------------------------------------------- */
/* ctx: coefficients around (nC), -1 = the four chroma averages */
static void put_levels(Bits *o, const short *l, int max, int ctx) {
    int at[16], n = 0, ones = 0, zeros, table, suffix, left;
    for (int i = max - 1; i >= 0; i--) if (l[i]) at[n++] = i;       /* from the highest down */
    while (ones < n && ones < 3 && (l[at[ones]] == 1 || l[at[ones]] == -1)) ones++;
    if (ctx < 0) put(o, token_dc_len[n * 4 + ones], token_dc_bits[n * 4 + ones]);
    else { table = ctx < 2 ? 0 : ctx < 4 ? 1 : ctx < 8 ? 2 : 3; put(o, token_len[table][n * 4 + ones], token_bits[table][n * 4 + ones]); }
    if (!n) return;
    for (int i = 0; i < ones; i++) put(o, 1, l[at[i]] < 0);
    suffix = n > 10 && ones < 3;
    for (int i = ones; i < n; i++) {
        int v = l[at[i]], a = v < 0 ? -v : v, code = 2 * a - 2 + (v < 0);
        if (i == ones && ones < 3) code -= 2;
        if (suffix == 0) {
            if (code < 14) put(o, code + 1, 1);
            else if (code < 30) { put(o, 15, 1); put(o, 4, (uint32_t)(code - 14)); }
            else { put(o, 16, 1); put(o, 12, (uint32_t)(code - 30)); }
        } else if (code < 15 << suffix) { put(o, (code >> suffix) + 1, 1); put(o, suffix, (uint32_t)(code & ((1 << suffix) - 1))); }
        else { put(o, 16, 1); put(o, 12, (uint32_t)(code - (15 << suffix))); }
        if (suffix == 0) suffix = 1;
        if (a > 3 << (suffix - 1) && suffix < 6) suffix++;
    }
    zeros = at[0] + 1 - n;
    if (n < max) {
        if (ctx < 0) put(o, zeros_dc_len[n - 1][zeros], zeros_dc_bits[n - 1][zeros]);
        else put(o, zeros_len[n - 1][zeros], zeros_bits[n - 1][zeros]);      /* (15 places: the same table) */
    }
    left = zeros;
    for (int i = 0; i + 1 < n && left > 0; i++) {
        int run = at[i] - at[i + 1] - 1, t = left > 7 ? 6 : left - 1;
        put(o, run_len[t][run], run_bits[t][run]);
        left -= run;
    }
}

/* coefficients in the blocks left and above -> the context */
static int context(CVideo *v, int mx, int my, int plane, int x, int y) {
    int w = plane ? 2 : 4, base = plane == 2 ? 20 : plane ? 16 : 0, a = -1, b = -1;
    Block *m = &v->mb[my * v->mw + mx];
#define AT(m, x, y) (m)->nnz[base + (y) * w + (x)]
    if (x) a = AT(m, x - 1, y); else if (mx) a = AT(m - 1, w - 1, y);
    if (y) b = AT(m, x, y - 1); else if (my) b = AT(m - v->mw, x, w - 1);
#undef AT
    return a >= 0 && b >= 0 ? (a + b + 1) >> 1 : a >= 0 ? a : b >= 0 ? b : 0;
}

/* --- Prediction -------------------------------------------------------------------------------------------- */
static int difference(const uint8_t *a, int as, const uint8_t *b, int bs, int w, int h) {
    int s = 0;
    for (int y = 0; y < h; y++, a += as, b += bs) for (int x = 0; x < w; x++) { int d = a[x] - b[x]; s += d < 0 ? -d : d; }
    return s;
}
/* from the neighbours: 0 down from above, 1 across from the left, 2 their average. 0 = not possible here */
static int predict(const uint8_t *r, int stride, int n, int mode, int above, int left, uint8_t *p, int ps) {
    if ((mode == 0 && !above) || (mode == 1 && !left)) return 0;
    if (mode == 0) for (int y = 0; y < n; y++) memcpy(p + y * ps, r - stride, (size_t)n);
    else if (mode == 1) for (int y = 0; y < n; y++) memset(p + y * ps, r[y * stride - 1], (size_t)n);
    else {
        int s = 0, sh = n == 4 ? 2 : n == 8 ? 3 : 4;
        if (above) for (int i = 0; i < n; i++) s += r[i - stride];
        if (left) for (int i = 0; i < n; i++) s += r[i * stride - 1];
        s = above && left ? (s + n) >> (sh + 1) : above || left ? (s + n / 2) >> sh : 128;
        for (int y = 0; y < n; y++) memset(p + y * ps, s, (size_t)n);
    }
    return 1;
}
/* chroma, the average: each quarter has its own */
static void predict_chroma_dc(const uint8_t *r, int stride, int above, int left, uint8_t *p) {
    for (int q = 0; q < 4; q++) {
        int x = (q & 1) * 4, y = (q >> 1) * 4, a = 0, l = 0, s;
        if (above) for (int i = 0; i < 4; i++) a += r[x + i - stride];
        if (left) for (int i = 0; i < 4; i++) l += r[(y + i) * stride - 1];
        if (q == 1 && above) s = (a + 2) >> 2;
        else if (q == 2 && left) s = (l + 2) >> 2;
        else s = above && left ? (a + l + 4) >> 3 : above ? (a + 2) >> 2 : left ? (l + 2) >> 2 : 128;
        for (int i = 0; i < 4; i++) memset(p + (y + i) * 8 + x, s, 4);
    }
}

static int median(int a, int b, int c) { return a > b ? (b > c ? b : a > c ? c : a) : (a > c ? a : b > c ? c : b); }
/* where the block probably comes from, judged by its neighbours; *skip: what a skipped one would use */
static void guess(CVideo *v, int mx, int my, int p[2], int skip[2]) {
    Block *m = &v->mb[my * v->mw + mx], *n[3] = {mx ? m - 1 : 0, my ? m - v->mw : 0, 0};
    int c[3][2] = {{0}}, same = 0, one = 0;
    n[2] = my ? (mx + 1 < v->mw ? m - v->mw + 1 : mx ? m - v->mw - 1 : 0) : 0;
    for (int i = 0; i < 3; i++) if (n[i] && n[i]->type <= INTER) { c[i][0] = n[i]->mx; c[i][1] = n[i]->my; same++; one = i; }
    if (!n[1] && !n[2] && n[0]) { p[0] = c[0][0]; p[1] = c[0][1]; }          /* the first line: only the left one counts */
    else if (same == 1) { p[0] = c[one][0]; p[1] = c[one][1]; }
    else for (int k = 0; k < 2; k++) p[k] = median(c[0][k], c[1][k], c[2][k]);
    if (!n[0] || !n[1] || (n[0]->type <= INTER && !n[0]->mx && !n[0]->my) || (n[1]->type <= INTER && !n[1]->mx && !n[1]->my)) skip[0] = skip[1] = 0;
    else { skip[0] = p[0]; skip[1] = p[1]; }
}

static void chroma_from(CVideo *v, int mx, int my, int dx, int dy, int plane, uint8_t *p) {       /* dx, dy in whole luma pixels */
    const uint8_t *r = v->ref[plane] + (my * 8 + (dy >> 1)) * v->cstride + mx * 8 + (dx >> 1);
    int hx = dx & 1, hy = dy & 1, s = v->cstride;
    for (int y = 0; y < 8; y++, r += s)
        for (int x = 0; x < 8; x++)
            p[y * 8 + x] = !hx && !hy ? r[x] : hx && hy ? (uint8_t)((r[x] + r[x + 1] + r[x + s] + r[x + s + 1] + 2) >> 2)
                           : hx ? (uint8_t)((r[x] + r[x + 1] + 1) >> 1) : (uint8_t)((r[x] + r[x + s] + 1) >> 1);
}
static int inside(CVideo *v, int mx, int my, int dx, int dy) {     /* (one pixel of air for the chroma in between) */
    int x = mx * 16 + dx, y = my * 16 + dy;
    return x >= 0 && y >= 0 && x + 16 + (dx & 1) * 2 <= v->stride && y + 16 + (dy & 1) * 2 <= v->mh * 16;
}

/* Did the content scroll? Look for a few changed blocks in the old picture, further up and down. -> lines */
static int scrolled(CVideo *v) {
    int total = v->mw * v->mh, seen = 0, votes = 0, best = 0, step = total / 24 + 1;
    for (int i = step / 2; i < total && seen < 24; i += step) {
        int k = i, mx, my, found = 0;
        const uint8_t *c;
        while (k < i + step && k < total && !v->mb[k].changed) k++;
        if (k >= i + step || k >= total) continue;
        mx = k % v->mw; my = k / v->mw;
        c = v->cur[0] + my * 16 * v->stride + mx * 16;
        {   int flat = 1;                               /* an empty block is everywhere */
            for (int y = 1; y < 16 && flat; y++) flat = !memcmp(c, c + y * v->stride, 16);
            if (flat) continue;
        }
        seen++;
        for (int d = 1; d < 400 && !found; d++)
            for (int s = -1; s <= 1 && !found; s += 2) {
                int dy = d * s, y0 = my * 16 + dy, y = 0;
                const uint8_t *o = v->old[0] + y0 * v->stride + mx * 16;
                if (y0 < 0 || y0 + 16 > v->mh * 16) continue;
                while (y < 16 && !memcmp(c + y * v->stride, o + y * v->stride, 16)) y++;
                if (y == 16) found = dy;
            }
        if (!found) continue;
        if (found == best) votes++;
        else if (!votes--) { best = found; votes = 1; }
    }
    return votes > 0 && best ? best : 0;
}

/* --- One block of 16 x 16 ----------------------------------------------------------------------------------- */
typedef struct {
    short luma[16][16], dc[16], chroma[2][4][16], cdc[2][4];
    int cbp, cmode;
} Rest;

/* both chroma planes against their prediction: levels and the result. -> 0 nothing, 1 only averages, 2 more */
static int code_chroma(CVideo *v, int mx, int my, uint8_t pred[2][64], int intra, Rest *r, Block *b) {
    int qp = qp_chroma[v->qp], any = 0, more = 0, bits = 15 + qp / 6, f = (1 << bits) / (intra ? 3 : 6), d[2][4][16];
    for (int p = 0; p < 2; p++) {
        const uint8_t *s = v->cur[p + 1] + my * 8 * v->cstride + mx * 8;
        int a, c, e, g, t[4];
        for (int k = 0; k < 4; k++) {
            forward(s + (k >> 1) * 4 * v->cstride + (k & 1) * 4, v->cstride, pred[p] + (k >> 1) * 32 + (k & 1) * 4, 8, d[p][k]);
            t[k] = d[p][k][0];
            b->nnz[16 + p * 4 + k] = (uint8_t)round4(d[p][k], r->chroma[p][k], 1, qp, intra);
            more |= b->nnz[16 + p * 4 + k];
        }
        a = t[0] + t[1]; c = t[0] - t[1]; e = t[2] + t[3]; g = t[2] - t[3];
        t[0] = a + e; t[1] = c + g; t[2] = a - e; t[3] = c - g;
        for (int k = 0; k < 4; k++) {
            int l = ((t[k] < 0 ? -t[k] : t[k]) * quant[qp % 6][0] + 2 * f) >> (bits + 1);
            if (l > 2000) l = 2000;
            r->cdc[p][k] = (short)(t[k] < 0 ? -l : l);
            any |= l;
            t[k] = r->cdc[p][k];
        }
        a = t[0] + t[1]; c = t[0] - t[1]; e = t[2] + t[3]; g = t[2] - t[3];
        t[0] = a + e; t[1] = c + g; t[2] = a - e; t[3] = c - g;
        for (int k = 0; k < 4; k++) d[p][k][0] = (t[k] * dequant[qp % 6][0] * (1 << (qp / 6))) >> 1;
    }
    for (int p = 0; p < 2; p++) {
        uint8_t *o = v->rec[p + 1] + my * 8 * v->cstride + mx * 8;
        for (int k = 0; k < 4; k++) {
            if (!more) { int dc = d[p][k][0]; memset(d[p][k], 0, sizeof(d[p][k])); d[p][k][0] = dc; }
            backward(d[p][k], pred[p] + (k >> 1) * 32 + (k & 1) * 4, 8, o + (k >> 1) * 4 * v->cstride + (k & 1) * 4, v->cstride);
        }
    }
    return more ? 2 : any ? 1 : 0;
}

static void put_chroma(CVideo *v, Bits *o, int mx, int my, Rest *r) {
    if (r->cbp >> 4) for (int p = 0; p < 2; p++) put_levels(o, r->cdc[p], 4, -1);
    if (r->cbp >> 4 == 2)
        for (int p = 0; p < 2; p++) for (int k = 0; k < 4; k++) put_levels(o, r->chroma[p][k] + 1, 15, context(v, mx, my, p + 1, k & 1, k >> 1));
}
static void put_luma(CVideo *v, Bits *o, int mx, int my, Rest *r, int first) {
    for (int k = 0; k < 16; k++)
        if (r->cbp >> (k >> 2) & 1) put_levels(o, r->luma[k] + first, 16 - first, context(v, mx, my, 0, bx[k], by[k]));
}

static void copy_block(CVideo *v, int mx, int my, const uint8_t *y16, int ys, uint8_t c[2][64]) {
    for (int y = 0; y < 16; y++) memcpy(v->rec[0] + (my * 16 + y) * v->stride + mx * 16, y16 + y * ys, 16);
    for (int p = 0; p < 2; p++) for (int y = 0; y < 8; y++) memcpy(v->rec[p + 1] + (my * 8 + y) * v->cstride + mx * 8, c[p] + y * 8, 8);
}

static int intra_chroma(CVideo *v, int mx, int my, uint8_t best[2][64]) {      /* -> INTRA_CHROMA_PRED_MODE */
    int mode = 0, cost = 1 << 30;
    for (int m = 0; m < 3; m++) {                       /* 0 average, 1 across, 2 down */
        uint8_t t[2][64];
        int s = 0;
        if ((m == 1 && !mx) || (m == 2 && !my)) continue;
        for (int p = 0; p < 2; p++) {
            const uint8_t *r = v->rec[p + 1] + my * 8 * v->cstride + mx * 8;
            if (m) predict(r, v->cstride, 8, m == 1 ? 1 : 0, my, mx, t[p], 8);
            else predict_chroma_dc(r, v->cstride, my, mx, t[p]);
            s += difference(v->cur[p + 1] + my * 8 * v->cstride + mx * 8, v->cstride, t[p], 8, 8, 8);
        }
        if (s < cost) { cost = s; mode = m; memcpy(best, t, sizeof(t)); }
    }
    return mode;
}

/* A block on its own, from its neighbours. inter: what it costs to take it from the old picture
   (then 0 = that is better, nothing is written) */
static int code_intra(CVideo *v, Bits *o, int mx, int my, int inter, int base, int *run) {
    Block *b = &v->mb[my * v->mw + mx];
    const uint8_t *s = v->cur[0] + my * 16 * v->stride + mx * 16;
    uint8_t *rec = v->rec[0] + my * 16 * v->stride + mx * 16, p16[256], t[256], c[2][64];
    static Rest r;
    int lambda = v->qp < 12 ? 1 : 1 << ((v->qp - 8) / 6), mode = 2, cost = 1 << 30, cost4 = lambda * 26;
    for (int m = 0; m < 3; m++) {
        int d;
        if (!predict(rec, v->stride, 16, m, my, mx, t, 16)) continue;
        d = difference(s, v->stride, t, 16, 16, 16);
        if (d < cost) { cost = d; mode = m; memcpy(p16, t, sizeof(t)); }
    }
    for (int k = 0; k < 16 && cost4 < cost; k++) {      /* small blocks: judged with the original as neighbour */
        const uint8_t *q = s + by[k] * 4 * v->stride + bx[k] * 4;
        int best = 1 << 30;
        for (int m = 0; m < 3; m++) {
            int d;
            if (!predict(q, v->stride, 4, m, my || by[k], mx || bx[k], t, 4)) continue;
            d = difference(q, v->stride, t, 4, 4, 4);
            if (d < best) best = d;
        }
        cost4 += best;
    }
    if (inter <= (cost < cost4 ? cost : cost4) + lambda * 8) return 0;
    if (run) { put_ue(o, (uint32_t)*run); *run = 0; }
    memset(b->nnz, 0, sizeof(b->nnz));
    b->mx = b->my = 0;
    b->still = 0;
    r.cbp = 0;
    if (cost4 < cost) {
        b->type = INTRA4;
        for (int k = 0; k < 16; k++) {
            const uint8_t *q = s + by[k] * 4 * v->stride + bx[k] * 4;
            uint8_t *w = rec + by[k] * 4 * v->stride + bx[k] * 4, p[16];
            int best = 1 << 30, d[16];
            for (int m = 0; m < 3; m++) {
                int e;
                if (!predict(w, v->stride, 4, m, my || by[k], mx || bx[k], t, 4)) continue;
                e = difference(q, v->stride, t, 4, 4, 4);
                if (e < best) { best = e; b->mode[by[k] * 4 + bx[k]] = (uint8_t)m; memcpy(p, t, 16); }
            }
            forward(q, v->stride, p, 4, d);
            b->nnz[by[k] * 4 + bx[k]] = (uint8_t)round4(d, r.luma[k], 0, v->qp, 1);
            if (b->nnz[by[k] * 4 + bx[k]]) r.cbp |= 1 << (k >> 2);
            backward(d, p, 4, w, v->stride);
        }
        r.cmode = intra_chroma(v, mx, my, c);
        r.cbp |= code_chroma(v, mx, my, c, 1, &r, b) << 4;
        put_ue(o, (uint32_t)base);
        for (int k = 0; k < 16; k++) {                  /* each block's way, told against what one would expect */
            int x = bx[k], y = by[k], a = -1, u = -1, expect, m = b->mode[y * 4 + x];
            Block *l = x ? b : mx ? b - 1 : 0, *w = y ? b : my ? b - v->mw : 0;
            if (l) a = l->type == INTRA4 ? l->mode[y * 4 + (x ? x - 1 : 3)] : 2;
            if (w) u = w->type == INTRA4 ? w->mode[(y ? y - 1 : 3) * 4 + x] : 2;
            expect = a < 0 || u < 0 ? 2 : a < u ? a : u;
            if (m == expect) put(o, 1, 1); else put(o, 4, (uint32_t)(m < expect ? m : m - 1));
        }
        put_ue(o, (uint32_t)r.cmode);
        put_ue(o, cbp_code[0][r.cbp]);
        if (r.cbp) { put_se(o, 0); put_luma(v, o, mx, my, &r, 0); }
    } else {
        int d[16][16], dc[16], x[16], any = 0, qp = v->qp, bits = 15 + qp / 6, f = (1 << bits) / 3;
        b->type = INTRA16;
        for (int k = 0; k < 16; k++) {
            forward(s + by[k] * 4 * v->stride + bx[k] * 4, v->stride, p16 + by[k] * 64 + bx[k] * 4, 16, d[k]);
            dc[by[k] * 4 + bx[k]] = d[k][0];
            b->nnz[by[k] * 4 + bx[k]] = (uint8_t)round4(d[k], r.luma[k], 1, qp, 1);
            any |= b->nnz[by[k] * 4 + bx[k]];
        }
        for (int pass = 0; pass < 2; pass++) {          /* the 16 averages get a transform of their own: there, and back */
            for (int i = 0; i < 4; i++) { int a = dc[i * 4] + dc[i * 4 + 3], e = dc[i * 4 + 1] + dc[i * 4 + 2], g = dc[i * 4 + 1] - dc[i * 4 + 2], h = dc[i * 4] - dc[i * 4 + 3];
                x[i * 4] = a + e; x[i * 4 + 1] = h + g; x[i * 4 + 2] = a - e; x[i * 4 + 3] = h - g; }
            for (int i = 0; i < 4; i++) { int a = x[i] + x[12 + i], e = x[4 + i] + x[8 + i], g = x[4 + i] - x[8 + i], h = x[i] - x[12 + i];
                dc[i] = a + e; dc[4 + i] = h + g; dc[8 + i] = a - e; dc[12 + i] = h - g; }
            if (pass) break;
            for (int i = 0; i < 16; i++) {
                int q = zigzag[i], h = (dc[q] + (dc[q] > 0)) >> 1, l = ((h < 0 ? -h : h) * quant[qp % 6][0] + 2 * f) >> (bits + 1);
                if (l > 2000) l = 2000;
                r.dc[i] = (short)(h < 0 ? -l : l);
            }
            for (int i = 0; i < 16; i++) dc[zigzag[i]] = r.dc[i];
        }
        for (int k = 0; k < 16; k++) {
            int e = dc[by[k] * 4 + bx[k]] * dequant[qp % 6][0];
            if (!any) memset(d[k], 0, sizeof(d[k]));
            d[k][0] = qp >= 12 ? e * (1 << (qp / 6 - 2)) : (e + (1 << (1 - qp / 6))) >> (2 - qp / 6);
            backward(d[k], p16 + by[k] * 64 + bx[k] * 4, 16, rec + by[k] * 4 * v->stride + bx[k] * 4, v->stride);
        }
        r.cmode = intra_chroma(v, mx, my, c);
        r.cbp = (any ? 15 : 0) | code_chroma(v, mx, my, c, 1, &r, b) << 4;
        put_ue(o, (uint32_t)(base + 1 + mode + 4 * (r.cbp >> 4) + (any ? 12 : 0)));
        put_ue(o, (uint32_t)r.cmode);
        put_se(o, 0);
        put_levels(o, r.dc, 16, context(v, mx, my, 0, 0, 0));
        if (any) put_luma(v, o, mx, my, &r, 1);
    }
    put_chroma(v, o, mx, my, &r);
    return 1;
}

/* A block that may come from the old picture */
static void code_inter(CVideo *v, Bits *o, int mx, int my, int scroll, int *run) {
    Block *b = &v->mb[my * v->mw + mx];
    const uint8_t *s = v->cur[0] + my * 16 * v->stride + mx * 16, *from;
    uint8_t c[2][64];
    static Rest r;
    int p[2], skip[2], try_[4][2], n = 0, cost = 1 << 30, dx = 0, dy = 0, lambda = v->qp < 12 ? 1 : 1 << ((v->qp - 8) / 6);
    guess(v, mx, my, p, skip);
    if (!b->changed) {
        if (!skip[0] && !skip[1] && b->still) { ++*run; return; }
        if (!skip[0] && !skip[1]) goto same;
    }
    else {
        try_[n][0] = 0; try_[n++][1] = 0;
        if (scroll) { try_[n][0] = 0; try_[n++][1] = scroll; }
        if (p[0] || p[1]) { try_[n][0] = p[0] / 4; try_[n++][1] = p[1] / 4; }
        for (int i = 0; i < n; i++) {
            int d;
            if (!inside(v, mx, my, try_[i][0], try_[i][1])) continue;
            d = difference(s, v->stride, s - v->cur[0] + v->ref[0] + try_[i][1] * v->stride + try_[i][0], v->stride, 16, 16)
                + (try_[i][0] * 4 == p[0] && try_[i][1] * 4 == p[1] ? 0 : 4 * lambda);
            if (d < cost) { cost = d; dx = try_[i][0]; dy = try_[i][1]; }
        }
        if (cost > 256 * 2 && code_intra(v, o, mx, my, cost, 5, run)) return;
    }
    b->still = 0;
    from = v->ref[0] + (my * 16 + dy) * v->stride + mx * 16 + dx;
    for (int k = 0; k < 2; k++) chroma_from(v, mx, my, dx, dy, k + 1, c[k]);
    b->type = INTER;
    b->mx = (short)(dx * 4); b->my = (short)(dy * 4);
    memset(b->nnz, 0, sizeof(b->nnz));
    r.cbp = 0;
    if (b->changed) {
        uint8_t *rec = v->rec[0] + my * 16 * v->stride + mx * 16;
        for (int k = 0; k < 16; k++) {
            int at = by[k] * 4 * v->stride + bx[k] * 4, d[16];
            forward(s + at, v->stride, from + at, v->stride, d);
            b->nnz[by[k] * 4 + bx[k]] = (uint8_t)round4(d, r.luma[k], 0, v->qp, 0);
            if (b->nnz[by[k] * 4 + bx[k]]) r.cbp |= 1 << (k >> 2);
            backward(d, from + at, v->stride, rec + at, v->stride);
        }
        r.cbp |= code_chroma(v, mx, my, c, 0, &r, b) << 4;
    }
    if (!r.cbp) {
        copy_block(v, mx, my, from, v->stride, c);
        if (b->mx == skip[0] && b->my == skip[1]) { b->type = SKIP; ++*run; return; }
    }
    put_ue(o, (uint32_t)*run); *run = 0;
    put_ue(o, 0);                                       /* P_L0_16x16 */
    put_se(o, b->mx - p[0]);
    put_se(o, b->my - p[1]);
    put_ue(o, cbp_code[1][r.cbp]);
    if (r.cbp) { put_se(o, 0); put_luma(v, o, mx, my, &r, 0); put_chroma(v, o, mx, my, &r); }
    return;
same:
    b->type = SKIP;
    b->still = 1;
    b->mx = b->my = 0;
    memset(b->nnz, 0, sizeof(b->nnz));
    for (int k = 0; k < 2; k++) chroma_from(v, mx, my, 0, 0, k + 1, c[k]);
    copy_block(v, mx, my, v->ref[0] + my * 16 * v->stride + mx * 16, v->stride, c);
    ++*run;
}

/* --- Whole pictures --------------------------------------------------------------------------------------------- */
/* One unit into the output: start code, kind, and a 3 wherever the bytes look like a start code */
static void put_unit(Bits *out, int head, const Bits *n) {
    int zeros = 0;
    if (n->bad || !room(out, n->n * 3 / 2 + 16)) { out->bad = 1; return; }
    out->b[out->n++] = 0; out->b[out->n++] = 0; out->b[out->n++] = 0; out->b[out->n++] = 1;
    out->b[out->n++] = (uint8_t)head;
    for (size_t i = 0; i < n->n; i++) {
        if (zeros == 2 && n->b[i] <= 3) { out->b[out->n++] = 3; zeros = 0; }
        zeros = n->b[i] ? 0 : zeros + 1;
        out->b[out->n++] = n->b[i];
    }
}

static void put_head(CVideo *v) {                       /* SPS and PPS: size, colours, "nothing comes out of order" */
    Bits *o = &v->nal;
    int mbs = v->mw * v->mh, level = mbs <= 3600 ? 32 : mbs <= 8192 ? 42 : mbs <= 22080 ? 50 : 52, cx = v->stride - v->w, cy = v->mh * 16 - v->h;
    if (v->mw > 256 || v->mh > 256) level = 52;
    o->n = 0; o->count = 0;
    put(o, 8, 66); put(o, 8, 0xC0); put(o, 8, (uint32_t)level);
    put_ue(o, 0);                                       /* number of this SPS */
    put_ue(o, 4);                                       /* frame_num has 8 bits */
    put_ue(o, 2);                                       /* pictures are shown in the order they come */
    put_ue(o, 1); put(o, 1, 0);                         /* one reference picture, no gaps */
    put_ue(o, (uint32_t)v->mw - 1); put_ue(o, (uint32_t)v->mh - 1);
    put(o, 1, 1); put(o, 1, 1);                         /* whole frames; direct_8x8 (unused) */
    put(o, 1, cx || cy);
    if (cx || cy) { put_ue(o, 0); put_ue(o, (uint32_t)cx / 2); put_ue(o, 0); put_ue(o, (uint32_t)cy / 2); }
    put(o, 1, 1);                                       /* VUI */
    put(o, 2, 0);                                       /* no aspect ratio, no overscan */
    put(o, 1, 1); put(o, 3, 5); put(o, 1, 0);           /* video signal: limited range ... */
    put(o, 1, 1); put(o, 8, 1); put(o, 8, 1); put(o, 8, 1);          /* ... BT.709 */
    put(o, 4, 0);                                       /* no chroma position, timing, NAL HRD, VCL HRD */
    put(o, 1, 0);                                       /* no pic_struct */
    put(o, 1, 1); put(o, 1, 1); put_ue(o, 0); put_ue(o, 0); put_ue(o, 12); put_ue(o, 12);
    put_ue(o, 0); put_ue(o, 1);                         /* 0 pictures out of order, 1 kept */
    put_end(o);
    put_unit(&v->out, 0x67, o);
    o->n = 0; o->count = 0;
    put_ue(o, 0); put_ue(o, 0);
    put(o, 2, 0);                                       /* CAVLC */
    put_ue(o, 0); put_ue(o, 0); put_ue(o, 0);           /* one slice group, one reference */
    put(o, 3, 0);                                       /* no weights */
    put_se(o, 0); put_se(o, 0); put_se(o, 0);           /* QP 26 to start from */
    put(o, 1, 1); put(o, 2, 0);                         /* the loop filter is switched in the slice */
    put_end(o);
    put_unit(&v->out, 0x68, o);
}

/* the next picture begins: nothing is new in it yet */
static void next_picture(CVideo *v) {
    for (int i = 0; i < v->mw * v->mh; i++) {
        if (v->mb[i].changed) {                         /* "old" becomes what "cur" was: only there they differ */
            size_t at = (size_t)(i / v->mw * 16) * (size_t)v->stride + (size_t)(i % v->mw * 16);
            for (int y = 0; y < 16; y++) memcpy(v->old[0] + at + y * v->stride, v->cur[0] + at + y * v->stride, 16);
        }
        v->mb[i].changed = 0;
    }
}

/* Writes the blocks marked as changed. most > 0: after so many bytes the rest has to wait (they stay as they are) */
static int write_picture(CVideo *v, int key, int scroll, int most, const uint8_t **data) {
    Bits *o = &v->nal;
    int run = 0;
    v->qp = v->next_qp;
    v->out.n = 0;
    for (int k = 0; k < 3; k++) { uint8_t *t = v->ref[k]; v->ref[k] = v->rec[k]; v->rec[k] = t; }
    if (key) { put_head(v); v->frame_num = 0; }
    o->n = 0; o->count = 0;
    put_ue(o, 0);                                       /* the slice begins with the first block */
    put_ue(o, key ? 7 : 5);                             /* I or P, the whole picture */
    put_ue(o, 0);
    put(o, 8, (uint32_t)(v->frame_num & 255));
    if (key) put_ue(o, (uint32_t)(v->idr++ & 1));
    if (!key) { put(o, 1, 0); put(o, 1, 0); }           /* one reference, usual order */
    if (key) put(o, 2, 0); else put(o, 1, 0);           /* how old ones are forgotten: as usual */
    put_se(o, v->qp - 26);
    put_ue(o, 1);                                       /* no loop filter */
    for (int y = 0; y < v->mh; y++)
        for (int x = 0; x < v->mw; x++) {
            Block *b = &v->mb[y * v->mw + x];
            if (most && o->n >= (size_t)most) b->changed = 0;
            if (key) code_intra(v, o, x, y, 1 << 30, 0, 0);
            else code_inter(v, o, x, y, scroll, &run);
            if (key || b->changed) b->qp = (uint8_t)v->qp;
        }
    if (run) put_ue(o, (uint32_t)run);
    put_end(o);
    put_unit(&v->out, key ? 0x65 : 0x41, o);
    v->pictures++;
    v->frame_num++;
    if (v->out.bad) { v->pictures = 0; return -C_ENOMEM; }           /* (the next one starts anew) */
    *data = v->out.b;
    return (int)v->out.n;
}

int c_video_frame(CVideo *v, const uint32_t *px, const CRect *changed, int n, int key, const uint8_t **data) {
    int total = v->mw * v->mh, any = 0;
    CRect all = {0, 0, v->w, v->h};
    *data = 0;
    key |= !v->pictures || v->out.bad;
    v->out.bad = v->nal.bad = 0;
    next_picture(v);
    if (n <= 0 || key) { changed = &all; n = 1; }
    for (int i = 0; i < n; i++) {
        int x0 = changed[i].x < 0 ? 0 : changed[i].x / 16, y0 = changed[i].y < 0 ? 0 : changed[i].y / 16;
        int x1 = (changed[i].x + changed[i].w + 15) / 16, y1 = (changed[i].y + changed[i].h + 15) / 16;
        if (x1 > v->mw) x1 = v->mw;
        if (y1 > v->mh) y1 = v->mh;
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) if (!v->mb[y * v->mw + x].changed) take_block(v, px, x, y);
    }
    for (int i = 0; i < total; i++) any += v->mb[i].changed;
    if (!any && !key) return 0;                         /* nothing new: no picture at all */
    return write_picture(v, key, !key && any > 8 ? scrolled(v) : 0, 0, data);
}

int c_video_sharpen(CVideo *v, int most, const uint8_t **data) {
    int any = 0;
    *data = 0;
    if (!v->pictures || v->out.bad) return 0;
    next_picture(v);
    for (int i = 0; i < v->mw * v->mh; i++) any += v->mb[i].changed = v->mb[i].qp > v->next_qp;
    return any ? write_picture(v, 0, 0, most < 1 ? 1 : most, data) : 0;
}
