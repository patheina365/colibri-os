/* Colibri OS -- maths (math.h). Accurate enough for programs, kept small. */
#include <math.h>

double sqrt(double x) { double r; __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x)); return r; }
float sqrtf(float x) { float r; __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x)); return r; }
double fabs(double x) { return x < 0 ? -x : x; }
float fabsf(float x) { return x < 0 ? -x : x; }
double trunc(double x) {
    if (x > 9.0e15 || x < -9.0e15 || x != x) return x;
    return (double)(long long)x;
}
double floor(double x) { double t = trunc(x); return t > x ? t - 1 : t; }
double ceil(double x) { double t = trunc(x); return t < x ? t + 1 : t; }
double round(double x) { return x < 0 ? -floor(-x + 0.5) : floor(x + 0.5); }
float floorf(float x) { return (float)floor(x); }
float ceilf(float x) { return (float)ceil(x); }
float roundf(float x) { return (float)round(x); }
double fmod(double a, double b) { if (b == 0) return 0; return a - trunc(a / b) * b; }
double fmin(double a, double b) { return a < b ? a : b; }
double fmax(double a, double b) { return a > b ? a : b; }
float fminf(float a, float b) { return a != a ? b : b != b ? a : a < b ? a : b; }     /* (one not a number: the other one) */
float fmaxf(float a, float b) { return a != a ? b : b != b ? a : a > b ? a : b; }
double hypot(double a, double b) { return sqrt(a * a + b * b); }
double modf(double x, double *ip) { double t = trunc(x); *ip = t; return x - t; }
double ldexp(double x, int e) { while (e > 0) { x *= 2; e--; } while (e < 0) { x /= 2; e++; } return x; }
double frexp(double x, int *e) {
    *e = 0;
    if (x == 0) return 0;
    while (fabs(x) >= 1) { x /= 2; (*e)++; }
    while (fabs(x) < 0.5) { x *= 2; (*e)--; }
    return x;
}

/* sin/cos: reduce to -pi/4..pi/4, then a series */
static double sin_core(double x) {
    double x2 = x * x;
    return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110 * (1 - x2 / 156))))));
}
static double cos_core(double x) {
    double x2 = x * x;
    return 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132)))));
}
double sin(double x) {
    double k = round(x / (M_PI / 2));
    double r = x - k * (M_PI / 2);
    long q = (long)fmod(k, 4);
    if (q < 0) q += 4;
    if (q == 0) return sin_core(r);
    if (q == 1) return cos_core(r);
    if (q == 2) return -sin_core(r);
    return -cos_core(r);
}
double cos(double x) { return sin(x + M_PI / 2); }
double tan(double x) { double c = cos(x); return c == 0 ? 1e300 : sin(x) / c; }
float sinf(float x) { return (float)sin(x); }
float cosf(float x) { return (float)cos(x); }

double atan(double x) {
    int neg = x < 0, inv = 0;
    double r, x2;
    if (neg) x = -x;
    if (x > 1) { x = 1 / x; inv = 1; }
    /* make it even smaller: atan(x) = 2 atan(x / (1 + sqrt(1 + x^2))) */
    x = x / (1 + sqrt(1 + x * x));
    x2 = x * x;
    r = 2 * x * (1 - x2 / 3 + x2 * x2 / 5 - x2 * x2 * x2 / 7 + x2 * x2 * x2 * x2 / 9 - x2 * x2 * x2 * x2 * x2 / 11);
    if (inv) r = M_PI / 2 - r;
    return neg ? -r : r;
}
double atan2(double y, double x) {
    if (x > 0) return atan(y / x);
    if (x < 0) return y >= 0 ? atan(y / x) + M_PI : atan(y / x) - M_PI;
    return y > 0 ? M_PI / 2 : y < 0 ? -M_PI / 2 : 0;
}
float atan2f(float y, float x) { return (float)atan2(y, x); }
double asin(double x) { return atan2(x, sqrt(1 - x * x)); }
double acos(double x) { return atan2(sqrt(1 - x * x), x); }

double exp(double x) {
    /* e^x = 2^k * e^r, |r| <= ln2/2 */
    double k = round(x / 0.69314718055994530942), r = x - k * 0.69314718055994530942, s = 1, t = 1;
    int i;
    if (x > 709) return 1e308;
    if (x < -745) return 0;
    for (i = 1; i < 18; i++) { t *= r / i; s += t; }
    return ldexp(s, (int)k);
}
double log(double x) {
    int e;
    double m, y, y2, s;
    if (x <= 0) return -1e308;
    m = frexp(x, &e);                   /* x = m * 2^e, m in [0.5, 1) */
    if (m < 0.70710678118654752440) { m *= 2; e--; }
    y = (m - 1) / (m + 1);
    y2 = y * y;
    s = 2 * y * (1 + y2 / 3 + y2 * y2 / 5 + y2 * y2 * y2 / 7 + y2 * y2 * y2 * y2 / 9 + y2 * y2 * y2 * y2 * y2 / 11);
    return s + e * 0.69314718055994530942;
}
double log10(double x) { return log(x) / 2.30258509299404568402; }
double log2(double x) { return log(x) / 0.69314718055994530942; }
double pow(double a, double b) {
    if (b == 0) return 1;
    if (a == 0) return 0;
    if (b == trunc(b) && fabs(b) < 1e9) {
        double r = 1, q = a;
        long long n = (long long)fabs(b);
        while (n) { if (n & 1) r *= q; q *= q; n >>= 1; }
        return b < 0 ? 1 / r : r;
    }
    if (a < 0) return 0.0 / 0.0;
    return exp(b * log(a));
}
float powf(float a, float b) { return (float)pow(a, b); }
double sinh(double x) { return (exp(x) - exp(-x)) / 2; }
double cosh(double x) { return (exp(x) + exp(-x)) / 2; }
double tanh(double x) { double a = exp(2 * x); return (a - 1) / (a + 1); }
