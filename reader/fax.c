/* Colibri's file reader -- pictures packed like a fax (CCITT groups 3 and 4): black and white
   scans in PDF files. A row is told by how long its white and black runs are, or by
   where it differs from the row above. */
#include <stdlib.h>
#include <string.h>
#include "pdf.h"

/* the codes as text: length in bits and value, for runs 0..63 and then 64, 128 ... (T.4) */
typedef struct { unsigned char n; unsigned short v; } Code;
static const Code white[64 + 27] = {{8, 0x35}, {6, 0x07}, {4, 0x07}, {4, 0x08}, {4, 0x0B}, {4, 0x0C}, {4, 0x0E}, {4, 0x0F}, {5, 0x13}, {5, 0x14}, {5, 0x07}, {5, 0x08}, {6, 0x08}, {6, 0x03}, {6, 0x34}, {6, 0x35},
    {6, 0x2A}, {6, 0x2B}, {7, 0x27}, {7, 0x0C}, {7, 0x08}, {7, 0x17}, {7, 0x03}, {7, 0x04}, {7, 0x28}, {7, 0x2B}, {7, 0x13}, {7, 0x24}, {7, 0x18}, {8, 0x02}, {8, 0x03}, {8, 0x1A},
    {8, 0x1B}, {8, 0x12}, {8, 0x13}, {8, 0x14}, {8, 0x15}, {8, 0x16}, {8, 0x17}, {8, 0x28}, {8, 0x29}, {8, 0x2A}, {8, 0x2B}, {8, 0x2C}, {8, 0x2D}, {8, 0x04}, {8, 0x05}, {8, 0x0A},
    {8, 0x0B}, {8, 0x52}, {8, 0x53}, {8, 0x54}, {8, 0x55}, {8, 0x24}, {8, 0x25}, {8, 0x58}, {8, 0x59}, {8, 0x5A}, {8, 0x5B}, {8, 0x4A}, {8, 0x4B}, {8, 0x32}, {8, 0x33}, {8, 0x34},
    {5, 0x1B}, {5, 0x12}, {6, 0x17}, {7, 0x37}, {8, 0x36}, {8, 0x37}, {8, 0x64}, {8, 0x65}, {8, 0x68}, {8, 0x67}, {9, 0xCC}, {9, 0xCD}, {9, 0xD2}, {9, 0xD3}, {9, 0xD4}, {9, 0xD5},
    {9, 0xD6}, {9, 0xD7}, {9, 0xD8}, {9, 0xD9}, {9, 0xDA}, {9, 0xDB}, {9, 0x98}, {9, 0x99}, {9, 0x9A}, {6, 0x18}, {9, 0x9B}};
static const Code black[64 + 27] = {{10, 0x37}, {3, 0x02}, {2, 0x03}, {2, 0x02}, {3, 0x03}, {4, 0x03}, {4, 0x02}, {5, 0x03}, {6, 0x05}, {6, 0x04}, {7, 0x04}, {7, 0x05}, {7, 0x07}, {8, 0x04}, {8, 0x07}, {9, 0x18},
    {10, 0x17}, {10, 0x18}, {10, 0x08}, {11, 0x67}, {11, 0x68}, {11, 0x6C}, {11, 0x37}, {11, 0x28}, {11, 0x17}, {11, 0x18}, {12, 0xCA}, {12, 0xCB}, {12, 0xCC}, {12, 0xCD}, {12, 0x68}, {12, 0x69},
    {12, 0x6A}, {12, 0x6B}, {12, 0xD2}, {12, 0xD3}, {12, 0xD4}, {12, 0xD5}, {12, 0xD6}, {12, 0xD7}, {12, 0x6C}, {12, 0x6D}, {12, 0xDA}, {12, 0xDB}, {12, 0x54}, {12, 0x55}, {12, 0x56}, {12, 0x57},
    {12, 0x64}, {12, 0x65}, {12, 0x52}, {12, 0x53}, {12, 0x24}, {12, 0x37}, {12, 0x38}, {12, 0x27}, {12, 0x28}, {12, 0x58}, {12, 0x59}, {12, 0x2B}, {12, 0x2C}, {12, 0x5A}, {12, 0x66}, {12, 0x67},
    {10, 0x0F}, {12, 0xC8}, {12, 0xC9}, {12, 0x5B}, {12, 0x33}, {12, 0x34}, {12, 0x35}, {13, 0x6C}, {13, 0x6D}, {13, 0x4A}, {13, 0x4B}, {13, 0x4C}, {13, 0x4D}, {13, 0x72}, {13, 0x73}, {13, 0x74},
    {13, 0x75}, {13, 0x76}, {13, 0x77}, {13, 0x52}, {13, 0x53}, {13, 0x54}, {13, 0x55}, {13, 0x5A}, {13, 0x5B}, {13, 0x64}, {13, 0x65}};
static const Code more[13] = {{11, 0x08}, {11, 0x0C}, {11, 0x0D}, {12, 0x12}, {12, 0x13}, {12, 0x14}, {12, 0x15}, {12, 0x16}, {12, 0x17}, {12, 0x1C}, {12, 0x1D}, {12, 0x1E}, {12, 0x1F}};     /* 1792 ... 2560, both colours */

