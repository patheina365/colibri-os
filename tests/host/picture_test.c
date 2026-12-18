/* The file reader's pictures (reader/picture.c): PNG in all its kinds (grey, palette, 1 bit, 16 bit, see-through,
   interlaced), BMP, GIF (also moving), JPEG (fine, coarse, progressive, grey, 4:2:0 and 4:4:4, CMYK), ICO, made by
   Python's PIL (tests/host/make_pictures.py); every pixel compared with what PIL reads. Then broken files:
   cut, bytes changed, nonsense sizes -- nothing may crash (the sanitizers watch).
   run_all: python3 tests/host/make_pictures.py {dir} && clang -std=gnu17 -w -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-sanitize=alignment -I tests/host -I reader tests/host/picture_test.c reader/picture.c sdk/lib/pack.c sdk/lib/picture.c -Wl,-undefined,dynamic_lookup -o {exe} */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"
#include "reader.h"
#include "check.h"

uint32_t c_crc32(const void *data, size_t len) {
    const unsigned char *p = data;
    uint32_t c = ~0u;
    while (len--) { c ^= *p++; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320 & -(c & 1)); }
    return ~c;
}
int c_save_file(const char *path, const void *d, size_t n) { (void)path; (void)d; (void)n; return -1; }

static unsigned char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    unsigned char *d;
    long len;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    d = malloc((size_t)len + 1);
    *n = fread(d, 1, (size_t)len, f);
    fclose(f);
    return d;
}

static void one(const char *file, const char *answer, int w, int h, int close) {
    size_t n = 0, rn = 0;
    unsigned char *d = slurp(file, &n), *ref = slurp(answer, &rn);
    int gw = 0, gh = 0, alpha = 0, worst = 0;
    long sum = 0;
    uint32_t *px;
    const char *name = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
    char what[200];
    if (!d || !ref) { snprintf(what, sizeof(what), "%s: the test files are there", name); must(what, 0); return; }
    px = picture_decode(d, n, &gw, &gh, &alpha);
    snprintf(what, sizeof(what), "%s: read, %d x %d", name, w, h);
    must(what, px && gw == w && gh == h);
    if (px && gw == w && gh == h) {
        for (int i = 0; i < w * h; i++) {
            uint32_t p = px[i];
            int got[4] = {(int)(p >> 16 & 255), (int)(p >> 8 & 255), (int)(p & 255), (int)(p >> 24)};
            int a = ref[4 * i + 3];
            for (int c = 0; c < 4; c++) {
                int want = ref[4 * i + c], diff;
                if (c == 3 && close < 0) continue;                                  /* (PIL does not read this alpha) */
                if (c < 3 && a == 0) continue;                                      /* (no colour where nothing shows) */
                if (c < 3 && a < 255 && got[3]) want = (want * a + 127) / 255, got[c] = got[c];     /* (pixels may come premultiplied) */
                diff = abs(got[c] - want);
                if (c < 3 && a < 255 && a > 0) { int un = abs(got[c] - ref[4 * i + c]); if (un < diff) diff = un; }
                sum += diff;
                if (diff > worst) worst = diff;
            }
        }
        snprintf(what, sizeof(what), "%s: every pixel as PIL reads it (average off by %.2f, the most %d; allowed %d on average)",
                 name, (double)sum / (w * h * 4), worst, close);
        must(what, close > 0 ? (double)sum / (w * h * 4) <= close && worst <= 64 + close * 8 : worst <= 1);
    }
    free(px);
    {   /* the same file, broken in many ways: only answers or "no picture", never a crash */
        unsigned char *b = malloc(n + 64);
        unsigned r = 1234;
        for (int k = 0; k < 300; k++) {
            size_t len = n;
            memcpy(b, d, n);
            r = r * 1103515245 + 12345;
            if (k % 3 == 0) len = (size_t)(r >> 8) % (n + 1);                       /* cut */
            else for (int j = 0; j < 1 + k % 9; j++) { r = r * 1103515245 + 12345; b[(r >> 8) % n] ^= (unsigned char)(1u << (r % 8)); }
            if (k == 299) { len = n; for (size_t q = 12; q < 24 && q < n; q++) b[q] = 0xFF; }   /* nonsense sizes */
            px = picture_decode(b, len, &gw, &gh, &alpha);
            if (px && (gw <= 0 || gh <= 0 || (long)gw * gh > 100000000L)) { snprintf(what, sizeof(what), "%s, broken: a sensible size or nothing", name); must(what, 0); }
            free(px);
        }
        free(b);
        snprintf(what, sizeof(what), "%s: 300 broken copies read without a crash", name);
        must(what, 1);
    }
    free(d); free(ref);
}

int main(int argc, char **argv) {
    char list[1024], line[2048];
    FILE *f;
    int n = 0;
    CHECKS_START();
    snprintf(list, sizeof(list), "%s.parts/list.txt", argc > 0 ? argv[0] : "");
    if (argc > 1) snprintf(list, sizeof(list), "%s/list.txt", argv[1]);
    if (!(f = fopen(list, "r"))) { must("the list of test pictures (python3 tests/host/make_pictures.py FOLDER first)", 0); return checks_done(); }
    while (fgets(line, sizeof(line), f)) {
        char file[900], answer[900];
        int w, h, close;
        if (sscanf(line, "%899s %899s %d %d %d", file, answer, &w, &h, &close) == 5) { one(file, answer, w, h, close); n++; }
    }
    fclose(f);
    must_int("21 kinds of picture files", n, 21);
    {
        int w, h, a;
        must("nothing at all: no picture", picture_decode((const unsigned char *)"", 0, &w, &h, &a) == 0);
        must("not a picture: no picture", picture_decode((const unsigned char *)"hello, this is text", 19, &w, &h, &a) == 0);
    }
    return checks_done();
}
