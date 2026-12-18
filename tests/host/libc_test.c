/* Colibri's own C library (sdk/lib/libc.c, stdio.c, math.c) next to the Mac's: the same question to both,
   the answers must be the same (numbers read from text, printf, sorting, text functions, maths, dates).
   Colibri's is x86 code, so this test runs in the Mac's x86 mode (Rosetta).
   run_all: python3 tests/host/colibri_libc.py {dir}/cl.o && clang -target x86_64-apple-macos11 -std=gnu17 -w -O1 -I tests/host tests/host/libc_test.c {dir}/cl.o -o {exe}
   (by hand: the same with /tmp in place of {dir} and {exe}, then start the program) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <ctype.h>
#include <strings.h>
#include "check.h"

/* Colibri's, renamed (tests/host/colibri_libc.py) */
size_t cl_strlen(const char *); int cl_strcmp(const char *, const char *); int cl_strncmp(const char *, const char *, size_t);
int cl_strcasecmp(const char *, const char *); int cl_strncasecmp(const char *, const char *, size_t);
char *cl_strchr(const char *, int); char *cl_strrchr(const char *, int); char *cl_strstr(const char *, const char *);
size_t cl_strcspn(const char *, const char *); size_t cl_strspn(const char *, const char *); char *cl_strtok(char *, const char *);
char *cl_strncpy(char *, const char *, size_t); char *cl_strncat(char *, const char *, size_t); char *cl_strcat(char *, const char *);
size_t cl_strnlen(const char *, size_t);
void *cl_memmove(void *, const void *, size_t); void *cl_memcpy(void *, const void *, size_t); void *cl_memset(void *, int, size_t);
int cl_memcmp(const void *, const void *, size_t); void *cl_memchr(const void *, int, size_t);
long cl_strtol(const char *, char **, int); unsigned long cl_strtoul(const char *, char **, int);
long long cl_strtoll(const char *, char **, int); unsigned long long cl_strtoull(const char *, char **, int);
double cl_strtod(const char *, char **); float cl_strtof(const char *, char **); int cl_atoi(const char *); double cl_atof(const char *);
int cl_snprintf(char *, size_t, const char *, ...); int cl_sscanf(const char *, const char *, ...);
void cl_qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void *cl_bsearch(const void *, const void *, size_t, size_t, int (*)(const void *, const void *));
int cl_rand(void); void cl_srand(unsigned);
int cl_isalpha(int); int cl_isdigit(int); int cl_isspace(int); int cl_isxdigit(int); int cl_isupper(int); int cl_islower(int);
int cl_ispunct(int); int cl_isalnum(int); int cl_isprint(int); int cl_toupper(int); int cl_tolower(int);
double cl_sin(double), cl_cos(double), cl_tan(double), cl_asin(double), cl_acos(double), cl_atan(double), cl_atan2(double, double);
double cl_exp(double), cl_log(double), cl_log10(double), cl_log2(double), cl_pow(double, double), cl_sqrt(double), cl_fmod(double, double);
double cl_floor(double), cl_ceil(double), cl_round(double), cl_trunc(double), cl_hypot(double, double), cl_sinh(double), cl_cosh(double), cl_tanh(double);
double cl_fabs(double), cl_modf(double, double *), cl_frexp(double, int *), cl_ldexp(double, int);
float cl_sinf(float), cl_cosf(float), cl_powf(float, float), cl_floorf(float), cl_roundf(float), cl_atan2f(float, float);
struct tm *cl_gmtime(const time_t *); time_t cl_mktime(struct tm *); size_t cl_strftime(char *, size_t, const char *, const struct tm *);
extern int cl_errno;                    /* (Colibri's errno, not the Mac's) */
void _colibri_start(void) {}            /* (Colibri's program start calls it by its bare name; never used here) */

