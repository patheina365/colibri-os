/* Colibri OS -- printf and files (stdio) */
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "colibri.h"
#include "decimal.h"

struct CFile { int fd, error, eof, unget; int rpos, rlen; char rbuf[512]; };   /* rbuf: read ahead (one read for many fgetc) */
static FILE std_in = {0, 0, 0, -1}, std_out = {1, 0, 0, -1}, std_err = {2, 0, 0, -1};
FILE *stdin = &std_in, *stdout = &std_out, *stderr = &std_err;

/* stdout is collected and written in one piece: per line on a screen (the
   Terminal, the system log), in 4 KB pieces into a pipe or a file -- a
   command printing 1000 lines then needs a few calls, not 1000. */
static char so_buf[4096];
static int so_n, so_mode = -1;          /* -1 = not looked yet, 0 = in pieces, 1 = per line */
static void so_flush(void) {
    if (so_n) write(1, so_buf, so_n);
    so_n = 0;
}
static ssize_t put_bytes(FILE *d, const void *p, size_t n) {
    if (d != stdout) return write(d->fd, p, n);
    if (so_mode < 0) {
        struct stat s;
        so_mode = !(fstat(1, &s) == 0 && (S_ISFIFO(s.st_mode) || S_ISREG(s.st_mode)));
    }
    if (so_n + n > sizeof(so_buf)) so_flush();
    if (n > sizeof(so_buf)) return write(1, p, n);
    memcpy(so_buf + so_n, p, n);
    so_n += n;
    if (so_mode == 1 && memchr(p, '\n', n)) so_flush();
    return n;
}

/* --- Formatting ---------------------------------------------------------- */
typedef struct { char *dst; size_t max, n; FILE *f; char buf[256]; int bn; } Out;

static void put(Out *o, char c) {
    if (o->f) {
        o->buf[o->bn++] = c;
        if (o->bn == sizeof(o->buf)) { put_bytes(o->f, o->buf, o->bn); o->bn = 0; }
    } else if (o->n + 1 < o->max) o->dst[o->n] = c;
    o->n++;
}

static void put_int(Out *o, unsigned long long w, int base, int upper, int neg, int width, int prec,
                    int left, int zero, int plus) {
    char t[32];
    int n = 0, i, len;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (w == 0 && prec != 0) t[n++] = '0';
    while (w) { t[n++] = digits[w % base]; w /= base; }
    while (n < prec) t[n++] = '0';
    len = n + (neg || plus);
    if (!left && !zero) for (i = len; i < width; i++) put(o, ' ');
    if (neg) put(o, '-');
    else if (plus) put(o, plus == 2 ? ' ' : '+');        /* (2: the space flag) */
    if (!left && zero) for (i = len; i < width; i++) put(o, '0');
    while (n) put(o, t[--n]);
    if (left) for (i = len; i < width; i++) put(o, ' ');
}

/* Numbers with a point: %f, %e, %g as in C, from the exact digits of the double (sdk/lib/decimal.c),
   rounded half to even like the big systems (2.5 with %.0f is "2", 3.5 is "4") */
