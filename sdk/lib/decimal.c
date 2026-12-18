/* Colibri OS -- numbers with a point, exactly: a double's decimal digits (printf) and the double nearest to
   decimal digits (strtod), like the big systems do it. A double is mant * 2^e; with whole numbers as big as
   needed (Big, up to 8192 bits) both ways are exact, so printf("%.17g") and strtod give back the same double. */
#include <stdint.h>
#include <string.h>
#include "decimal.h"

#define WORDS 256                                      /* (1 KB: room for 0.000...1 with 768 digits) */
typedef struct { uint32_t w[WORDS]; int n; } Big;                      /* lowest word first */

static void big_set(Big *b, uint64_t v) { b->n = 0; while (v) { b->w[b->n++] = (uint32_t)v; v >>= 32; } }
static void big_mul(Big *b, uint32_t m, uint32_t add) {               /* b = b * m + add */
    uint64_t carry = add;
    for (int i = 0; i < b->n; i++) { carry += (uint64_t)b->w[i] * m; b->w[i] = (uint32_t)carry; carry >>= 32; }
    if (carry && b->n < WORDS) b->w[b->n++] = (uint32_t)carry;
}
static void big_pow5(Big *b, int k) {                                 /* b = b * 5^k */
    while (k >= 13) { big_mul(b, 1220703125u, 0); k -= 13; }           /* (5^13 fits in 32 bits) */
    if (k) { uint32_t p = 1; while (k--) p *= 5; big_mul(b, p, 0); }
}
static void big_shl(Big *b, int bits) {
    int words = bits / 32, s = bits % 32;
    if (!b->n) return;
    if (b->n + words + 1 > WORDS) { words = WORDS - b->n - 1; if (words < 0) return; }
    if (s) {
        b->w[b->n] = 0;
        for (int i = b->n; i > 0; i--) b->w[i] = b->w[i] << s | b->w[i - 1] >> (32 - s);
        b->w[0] <<= s;
        b->n++;
    }
    memmove(b->w + words, b->w, sizeof(uint32_t) * (size_t)b->n);
    memset(b->w, 0, sizeof(uint32_t) * (size_t)words);
    b->n += words;
    while (b->n && !b->w[b->n - 1]) b->n--;
}
static int big_cmp(const Big *a, const Big *b) {
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (int i = a->n - 1; i >= 0; i--) if (a->w[i] != b->w[i]) return a->w[i] < b->w[i] ? -1 : 1;
    return 0;
}
static uint32_t big_div(Big *b, uint32_t d) {                         /* b = b / d, gives the rest */
    uint64_t r = 0;
    for (int i = b->n - 1; i >= 0; i--) { r = r << 32 | b->w[i]; b->w[i] = (uint32_t)(r / d); r %= d; }
    while (b->n && !b->w[b->n - 1]) b->n--;
    return (uint32_t)r;
}

static uint64_t bits_of(double v) { uint64_t u; memcpy(&u, &v, 8); return u; }
static double double_of(uint64_t u) { double v; memcpy(&v, &u, 8); return v; }

/* --- a double's digits ----------------------------------------------------------------------------- */
int decimal_digits(double v, char *digits, int max, int *point) {
    uint64_t u = bits_of(v) & 0x7FFFFFFFFFFFFFFFull, mant = u & 0xFFFFFFFFFFFFFull;
    int ex = (int)(u >> 52), e2, n = 0, i;
    Big b;
    char rev[2600];
    if (!u) { digits[0] = '0'; *point = 1; return 1; }
    if (ex) { mant |= 1ull << 52; e2 = ex - 1075; } else e2 = -1074;
    big_set(&b, mant);
    if (e2 >= 0) big_shl(&b, e2); else big_pow5(&b, -e2);   /* v = b (* 10^e2 when e2 < 0) */
    while (b.n) {                                       /* 9 digits at a time */
        uint32_t r = big_div(&b, 1000000000u);
        for (i = 0; i < 9; i++) { rev[n++] = (char)('0' + r % 10); r /= 10; }
    }
    while (n > 1 && rev[n - 1] == '0') n--;             /* (the last piece had leading zeros) */
    *point = n + (e2 < 0 ? e2 : 0);
    for (i = 0; i < n && i < max; i++) digits[i] = rev[n - 1 - i];
    n = i;
    while (n > 1 && digits[n - 1] == '0') n--;
    return n;
}

/* --- the double nearest to digits ------------------------------------------------------------------------
   Compare the exact decimal number with the point halfway to the next double: D = N * 10^q, H = K * 2^t */
static int compare(const char *dig, int n, int sticky, int q, uint64_t k, int t) {
    Big d, h;
    int a2 = 0;
    d.n = 0;
    for (int i = 0; i < n; i++) big_mul(&d, 10, (uint32_t)(dig[i] - '0'));
    if (sticky) big_mul(&d, 10, 1);                     /* more digits after these: a little more */
    q -= sticky;
    big_set(&h, k);
    if (q >= 0) { big_pow5(&d, q); a2 = q; } else { big_pow5(&h, -q); a2 = q; }
    if (a2 > t) big_shl(&d, a2 - t); else big_shl(&h, t - a2);
    return big_cmp(&d, &h);
}
double decimal_double(const char *dig, int n, int point, int sticky, long double guess) {
    double v = (double)guess;
    int q = point - n;                                  /* the number is N * 10^q */
    if (!n) return 0;
    if (v != v || v < 0) v = 0;
    if (v > 1.7976931348623157e308) v = 1.7976931348623157e308;
    for (int step = 0; step < 200; step++) {            /* (the guess is near: one or two steps) */
        uint64_t u = bits_of(v), mant = u & 0xFFFFFFFFFFFFFull;
        int ex = (int)(u >> 52), e2, c;
        if (ex == 2047) return v;
        if (ex) { mant |= 1ull << 52; e2 = ex - 1075; } else e2 = -1074;
        c = compare(dig, n, sticky, q, 2 * mant + 1, e2 - 1);          /* the point halfway up */
        if (c > 0 || (c == 0 && (mant & 1))) {
            if (u == 0x7FEFFFFFFFFFFFFFull) return double_of(0x7FF0000000000000ull);   /* past the biggest: infinite */
            v = double_of(u + 1);
            continue;
        }
        if (!mant) return v;                            /* (0 and nothing below) */
        if (mant == 1ull << 52 && ex > 1) c = compare(dig, n, sticky, q, 4 * mant - 1, e2 - 2);   /* the step below is half as big */
        else c = compare(dig, n, sticky, q, 2 * mant - 1, e2 - 1);
        if (c < 0 || (c == 0 && (mant & 1))) { v = double_of(u - 1); continue; }
        return v;
    }
    return v;
}