/* --- text --------------------------------------------------------------------------------------- */
static int sign(int v) { return v < 0 ? -1 : v > 0; }
static void text(void) {
    static const char *words[] = {"", "a", "abc", "abd", "ABC", "ab", "\xC3\xA4", "zz", "a b", "123"};
    char a[64], b[64];
    for (int i = 0; i < 10; i++)
        for (int j = 0; j < 10; j++) {
            char w[200];
            snprintf(w, sizeof(w), "strcmp(\"%s\", \"%s\")", words[i], words[j]);
            must_int(w, sign(cl_strcmp(words[i], words[j])), sign(strcmp(words[i], words[j])));
            snprintf(w, sizeof(w), "strcasecmp(\"%s\", \"%s\")", words[i], words[j]);
            must_int(w, sign(cl_strcasecmp(words[i], words[j])), sign(strcasecmp(words[i], words[j])));
            snprintf(w, sizeof(w), "strncmp(\"%s\", \"%s\", 2)", words[i], words[j]);
            must_int(w, sign(cl_strncmp(words[i], words[j], 2)), sign(strncmp(words[i], words[j], 2)));
            snprintf(w, sizeof(w), "strstr(\"%s\", \"%s\")", words[i], words[j]);
            { char *x = cl_strstr(words[i], words[j]), *y = strstr(words[i], words[j]); must_int(w, x ? x - words[i] : -1, y ? y - words[i] : -1); }
        }
    must_int("strlen", (long long)cl_strlen("Colibri"), 7);
    must_int("strnlen stops", (long long)cl_strnlen("Colibri", 3), 3);
    must_int("strchr finds the first", cl_strchr("banana", 'n') - (char *)0 == 0 ? -1 : 0, 0);
    { const char *s = "banana"; must_int("strchr", cl_strchr(s, 'n') - s, 2); must_int("strrchr", cl_strrchr(s, 'n') - s, 4);
      must("strchr of 0 finds the end", cl_strchr(s, 0) == s + 6); must("strchr of what is not there", cl_strchr(s, 'x') == 0); }
    must_int("strcspn", (long long)cl_strcspn("hello, world", ", "), 5);
    must_int("strspn", (long long)cl_strspn("   x", " "), 3);
    strcpy(a, "one,two,,three");
    { char *t = cl_strtok(a, ","), got[80] = "";
      while (t) { strcat(got, t); strcat(got, "|"); t = cl_strtok(0, ","); }
      must_str("strtok skips empty parts", got, "one|two|three|"); }
    memset(a, 'x', sizeof(a)); cl_strncpy(a, "ab", 5);
    must("strncpy fills up with zeros", a[2] == 0 && a[4] == 0 && a[5] == 'x');
    strcpy(a, "ab"); cl_strncat(a, "cdef", 2); must_str("strncat", a, "abcd");
    strcpy(a, "0123456789"); cl_memmove(a + 2, a, 5); must_str("memmove forwards over itself", a, "0101234789");
    strcpy(a, "0123456789"); cl_memmove(a, a + 3, 5); must_str("memmove backwards over itself", a, "3456756789");
    strcpy(b, "0123456789");
    for (int n = 0; n <= 40; n++) {                 /* every length and every alignment */
        char s[48], d1[48], d2[48];
        for (int k = 0; k < 48; k++) s[k] = (char)(k * 7 + 1);
        for (int off = 0; off < 4; off++) {
            memset(d1, 0, sizeof(d1)); memset(d2, 0, sizeof(d2));
            cl_memcpy(d1 + off, s + (3 - off), (size_t)n); memcpy(d2 + off, s + (3 - off), (size_t)n);
            if (memcmp(d1, d2, sizeof(d1))) { must("memcpy of every length and alignment", 0); n = 99; break; }
            cl_memset(d1, 0x5A, (size_t)n); memset(d2, 0x5A, (size_t)n);
            if (memcmp(d1, d2, sizeof(d1))) { must("memset of every length", 0); n = 99; break; }
        }
    }
    must_int("memcmp sees the byte as unsigned", sign(cl_memcmp("\x80", "\x01", 1)), 1);
    must("memchr", cl_memchr(b, '7', 10) == b + 7 && cl_memchr(b, 'q', 10) == 0);
    for (int c = -1; c < 256; c++) {
        int same = !!cl_isalpha(c) == !!isalpha(c) && !!cl_isdigit(c) == !!isdigit(c) && !!cl_isspace(c) == !!isspace(c) &&
                   !!cl_isxdigit(c) == !!isxdigit(c) && !!cl_isupper(c) == !!isupper(c) && !!cl_islower(c) == !!islower(c) &&
                   !!cl_isalnum(c) == !!isalnum(c) && (c < 0 || c > 127 || (!!cl_ispunct(c) == !!ispunct(c) && !!cl_isprint(c) == !!isprint(c))) &&
                   cl_toupper(c) == (c >= 0 && c < 128 ? toupper(c) : cl_toupper(c)) && cl_tolower(c) == (c >= 0 && c < 128 ? tolower(c) : cl_tolower(c));
        if (!same) { char w[80]; snprintf(w, sizeof(w), "the kind of letter %d (isalpha, isdigit ...)", c); must(w, 0); }
    }
}