static int round_digits(char *d, int n, int keep, int *point) {     /* keep the first keep digits -> how many there are now */
    int up;
    if (keep < 0) return 0;
    if (keep >= n) return n;
    up = d[keep] > '5' || (d[keep] == '5' && (keep + 1 < n || (keep > 0 && (d[keep - 1] - '0') % 2)));
    n = keep;
    if (up) {
        int i = n - 1;
        while (i >= 0 && d[i] == '9') d[i--] = '0';
        if (i >= 0) d[i]++;
        else { memmove(d + 1, d, (size_t)n); d[0] = '1'; n++; (*point)++; }   /* 9.99 -> 10.0 */
    }
    while (n > 0 && d[n - 1] == '0') n--;
    return n;
}
static void put_float(Out *o, double w, int prec, int width, int left, int zero, int plus, int space, char kind) {
    char d[800], body[1100];
    int n, point, len = 0, neg = w < 0 || (w == 0 && 1 / w < 0), upper = kind == 'F' || kind == 'E' || kind == 'G', e = 0, i, sign;
    if (neg) w = -w;
    if (prec < 0) prec = 6;
    if (prec > 700) prec = 700;
    if (w != w || w > 1.7976931348623157e308) {          /* not a number, infinite */
        const char *t = w != w ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf");
        memcpy(body, t, 4);
        len = 3;
        zero = 0;
    } else {
        int exp_form = kind == 'e' || kind == 'E', trim = 0;
        n = w == 0 ? 0 : decimal_digits(w, d, sizeof(d), &point);
        if (w == 0) point = 1;
        if (kind == 'g' || kind == 'G') {               /* the shorter of the two, without zeros at the end */
            char probe[800];
            int p = prec ? prec : 1, x, pt = point;
            memcpy(probe, d, (size_t)n);
            round_digits(probe, n, p, &pt);             /* (on a copy: the exponent after rounding decides) */
            x = (w == 0 ? 1 : pt) - 1;
            if (p > x && x >= -4) prec = p - 1 - x; else { exp_form = 1; prec = p - 1; }
            trim = 1;
        }
        if (exp_form) {
            n = round_digits(d, n, prec + 1, &point);
            e = w == 0 ? 0 : point - 1;
            body[len++] = n ? d[0] : '0';
            if (prec) body[len++] = '.';
            for (i = 1; i <= prec; i++) body[len++] = i < n ? d[i] : '0';
        } else {
            n = round_digits(d, n, point + prec, &point);
            if (n == 0) point = 1;
            if (point <= 0) body[len++] = '0';
            for (i = 0; i < point; i++) body[len++] = i < n ? d[i] : '0';
            if (prec) body[len++] = '.';
            for (i = 0; i < prec; i++) { int at = point + i; body[len++] = at >= 0 && at < n ? d[at] : '0'; }
        }
        if (trim && memchr(body, '.', (size_t)len)) { while (body[len - 1] == '0') len--; if (body[len - 1] == '.') len--; }
        if (exp_form) {
            body[len++] = upper ? 'E' : 'e';
            body[len++] = e < 0 ? '-' : '+';
            if (e < 0) e = -e;
            if (e >= 100) body[len++] = (char)('0' + e / 100);
            body[len++] = (char)('0' + e / 10 % 10);
            body[len++] = (char)('0' + e % 10);
        }
    }
    sign = neg || plus || space;
    if (!left && !zero) for (i = len + sign; i < width; i++) put(o, ' ');
    if (neg) put(o, '-'); else if (plus) put(o, '+'); else if (space) put(o, ' ');
    if (!left && zero) for (i = len + sign; i < width; i++) put(o, '0');
    for (i = 0; i < len; i++) put(o, body[i]);
    if (left) for (i = len + sign; i < width; i++) put(o, ' ');
}

static int format(Out *o, const char *f, va_list va) {
    for (; *f; f++) {
        int left = 0, zero = 0, plus = 0, space = 0, width = 0, prec = -1, longs = 0;
        if (*f != '%') { put(o, *f); continue; }
        f++;
        for (;; f++) {
            if (*f == '-') left = 1;
            else if (*f == '0') zero = 1;
            else if (*f == '+') plus = 1;
            else if (*f == ' ') space = 1;
            else if (*f == '#') ;
            else break;
        }
        if (*f == '*') { width = va_arg(va, int); f++; if (width < 0) { left = 1; width = -width; } }
        else while (isdigit((unsigned char)*f)) width = width * 10 + (*f++ - '0');
        if (*f == '.') {
            f++;
            prec = 0;
            if (*f == '*') { prec = va_arg(va, int); f++; }
            else while (isdigit((unsigned char)*f)) prec = prec * 10 + (*f++ - '0');
        }
        while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'j' || *f == 't' || *f == 'L') { if (*f == 'l' || *f == 'z' || *f == 'j' || *f == 't') longs++; f++; }
        switch (*f) {
        case 'd': case 'i': {
            long long v = longs ? va_arg(va, long long) : va_arg(va, int);
            put_int(o, v < 0 ? -(unsigned long long)v : (unsigned long long)v, 10, 0, v < 0, width, prec, left, zero && prec < 0, plus ? 1 : space ? 2 : 0);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            unsigned long long v = longs ? va_arg(va, unsigned long long) : va_arg(va, unsigned);
            put_int(o, v, *f == 'u' ? 10 : *f == 'o' ? 8 : 16, *f == 'X', 0, width, prec, left, zero, 0);
            break;
        }
        case 'p':
            put(o, '0'); put(o, 'x');
            put_int(o, (uintptr_t)va_arg(va, void *), 16, 0, 0, 0, -1, 0, 0, 0);
            break;
        case 'c': put(o, (char)va_arg(va, int)); break;
        case 's': {
            const char *s = va_arg(va, const char *);
            int n, i;
            if (!s) s = "(null)";
            n = (int)strlen(s);
            if (prec >= 0 && n > prec) n = prec;
            if (!left) for (i = n; i < width; i++) put(o, ' ');
            for (i = 0; i < n; i++) put(o, s[i]);
            if (left) for (i = n; i < width; i++) put(o, ' ');
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            put_float(o, va_arg(va, double), prec, width, left, zero, plus, space, *f);
            break;
        case '%': put(o, '%'); break;
        case 0: f--; break;
        default: put(o, '%'); put(o, *f); break;
        }
    }
    return (int)o->n;
}

