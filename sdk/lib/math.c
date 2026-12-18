/* Colibri OS -- maths (math.h). As exact as a double allows, nearly: tests/host/libc_test.c holds them
   against the Mac's (at most a few in 10^15 apart). The usual ways: make x small (pi/2, ln 2 in two parts
   so no digit is lost), then a short series. */
#include <math.h>
#include <stdint.h>
#include <string.h>

#define INF __builtin_inf()
#define NAN_ __builtin_nan("")
static uint64_t bits(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }
static double from_bits(uint64_t u) { double x; memcpy(&x, &u, 8); return x; }

double sqrt(double x) { double r; __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x)); return r; }
float sqrtf(float x) { float r; __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x)); return r; }
double fabs(double x) { return from_bits(bits(x) & 0x7FFFFFFFFFFFFFFFull); }
float fabsf(float x) { return x < 0 ? -x : x; }
double trunc(double x) {
    if (x > 9.0e15 || x < -9.0e15 || x != x) return x;
    return (double)(long long)x;
}
double floor(double x) { double t = trunc(x); return t > x ? t - 1 : t; }
double ceil(double x) { double t = trunc(x); return t < x ? t + 1 : t; }
double round(double x) {                    /* halves away from 0; (x + 0.5 would turn 0.49999999999999994 into 1) */
    double t = trunc(x);
    if (fabs(x - t) >= 0.5) t += x < 0 ? -1 : 1;
    return t;
}
float floorf(float x) { return (float)floor(x); }
float ceilf(float x) { return (float)ceil(x); }
float roundf(float x) { return (float)round(x); }
double fmod(double a, double b) {
    double q;
    if (b == 0 || a != a || b != b) return NAN_;
    b = fabs(b);
    q = fabs(a);
    if (q < b) return a;
    while (q >= b) {                        /* take away the biggest b * 2^k that fits: exact, step by step */
        double s = b;
        while (s * 2 <= q) s *= 2;
        q -= s;
    }
    return a < 0 ? -q : q;
}
double fmin(double a, double b) { return a < b ? a : b; }
double fmax(double a, double b) { return a > b ? a : b; }
float fminf(float a, float b) { return a != a ? b : b != b ? a : a < b ? a : b; }     /* (one not a number: the other one) */
float fmaxf(float a, float b) { return a != a ? b : b != b ? a : a > b ? a : b; }
double hypot(double a, double b) {          /* without squaring big numbers into infinity */
    double r;
    a = fabs(a); b = fabs(b);
    if (a < b) { r = a; a = b; b = r; }
    if (a == 0 || a > 1.7976931348623157e308) return a;
    r = b / a;
    return a * sqrt(1 + r * r);
}
double modf(double x, double *ip) { double t = trunc(x); *ip = t; return x - t; }
double ldexp(double x, int n) {             /* by the exponent's bits: one rounding at most (for very small results) */
    uint64_t u = bits(x);
    int k = (int)(u >> 52 & 2047);
    if (!k) {                               /* 0, or very small */
        if (!(u << 1)) return x;
        x *= 0x1p54; u = bits(x); k = (int)(u >> 52 & 2047) - 54;
    }
    if (k == 2047) return x;
    if (n > 5000) n = 5000;
    if (n < -5000) n = -5000;
    k += n;
    if (k > 2046) return x > 0 ? INF : -INF;
    if (k > 0) return from_bits((u & 0x800FFFFFFFFFFFFFull) | (uint64_t)k << 52);
    if (k <= -54) return x > 0 ? 0.0 : -0.0;
    return from_bits((u & 0x800FFFFFFFFFFFFFull) | (uint64_t)(k + 54) << 52) * 0x1p-54;
}
double frexp(double x, int *e) {
    uint64_t u = bits(x);
    int ex = (int)(u >> 52 & 2047);
    *e = 0;
    if (x == 0 || ex == 2047) return x;
    if (!ex) { x *= 0x1p64; u = bits(x); ex = (int)(u >> 52 & 2047) - 64; }   /* very small: make it normal first */
    *e = ex - 1022;
    return from_bits((u & 0x800FFFFFFFFFFFFFull) | 0x3FE0000000000000ull);
}

/* sin/cos: x - k pi/2 (pi/2 in two parts), then a series on -pi/4..pi/4 */
static const double PIO2_HI = 1.57079632673412561417e+00, PIO2_LO = 6.07710050650619224932e-11;
static double sin_core(double x) {
    double x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110 * (1 - x2 / 156 * (1 - x2 / 210 * (1 - x2 / 272))))))));
}
static double cos_core(double x) {
    double x2 = x * x;
    return 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132 * (1 - x2 / 182 * (1 - x2 / 240)))))));
}
static double reduce(double x, long *q) {
    double k = round(x / (PIO2_HI + PIO2_LO));
    *q = (long)fmod(k, 4);
    if (*q < 0) *q += 4;
    return (x - k * PIO2_HI) - k * PIO2_LO;
}
double sin(double x) {
    long q;
    double r;
    if (x != x || fabs(x) > 1e18) return x != x ? x : NAN_;
    r = reduce(x, &q);
    return q == 0 ? sin_core(r) : q == 1 ? cos_core(r) : q == 2 ? -sin_core(r) : -cos_core(r);
}
double cos(double x) {
    long q;
    double r;
    if (x != x || fabs(x) > 1e18) return x != x ? x : NAN_;
    r = reduce(x, &q);
    return q == 0 ? cos_core(r) : q == 1 ? -sin_core(r) : q == 2 ? -cos_core(r) : sin_core(r);
}
double tan(double x) { double c = cos(x); return c == 0 ? 1e300 : sin(x) / c; }
float sinf(float x) { return (float)sin(x); }
float cosf(float x) { return (float)cos(x); }