/* --- numbers from text ----------------------------------------------------------------------------- */
static void numbers(void) {
    static const char *ints[] = {"0", "42", "-42", "+7", "  12", "0x1F", "0X1f", "010", "08", "-0x10", "12abc", "abc", "", "-",
        "9223372036854775807", "-9223372036854775808", "99999999999999999999", "-99999999999999999999", "0x", "\t-3"};
    static const int bases[] = {10, 0, 16, 8, 2, 36};
    static const char *doubles[] = {"0", "1", "-1", "3.25", "0.1", "1e10", "1E-5", "-2.5e+3", ".5", "5.", "123456789012345678", "1e308",
        "1e-308", "4.9e-324", "2.2250738585072014e-308", "1.7976931348623157e308", "0.30000000000000004", "3.14159265358979323846",
        "  42abc", "abc", "1e", "1e+", "-0", "0.000001", "123.456e-2", "9007199254740993", "1.5e400", "inf", "nan", "0x10"};
    char w[160];
    for (unsigned i = 0; i < sizeof(ints) / sizeof(ints[0]); i++)
        for (unsigned k = 0; k < sizeof(bases) / sizeof(bases[0]); k++) {
            char *e1, *e2;
            long long a = cl_strtoll(ints[i], &e1, bases[k]), b = strtoll(ints[i], &e2, bases[k]);
            snprintf(w, sizeof(w), "strtoll(\"%s\", base %d)", ints[i], bases[k]);
            must_int(w, a, b);
            snprintf(w, sizeof(w), "strtoll(\"%s\", base %d): where it stopped", ints[i], bases[k]);
            must_int(w, e1 - ints[i], e2 - ints[i]);
            { long x = cl_strtol(ints[i], 0, bases[k]), y = strtol(ints[i], 0, bases[k]);
              snprintf(w, sizeof(w), "strtol(\"%s\", base %d)", ints[i], bases[k]); must_int(w, x, y); }
            { unsigned long long x = cl_strtoull(ints[i], 0, bases[k]), y = strtoull(ints[i], 0, bases[k]);
              snprintf(w, sizeof(w), "strtoull(\"%s\", base %d)", ints[i], bases[k]); must(w, x == y); }
        }
    must_int("atoi", cl_atoi(" -17x"), -17);
    for (unsigned i = 0; i < sizeof(doubles) / sizeof(doubles[0]); i++) {
        char *e1, *e2;
        double a = cl_strtod(doubles[i], &e1), b = strtod(doubles[i], &e2);
        snprintf(w, sizeof(w), "strtod(\"%s\") = %.17g (should be %.17g)", doubles[i], a, b);
        must(w, a == b || (isnan(a) && isnan(b)));
        snprintf(w, sizeof(w), "strtod(\"%s\"): where it stopped", doubles[i]);
        must_int(w, e1 - doubles[i], e2 - doubles[i]);
    }
    {   /* many numbers: exactly the same double */
        int off = 0, n = 0;
        unsigned r = 7;
        for (int i = 0; i < 20000; i++) {
            char t[40];
            r = r * 1103515245 + 12345;
            snprintf(t, sizeof(t), "%u.%05ue%d", r % 100000, (r >> 7) % 100000, (int)(r >> 20) % 40 - 20);
            if (cl_strtod(t, 0) != strtod(t, 0)) { off++; if (n++ < 3) { snprintf(w, sizeof(w), "strtod(\"%s\") exactly: %.17g, should be %.17g", t, cl_strtod(t, 0), strtod(t, 0)); must(w, 0); } }
        }
        snprintf(w, sizeof(w), "20000 random numbers read exactly (%d were off)", off);
        must(w, off == 0);
    }
    {   /* and back: %.17g of any double, read again, is the same double (CountBird saves its numbers so) */
        int off = 0;
        unsigned long long r = 11;
        for (int i = 0; i < 20000; i++) {
            char t[40], u[40];
            double v, back;
            r = r * 6364136223846793005ull + 1442695040888963407ull;
            memcpy(&v, &r, 8);
            if (v != v || isinf(v)) continue;
            cl_snprintf(t, sizeof(t), "%.17g", v);
            snprintf(u, sizeof(u), "%.17g", v);
            back = cl_strtod(t, 0);
            if (strcmp(t, u) || back != v) { if (off++ < 3) { snprintf(w, sizeof(w), "%.17g of any double: \"%s\" (should be \"%s\"), back the same", t, u); must(w, 0); } }
        }
        snprintf(w, sizeof(w), "20000 random doubles written and read back exactly (%d were off)", off);
        must(w, off == 0);
    }
    must("hex: 0x1.8p3 = 12", cl_strtod("0x1.8p3", 0) == 12 && cl_strtod("-0x10", 0) == -16 && cl_strtod("0x.8", 0) == 0.5);
    must("inf and nan", isinf(cl_strtod("-Infinity", 0)) && cl_strtod("-inf", 0) < 0 && isnan(cl_strtod("nan", 0)));
    { char *e; cl_errno = 0; cl_strtod("1e999", &e); must("too big: ERANGE", cl_errno == ERANGE && *e == 0);
      cl_errno = 0; cl_strtoll("99999999999999999999", 0, 10); must("strtoll too big: ERANGE", cl_errno == ERANGE); }
    must("strtof", cl_strtof("0.1", 0) == 0.1f);
}