int vsnprintf(char *s, size_t max, const char *f, va_list va) {
    Out o;
    memset(&o, 0, sizeof(o));
    o.dst = s;
    o.max = max;
    format(&o, f, va);
    if (max) s[o.n < max ? o.n : max - 1] = 0;
    return (int)o.n;
}
int vsprintf(char *s, const char *f, va_list va) { return vsnprintf(s, (size_t)-1 / 2, f, va); }
int snprintf(char *s, size_t m, const char *f, ...) {
    va_list va; int n;
    va_start(va, f); n = vsnprintf(s, m, f, va); va_end(va);
    return n;
}
int sprintf(char *s, const char *f, ...) {
    va_list va; int n;
    va_start(va, f); n = vsprintf(s, f, va); va_end(va);
    return n;
}
int vfprintf(FILE *d, const char *f, va_list va) {
    Out o;
    memset(&o, 0, sizeof(o));
    o.f = d;
    format(&o, f, va);
    if (o.bn) put_bytes(d, o.buf, o.bn);
    return (int)o.n;
}
int fprintf(FILE *d, const char *f, ...) {
    va_list va; int n;
    va_start(va, f); n = vfprintf(d, f, va); va_end(va);
    return n;
}
int vprintf(const char *f, va_list va) { return vfprintf(stdout, f, va); }
int printf(const char *f, ...) {
    va_list va; int n;
    va_start(va, f); n = vfprintf(stdout, f, va); va_end(va);
    return n;
}

/* sscanf: %d %u %x %f %lf %s %c -- enough for numbers and words */
/* sscanf: %d %i %u %x %f %g %e %s %c %[set] %[^set] %n, with field widths, 'l'/'ll'/'h'
   sizes and '*' (read but do not store), like the C standard. */
int sscanf(const char *s, const char *f, ...) {
    const char *start = s;
    va_list va;
    int n = 0;
    va_start(va, f);
    for (; *f; f++) {
        int longs = 0, skip = 0, width = 0;
        if (isspace((unsigned char)*f)) { while (isspace((unsigned char)*s)) s++; continue; }
        if (*f != '%') { if (*s != *f) break; s++; continue; }
        f++;
        if (*f == '%') { while (isspace((unsigned char)*s)) s++; if (*s != '%') break; s++; continue; }
        if (*f == '*') { skip = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'j') { if (*f == 'l' || *f == 'z' || *f == 'j') longs++; f++; }
        if (*f == 'n') { if (!skip) *va_arg(va, int *) = (int)(s - start); continue; }
        if (*f != 'c' && *f != '[') while (isspace((unsigned char)*s)) s++;
        if (!*s) { if (!n) n = -1; break; }             /* (the text ended before the first number: EOF) */
        if (*f == 'd' || *f == 'u' || *f == 'x' || *f == 'X' || *f == 'i') {
            char tmp[64], *e;
            const char *src = s;
            long long v;
            if (width > 0 && width < (int)sizeof(tmp)) { memcpy(tmp, s, (size_t)width); tmp[width] = 0; src = tmp; }
            v = (*f == 'u' || *f == 'x' || *f == 'X') ? (long long)strtoull(src, &e, (*f == 'u') ? 10 : 16)
                                                       : strtoll(src, &e, *f == 'i' ? 0 : 10);
            if (e == src) break;
            s += e - src;
            if (!skip) {
                if (longs) *va_arg(va, long long *) = v;
                else *va_arg(va, int *) = (int)v;
                n++;
            }
        } else if (*f == 'f' || *f == 'g' || *f == 'e') {
            char *e;
            double v = strtod(s, &e);
            if (e == s) break;
            s = e;
            if (!skip) {
                if (longs) *va_arg(va, double *) = v;
                else *va_arg(va, float *) = (float)v;
                n++;
            }
        } else if (*f == 's') {
            char *dst = skip ? 0 : va_arg(va, char *);
            int k = 0;
            while (*s && !isspace((unsigned char)*s) && (!width || k < width)) { if (dst) dst[k] = *s; k++; s++; }
            if (dst) { dst[k] = 0; n++; }
        } else if (*f == 'c') {
            char *dst = skip ? 0 : va_arg(va, char *);
            int k = 0, w = width ? width : 1;
            while (*s && k < w) { if (dst) dst[k] = *s; k++; s++; }
            if (k < w) break;
            if (dst) n++;
        } else if (*f == '[') {
            unsigned char set[256];
            int neg = 0, k = 0;
            char *dst;
            memset(set, 0, sizeof(set));
            f++;
            if (*f == '^') { neg = 1; f++; }
            if (*f == ']') { set[']'] = 1; f++; }
            while (*f && *f != ']') {
                if (f[1] == '-' && f[2] && f[2] != ']') { for (int c = (unsigned char)f[0]; c <= (unsigned char)f[2]; c++) set[c] = 1; f += 3; }
                else set[(unsigned char)*f++] = 1;
            }
            if (!*f) break;
            dst = skip ? 0 : va_arg(va, char *);
            while (*s && (set[(unsigned char)*s] != neg) && (!width || k < width)) { if (dst) dst[k] = *s; k++; s++; }
            if (!k) break;
            if (dst) { dst[k] = 0; n++; }
        } else break;
    }
    va_end(va);
    return n;
}

