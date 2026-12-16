/* Browser -- the few C library functions QuickJS needs that Colibri's libc does
   not have yet (some maths, gettimeofday, the _r time functions). */
#include <math.h>
#include <time.h>
#include <string.h>
#include <stdint.h>
#include "sys/time.h"

#ifndef HOST_TEST
double copysign(double x, double y) {
    union { double d; uint64_t u; } a = {x}, b = {y};
    a.u = (a.u & ~(1ull << 63)) | (b.u & (1ull << 63));
    return a.d;
}

double scalbn(double x, int n) {
    if (x == 0 || isinf(x) || isnan(x)) return x;
    while (n > 1000) { x *= 0x1p1000; n -= 1000; }
    while (n < -1000) { x *= 0x1p-1000; n += 1000; }
    union { double d; uint64_t u; } f;
    f.u = (uint64_t)(n + 1023) << 52;
    return x * f.d;
}

double expm1(double x) {
    if (fabs(x) < 1e-5) return x + x * x / 2 + x * x * x / 6;
    return exp(x) - 1;
}

double log1p(double x) {
    if (fabs(x) < 1e-4) return x - x * x / 2 + x * x * x / 3;
    return log(1 + x);
}

double cbrt(double x) {
    if (x == 0 || isinf(x) || isnan(x)) return x;
    double r = pow(fabs(x), 1.0 / 3);
    r = r - (r * r * r - fabs(x)) / (3 * r * r);      /* one Newton step for the last digits */
    return x < 0 ? -r : r;
}

double asinh(double x) {
    double a = fabs(x);
    double r = a > 1e8 ? log(a) + 0.69314718055994530942 : log1p(a + a * a / (1 + sqrt(1 + a * a)));
    return x < 0 ? -r : r;
}

double acosh(double x) {
    if (x < 1) return NAN;
    if (x > 1e8) return log(x) + 0.69314718055994530942;
    return log(x + sqrt(x * x - 1));
}

double atanh(double x) {
    double a = fabs(x);
    if (a > 1) return NAN;
    double r = 0.5 * log1p(2 * a / (1 - a));
    return x < 0 ? -r : r;
}

long lrint(double x) {
    /* round half to even, like the default rounding mode */
    double f = floor(x), d = x - f;
    long r = (long)f;
    if (d > 0.5 || (d == 0.5 && (r & 1))) r++;
    return r;
}

int gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    tv->tv_sec = ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
    return 0;
}

struct tm *gmtime_r(const time_t *t, struct tm *out) {
    struct tm *r = gmtime(t);
    if (!r) return 0;
    *out = *r;
    return out;
}

struct tm *localtime_r(const time_t *t, struct tm *out) {
    struct tm *r = localtime(t);
    if (!r) return 0;
    *out = *r;
    return out;
}
#endif