/* --- printf -------------------------------------------------------------------------------------- */
#define SAME(fmt, ...) do { char x[128], y[128]; int a = cl_snprintf(x, sizeof(x), fmt, __VA_ARGS__), b = snprintf(y, sizeof(y), fmt, __VA_ARGS__); \
    char w[300]; snprintf(w, sizeof(w), "printf(\"%s\"): \"%s\" (should be \"%s\")", fmt, x, y); must(w, !strcmp(x, y) && a == b); } while (0)
static void formatting(void) {
    char t[8];
    SAME("%d", 0); SAME("%d", -123); SAME("%i", 2147483647); SAME("%d", (int)-2147483648LL); SAME("%u", 4000000000u);
    SAME("%5d|%-5d|%05d", 42, 42, 42); SAME("%+d %+d", 5, -5); SAME("%x %X %o", 255, 255, 8); SAME("%08x", 0xBEEF);
    SAME("%ld", 1234567890123L); SAME("%lld", -1234567890123456789LL); SAME("%llu", 18446744073709551615ULL); SAME("%zu", (size_t)77);
    SAME("%lx", 0xFFFFFFFFFFL); SAME("%c%c", 'O', 'K'); SAME("[%s]", "hi"); SAME("[%10s]", "hi"); SAME("[%-10s]", "hi");
    SAME("[%.3s]", "abcdef"); SAME("[%*d]", 6, 7); SAME("[%-*d]", 6, 7); SAME("%%%d%%", 50); SAME("%.0d", 3); SAME("[%s]", "");
    SAME("%f", 0.0); SAME("%f", 1.5); SAME("%f", -2.25); SAME("%.2f", 3.14159); SAME("%.0f", 2.5); SAME("%.0f", 3.5); SAME("%.3f", 0.0005);
    SAME("%10.3f", 3.14159); SAME("%-10.2f|", 1.0); SAME("%010.2f", -1.5); SAME("%f", 1e15); SAME("%.1f", 0.05); SAME("%.2f", 1.005);
    SAME("%f", 123456789.125); SAME("%.6f", 1.0 / 3); SAME("%.10f", 0.1); SAME("%+.1f", 2.0);
    SAME("%g", 0.0); SAME("%g", 1.0); SAME("%g", 0.5); SAME("%g", 100000.0); SAME("%g", 1000000.0); SAME("%g", 1e-5); SAME("%g", 123.456);
    SAME("%g", 1.0 / 3); SAME("%.3g", 3.14159); SAME("%g", -2.5e-10); SAME("%.10g", 1.0 / 7);
    SAME("%e", 12345.678); SAME("%.2e", 0.000123); SAME("%e", 0.0); SAME("%E", 1e-300); SAME("%.3e", 9.9996); SAME("%g", 9.99999e5);
    SAME("%.17g", 0.1); SAME("%.17g", 1e20); SAME("%.17g", 1e-20); SAME("%.17g", 5e-324); SAME("%.17g", 1.7976931348623157e308);
    SAME("%f", 1e300 / 1e290); SAME("%.0f", 0.5); SAME("%.0f", 1.5); SAME("%.2f", -0.005); SAME("%f", -0.0); SAME("%g", 1e100);
    SAME("% d|% d", 5, -5); SAME("%f %F", 1.0 / 0.0, 1.0 / 0.0); SAME("%f", -1.0 / 0.0); SAME("%5.1f|%-7.2e|", 2.25, 2.25);
    {   /* a buffer too small: cut, ends with 0, and says how long it would have been */
        int n = cl_snprintf(t, sizeof(t), "%s", "Colibri OS");
        must_int("too small: says the whole length", n, 10);
        must_str("too small: cut with a 0 at the end", t, "Colibri");
        n = cl_snprintf(0, 0, "%d", 12345);
        must_int("no buffer: only the length", n, 5);
    }
    {
        int a = 0, b = 0, n; char s[16] = "", c = 0; unsigned x = 0; double d = 0; float f = 0;
        n = cl_sscanf("12 -7 word 1f 2.5 Z 0.25", "%d %d %15s %x %lf %c %f", &a, &b, s, &x, &d, &c, &f);
        must_int("sscanf: how many", n, 7);
        must("sscanf: what", a == 12 && b == -7 && !strcmp(s, "word") && x == 0x1F && d == 2.5 && c == 'Z' && f == 0.25f);
        n = cl_sscanf("abc", "%d", &a);
        must_int("sscanf: not a number", n, 0);
        n = cl_sscanf("", "%d", &a);
        must_int("sscanf: nothing at all", n, -1);
        n = cl_sscanf("10:20", "%d:%d", &a, &b);
        must("sscanf: with a sign between", n == 2 && a == 10 && b == 20);
    }
}