/* atan: 1/x above 1, then halved twice (atan x = 2 atan(x / (1 + sqrt(1 + x^2)))), then the series */
double atan(double x) {
    int neg = x < 0, inv = 0;
    double r, x2, t;
    if (x != x) return x;
    if (neg) x = -x;
    if (x > 1) { x = 1 / x; inv = 1; }
    x = x / (1 + sqrt(1 + x * x));
    x = x / (1 + sqrt(1 + x * x));          /* now at most tan(pi/16) = 0.199 */
    x2 = x * x;
    t = 0;
    for (int k = 25; k >= 3; k -= 2) t = x2 * (1.0 / k - t);       /* x - x^3/3 + x^5/5 ... (to x^25) */
    r = 4 * (x - x * t);
    if (inv) r = (PIO2_HI - r) + PIO2_LO;
    return neg ? -r : r;
}
double atan2(double y, double x) {
    if (x != x || y != y) return x + y;
    if (x > 0) return atan(y / x);
    if (x < 0) {
        if (fabs(y) > fabs(x)) return y >= 0 ? (PIO2_HI + PIO2_LO) - atan(x / y) : -(PIO2_HI + PIO2_LO) - atan(x / y);
        return y >= 0 || (y == 0 && !(bits(y) >> 63)) ? atan(y / x) + 2 * (PIO2_HI + PIO2_LO) : atan(y / x) - 2 * (PIO2_HI + PIO2_LO);
    }
    return y > 0 ? PIO2_HI + PIO2_LO : y < 0 ? -(PIO2_HI + PIO2_LO) : (bits(x) >> 63 ? (bits(y) >> 63 ? -M_PI : M_PI) : y);
}
float atan2f(float y, float x) { return (float)atan2(y, x); }
double asin(double x) { return fabs(x) > 1 ? NAN_ : atan2(x, sqrt((1 - x) * (1 + x))); }
double acos(double x) { return fabs(x) > 1 ? NAN_ : atan2(sqrt((1 - x) * (1 + x)), x); }

/* exp: e^x = 2^k e^r with r = x - k ln 2 (ln 2 in two parts), |r| <= ln2 / 2 */
static const double LN2_HI = 6.93147180369123816490e-01, LN2_LO = 1.90821492927058770002e-10;
double exp(double x) {
    double k, r, s = 1, t = 1;
    if (x != x) return x;
    if (x > 709.782712893384) return INF;
    if (x < -745.1332191019412) return 0;
    k = round(x / (LN2_HI + LN2_LO));
    r = (x - k * LN2_HI) - k * LN2_LO;
    for (int i = 1; i < 20; i++) { t *= r / i; s += t; }
    return ldexp(s, (int)k);
}
/* log: x = m 2^e with m in [0.707, 1.414); log m = 2 atanh((m - 1) / (m + 1)) as a series */
double log(double x) {
    int e;
    double m, y, y2, t;
    if (x != x || x < 0) return NAN_;
    if (x == 0) return -INF;
    if (x > 1.7976931348623157e308) return x;
    m = frexp(x, &e);
    if (m < 0.70710678118654752440) { m *= 2; e--; }
    y = (m - 1) / (m + 1);
    y2 = y * y;
    t = 0;
    for (int k = 23; k >= 3; k -= 2) t = y2 * (1.0 / k + t);    /* y2/3 + y2^2/5 ... (to y^23) */
    return e * LN2_HI + (2 * y + (2 * y * t + e * LN2_LO));
}
double log10(double x) { return log(x) * 0.43429448190325182765; }
double log2(double x) {
    int e;
    double m = frexp(x, &e);
    if (x > 0 && m == 0.5) return e - 1;    /* powers of two exactly */
    return log(x) * 1.44269504088896340736;
}
double pow(double a, double b) {
    if (b == 0) return 1;
    if (a != a || b != b) return a + b;
    if (a == 0) return b < 0 ? INF : 0;
    if (b == trunc(b) && fabs(b) < 1e9) {
        double r = 1, q = a;
        long long n = (long long)fabs(b);
        while (n) { if (n & 1) r *= q; q *= q; n >>= 1; }
        return b < 0 ? 1 / r : r;
    }
    if (a < 0) return NAN_;
    return exp(b * log(a));
}
float powf(float a, float b) { return (float)pow(a, b); }
double sinh(double x) {
    if (fabs(x) < 1e-5) return x + x * x * x / 6;          /* (no digits lost in e^x - e^-x near 0) */
    return (exp(x) - exp(-x)) / 2;
}
double cosh(double x) { return (exp(x) + exp(-x)) / 2; }
double tanh(double x) {
    double a;
    if (x > 20) return 1;
    if (x < -20) return -1;
    if (fabs(x) < 1e-5) return x - x * x * x / 3;
    a = exp(2 * x);
    return (a - 1) / (a + 1);
}
