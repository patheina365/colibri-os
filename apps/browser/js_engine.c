/* Browser -- QuickJS-ng (MIT licence, extern.nosync/quickjs-ng), the JavaScript
   engine, built for Colibri. It is taken as it is; only the platform is chosen:
   no threads, no atomics (one thread), time from gettimeofday (js_compat.c). */
#define NDEBUG 1                  /* its asserts would stop the whole browser (e.g. a leak at page end) */
#undef __linux__
#define __DJGPP 1
#define NO_TM_GMTOFF 1
#define alloca __builtin_alloca
#ifndef isfinite
#define isfinite(x) __builtin_isfinite(x)
#endif
#ifndef signbit
#define signbit(x) __builtin_signbit(x)
#endif
#include <time.h>
struct tm *gmtime_r(const time_t *t, struct tm *out);
struct tm *localtime_r(const time_t *t, struct tm *out);
double copysign(double, double);
double scalbn(double, int);
double expm1(double);
double log1p(double);
double cbrt(double);
double asinh(double);
double acosh(double);
double atanh(double);
long lrint(double);
#pragma clang diagnostic ignored "-Wall"
#pragma clang diagnostic ignored "-Wextra"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-but-set-variable"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#include "../../extern.nosync/quickjs-ng/quickjs-amalgam.c"