/* --- sorting, searching, random -------------------------------------------------------------------- */
static int by_int(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return (x > y) - (x < y); }
typedef struct { int key, order; } Pair;
static int by_key(const void *a, const void *b) { return by_int(a, b); }
static void sorting(void) {
    static int v[5000], w2[5000];
    unsigned r = 99;
    int sizes[] = {0, 1, 2, 3, 7, 16, 17, 100, 1000, 5000};
    for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++)
        for (int kind = 0; kind < 4; kind++) {
            int n = sizes[s], ok = 1;
            char w[100];
            for (int i = 0; i < n; i++) { r = r * 1103515245 + 12345; v[i] = kind == 0 ? (int)(r >> 8) : kind == 1 ? i : kind == 2 ? n - i : (int)(r >> 28); }
            memcpy(w2, v, sizeof(int) * (size_t)n);
            cl_qsort(v, (size_t)n, sizeof(int), by_int);
            qsort(w2, (size_t)n, sizeof(int), by_int);
            for (int i = 0; i < n; i++) ok &= v[i] == w2[i];
            snprintf(w, sizeof(w), "qsort of %d numbers (%s)", n, (const char *[]){"random", "in order", "backwards", "many the same"}[kind]);
            must(w, ok);
        }
    for (int i = 0; i < 1000; i++) v[i] = i * 3;
    {
        int ok = 1;
        for (int k = -2; k < 3002; k++) { int *p = cl_bsearch(&k, v, 1000, sizeof(int), by_int); ok &= (k >= 0 && k % 3 == 0 && k < 3000) ? p && *p == k : p == 0; }
        must("bsearch finds what is there and nothing else", ok);
    }
    {
        Pair p[300]; int ok = 1;
        for (int i = 0; i < 300; i++) { p[i].key = (i * 37) % 11; p[i].order = i; }
        cl_qsort(p, 300, sizeof(Pair), by_key);
        for (int i = 1; i < 300; i++) ok &= p[i - 1].key <= p[i].key;
        must("qsort of records bigger than a number", ok);
    }
    {
        int a[5], b[5];
        cl_srand(5); for (int i = 0; i < 5; i++) a[i] = cl_rand();
        cl_srand(5); for (int i = 0; i < 5; i++) b[i] = cl_rand();
        must("rand: the same seed gives the same numbers", !memcmp(a, b, sizeof(a)));
        must("rand: not always the same number", a[0] != a[1] || a[1] != a[2]);
        must("rand: never below 0", a[0] >= 0 && a[1] >= 0 && a[2] >= 0);
    }
}