/* --- Files --------------------------------------------------------------- */
int fileno(FILE *d) { return d->fd; }
FILE *fopen(const char *p, const char *m) {
    int flags = O_RDONLY, fd;
    FILE *d;
    if (m[0] == 'w') flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (m[0] == 'a') flags = O_WRONLY | O_CREAT | O_APPEND;
    if (strchr(m, '+')) flags = (flags & ~3) | O_RDWR;
    fd = open(p, flags);
    if (fd < 0) return 0;
    d = calloc(1, sizeof(FILE));
    if (!d) { close(fd); return 0; }
    d->fd = fd;
    d->unget = -1;
    return d;
}
int fclose(FILE *d) {
    if (!d || d->fd < 3) return 0;
    close(d->fd);
    free(d);
    return 0;
}
size_t fread(void *p, size_t size, size_t n, FILE *d) {
    size_t total = size * n, got = 0;
    if (!total) return 0;
    if (d->unget >= 0) { *(char *)p = (char)d->unget; d->unget = -1; got = 1; }
    while (got < total && d->rpos < d->rlen) {             /* first what was read ahead */
        size_t k = d->rlen - d->rpos;
        if (k > total - got) k = total - got;
        memcpy((char *)p + got, d->rbuf + d->rpos, k);
        d->rpos += k;
        got += k;
    }
    while (got < total && total - got < sizeof(d->rbuf)) {  /* small reads: fill the read-ahead */
        ssize_t r = read(d->fd, d->rbuf, sizeof(d->rbuf));
        size_t k;
        if (r < 0) { d->error = 1; return got / size; }
        if (r == 0) { d->eof = 1; return got / size; }
        d->rpos = 0;
        d->rlen = (int)r;
        k = (size_t)r < total - got ? (size_t)r : total - got;
        memcpy((char *)p + got, d->rbuf, k);
        d->rpos = (int)k;
        got += k;
        if (d->fd == 0) break;                              /* stdin: give what came (a typed line), do not wait for more */
    }
    while (got < total) {
        ssize_t r = read(d->fd, (char *)p + got, total - got);
        if (r < 0) { d->error = 1; break; }
        if (r == 0) { d->eof = 1; break; }
        got += r;
    }
    return got / size;
}
size_t fwrite(const void *p, size_t size, size_t n, FILE *d) {
    ssize_t r = put_bytes(d, p, size * n);
    if (r < 0) { d->error = 1; return 0; }
    return size ? (size_t)r / size : 0;
}
int fgetc(FILE *d) {
    unsigned char c;
    return fread(&c, 1, 1, d) == 1 ? c : EOF;
}
int getc(FILE *d) { return fgetc(d); }
int getchar(void) { return fgetc(stdin); }
int ungetc(int c, FILE *d) { d->unget = c; d->eof = 0; return c; }
char *fgets(char *s, int n, FILE *d) {
    int i = 0, c = 0;
    while (i < n - 1 && (c = fgetc(d)) != EOF) {
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0 && c == EOF) return 0;
    s[i] = 0;
    return s;
}
int fputc(int c, FILE *d) { char b = (char)c; return fwrite(&b, 1, 1, d) == 1 ? c : EOF; }
int putc(int c, FILE *d) { return fputc(c, d); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char *s, FILE *d) { return fwrite(s, 1, strlen(s), d) ? 0 : EOF; }
int puts(const char *s) { fputs(s, stdout); return fputc('\n', stdout); }
int fseek(FILE *d, long o, int w) {
    if (w == SEEK_CUR) o -= d->rlen - d->rpos;             /* the read-ahead is not read yet */
    d->eof = 0; d->unget = -1; d->rpos = d->rlen = 0;
    return lseek(d->fd, o, w) < 0 ? -1 : 0;
}
long ftell(FILE *d) { return lseek(d->fd, 0, SEEK_CUR) - (d->rlen - d->rpos); }
void rewind(FILE *d) { fseek(d, 0, SEEK_SET); }
int feof(FILE *d) { return d->eof; }
int ferror(FILE *d) { return d->error; }
int fflush(FILE *d) { if (!d || d == stdout) so_flush(); return 0; }
void perror(const char *s) { fprintf(stderr, "%s: %s\n", s ? s : "", strerror(errno)); }
