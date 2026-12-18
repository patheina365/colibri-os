#pragma once
#define M_PI 3.14159265358979323846
#define M_E 2.7182818284590452354
#define HUGE_VAL __builtin_huge_val()
#define INFINITY __builtin_inff()
#define NAN __builtin_nanf("")
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
double sqrt(double); float sqrtf(float);
double fabs(double); float fabsf(float);
double floor(double); double ceil(double); double round(double); double trunc(double);
float floorf(float); float ceilf(float); float roundf(float);
double fmod(double, double);
double sin(double); double cos(double); double tan(double);
float sinf(float); float cosf(float);
double asin(double); double acos(double); double atan(double); double atan2(double, double);
float atan2f(float, float);
double exp(double); double log(double); double log10(double); double log2(double);
double pow(double, double); float powf(float, float);
double fmin(double, double); double fmax(double, double);
float fminf(float, float); float fmaxf(float, float);
double hypot(double, double);
double sinh(double); double cosh(double); double tanh(double);
double ldexp(double, int); double frexp(double, int *); double modf(double, double *);