/* --- maths: as close as programs need (relative error) --------------------------------------------------- */
static double worst;
static void close_to(const char *name, double x, double got, double want, double allowed) {
    double err = want == got || (isnan(want) && isnan(got)) ? 0 : fabs(got - want) / (fabs(want) > 1e-300 ? fabs(want) : 1);
    if (isinf(want) && isinf(got) && (want > 0) == (got > 0)) err = 0;
    if (err > worst) worst = err;
    { char w[200]; snprintf(w, sizeof(w), "%s(%g) = %.17g, should be %.17g", name, x, got, want); must(w, err <= allowed); }
}
static void maths(void) {
    const double A = 1e-12;
    for (int i = -400; i <= 400; i++) {
        double x = i * 0.0731;
        close_to("sin", x, cl_sin(x), sin(x), fabs(sin(x)) < 1e-6 ? 1e-6 : A);
        close_to("cos", x, cl_cos(x), cos(x), fabs(cos(x)) < 1e-6 ? 1e-6 : A);
        if (fabs(cos(x)) > 1e-3) close_to("tan", x, cl_tan(x), tan(x), 1e-10);
        close_to("atan", x, cl_atan(x), atan(x), A);
        close_to("exp", x, cl_exp(x), exp(x), A);
        close_to("sinh", x, cl_sinh(x), sinh(x), 1e-10);
        close_to("cosh", x, cl_cosh(x), cosh(x), 1e-10);
        close_to("tanh", x, cl_tanh(x), tanh(x), 1e-10);
        close_to("atan2", x, cl_atan2(x, 1.3), atan2(x, 1.3), A);
        close_to("atan2 (left half)", x, cl_atan2(1.3, -x - 0.01), atan2(1.3, -x - 0.01), A);
        close_to("floor", x, cl_floor(x), floor(x), 0);
        close_to("ceil", x, cl_ceil(x), ceil(x), 0);
        close_to("round", x, cl_round(x), round(x), 0);
        close_to("trunc", x, cl_trunc(x), trunc(x), 0);
        close_to("fmod", x, cl_fmod(x, 1.7), fmod(x, 1.7), 1e-12);
        if (x > 0) {
            close_to("log", x, cl_log(x), log(x), fabs(log(x)) < 1e-3 ? 1e-9 : A);
            close_to("log10", x, cl_log10(x), log10(x), fabs(log10(x)) < 1e-3 ? 1e-9 : A);
            close_to("log2", x, cl_log2(x), log2(x), fabs(log2(x)) < 1e-3 ? 1e-9 : A);
            close_to("sqrt", x, cl_sqrt(x), sqrt(x), 0);
            close_to("pow(x, 2.5)", x, cl_pow(x, 2.5), pow(x, 2.5), A);
            close_to("pow(x, -1.25)", x, cl_pow(x, -1.25), pow(x, -1.25), A);
        }
        if (fabs(x) <= 1) { close_to("asin", x, cl_asin(x), asin(x), A); close_to("acos", x, cl_acos(x), acos(x), A); }
    }
    close_to("pow(2, 10)", 2, cl_pow(2, 10), 1024, 0);
    close_to("pow(-2, 3)", -2, cl_pow(-2, 3), -8, 0);
    close_to("pow(-8, 1/3): no answer", -8, cl_pow(-8, 1.0 / 3), pow(-8, 1.0 / 3), 0);
    close_to("pow(0, 0)", 0, cl_pow(0, 0), 1, 0);
    close_to("pow(10, 300)", 10, cl_pow(10, 300), 1e300, 1e-12);
    close_to("exp(710): too big", 710, cl_exp(710), exp(710), 0);
    close_to("exp(-800): 0", -800, cl_exp(-800), 0, 0);
    close_to("log(0)", 0, cl_log(0), log(0), 0);
    close_to("sqrt(-1)", -1, cl_sqrt(-1), sqrt(-1), 0);
    close_to("hypot(3, 4)", 3, cl_hypot(3, 4), 5, 1e-15);
    close_to("hypot of big ones", 1e200, cl_hypot(3e200, 4e200), 5e200, 1e-12);
    close_to("round(-2.5)", -2.5, cl_round(-2.5), -3, 0);
    close_to("round(0.49999999999999994)", 0.49999999999999994, cl_round(0.49999999999999994), 0, 0);
    close_to("floor(-0.5)", -0.5, cl_floor(-0.5), -1, 0);
    close_to("floor(1e17)", 1e17, cl_floor(1e17), 1e17, 0);
    close_to("sin(1e6)", 1e6, cl_sin(1e6), sin(1e6), 1e-9);
    { double ip, fr = cl_modf(-3.75, &ip); must("modf(-3.75)", fr == -0.75 && ip == -3); }
    { int e; double m = cl_frexp(48, &e); must("frexp(48) = 0.75 * 2^6", m == 0.75 && e == 6); }
    must("ldexp(0.75, 6) = 48", cl_ldexp(0.75, 6) == 48);
    must("ldexp into the very small numbers: one rounding", cl_ldexp(0x1.8p-1, -1074) == ldexp(0x1.8p-1, -1074) && cl_ldexp(0x1.0000000000001p0, -1060) == ldexp(0x1.0000000000001p0, -1060));
    must("ldexp too big: infinite", isinf(cl_ldexp(1, 2000)) && cl_ldexp(1, -2000) == 0);
    { int e; must("frexp of a very small number", cl_frexp(4.9e-324, &e) == 0.5 && e == -1073); }
    must("fmod exactly", cl_fmod(1e17, 3) == fmod(1e17, 3) && cl_fmod(-7.5, 2) == fmod(-7.5, 2) && cl_fmod(5.3, 0.1) == fmod(5.3, 0.1));
    must("fabs(-0)", cl_fabs(-0.0) == 0);
    close_to("sinf", 1, cl_sinf(1), sinf(1), 1e-6);
    close_to("cosf", 1, cl_cosf(1), cosf(1), 1e-6);
    close_to("powf", 2, cl_powf(2, 0.5f), powf(2, 0.5f), 1e-6);
    close_to("floorf", -1.5, cl_floorf(-1.5f), -2, 0);
    close_to("roundf", 2.5, cl_roundf(2.5f), 3, 0);
    close_to("atan2f", 1, cl_atan2f(1, 1), atan2f(1, 1), 1e-6);
    { char w[100]; snprintf(w, sizeof(w), "maths: the worst error is %.2g of the value", worst); must(w, worst < 1e-6); }
}