typedef struct { const unsigned char *d; size_t n, at; } In;       /* at: in bits */
static unsigned peek(const In *i, int n) {
    unsigned v = 0;
    for (int k = 0; k < n; k++) { size_t p = i->at + (size_t)k; v = v << 1 | (p / 8 < i->n ? i->d[p / 8] >> (7 - p % 8) & 1u : 0); }
    return v;
}

static short look[2][8192];                                 /* the next 13 bits -> run (and how many bits, in size) */
static unsigned char size_[2][8192];
static void tables(void) {
    if (size_[0][0x35 << 5]) return;
    memset(look, -1, sizeof(look));
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < 64 + 27 + 13; i++) {
            Code k = i < 91 ? (c ? black : white)[i] : more[i - 91];
            int run = i < 64 ? i : i < 91 ? (i - 63) * 64 : 1792 + (i - 91) * 64;
            for (int j = 0; j < 1 << (13 - k.n); j++) { int at = k.v << (13 - k.n) | j; look[c][at] = (short)run; size_[c][at] = k.n; }
        }
}
static int run_(In *i, int c) {                             /* a whole run, -1 = nonsense */
    int all = 0;
    for (;;) {
        unsigned p = peek(i, 13);
        int r = look[c][p];
        if (r < 0) return -1;
        i->at += size_[c][p];
        all += r;
        if (r < 64) return all;
        if (all > 100000) return -1;
    }
}

unsigned char *fax_unpack(const unsigned char *in, size_t n, int k, int w, int h, int aligned, int black1, size_t *out_n) {
    In i = {in, n, 0};
    size_t row = ((size_t)w + 7) / 8;
    unsigned char *out;
    int *ref, *cur, refs = 0, y = 0;                        /* where the colour changes in the row above and in this one */
    tables();
    if (h < 1) h = 1;
    out = malloc(row * (size_t)h);
    ref = calloc((size_t)w + 8, sizeof(int));
    cur = calloc((size_t)w + 8, sizeof(int));
    *out_n = row * (size_t)h;
    if (!out || !ref || !cur) { free(out); free(ref); free(cur); return 0; }
    memset(out, black1 ? 0 : 0xFF, *out_n);                 /* all white */
    ref[0] = ref[1] = ref[2] = w;
    for (; y < h && i.at / 8 < n; y++) {
        int a = 0, color = 0, c = 0, two, ok = 1;
        if (aligned) i.at = (i.at + 7) / 8 * 8;
        while (k >= 0 && i.at / 8 < n && peek(&i, 12) <= 1) { if (peek(&i, 12) == 1) { i.at += 12; break; } i.at++; }       /* the mark at the start of a row */
        two = k < 0;
        if (k > 0) two = !peek(&i, 1), i.at++;
        if (!two) {
            while (a < w) { int r = run_(&i, color); if (r < 0) { ok = 0; break; } a += r; if (a > w) a = w; cur[c++] = a; color = !color; if (c > w + 2) break; }
        } else {
            int first = 1;
            while (a < w) {
                int b1, b2, b = 0, v = (int)peek(&i, 7), move = 100;
                while (!first && b < refs && ref[b] <= a) b++;      /* the next change right of a (at the start: also one at 0) ... */
                if ((b & 1) != color) b++;                          /* ... to the other colour */
                b1 = b < refs ? ref[b] : w;
                b2 = b + 1 < refs ? ref[b + 1] : w;
                if (v >= 64) { move = 0; i.at += 1; }
                else if (v >> 4 == 3) { move = 1; i.at += 3; }
                else if (v >> 4 == 2) { move = -1; i.at += 3; }
                else if (v >> 4 == 1) {                     /* two runs of their own */
                    int r1, r2;
                    i.at += 3;
                    r1 = run_(&i, color);
                    r2 = r1 < 0 ? -1 : run_(&i, !color);
                    if (r2 < 0) { ok = 0; break; }
                    a = a + r1 > w ? w : a + r1; cur[c++] = a;
                    a = a + r2 > w ? w : a + r2; cur[c++] = a;
                    first = 0;
                    if (c > w + 2) break;
                    continue;
                } else if (v >> 3 == 1) { i.at += 4; a = b2; first = 0; continue; }        /* goes on under two changes */
                else if (v >> 1 == 3) { move = 2; i.at += 6; }
                else if (v >> 1 == 2) { move = -2; i.at += 6; }
                else if (v == 3) { move = 3; i.at += 7; }
                else if (v == 2) { move = -3; i.at += 7; }
                else { ok = 0; break; }                     /* the end, or damage */
                b1 += move;
                a = b1 < a ? a : b1 > w ? w : b1;
                cur[c++] = a;
                color = !color;
                first = 0;
                if (c > w + 2) break;
            }
        }
        if (!ok && k < 0 && a == 0) break;
        for (int q = 0; q < c; q += 2) {                    /* black from cur[0] to cur[1], from cur[2] to cur[3] ... */
            int from = cur[q], to = q + 1 < c ? cur[q + 1] : w;
            for (int x = from; x < to; x++) { if (black1) out[(size_t)y * row + (size_t)x / 8] |= (unsigned char)(128 >> x % 8); else out[(size_t)y * row + (size_t)x / 8] &= (unsigned char)~(128 >> x % 8); }
        }
        { int *t = ref; ref = cur; cur = t; }
        refs = c;
    }
    free(ref);
    free(cur);
    return out;
}