/* --- dates ------------------------------------------------------------------------------------------- */
static void dates(void) {
    static const long long moments[] = {0, 86399, 86400, 951782400, 951868800, 1709164800, 1767225599, 2147483647, 4102444800, 1798675200};
    char w[160], a[80], b[80];
    for (unsigned i = 0; i < sizeof(moments) / sizeof(moments[0]); i++) {
        time_t t = (time_t)moments[i];
        struct tm x = *cl_gmtime(&t), y = *gmtime(&t);
        snprintf(w, sizeof(w), "gmtime(%lld): %04d-%02d-%02d %02d:%02d:%02d day %d of the week, %d of the year", moments[i],
                 x.tm_year + 1900, x.tm_mon + 1, x.tm_mday, x.tm_hour, x.tm_min, x.tm_sec, x.tm_wday, x.tm_yday);
        must(w, x.tm_year == y.tm_year && x.tm_mon == y.tm_mon && x.tm_mday == y.tm_mday && x.tm_hour == y.tm_hour &&
                x.tm_min == y.tm_min && x.tm_sec == y.tm_sec && x.tm_wday == y.tm_wday && x.tm_yday == y.tm_yday);
        snprintf(w, sizeof(w), "mktime(gmtime(%lld)) back (Colibri's clock has no zones)", moments[i]);
        must_int(w, (long long)cl_mktime(&x), moments[i]);
        cl_strftime(a, sizeof(a), "%Y-%m-%d %H:%M:%S %d.%m.%y %j", &x);
        strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S %d.%m.%y %j", &y);
        snprintf(w, sizeof(w), "strftime of %lld", moments[i]);
        must_str(w, a, b);
    }
    {
        struct tm t = {0};
        t.tm_year = 2026 - 1900; t.tm_mon = 0; t.tm_mday = 32;      /* 32 January = 1 February */
        must_int("mktime counts on past the end of a month", (long long)cl_mktime(&t), 1769904000);
    }
}

int main(void) {
    CHECKS_START();
    text();
    numbers();
    formatting();
    sorting();
    maths();
    dates();
    return checks_done();
}
