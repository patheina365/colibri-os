/* Colibri's file reader -- PDF, part 2: what a page draws.

   A page is a list of orders ("move here", "line to there", "fill", "this text in
   that font"), with their numbers in front of them. run() goes through them; the
   painting itself is paint.c. Colours can come from many colour systems, be made by
   small functions, run from one to another, or be a pattern. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "pdf.h"

/* --- Functions: numbers in, numbers out ------------------------------------------------- */
#define MOST_IN 8
#define MOST_OUT 32
typedef struct Func Func;
struct Func {
    int type, in, out;
    float dom[2 * MOST_IN], ran[2 * MOST_OUT]; int has_range;
    int size[MOST_IN]; float enc[2 * MOST_IN], dec[2 * MOST_OUT], *samples;         /* 0: a table */
    float c0[MOST_OUT], c1[MOST_OUT], power;                                        /* 2: from c0 to c1 */
    Func **sub; int subs; float *bounds, *enc3;                                     /* 3: several in a row */
    Obj *prog; int progs;                                                           /* 4: a little program */
};

static float within(float v, float lo, float hi) { return v > lo ? v < hi ? v : hi : lo; }       /* (not a number: lo) */

static int program(Lex *l, Obj **out, int *n, int *cap, int depth) {      /* "{ ... }" -> a flat list; a block becomes a LIST */
    Obj o;
    while (depth < 20 && pdf_lex_obj(l, &o)) {
        if (o.t == O_WORD && !strcmp(o.v.s, "}")) return 1;
        if (o.t == O_WORD && !strcmp(o.v.s, "{")) {
            Obj *v = 0;
            int k = 0, c = 0, ok = program(l, &v, &k, &c, depth + 1);
            memset(&o, 0, sizeof(o));
            o.t = O_LIST;
            o.n = k;
            o.v.a = pdf_arena_get(l->a, (size_t)k * sizeof(Obj) + 1);
            if (o.v.a && k) memcpy(o.v.a, v, (size_t)k * sizeof(Obj)); else o.n = 0;
            free(v);
            if (!ok) return 0;
        }
        if (*n == *cap) { Obj *q = *cap > 100000 ? 0 : realloc(*out, (size_t)(*cap = *cap * 2 + 32) * sizeof(Obj)); if (!q) return 0; *out = q; }
        (*out)[(*n)++] = o;
    }
    return 0;
}

static Func *func_load(CPdf *p, const Obj *o, int depth) {
    Func *f;
    if ((o->t != O_DICT && o->t != O_STREAM) || depth > 8 || !(f = pdf_arena_get(&p->a, sizeof(Func)))) return 0;
    f->type = (int)pdf_num(pdf_key(p, o, "FunctionType"), -1);
    f->in = pdf_numbers(p, pdf_key(p, o, "Domain"), f->dom, 2 * MOST_IN) / 2;
    f->out = pdf_numbers(p, pdf_key(p, o, "Range"), f->ran, 2 * MOST_OUT) / 2;
    f->has_range = f->out > 0;
    if (!f->in) return 0;
    if (f->type == 0) {
        float s[MOST_IN];
        int bits = (int)pdf_num(pdf_key(p, o, "BitsPerSample"), 8);
        size_t n, all = (size_t)f->out, at = 0;
        unsigned char *d;
        if (pdf_numbers(p, pdf_key(p, o, "Size"), s, MOST_IN) < f->in || !f->out || bits < 1 || bits > 32) return 0;
        for (int i = 0; i < f->in; i++) { f->size[i] = (int)s[i]; if (f->size[i] < 1 || f->size[i] > 65536) return 0; all *= (size_t)f->size[i]; if (all > 20000000) return 0; f->enc[2 * i] = 0; f->enc[2 * i + 1] = (float)(f->size[i] - 1); }
        pdf_numbers(p, pdf_key(p, o, "Encode"), f->enc, 2 * f->in);
        memcpy(f->dec, f->ran, sizeof(f->dec));
        pdf_numbers(p, pdf_key(p, o, "Decode"), f->dec, 2 * f->out);
        d = pdf_data(p, o, &n, 0, 0);
        f->samples = pdf_arena_get(&p->a, all * sizeof(float));
        if (!d || !f->samples) { free(d); return 0; }
        for (size_t i = 0; i < all; i++, at += (size_t)bits) f->samples[i] = (float)((double)pdf_bits(d, n, at, bits) / (double)((1ull << bits) - 1));
        free(d);
    } else if (f->type == 2) {
        int a = pdf_numbers(p, pdf_key(p, o, "C0"), f->c0, MOST_OUT), b = pdf_numbers(p, pdf_key(p, o, "C1"), f->c1, MOST_OUT);
        if (!b) f->c1[0] = 1;
        f->power = (float)pdf_num(pdf_key(p, o, "N"), 1);
        f->out = a > b ? a : b ? b : 1;
    } else if (f->type == 3) {
        Obj *l = pdf_key(p, o, "Functions");
        if (l->t != O_LIST || l->n < 1 || l->n > 10000) return 0;
        f->subs = l->n;
        f->sub = pdf_arena_get(&p->a, (size_t)l->n * sizeof(Func *));
        f->bounds = pdf_arena_get(&p->a, (size_t)l->n * sizeof(float));
        f->enc3 = pdf_arena_get(&p->a, (size_t)l->n * 2 * sizeof(float));
        if (!f->sub || !f->bounds || !f->enc3) return 0;
        for (int i = 0; i < l->n; i++) if (!(f->sub[i] = func_load(p, pdf_at(p, l, i), depth + 1))) return 0;
        pdf_numbers(p, pdf_key(p, o, "Bounds"), f->bounds, l->n - 1);
        for (int i = 0; i < l->n; i++) f->enc3[2 * i + 1] = 1;
        pdf_numbers(p, pdf_key(p, o, "Encode"), f->enc3, 2 * l->n);
        f->out = f->sub[0]->out;
    } else if (f->type == 4) {
        size_t n;
        unsigned char *d = pdf_data(p, o, &n, 0, 0);
        Lex l = {0};
        Obj a, *v = 0;
        int cap = 0;
        if (!d || !f->out) { free(d); return 0; }
        l.d = d; l.n = n; l.a = &p->a;
        if (pdf_lex_obj(&l, &a)) program(&l, &v, &f->progs, &cap, 0);
        f->prog = pdf_arena_get(&p->a, (size_t)f->progs * sizeof(Obj) + 1);
        if (f->prog && f->progs) memcpy(f->prog, v, (size_t)f->progs * sizeof(Obj)); else f->progs = 0;
        free(v);
        free(d);
    } else return 0;
    return f;
}

static int calc(const Obj *p, int n, float *s, int k, int *steps) {        /* the little program; s: the stack, k numbers on it -> how many then */
#define WANT(x) if (k < (x)) return k
    for (int i = 0; i < n; i++) {
        const char *w = p[i].v.s;
        if (++*steps > 20000) return k;
        if (p[i].t == O_INT || p[i].t == O_REAL) { if (k < 100) s[k++] = (float)pdf_num(&p[i], 0); continue; }
        if (p[i].t == O_BOOL) { if (k < 100) s[k++] = (float)p[i].v.i; continue; }
        if (p[i].t == O_LIST) {
            int other = i + 1 < n && p[i + 1].t == O_LIST;
            const Obj *op = i + 1 + other < n ? &p[i + 1 + other] : 0;
            WANT(1);
            if (op && op->t == O_WORD && !strcmp(op->v.s, other ? "ifelse" : "if")) {
                int yes = s[--k] != 0;
                if (yes) k = calc(p[i].v.a, p[i].n, s, k, steps);
                else if (other) k = calc(p[i + 1].v.a, p[i + 1].n, s, k, steps);
            }
            i += 1 + other;
            continue;
        }
        if (p[i].t != O_WORD) continue;
#define TWO(name, r) if (!strcmp(w, name)) { float a, b; WANT(2); a = s[k - 2]; b = s[k - 1]; (void)a; (void)b; k--; s[k - 1] = (float)(r); continue; }
#define ONE(name, r) if (!strcmp(w, name)) { float a; WANT(1); a = s[k - 1]; s[k - 1] = (float)(r); continue; }
        TWO("add", a + b) TWO("sub", a - b) TWO("mul", a * b) TWO("div", b ? a / b : 0)
        TWO("idiv", (int)within(b, -1e9f, 1e9f) ? (int)within(a, -1e9f, 1e9f) / (int)within(b, -1e9f, 1e9f) : 0) TWO("mod", (int)within(b, -1e9f, 1e9f) ? (int)within(a, -1e9f, 1e9f) % (int)within(b, -1e9f, 1e9f) : 0)
        TWO("eq", a == b) TWO("ne", a != b) TWO("gt", a > b) TWO("ge", a >= b) TWO("lt", a < b) TWO("le", a <= b)
        TWO("and", (int)within(a, -1e9f, 1e9f) & (int)within(b, -1e9f, 1e9f)) TWO("or", (int)within(a, -1e9f, 1e9f) | (int)within(b, -1e9f, 1e9f)) TWO("xor", (int)within(a, -1e9f, 1e9f) ^ (int)within(b, -1e9f, 1e9f))
        TWO("exp", pow(a, b)) TWO("atan", a == 0 && b == 0 ? 0 : fmod(atan2(a, b) * 57.29577951 + 360, 360))
        TWO("bitshift", b >= 0 ? (int)((unsigned)(int)within(a, -1e9f, 1e9f) << ((int)within(b, 0, 31))) : (int)within(a, -1e9f, 1e9f) >> (int)within(-b, 0, 31))
        ONE("neg", -a) ONE("abs", fabsf(a)) ONE("sqrt", a > 0 ? sqrtf(a) : 0) ONE("sin", sin(a / 57.29577951)) ONE("cos", cos(a / 57.29577951))
        ONE("ln", a > 0 ? log(a) : 0) ONE("log", a > 0 ? log10(a) : 0) ONE("ceiling", ceilf(a)) ONE("floor", floorf(a)) ONE("round", floorf(a + 0.5f))
        ONE("truncate", a < 0 ? ceilf(a) : floorf(a)) ONE("cvi", a < 0 ? ceilf(a) : floorf(a)) ONE("cvr", a) ONE("not", a == 0 || a == 1 ? !(int)a : (float)~(int)within(a, -1e9f, 1e9f))
        if (!strcmp(w, "pop")) { WANT(1); k--; }
        else if (!strcmp(w, "dup")) { WANT(1); if (k < 100) { s[k] = s[k - 1]; k++; } }
        else if (!strcmp(w, "exch")) { float t; WANT(2); t = s[k - 1]; s[k - 1] = s[k - 2]; s[k - 2] = t; }
        else if (!strcmp(w, "copy")) { int c; WANT(1); c = (int)within(s[--k], 0, 100); if (c <= k && k + c <= 100) { memcpy(s + k, s + k - c, (size_t)c * sizeof(float)); k += c; } }
        else if (!strcmp(w, "index")) { int c; WANT(1); c = (int)within(s[k - 1], 0, 100); s[k - 1] = c < k - 1 ? s[k - 2 - c] : 0; }
        else if (!strcmp(w, "roll")) {
            int j, c;
            float t[100];
            WANT(2);
            j = (int)within(s[k - 1], -1000, 1000); c = (int)within(s[k - 2], 0, 100);
            k -= 2;
            if (c > 0 && c <= k) { j = (j % c + c) % c; for (int q = 0; q < c; q++) t[(q + j) % c] = s[k - c + q]; memcpy(s + k - c, t, (size_t)c * sizeof(float)); }
        }
    }
    return k;
}

static void func_run(const Func *f, const float *in, float *out) {
    float x[MOST_IN], y[MOST_OUT] = {0};
    for (int i = 0; i < f->in; i++) x[i] = within(in[i], f->dom[2 * i], f->dom[2 * i + 1]);
    if (f->type == 0) {
        int lo[MOST_IN], n = 1 << f->in;
        float part[MOST_IN];
        for (int i = 0; i < f->in; i++) {
            float d = f->dom[2 * i + 1] - f->dom[2 * i], e = d ? f->enc[2 * i] + (x[i] - f->dom[2 * i]) * (f->enc[2 * i + 1] - f->enc[2 * i]) / d : f->enc[2 * i];
            e = within(e, 0, (float)(f->size[i] - 1));
            lo[i] = (int)e;
            part[i] = e - lo[i];
        }
        for (int c = 0; c < n; c++) {
            float w = 1;
            size_t at = 0, step = 1;
            for (int i = 0; i < f->in; i++) {
                int up = c >> i & 1, k = lo[i] + up;
                w *= up ? part[i] : 1 - part[i];
                if (k >= f->size[i]) k = f->size[i] - 1;
                at += (size_t)k * step;
                step *= (size_t)f->size[i];
            }
            if (w) for (int j = 0; j < f->out; j++) y[j] += w * f->samples[at * (size_t)f->out + (size_t)j];
        }
        for (int j = 0; j < f->out; j++) y[j] = f->dec[2 * j] + y[j] * (f->dec[2 * j + 1] - f->dec[2 * j]);
    } else if (f->type == 2) {
        float t = f->power == 1 ? x[0] : x[0] > 0 ? powf(x[0], f->power) : f->power > 0 ? 0 : 1;
        for (int j = 0; j < f->out; j++) y[j] = f->c0[j] + t * (f->c1[j] - f->c0[j]);
    } else if (f->type == 3) {
        int k = 0;
        float a, b, v;
        while (k < f->subs - 1 && x[0] >= f->bounds[k]) k++;
        a = k ? f->bounds[k - 1] : f->dom[0];
        b = k < f->subs - 1 ? f->bounds[k] : f->dom[1];
        v = b > a ? f->enc3[2 * k] + (x[0] - a) * (f->enc3[2 * k + 1] - f->enc3[2 * k]) / (b - a) : f->enc3[2 * k];
        func_run(f->sub[k], &v, y);
    } else if (f->type == 4) {
        float s[104];
        int k = f->in, steps = 0;
        memcpy(s, x, (size_t)k * sizeof(float));
        k = calc(f->prog, f->progs, s, k, &steps);
        for (int j = 0; j < f->out; j++) y[j] = k - f->out + j >= 0 ? s[k - f->out + j] : 0;
    }
    for (int j = 0; j < f->out; j++) out[j] = f->has_range ? within(y[j], f->ran[2 * j], f->ran[2 * j + 1]) : y[j];
}

/* --- Colours ------------------------------------------------------------------------------- */
enum { CS_GRAY, CS_RGB, CS_CMYK, CS_LAB, CS_INDEXED, CS_TINT, CS_PATTERN };
typedef struct Cs Cs;
struct Cs { int kind, n; Cs *base; unsigned char *table; int most, table_n; Func *tint; float range[8], white[3]; };
static Cs cs_gray = {CS_GRAY, 1}, cs_rgb = {CS_RGB, 3}, cs_cmyk = {CS_CMYK, 4}, cs_pattern = {CS_PATTERN, 0};

static Cs *cs_load(CPdf *p, const Obj *o, const Obj *res, int depth) {
    Cs *c;
    Obj *k;
    const char *w;
    if (depth > 8) return &cs_gray;
    if (o->t == O_NAME) {
        w = o->v.s;
        if (!strcmp(w, "DeviceGray") || !strcmp(w, "G") || !strcmp(w, "CalGray")) return &cs_gray;
        if (!strcmp(w, "DeviceRGB") || !strcmp(w, "RGB") || !strcmp(w, "CalRGB")) return &cs_rgb;
        if (!strcmp(w, "DeviceCMYK") || !strcmp(w, "CMYK")) return &cs_cmyk;
        if (!strcmp(w, "Pattern")) return &cs_pattern;
        k = res ? pdf_key(p, pdf_key(p, res, "ColorSpace"), w) : 0;
        return k && k->t != O_NULL && !(k->t == O_NAME && !strcmp(k->v.s, w)) ? cs_load(p, k, res, depth + 1) : &cs_gray;
    }
    if (o->t != O_LIST || !o->n) return &cs_gray;
    k = pdf_at(p, o, 0);
    w = k->t == O_NAME ? k->v.s : "";
    if (o->n == 1) return cs_load(p, k, res, depth + 1);
    if (!strcmp(w, "CalGray")) return &cs_gray;
    if (!strcmp(w, "CalRGB")) return &cs_rgb;
    if (!strcmp(w, "ICCBased")) {
        Obj *s = pdf_at(p, o, 1), *alt = pdf_key(p, s, "Alternate");
        int n = (int)pdf_num(pdf_key(p, s, "N"), 0);
        if (n == 3 && alt->t == O_LIST) { Cs *a = cs_load(p, alt, res, depth + 1); if (a->kind == CS_LAB) return a; }
        return n == 1 ? &cs_gray : n == 4 ? &cs_cmyk : &cs_rgb;
    }
    if (!(c = pdf_arena_get(&p->a, sizeof(Cs)))) return &cs_gray;
    if (!strcmp(w, "Lab")) {
        Obj *d = pdf_at(p, o, 1);
        c->kind = CS_LAB;
        c->n = 3;
        c->white[0] = 0.9505f; c->white[1] = 1; c->white[2] = 1.089f;
        c->range[0] = c->range[2] = -100; c->range[1] = c->range[3] = 100;
        pdf_numbers(p, pdf_key(p, d, "WhitePoint"), c->white, 3);
        pdf_numbers(p, pdf_key(p, d, "Range"), c->range, 4);
        return c;
    }
    if (!strcmp(w, "Indexed") || !strcmp(w, "I")) {
        Obj *t = pdf_at(p, o, 3);
        c->kind = CS_INDEXED;
        c->n = 1;
        c->base = cs_load(p, pdf_at(p, o, 1), res, depth + 1);
        c->most = (int)within((float)pdf_num(pdf_at(p, o, 2), 0), 0, 255);
        if (t->t == O_TEXT) { c->table = (unsigned char *)t->v.s; c->table_n = t->n; }
        else if (t->t == O_STREAM) {
            size_t n;
            unsigned char *d = pdf_data(p, t, &n, 0, 0);
            if (d && (c->table = pdf_arena_get(&p->a, n + 1))) { memcpy(c->table, d, n); c->table_n = (int)n; }
            free(d);
        }
        return c->base->kind == CS_INDEXED || c->base->kind == CS_PATTERN ? &cs_gray : c;
    }
    if (!strcmp(w, "Separation") || !strcmp(w, "DeviceN")) {
        Obj *names = pdf_at(p, o, 1);
        c->kind = CS_TINT;
        c->n = names->t == O_LIST ? names->n : 1;
        c->base = cs_load(p, pdf_at(p, o, 2), res, depth + 1);
        c->tint = func_load(p, pdf_at(p, o, 3), 0);
        if (c->n < 1 || c->n > MOST_OUT || !c->tint || c->tint->in != c->n || c->tint->out < c->base->n || c->base->kind == CS_PATTERN || c->base->kind == CS_INDEXED) return &cs_gray;
        return c;
    }
    if (!strcmp(w, "Pattern")) { c->kind = CS_PATTERN; c->base = cs_load(p, pdf_at(p, o, 1), res, depth + 1); c->n = c->base->n; return c; }
    return cs_load(p, k, res, depth + 1);
}

static int byte_(float v) { return (int)(within(v, 0, 1) * 255 + 0.5f); }
static float gamma_(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - 0.055f; }
static uint32_t cs_color(const Cs *c, const float *v) {
    switch (c->kind) {
    case CS_GRAY: { int g = byte_(v[0]); return C_RGB(g, g, g); }
    case CS_RGB: return C_RGB(byte_(v[0]), byte_(v[1]), byte_(v[2]));
    case CS_CMYK: {                                         /* (real ink is duller than light: a little of that) */
        float k = 1 - within(v[3], 0, 1), a = within(v[0], 0, 1), b = within(v[1], 0, 1), y = within(v[2], 0, 1);
        return C_RGB(byte_(k * (1 - a) + 0.08f * a * k * (1 - b)), byte_(k * (1 - 0.35f * a) * (1 - b) ), byte_(k * (1 - 0.05f * a) * (1 - 0.4f * b) * (1 - y)));
    }
    case CS_LAB: {
        float l = (v[0] + 16) / 116, m = l + v[1] / 500, n = l - v[2] / 200, x, y, z;
#define G(t) ((t) >= 6.0f / 29 ? (t) * (t) * (t) : 108.0f / 841 * ((t) - 4.0f / 29))
        x = c->white[0] * G(m); y = c->white[1] * G(l); z = c->white[2] * G(n);
        return C_RGB(byte_(gamma_(3.2406f * x - 1.5372f * y - 0.4986f * z)), byte_(gamma_(-0.9689f * x + 1.8758f * y + 0.0415f * z)), byte_(gamma_(0.0557f * x - 0.2040f * y + 1.0570f * z)));
    }
    case CS_INDEXED: {
        int i = (int)within(v[0], 0, (float)c->most), n = c->base->n;
        float w[MOST_OUT] = {0};
        for (int k = 0; k < n && k < MOST_OUT; k++) {
            float q = i * n + k < c->table_n ? c->table[i * n + k] / 255.0f : 0;
            w[k] = c->base->kind == CS_LAB ? k ? c->base->range[2 * k - 2] + q * (c->base->range[2 * k - 1] - c->base->range[2 * k - 2]) : q * 100 : q;
        }
        return cs_color(c->base, w);
    }
    case CS_TINT: { float w[MOST_OUT]; func_run(c->tint, v, w); return cs_color(c->base, w); }
    }
    return C_RGB(0, 0, 0);
}
static void cs_first(const Cs *c, float *v) {               /* the colour that counts right after choosing a system */
    for (int i = 0; i < MOST_OUT; i++) v[i] = c->kind == CS_TINT ? 1 : 0;
    if (c->kind == CS_CMYK) v[3] = 1;
}

/* --- Pictures ---------------------------------------------------------------------------------- */
typedef struct Pic Pic;
struct Pic { Pic *next; const Obj *obj; CPicture pic; size_t bytes; int stencil; };
void pdf_pics_free(CPdf *p) { while (p->pics) { Pic *q = p->pics; p->pics = q->next; c_picture_free(&q->pic); free(q); } p->pics_bytes = 0; }

static Obj *either(CPdf *p, const Obj *o, const char *a, const char *b) { Obj *r = pdf_key(p, o, a); return r->t == O_NULL ? pdf_key(p, o, b) : r; }

/* d: packed rows -> value number i of a row */
static unsigned sample(const unsigned char *row, size_t n, size_t i, int bits) {
    if (bits == 8) return i < n ? row[i] : 0;               /* (the usual one, quick) */
    if (bits == 16) return 2 * i < n ? row[2 * i] : 0;      /* (the upper half is enough) */
    return (unsigned)pdf_bits(row, n, i * (size_t)bits, bits);
}

static uint32_t *picture_read(CPdf *p, const Obj *o, const Obj *res, int gray, int *pw, int *ph, int *stencil, int depth);

static uint32_t *picture_alpha(CPdf *p, const Obj *o, uint32_t *px, int *pw, int *ph, int depth) {      /* its see-through part comes as a second picture */
    Obj *soft = pdf_key(p, o, "SMask"), *hard = pdf_key(p, o, "Mask");
    int w, h, st = 0, W = *pw, H = *ph;
    uint32_t *m;
    if (soft->t != O_STREAM && hard->t != O_STREAM) return px;
    m = picture_read(p, soft->t == O_STREAM ? soft : hard, 0, soft->t == O_STREAM, &w, &h, &st, depth + 1);
    if (!m) return px;
    if ((w > W || h > H) && (long)(w > W ? w : W) * (h > H ? h : H) <= 16000000) {      /* the finer one decides */
        int nw = w > W ? w : W, nh = h > H ? h : H;
        uint32_t *q = malloc((size_t)nw * nh * 4);
        if (q) {
            for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) q[(size_t)y * nw + x] = px[(size_t)((long)y * H / nh) * W + (long)x * W / nw];
            free(px);
            px = q;
            *pw = W = nw; *ph = H = nh;
        }
    }
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        uint32_t v = m[(size_t)((long)y * h / H) * w + (long)x * w / W], a = st ? v >> 24 : v & 255;
        px[(size_t)y * W + x] = (px[(size_t)y * W + x] & 0xFFFFFF) | a << 24;
    }
    free(m);
    return px;
}

/* gray = 1: the brightness is wanted (a soft mask); stencil: 1 = only its alpha counts */
static uint32_t *picture_read(CPdf *p, const Obj *o, const Obj *res, int gray, int *pw, int *ph, int *stencil, int depth) {
    long w = (long)pdf_num(either(p, o, "Width", "W"), 0), h = (long)pdf_num(either(p, o, "Height", "H"), 0);
    int bits = (int)pdf_num(either(p, o, "BitsPerComponent", "BPC"), 8), n, inverted;
    Obj *mask = either(p, o, "ImageMask", "IM"), *cs_o = either(p, o, "ColorSpace", "CS"), *dec = either(p, o, "Decode", "D"), *how = 0, *key = pdf_key(p, o, "Mask");
    const char *last = 0;
    size_t len, row;
    unsigned char *d;
    uint32_t *px = 0, table[256];
    float dv[2 * MOST_OUT], hide[2 * MOST_OUT];
    int decs, hides;
    Cs *cs;
    *stencil = mask->t == O_BOOL && mask->v.i;
    if (depth > 3 || w < 1 || h < 1 || w > 60000 || h > 60000 || w * h > 120000000) return 0;
    d = pdf_data(p, o, &len, &last, &how);
    if (!d) return 0;
    decs = pdf_numbers(p, dec, dv, 2 * MOST_OUT) / 2;
    cs = cs_o->t == O_NULL ? &cs_gray : cs_load(p, cs_o, res, 0);
    if (last && (!strcmp(last, "DCTDecode") || !strcmp(last, "DCT"))) {
        int jw, jh, a;
        px = picture_decode(d, len, &jw, &jh, &a);
        free(d);
        if (!px) { pdf_note(p, "A picture in this file is damaged."); return 0; }
        if ((cs->kind == CS_TINT || cs->kind == CS_INDEXED) && cs->n == 1) {
            for (int i = 0; i < 256; i++) { float v = cs->kind == CS_INDEXED ? (float)i : decs ? dv[0] + i / 255.0f * (dv[1] - dv[0]) : i / 255.0f; table[i] = cs_color(cs, &v); }
            for (size_t i = 0; i < (size_t)jw * jh; i++) px[i] = table[px[i] & 255];
        } else if (decs && dv[0] > dv[1] && cs->kind != CS_CMYK) for (size_t i = 0; i < (size_t)jw * jh; i++) px[i] ^= 0xFFFFFF;
        *pw = jw; *ph = jh;
        return gray ? px : picture_alpha(p, o, px, pw, ph, depth);
    }
    if (last && (!strcmp(last, "CCITTFaxDecode") || !strcmp(last, "CCF"))) {
        int columns = (int)pdf_num(pdf_key(p, how, "Columns"), 1728);
        Obj *b1 = pdf_key(p, how, "BlackIs1"), *al = pdf_key(p, how, "EncodedByteAlign");
        unsigned char *q = columns > 0 && columns <= 60000 ? fax_unpack(d, len, (int)pdf_num(pdf_key(p, how, "K"), 0), columns, (int)h, al->t == O_BOOL && al->v.i, b1->t == O_BOOL && b1->v.i, &len) : 0;
        free(d);
        d = q;
        bits = 1;
        last = 0;
        if (!d) return 0;
    }
    if (last) {
        pdf_note(p, strstr(last, "JPX") ? "Some pictures are packed as JPEG 2000, which Colibri cannot read yet." : strstr(last, "JBIG2") ? "Some pictures are packed as JBIG2, which Colibri cannot read yet." : "Some pictures are packed in a way Colibri does not know.");
        free(d);
        if (*stencil || gray) return 0;
        *pw = *ph = 1;
        px = malloc(4);
        if (px) px[0] = 0xFFE4E6EC;
        return px;
    }
    if (*stencil) { cs = &cs_gray; bits = 1; }
    n = cs->n;
    if (n < 1 || (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16)) { free(d); return 0; }
    row = ((size_t)w * (size_t)n * (size_t)bits + 7) / 8;
    px = malloc((size_t)w * (size_t)h * 4);
    if (!px) { free(d); return 0; }
    inverted = decs && dv[0] > dv[1];
    hides = key->t == O_LIST ? pdf_numbers(p, key, hide, 2 * MOST_OUT) / 2 : 0;
    if (hides < n) hides = 0;
    if (decs < n) {                                         /* what the numbers mean, when the file does not say */
        for (int k = 0; k < n; k++) { dv[2 * k] = 0; dv[2 * k + 1] = cs->kind == CS_INDEXED ? (float)((1 << (bits > 8 ? 8 : bits)) - 1) : 1; }
        if (cs->kind == CS_LAB) { dv[1] = 100; for (int k = 0; k < 4; k++) dv[2 + k] = cs->range[k]; }
    }
    {
        int steps = bits >= 8 ? 255 : (1 << bits) - 1;
        if (n == 1) for (int i = 0; i <= steps; i++) { float v = dv[0] + (float)i * (dv[1] - dv[0]) / (float)steps; table[i] = cs_color(cs, &v); }
        for (long y = 0; y < h; y++) {
            const unsigned char *r = (size_t)y * row < len ? d + (size_t)y * row : 0;
            size_t have = r ? len - (size_t)y * row : 0;
            uint32_t *q = px + (size_t)y * (size_t)w;
            uint32_t was_c = 0;
            unsigned was[4] = {~0u, 0, 0, 0};
            if (have > row) have = row;
            for (long x = 0; x < w; x++) {
                if (*stencil) { q[x] = r && (sample(r, have, (size_t)x, 1) != 0) == inverted ? 0xFF000000u : 0; continue; }
                if (!r) { q[x] = 0xFFFFFFFF; continue; }
                if (n == 1) {
                    unsigned s = sample(r, have, (size_t)x, bits);
                    q[x] = table[s];
                    if (hides && s >= hide[0] && s <= hide[1]) q[x] = 0;
                } else if (cs->kind == CS_RGB && bits == 8 && decs < n && !hides) q[x] = (size_t)x * 3 + 2 < have ? C_RGB(r[3 * x], r[3 * x + 1], r[3 * x + 2]) : 0xFFFFFFFF;
                else {
                    float v[MOST_OUT];
                    unsigned s[MOST_OUT];
                    int hidden = hides != 0;
                    for (int k = 0; k < n; k++) { s[k] = sample(r, have, (size_t)x * (size_t)n + (size_t)k, bits); if (hides && (s[k] < hide[2 * k] || s[k] > hide[2 * k + 1])) hidden = 0; }
                    if (hidden) { q[x] = 0; continue; }
                    if (n <= 4 && !memcmp(s, was, (size_t)n * sizeof(unsigned))) { q[x] = was_c; continue; }        /* (neighbours are often alike) */
                    for (int k = 0; k < n; k++) v[k] = dv[2 * k] + (float)s[k] * (dv[2 * k + 1] - dv[2 * k]) / (float)steps;
                    was_c = q[x] = cs_color(cs, v);
                    if (n <= 4) memcpy(was, s, (size_t)n * sizeof(unsigned));
                }
            }
        }
    }
    free(d);
    *pw = (int)w; *ph = (int)h;
    return gray || *stencil ? px : picture_alpha(p, o, px, pw, ph, depth);
}

static Pic *pic_load(CPdf *p, const Obj *o, const Obj *res) {
    Pic *q, **at;
    int w = 0, h = 0, st = 0;
    uint32_t *px;
    for (at = &p->pics; (q = *at); at = &q->next) if (q->obj == o) { *at = q->next; q->next = p->pics; p->pics = q; return q; }       /* used last = first */
    px = picture_read(p, o, res, 0, &w, &h, &st, 0);
    if (!px || !(q = calloc(1, sizeof(*q)))) { free(px); return 0; }
    c_picture_make(&q->pic, px, w, h);
    q->obj = o;
    q->stencil = st;
    q->bytes = (size_t)w * (size_t)h * 16 / 3;
    q->next = p->pics;
    p->pics = q;
    p->pics_bytes += q->bytes;
    while (p->pics_bytes > ((size_t)200 << 20) && p->pics->next) {                  /* too many: the one that was not used for the longest time goes */
        for (at = &p->pics; (*at)->next; at = &(*at)->next) ;
        p->pics_bytes -= (*at)->bytes;
        c_picture_free(&(*at)->pic);
        free(*at);
        *at = 0;
    }
    return q;
}

/* --- The state of drawing ------------------------------------------------------------------------ */
typedef struct { int refs; CWindow c; } Soft;               /* a soft mask: how much shows through, in a canvas as big as the window */
static void soft_drop(Soft *s) { if (s && !--s->refs) { free(s->c.pixels); free(s); } }

typedef struct {
    CMatrix m;                          /* the page's units -> pixels */
    CPaint clip, with_soft;
    Soft *soft;
    int soft_ready;
    Cs *cs[2];                          /* 0: filling, 1: lines */
    float v[2][MOST_OUT];
    Obj *pattern[2];
    uint32_t color[2];
    float alpha[2];
    int blend;
    CStroke pen;
    Font *font;
    float size, char_space, word_space, squeeze, leading, rise;
    int mode;
} State;

typedef struct {
    CPdf *p;
    CWindow *win;
    State *s;
    int n, cap;                         /* states kept by "q" */
    CPath path;
    int clip;                           /* 1, 2: the next path also cuts (2: even-odd) */
    CMatrix tm, tl;                     /* where the next letter goes, and where the line started */
    CMatrix base;                       /* the page's own matrix: patterns hang on it */
    CPath letters;                      /* letters that will cut (text mode 4 to 7) */
    int depth, groups, plain;           /* plain: a pattern or letter without own colours */
    int off, marks; unsigned char mark_off[64];     /* inside a layer that is switched off */
    long orders;
    CPdfText *text; int text_cap;       /* not painting, only collecting the letters */
} Draw;

static void run(Draw *d, const unsigned char *data, size_t n, Obj *res);

static void state_drop(State *s) { c_paint_end(&s->clip); c_paint_end(&s->with_soft); soft_drop(s->soft); }
static int push(Draw *d) {
    State *s;
    if (d->n + 1 >= 500) return 0;
    if (d->n + 1 == d->cap) {
        State *q = realloc(d->s, (size_t)(d->cap * 2) * sizeof(State));
        if (!q) return 0;
        d->s = q;
        d->cap *= 2;
    }
    s = &d->s[d->n + 1];
    *s = d->s[d->n];
    c_paint_keep(&s->clip, &d->s[d->n].clip);
    memset(&s->with_soft, 0, sizeof(s->with_soft));
    s->soft_ready = 0;
    if (s->soft) s->soft->refs++;
    d->n++;
    return 1;
}
static void pop(Draw *d) { if (d->n > 0) state_drop(&d->s[d->n--]); }

static const CPaint *painter(Draw *d, int which) {          /* ready to paint: clip, soft mask, see-through, blending */
    State *s = &d->s[d->n];
    CPaint *p = &s->clip;
    if (s->soft) {
        if (!s->soft_ready) { c_paint_end(&s->with_soft); c_paint_keep(&s->with_soft, &s->clip); c_paint_clip_alpha(&s->with_soft, &s->soft->c); s->soft_ready = 1; }
        p = &s->with_soft;
    }
    p->opacity = (int)(within(s->alpha[which], 0, 1) * 255 + 0.5f);
    p->blend = s->blend;
    return p;
}

static int canvas_like(CWindow *c, const CWindow *w, uint32_t color) {
    *c = *w;
    c->pixels = malloc((size_t)w->pw * w->ph * 4);
    if (!c->pixels) return 0;
    if (!color) memset(c->pixels, 0, (size_t)w->pw * w->ph * 4);
    else for (size_t i = 0; i < (size_t)w->pw * w->ph; i++) c->pixels[i] = color;
    return 1;
}
static void canvas_shade(void *who, int x, int y, int n, uint32_t *out) { const CWindow *c = who; memcpy(out, c->pixels + (size_t)y * c->pw + x, (size_t)n * 4); }
static void fill_clip(const CPaint *p, CShade shade, void *who, CColor color) {      /* everything that the clip lets through */
    CPath box = {0};
    c_path_rect(&box, (float)p->x0, (float)p->y0, (float)(p->x1 - p->x0), (float)(p->y1 - p->y0));
    c_paint_fill_with(p, &box, c_matrix_none, 0, color, shade, who);
    c_path_free(&box);
}

/* --- Colour runs ------------------------------------------------------------------------------------ */
typedef struct {
    int type;
    CMatrix back;
    float c[6], t0, t1, dom[4];
    int before, after;
    uint32_t table[1025], ground;        /* ground: outside (0 = nothing) */
    Func *f[MOST_OUT]; int fs; Cs *cs;
    CWindow mesh;
} Run;

static uint32_t run_color(const Run *r, const float *in) {
    float v[MOST_OUT] = {0};
    if (r->fs > 1) for (int i = 0; i < r->fs; i++) { float o[MOST_OUT]; func_run(r->f[i], in, o); v[i] = o[0]; }
    else if (r->fs) func_run(r->f[0], in, v);
    else v[0] = in[0];
    return cs_color(r->cs, v);
}

static void run_shade(void *who, int x0, int y0, int n, uint32_t *out) {
    const Run *r = who;
    for (int i = 0; i < n; i++) {
        float x, y, t;
        c_matrix_point(r->back, x0 + i + 0.5f, y0 + 0.5f, &x, &y);
        if (r->type == 1) {
            float v[2] = {x, y};
            out[i] = x < r->dom[0] || x > r->dom[1] || y < r->dom[2] || y > r->dom[3] ? r->ground : run_color(r, v);
            continue;
        }
        if (r->type == 2) {
            float dx = r->c[2] - r->c[0], dy = r->c[3] - r->c[1], l = dx * dx + dy * dy;
            t = l > 0 ? ((x - r->c[0]) * dx + (y - r->c[1]) * dy) / l : 0;
            if ((t < 0 && !r->before) || (t > 1 && !r->after)) { out[i] = r->ground; continue; }
        } else {                                            /* circles from (c0 c1, radius c2) to (c3 c4, radius c5): the biggest t whose circle goes through here */
            float dx = r->c[3] - r->c[0], dy = r->c[4] - r->c[1], dr = r->c[5] - r->c[2], px = x - r->c[0], py = y - r->c[1];
            float a = dx * dx + dy * dy - dr * dr, b = px * dx + py * dy + r->c[2] * dr, c = px * px + py * py - r->c[2] * r->c[2], s[2];
            int k = 0, ok = 0;
            if (fabsf(a) < 1e-6f) { if (fabsf(b) < 1e-9f) { out[i] = r->ground; continue; } s[k++] = c / (2 * b); }
            else {
                float q = b * b - a * c;
                if (q < 0) { out[i] = r->ground; continue; }
                q = sqrtf(q);
                s[0] = (b + q) / a; s[1] = (b - q) / a;
                if (s[0] < s[1]) { float z = s[0]; s[0] = s[1]; s[1] = z; }
                k = 2;
            }
            t = 0;
            for (int j = 0; j < k && !ok; j++) { t = s[j]; ok = r->c[2] + t * dr >= 0 && (t >= 0 || r->before) && (t <= 1 || r->after); }
            if (!ok) { out[i] = r->ground; continue; }
        }
        out[i] = r->table[(int)(within(t, 0, 1) * 1024)];
    }
}

static void triangle(CWindow *c, const float *x, const float *y, const float col[3][4]) {      /* colours run between its corners; whole pixels */
    float lo = y[0], hi = y[0], area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (!(fabsf(area) > 1e-9f)) return;
    for (int i = 1; i < 3; i++) { if (y[i] < lo) lo = y[i]; if (y[i] > hi) hi = y[i]; }
    for (int Y = (int)within(floorf(lo), 0, (float)c->ph); Y < c->ph && Y <= hi; Y++) {
        float a = 1e9f, b = -1e9f, yy = Y + 0.5f;
        yy = yy < lo ? lo : yy > hi ? hi : yy;
        for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            float q;
            if ((y[i] < yy && y[j] < yy) || (y[i] > yy && y[j] > yy)) continue;
            if (y[i] == y[j]) { if (x[i] < a) a = x[i]; if (x[i] > b) b = x[i]; continue; }
            q = x[i] + (yy - y[i]) * (x[j] - x[i]) / (y[j] - y[i]);
            if (q < a) a = q;
            if (q > b) b = q;
        }
        for (int X = (int)within(floorf(a), 0, (float)c->pw); X < c->pw && X <= b; X++) {
            float px = X + 0.5f, u = ((x[1] - px) * (y[2] - yy) - (x[2] - px) * (y[1] - yy)) / area, v = ((x[2] - px) * (y[0] - yy) - (x[0] - px) * (y[2] - yy)) / area, w;
            uint32_t o = 0xFF000000u;
            u = within(u, 0, 1); v = within(v, 0, 1); w = within(1 - u - v, 0, 1);
            for (int k = 0; k < 3; k++) o |= (uint32_t)byte_((u * col[0][k] + v * col[1][k] + w * col[2][k]) / (u + v + w)) << (16 - 8 * k);
            c->pixels[(size_t)Y * c->pw + X] = o;
        }
    }
}

typedef struct { const unsigned char *d; size_t n, at; } Bits;
static double bits_get(Bits *b, int n) { double v = (double)pdf_bits(b->d, b->n, b->at, n); b->at += (size_t)n; return v; }

static void mesh(CPdf *p, Run *r, const Obj *sh, CMatrix m) {
    int bc = (int)pdf_num(pdf_key(p, sh, "BitsPerCoordinate"), 0), bv = (int)pdf_num(pdf_key(p, sh, "BitsPerComponent"), 0), bf = (int)pdf_num(pdf_key(p, sh, "BitsPerFlag"), 0);
    int per = (int)pdf_num(pdf_key(p, sh, "VerticesPerRow"), 0), nc = r->fs ? 1 : r->cs->n;
    float dec[4 + 2 * MOST_OUT];
    size_t n;
    unsigned char *data;
    Bits b;
    long count = 0;
    if (bc < 1 || bc > 32 || bv < 1 || bv > 16 || nc < 1 || nc > MOST_OUT || pdf_numbers(p, pdf_key(p, sh, "Decode"), dec, 4 + 2 * MOST_OUT) < 4 + 2 * nc) return;
    if (!(data = pdf_data(p, sh, &n, 0, 0))) return;
    b = (Bits){data, n, 0};
#define POINT(px, py) do { double a_ = bits_get(&b, bc) / (pow(2, bc) - 1), b_ = bits_get(&b, bc) / (pow(2, bc) - 1); c_matrix_point(m, (float)(dec[0] + a_ * (dec[1] - dec[0])), (float)(dec[2] + b_ * (dec[3] - dec[2])), &(px), &(py)); } while (0)
#define COLOR(co) do { float v_[MOST_OUT]; uint32_t q_; for (int k_ = 0; k_ < nc; k_++) v_[k_] = (float)(dec[4 + 2 * k_] + bits_get(&b, bv) / (pow(2, bv) - 1) * (dec[5 + 2 * k_] - dec[4 + 2 * k_])); \
        q_ = r->fs ? run_color(r, v_) : cs_color(r->cs, v_); (co)[0] = (q_ >> 16 & 255) / 255.0f; (co)[1] = (q_ >> 8 & 255) / 255.0f; (co)[2] = (q_ & 255) / 255.0f; } while (0)
    if (r->type == 4) {
        float x[3], y[3], c[3][4];
        int have = 0;
        while (b.at / 8 < n && count++ < 500000) {
            int f = (int)bits_get(&b, bf) & 3;
            float nx, ny, co[4];
            POINT(nx, ny);
            COLOR(co);
            b.at = (b.at + 7) / 8 * 8;
            if (have < 3 || f == 0) { if (have >= 3) have = 0; x[have] = nx; y[have] = ny; memcpy(c[have++], co, sizeof(co)); if (have < 3) continue; }
            else { if (f == 1) { x[0] = x[1]; y[0] = y[1]; memcpy(c[0], c[1], sizeof(co)); } x[1] = x[2]; y[1] = y[2]; memcpy(c[1], c[2], sizeof(co)); x[2] = nx; y[2] = ny; memcpy(c[2], co, sizeof(co)); }
            triangle(&r->mesh, x, y, c);
        }
    } else if (r->type == 5 && per >= 2 && per < 100000) {
        struct { float x, y, c[4]; } *row = calloc((size_t)per * 2, sizeof(*row));
        for (int k = 0; row && b.at / 8 < n && count < 500000; k++) {
            for (int i = 0; i < per; i++, count++) { POINT(row[per + i].x, row[per + i].y); COLOR(row[per + i].c); b.at = (b.at + 7) / 8 * 8; }
            if (k) for (int i = 0; i + 1 < per; i++) {
                int q[6] = {i, i + 1, per + i, i + 1, per + i, per + i + 1};
                for (int t = 0; t < 6; t += 3) {
                    float x[3], y[3], c[3][4];
                    for (int j = 0; j < 3; j++) { x[j] = row[q[t + j]].x; y[j] = row[q[t + j]].y; memcpy(c[j], row[q[t + j]].c, sizeof(c[j])); }
                    triangle(&r->mesh, x, y, c);
                }
            }
            memcpy(row, row + per, (size_t)per * sizeof(*row));
        }
        free(row);
    } else if (r->type == 6 || r->type == 7) {              /* patches with bent edges: cut into a grid of small triangles */
        float X[16] = {0}, Y[16] = {0}, c[4][4] = {{0}};
        int all = r->type == 6 ? 12 : 16;
        while (b.at / 8 < n && count++ < 50000) {
            int f = (int)bits_get(&b, bf) & 3, from = 0, cf = 0;
            static const int edge[4][4] = {{0, 1, 2, 3}, {3, 4, 5, 6}, {6, 7, 8, 9}, {9, 10, 11, 0}};
            float gx[9][9], gy[9][9];
            if (f) {
                float ox[4], oy[4], o0[4], o1[4];
                for (int i = 0; i < 4; i++) { ox[i] = X[edge[f][i]]; oy[i] = Y[edge[f][i]]; }
                memcpy(o0, c[f], sizeof(o0)); memcpy(o1, c[(f + 1) % 4], sizeof(o1));
                for (int i = 0; i < 4; i++) { X[i] = ox[i]; Y[i] = oy[i]; }
                memcpy(c[0], o0, sizeof(o0)); memcpy(c[1], o1, sizeof(o1));
                from = 4; cf = 2;
            }
            for (int i = from; i < all; i++) POINT(X[i], Y[i]);
            for (int i = cf; i < 4; i++) COLOR(c[i]);
            b.at = (b.at + 7) / 8 * 8;
            for (int i = 0; i <= 8; i++) for (int j = 0; j <= 8; j++) {     /* the surface between the four curves */
                float u = i / 8.0f, v = j / 8.0f;
#define BEZ(P, a, b_, c_, d_, t) ((1 - t) * (1 - t) * (1 - t) * P[a] + 3 * (1 - t) * (1 - t) * t * P[b_] + 3 * (1 - t) * t * t * P[c_] + t * t * t * P[d_])
#define SURFACE(P) ((1 - u) * BEZ(P, 0, 1, 2, 3, v) + u * BEZ(P, 9, 8, 7, 6, v) + (1 - v) * BEZ(P, 0, 11, 10, 9, u) + v * BEZ(P, 3, 4, 5, 6, u) \
                    - ((1 - u) * ((1 - v) * P[0] + v * P[3]) + u * ((1 - v) * P[9] + v * P[6])))
                gx[i][j] = SURFACE(X);
                gy[i][j] = SURFACE(Y);
            }
            for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++)
                for (int t = 0; t < 2; t++) {
                    int a[3][2] = {{i + t, j + t}, {i + 1, j}, {i, j + 1}};
                    float x[3], y[3], co[3][4];
                    for (int k = 0; k < 3; k++) {
                        float u = a[k][0] / 8.0f, v = a[k][1] / 8.0f;
                        x[k] = gx[a[k][0]][a[k][1]]; y[k] = gy[a[k][0]][a[k][1]];
                        for (int q = 0; q < 3; q++) co[k][q] = (1 - u) * ((1 - v) * c[0][q] + v * c[1][q]) + u * ((1 - v) * c[3][q] + v * c[2][q]);
                    }
                    triangle(&r->mesh, x, y, co);
                }
        }
    }
    free(data);
}

static int run_load(Draw *d, Run *r, const Obj *sh, CMatrix m, Obj *res, int pattern) {     /* 1 = ready */
    CPdf *p = d->p;
    Obj *f = pdf_key(p, sh, "Function"), *e = pdf_key(p, sh, "Extend"), *g = pdf_key(p, sh, "Background");
    float dom[4] = {0, 1, 0, 1};
    memset(r, 0, sizeof(*r));
    r->type = (int)pdf_num(pdf_key(p, sh, "ShadingType"), 0);
    r->cs = cs_load(p, pdf_key(p, sh, "ColorSpace"), res, 0);
    if (r->cs->kind == CS_PATTERN || r->type < 1 || r->type > 7) return 0;
    if (f->t == O_LIST) { r->fs = f->n > MOST_OUT ? MOST_OUT : f->n; for (int i = 0; i < r->fs; i++) if (!(r->f[i] = func_load(p, pdf_at(p, f, i), 0))) return 0; }
    else if (f->t != O_NULL) { r->fs = 1; if (!(r->f[0] = func_load(p, f, 0)) || r->f[0]->out < r->cs->n) return 0; }
    if (r->fs > 1 && r->fs < r->cs->n) return 0;
    for (int i = 0; i < r->fs; i++) if (r->f[i]->in != (r->type == 1 ? 2 : 1)) return 0;
    if (g->t == O_LIST && pattern) { float v[MOST_OUT] = {0}; pdf_numbers(p, g, v, MOST_OUT); r->ground = cs_color(r->cs, v); }
    if (r->type == 1) {
        float v[6];
        memcpy(r->dom, dom, sizeof(dom));
        pdf_numbers(p, pdf_key(p, sh, "Domain"), r->dom, 4);
        if (pdf_numbers(p, pdf_key(p, sh, "Matrix"), v, 6) == 6) m = c_matrix_mul((CMatrix){v[0], v[1], v[2], v[3], v[4], v[5]}, m);
        return r->fs && c_matrix_invert(m, &r->back);
    }
    if (r->type <= 3) {
        if (!r->fs || pdf_numbers(p, pdf_key(p, sh, "Coords"), r->c, 6) < (r->type == 2 ? 4 : 6)) return 0;
        pdf_numbers(p, pdf_key(p, sh, "Domain"), dom, 2);
        if (e->t == O_LIST) { Obj *a = pdf_at(p, e, 0), *b = pdf_at(p, e, 1); r->before = a->t == O_BOOL && a->v.i; r->after = b->t == O_BOOL && b->v.i; }
        for (int i = 0; i <= 1024; i++) { float t = dom[0] + (dom[1] - dom[0]) * (float)i / 1024; r->table[i] = run_color(r, &t); }
        return c_matrix_invert(m, &r->back);
    }
    if (!canvas_like(&r->mesh, d->win, r->ground)) return 0;
    mesh(p, r, sh, m);
    return 1;
}
static CShade run_how(const Run *r, void **who) { *who = r->mesh.pixels ? (void *)&r->mesh : (void *)r; return r->mesh.pixels ? canvas_shade : run_shade; }

/* --- Patterns: a small picture again and again --------------------------------------------------------- */
typedef struct { CWindow c; CMatrix back; float x, y, sx, sy; } Tile;
static void tile_shade(void *who, int x0, int y0, int n, uint32_t *out) {
    const Tile *t = who;
    for (int i = 0; i < n; i++) {
        float x, y;
        int a, b;
        c_matrix_point(t->back, x0 + i + 0.5f, y0 + 0.5f, &x, &y);
        x = (x - t->x) / t->sx; y = (y - t->y) / t->sy;
        a = (int)((x - floorf(x)) * t->c.pw); b = (int)((y - floorf(y)) * t->c.ph);
        out[i] = t->c.pixels[(size_t)(b < t->c.ph ? b : t->c.ph - 1) * t->c.pw + (a < t->c.pw ? a : t->c.pw - 1)];
    }
}

static void draw_start(Draw *n, CPdf *p, CWindow *win, CMatrix m) {
    State *s;
    memset(n, 0, sizeof(*n));
    n->p = p;
    n->win = win;
    n->base = m;
    n->cap = 16;
    n->s = calloc((size_t)n->cap, sizeof(State));
    n->tm = n->tl = c_matrix_none;
    if (!n->s) return;
    s = n->s;
    s->m = m;
    c_paint_start(&s->clip, win);
    s->cs[0] = s->cs[1] = &cs_gray;
    s->color[0] = s->color[1] = 0xFF000000u;
    s->alpha[0] = s->alpha[1] = 1;
    s->pen.width = 1;
    s->pen.miter = 10;
    s->squeeze = 1;
}
static void draw_end(Draw *n) {
    while (n->n > 0) pop(n);
    if (n->s) state_drop(&n->s[0]);
    free(n->s);
    c_path_free(&n->path);
    c_path_free(&n->letters);
}

static int tile_load(Draw *d, Tile *t, Obj *pat, CMatrix m, int which) {
    CPdf *p = d->p;
    float box[4], xs = (float)pdf_num(pdf_key(p, pat, "XStep"), 0), ys = (float)pdf_num(pdf_key(p, pat, "YStep"), 0), w, h;
    size_t n;
    unsigned char *data;
    Draw in;
    memset(t, 0, sizeof(*t));
    if (pdf_numbers(p, pdf_key(p, pat, "BBox"), box, 4) < 4 || !c_matrix_invert(m, &t->back) || d->depth > 8) return 0;
    if (box[0] > box[2]) { float q = box[0]; box[0] = box[2]; box[2] = q; }
    if (box[1] > box[3]) { float q = box[1]; box[1] = box[3]; box[3] = q; }
    xs = fabsf(xs); ys = fabsf(ys);
    if (!(xs > 0)) xs = box[2] - box[0];
    if (!(ys > 0)) ys = box[3] - box[1];
    if (!(xs > 0) || !(ys > 0)) return 0;
    w = within(ceilf(xs * sqrtf(m.a * m.a + m.b * m.b) - 0.01f), 1, 3000);
    h = within(ceilf(ys * sqrtf(m.c * m.c + m.d * m.d) - 0.01f), 1, 3000);
    t->x = box[0]; t->y = box[1]; t->sx = xs; t->sy = ys;
    t->c.scale = 1;
    t->c.pw = t->c.w = t->c.cx1 = (int)w;
    t->c.ph = t->c.h = t->c.cy1 = (int)h;
    t->c.pixels = calloc((size_t)t->c.pw * t->c.ph, 4);
    data = pdf_data(p, pat, &n, 0, 0);
    if (!t->c.pixels || !data) { free(data); free(t->c.pixels); t->c.pixels = 0; return 0; }
    {
        int more_x = box[2] - box[0] > xs * 1.001f, more_y = box[3] - box[1] > ys * 1.001f;         /* bigger than its step: parts of the neighbours show, too */
        for (int j = -more_y; j <= 0; j++) for (int i = -more_x; i <= 0; i++) {
            CMatrix k = {w / xs, 0, 0, h / ys, (-box[0] + i * xs) * w / xs, (-box[1] + j * ys) * h / ys};
            draw_start(&in, p, &t->c, k);
            if (!in.s) break;
            in.depth = d->depth + 1;
            in.groups = d->groups;
            in.orders = d->orders;
            if (pdf_num(pdf_key(p, pat, "PaintType"), 1) == 2) { in.plain = 1; in.s[0].color[0] = in.s[0].color[1] = d->s[d->n].color[which]; }
            run(&in, data, n, pdf_key(p, pat, "Resources"));
            d->orders = in.orders;
            draw_end(&in);
        }
    }
    free(data);
    return 1;
}

/* --- Filling and lines in the current colour ------------------------------------------------------------- */
static void paint_path(Draw *d, const CPath *path, CMatrix m, int which, int even_odd, const CStroke *pen) {
    State *s = &d->s[d->n];
    const CPaint *p;
    Run r;
    Tile t;
    CShade shade = 0;
    void *who = 0;
    if (d->text || d->off) return;
    memset(&t, 0, sizeof(t));
    memset(&r, 0, sizeof(r));
    if (s->cs[which]->kind == CS_PATTERN && !d->plain) {
        Obj *pat = s->pattern[which];
        float v[6];
        CMatrix pm = d->base;
        if (!pat || (pat->t != O_DICT && pat->t != O_STREAM)) return;
        if (pdf_numbers(d->p, pdf_key(d->p, pat, "Matrix"), v, 6) == 6) pm = c_matrix_mul((CMatrix){v[0], v[1], v[2], v[3], v[4], v[5]}, pm);
        if (pdf_num(pdf_key(d->p, pat, "PatternType"), 0) == 2) { if (!run_load(d, &r, pdf_key(d->p, pat, "Shading"), pm, 0, 1)) return; shade = run_how(&r, &who); }
        else { if (!tile_load(d, &t, pat, pm, which)) return; shade = tile_shade; who = &t; }
        s = &d->s[d->n];
    }
    p = painter(d, which);
    if (pen) c_paint_stroke_with(p, path, m, pen, s->color[which], shade, who);
    else c_paint_fill_with(p, path, m, even_odd, s->color[which], shade, who);
    free(r.mesh.pixels);
    free(t.c.pixels);
}

static void end_path(Draw *d, int fill, int line) {         /* fill 1, 2: even-odd */
    State *s = &d->s[d->n];
    if (fill) paint_path(d, &d->path, s->m, 0, fill == 2, 0);
    if (line) paint_path(d, &d->path, s->m, 1, 0, &s->pen);
    s = &d->s[d->n];
    if (d->clip && !d->text) { c_paint_clip(&s->clip, &d->path, s->m, d->clip == 2); s->soft_ready = 0; }
    d->clip = 0;
    c_path_clear(&d->path);
}

/* --- Forms: pages in the page; groups and soft masks --------------------------------------------------------- */
static void form(Draw *d, Obj *f, Obj *res, int as_is) {
    CPdf *p = d->p;
    Obj *r = pdf_key(p, f, "Resources"), *g = pdf_key(p, f, "Group");
    float v[6], box[4];
    size_t n;
    unsigned char *data;
    CWindow own, *was = 0;
    CPath keep = d->path;
    CMatrix tm = d->tm, tl = d->tl, base = d->base;
    int level, group, plain = d->plain;
    if (d->depth > 20 || f->t != O_STREAM || !push(d)) return;
    level = d->n;
    d->depth++;
    memset(&d->path, 0, sizeof(d->path));
    if (pdf_numbers(p, pdf_key(p, f, "Matrix"), v, 6) == 6) d->s[d->n].m = c_matrix_mul((CMatrix){v[0], v[1], v[2], v[3], v[4], v[5]}, d->s[d->n].m);
    if (pdf_numbers(p, pdf_key(p, f, "BBox"), box, 4) == 4) {
        CPath b = {0};
        c_path_rect(&b, box[0], box[1], box[2] - box[0], box[3] - box[1]);
        c_paint_clip(&d->s[d->n].clip, &b, d->s[d->n].m, 0);
        c_path_free(&b);
    }
    {
        State *s = &d->s[d->n];
        group = !as_is && !d->text && g->t == O_DICT && pdf_is(pdf_key(p, g, "S"), "Transparency") && (s->alpha[0] < 0.999f || s->blend || s->soft) && d->groups < 3 && s->clip.x1 > s->clip.x0 && s->clip.y1 > s->clip.y0;
    }
    if (group && canvas_like(&own, d->win, 0)) {            /* drawn for itself first, then laid on the page as one */
        was = d->win;
        d->win = &own;
        if (push(d)) {
            State *s = &d->s[d->n];
            s->clip.win = &own;
            s->alpha[0] = s->alpha[1] = 1;
            s->blend = 0;
            soft_drop(s->soft);
            s->soft = 0;
        }
        d->groups++;
    }
    data = pdf_data(p, f, &n, 0, 0);
    if (data) run(d, data, n, r->t == O_DICT ? r : res);
    free(data);
    if (was) {
        d->groups--;
        d->win = was;
        while (d->n > level) pop(d);
        fill_clip(painter(d, 0), canvas_shade, &own, 0);
        free(own.pixels);
    }
    while (d->n >= level) pop(d);
    c_path_free(&d->path);
    d->path = keep;
    d->tm = tm; d->tl = tl; d->base = base;
    d->plain = plain;
    d->depth--;
}

static void soft_mask(Draw *d, Obj *m, Obj *res) {
    State *s = &d->s[d->n];
    CPdf *p = d->p;
    Obj *g = pdf_key(p, m, "G"), *bc = pdf_key(p, m, "BC"), *tr = pdf_key(p, m, "TR");
    Soft *q;
    Draw in;
    int light = pdf_is(pdf_key(p, m, "S"), "Luminosity");
    uint32_t ground = 0;
    Func *f;
    soft_drop(s->soft);
    s->soft = 0;
    s->soft_ready = 0;
    if (g->t != O_STREAM || d->groups > 2 || d->depth > 12 || d->text) return;
    if (light) {
        Cs *cs = cs_load(p, pdf_key(p, pdf_key(p, g, "Group"), "CS"), res, 0);
        float v[MOST_OUT];
        cs_first(cs, v);
        pdf_numbers(p, bc, v, MOST_OUT);
        ground = cs->kind == CS_PATTERN ? 0xFF000000u : cs_color(cs, v);
    }
    if (!(q = calloc(1, sizeof(*q)))) return;
    q->refs = 1;
    if (!canvas_like(&q->c, d->win, ground)) { free(q); return; }
    draw_start(&in, p, &q->c, s->m);
    if (in.s) {
        in.base = d->base;
        in.depth = d->depth + 1;
        in.groups = d->groups + 1;
        in.orders = d->orders;
        form(&in, g, res, 1);
        d->orders = in.orders;
        draw_end(&in);
    }
    f = tr->t == O_DICT || tr->t == O_STREAM ? func_load(p, tr, 0) : 0;
    if (f && (f->in != 1 || f->out < 1)) f = 0;
    for (size_t i = 0; i < (size_t)q->c.pw * q->c.ph; i++) {
        uint32_t c = q->c.pixels[i], a = light ? ((c >> 16 & 255) * 77 + (c >> 8 & 255) * 151 + (c & 255) * 28) >> 8 : c >> 24;
        if (f) { float x = (float)a / 255, y[MOST_OUT]; func_run(f, &x, y); a = (uint32_t)byte_(y[0]); }
        q->c.pixels[i] = a << 24;
    }
    d->s[d->n].soft = q;
}

/* --- Text ------------------------------------------------------------------------------------------------------ */
static void text_char(Draw *d, int code, const float *box) {
    CPdfText *t = d->text;
    if (t->n >= 2000000) return;
    if (t->n == d->text_cap) {
        CPdfChar *q = realloc(t->ch, (size_t)(d->text_cap * 2 + 256) * sizeof(CPdfChar));
        if (!q) return;
        t->ch = q;
        d->text_cap = d->text_cap * 2 + 256;
    }
    t->ch[t->n++] = (CPdfChar){code, box[0], box[1], box[2], box[3]};
}

static void collect(Draw *d, const Char *c, CMatrix m) {    /* m: the size 1 -> the page */
    float x[4], y[4], up, down, box[4], w = c->width > 0.02f ? c->width : 0.02f;
    CPdfChar *last = d->text->n ? &d->text->ch[d->text->n - 1] : 0;
    pdf_font_lines(d->s[d->n].font, &up, &down);
    c_matrix_point(m, 0, down, &x[0], &y[0]);
    c_matrix_point(m, w, down, &x[1], &y[1]);
    c_matrix_point(m, w, up, &x[2], &y[2]);
    c_matrix_point(m, 0, up, &x[3], &y[3]);
    box[0] = box[2] = x[0]; box[1] = box[3] = y[0];
    for (int i = 1; i < 4; i++) { if (x[i] < box[0]) box[0] = x[i]; if (x[i] > box[2]) box[2] = x[i]; if (y[i] < box[1]) box[1] = y[i]; if (y[i] > box[3]) box[3] = y[i]; }
    if (last && last->code != '\n') {                       /* a gap is a space, another height another line */
        float h = box[3] - box[1], lh = last->y1 - last->y0, mid = (box[1] + box[3]) / 2, gap = box[0] - last->x1, small = h < lh ? h : lh;
        if (mid < last->y0 - small * 0.1f || mid > last->y1 + small * 0.1f || gap < -3 * h || gap > 12 * h) { float b[4] = {last->x1, last->y0, last->x1, last->y1}; text_char(d, '\n', b); }
        else if (gap > 0.16f * h && last->code != ' ' && !(c->unis && c->uni[0] == ' ')) { float b[4] = {last->x1, box[1], box[0], box[3]}; text_char(d, ' ', b); }
    }
    for (int i = 0; i < c->unis; i++) {                     /* (one drawn letter may mean several: "fi") */
        float b[4] = {box[0] + (box[2] - box[0]) * i / c->unis, box[1], box[0] + (box[2] - box[0]) * (i + 1) / c->unis, box[3]};
        int u = c->uni[i];
        if (u == 0xA0) u = ' ';
        if (u >= 0xFB00 && u <= 0xFB04) {
            static const char *const two[] = {"ff", "fi", "fl", "ffi", "ffl"};
            const char *q = two[u - 0xFB00];
            int n = (int)strlen(q);
            for (int k = 0; k < n; k++) { float e[4] = {b[0] + (b[2] - b[0]) * k / n, b[1], b[0] + (b[2] - b[0]) * (k + 1) / n, b[3]}; text_char(d, q[k], e); }
        } else if (u >= 32 && u != 0xAD) text_char(d, u, b);
    }
}

static void show(Draw *d, const Obj *t, Obj *res) {
    const unsigned char *b = (const unsigned char *)t->v.s;
    int n = t->n;
    State *s = &d->s[d->n];
    if (t->t != O_TEXT || !s->font) return;
    while (n > 0) {
        Char c;
        int used = pdf_font_next(s->font, b, n, &c);
        CMatrix at = {s->size * s->squeeze, 0, 0, s->size, 0, s->rise}, m = c_matrix_mul(c_matrix_mul(at, d->tm), s->m), fm;
        float go;
        Obj *proc, *r;
        if (used < 1) break;
        if (d->text) { if (!d->off) collect(d, &c, m); }
        else if (!d->off && pdf_font_type3(s->font, &c, &proc, &r, &fm)) {
            if (proc && d->depth < 8 && s->mode != 3 && push(d)) {
                size_t k;
                unsigned char *data = pdf_data(d->p, proc, &k, 0, 0);
                CPath keep = d->path;
                CMatrix tm = d->tm, tl = d->tl;
                int level = d->n, plain = d->plain;
                d->s[d->n].m = c_matrix_mul(fm, m);
                memset(&d->path, 0, sizeof(d->path));
                d->depth++;
                if (data) run(d, data, k, r->t == O_DICT ? r : res);
                d->depth--;
                free(data);
                while (d->n >= level) pop(d);
                c_path_free(&d->path);
                d->path = keep;
                d->tm = tm; d->tl = tl;
                d->plain = plain;
                s = &d->s[d->n];
            }
        } else if (!d->off) {
            const CPath *path = pdf_font_path(s->font, &c, &fm);
            if (path) {
                int mode = s->mode & 3;
                CMatrix all = c_matrix_mul(fm, m);
                if (mode == 0 || mode == 2) paint_path(d, path, all, 0, 0, 0);
                s = &d->s[d->n];
                if (mode == 1 || mode == 2) {               /* the line's width is in the page's units, not the letter's */
                    CStroke pen = s->pen;
                    float k = c_matrix_scale(s->m), l = c_matrix_scale(all);
                    if (l > 0) { pen.width *= k / l; for (int i = 0; i < pen.dashes; i++) pen.dash[i] *= k / l; paint_path(d, path, all, 1, 0, &pen); }
                    s = &d->s[d->n];
                }
                if (s->mode >= 4) c_path_add(&d->letters, path, all);
            }
        }
        go = (c.width * s->size + s->char_space + (c.code == 32 && c.bytes == 1 ? s->word_space : 0)) * s->squeeze;
        d->tm = c_matrix_mul((CMatrix){1, 0, 0, 1, go, 0}, d->tm);
        b += used;
        n -= used;
        if (++d->orders > 30000000) return;
    }
}

/* --- The orders -------------------------------------------------------------------------------------------------- */
static int layer_off(CPdf *p, const Obj *oc) {              /* is this layer (or group of layers) switched off? */
    Obj *l;
    const Obj *h = p->hidden;
    if (!oc || oc->t != O_DICT || !h || h->t != O_LIST) return 0;
    for (int i = 0; i < h->n; i++) if (pdf_at(p, h, i) == oc) return 1;
    l = pdf_key(p, oc, "OCGs");
    if (l->t == O_DICT) return layer_off(p, l);
    if (l->t == O_LIST && l->n) { for (int i = 0; i < l->n && i < 50; i++) if (!layer_off(p, pdf_at(p, l, i))) return 0; return 1; }
    return 0;
}

static void set_color(Draw *d, int which, Cs *cs, const float *v) {
    State *s = &d->s[d->n];
    s->cs[which] = cs;
    if (v) memcpy(s->v[which], v, (size_t)(cs->n < MOST_OUT ? cs->n : MOST_OUT) * sizeof(float)); else cs_first(cs, s->v[which]);
    if (!d->plain && cs->kind != CS_PATTERN) s->color[which] = cs_color(cs, s->v[which]);
}

static void ext_state(Draw *d, Obj *g, Obj *res) {
    State *s = &d->s[d->n];
    CPdf *p = d->p;
    for (int i = 0; g->t == O_DICT && i < g->n; i++) {
        const char *k = g->v.a[2 * i].t == O_NAME ? g->v.a[2 * i].v.s : "";
        Obj *v = pdf_get(p, &g->v.a[2 * i + 1]);
        if (!strcmp(k, "ca")) s->alpha[0] = (float)pdf_num(v, 1);
        else if (!strcmp(k, "CA")) s->alpha[1] = (float)pdf_num(v, 1);
        else if (!strcmp(k, "LW")) s->pen.width = (float)pdf_num(v, 1);
        else if (!strcmp(k, "LC")) s->pen.cap = (int)pdf_num(v, 0);
        else if (!strcmp(k, "LJ")) s->pen.join = (int)pdf_num(v, 0);
        else if (!strcmp(k, "ML")) s->pen.miter = (float)pdf_num(v, 10);
        else if (!strcmp(k, "D")) { s->pen.dashes = pdf_numbers(p, pdf_at(p, v, 0), s->pen.dash, C_DASHES); s->pen.dash_start = (float)pdf_num(pdf_at(p, v, 1), 0); }
        else if (!strcmp(k, "Font")) { Font *f = pdf_font_load(p, pdf_at(p, v, 0)); if (f) { s->font = f; s->size = (float)pdf_num(pdf_at(p, v, 1), 1); } }
        else if (!strcmp(k, "SMask")) { soft_mask(d, v, res); s = &d->s[d->n]; }
        else if (!strcmp(k, "BM")) {
            static const char *const names[] = {"Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten", "ColorDodge", "ColorBurn", "HardLight", "SoftLight", "Difference", "Exclusion"};
            if (v->t == O_LIST) v = pdf_at(p, v, 0);
            s->blend = 0;
            for (int b = 0; b < 12; b++) if (pdf_is(v, names[b])) s->blend = b;
        }
    }
}

static void picture(Draw *d, const Pic *q) {
    State *s = &d->s[d->n];
    CMatrix m;
    if (d->text || d->off || !q) return;
    m = c_matrix_mul((CMatrix){1.0f / q->pic.w, 0, 0, -1.0f / q->pic.h, 0, 1}, s->m);      /* a picture fills the square from 0 to 1 */
    if (q->stencil && s->cs[0]->kind == CS_PATTERN && !d->plain) {      /* a stencil in a pattern: the pattern, cut by it */
        CPath box = {0};
        CWindow own;
        if (canvas_like(&own, d->win, 0)) {
            CPaint g;
            c_paint_start(&g, &own);
            c_paint_picture(&g, &q->pic, m, 0);
            c_paint_end(&g);
            if (push(d)) {
                c_paint_clip_alpha(&d->s[d->n].clip, &own);
                c_path_rect(&box, 0, 0, 1, 1);
                paint_path(d, &box, d->s[d->n].m, 0, 0, 0);
                c_path_free(&box);
                pop(d);
            }
            free(own.pixels);
        }
        return;
    }
    c_paint_picture(painter(d, 0), &q->pic, m, q->stencil ? s->color[0] : 0);
}

static void inline_picture(Draw *d, Lex *l, Obj *res) {     /* BI settings ID bytes EI */
    Obj o, *kv = 0;
    int n = 0;
    size_t start, e;
    Obj s = {0};
    CPdf q = *d->p;
    Pic pic;
    int w, h, st;
    uint32_t *px;
    while (pdf_lex_obj(l, &o) && !(o.t == O_WORD && !strcmp(o.v.s, "ID"))) {
        if (n >= 60) return;
        if (!kv && !(kv = pdf_arena_get(l->a, 64 * sizeof(Obj)))) return;
        kv[n++] = o;
    }
    if (l->i < l->n) l->i++;
    start = l->i;
    for (e = start; e + 2 <= l->n; e++)                     /* "EI" as a word of its own, and after it more orders, not bytes */
        if (l->d[e] == 'E' && l->d[e + 1] == 'I' && (e == start || l->d[e - 1] == '\n' || l->d[e - 1] == ' ' || l->d[e - 1] == '\r' || l->d[e - 1] == '>') && (e + 2 == l->n || strchr(" \n\r\tQ", l->d[e + 2]))) {
            int text = 1;
            for (size_t k = e + 2; k < l->n && k < e + 12; k++) if (l->d[k] >= 127 || (l->d[k] < 32 && !strchr("\n\r\t", l->d[k]))) text = 0;
            if (text) break;
        }
    l->i = e + 2 < l->n ? e + 2 : l->n;
    s.t = O_STREAM;
    s.n = n / 2;
    s.v.a = kv;
    q.d = l->d;                                             /* (its bytes are here, not in the file) */
    q.n = l->n;
    q.cipher = 0;
    s.at = start;
    s.len = e > start ? e - start : 1;
    {
        CPdf was = *d->p;                                   /* references still go to the file: only the bytes come from here */
        int c = was.cipher;
        d->p->d = l->d; d->p->n = l->n; d->p->cipher = 0;
        px = picture_read(d->p, &s, res, 0, &w, &h, &st, 0);
        d->p->d = was.d; d->p->n = was.n; d->p->cipher = c;
    }
    if (!px) return;
    memset(&pic, 0, sizeof(pic));
    c_picture_make(&pic.pic, px, w, h);
    pic.stencil = st;
    picture(d, &pic);
    c_picture_free(&pic.pic);
}

#define W1(a) ((a) << 16)
#define W2(a, b) ((a) << 16 | (b) << 8)
#define W3(a, b, c) ((a) << 16 | (b) << 8 | (c))
/* The orders, in groups: each says 1 when the order was one of its own. v[0 .. n-1]: the operands before it */
#define F(i) ((float)(n > (i) ? pdf_num(&v[i], 0) : 0))
#define HAVE(k) if (n < (k)) break

/* the state and paths */
static int ops_state(Draw *d, int op, Obj *v, int n, Obj *res, int floor_) {
    CPdf *p = d->p;
    State *s = &d->s[d->n];
    switch (op) {
    case W1('q'): push(d); break;
    case W1('Q'): if (d->n > floor_) pop(d); break;
    case W2('c', 'm'): HAVE(6); s->m = c_matrix_mul((CMatrix){F(0), F(1), F(2), F(3), F(4), F(5)}, s->m); break;
    case W1('w'): s->pen.width = fabsf(F(0)); break;
    case W1('J'): s->pen.cap = (int)within(F(0), 0, 2); break;
    case W1('j'): s->pen.join = (int)within(F(0), 0, 2); break;
    case W1('M'): s->pen.miter = F(0); break;
    case W1('d'): HAVE(2); s->pen.dashes = pdf_numbers(p, &v[0], s->pen.dash, C_DASHES); s->pen.dash_start = F(1); break;
    case W2('g', 's'): HAVE(1); if (v[0].t == O_NAME) ext_state(d, pdf_key(p, pdf_key(p, res, "ExtGState"), v[0].v.s), res); break;
    /* paths */
    case W1('m'): HAVE(2); c_path_move(&d->path, F(0), F(1)); break;
    case W1('l'): HAVE(2); c_path_line(&d->path, F(0), F(1)); break;
    case W1('c'): HAVE(6); c_path_curve(&d->path, F(0), F(1), F(2), F(3), F(4), F(5)); break;
    case W1('v'): HAVE(4); c_path_curve(&d->path, d->path.x, d->path.y, F(0), F(1), F(2), F(3)); break;
    case W1('y'): HAVE(4); c_path_curve(&d->path, F(0), F(1), F(2), F(3), F(2), F(3)); break;
    case W1('h'): c_path_close(&d->path); break;
    case W2('r', 'e'): HAVE(4); c_path_rect(&d->path, F(0), F(1), F(2), F(3)); break;
    case W1('S'): end_path(d, 0, 1); break;
    case W1('s'): c_path_close(&d->path); end_path(d, 0, 1); break;
    case W1('f'): case W1('F'): end_path(d, 1, 0); break;
    case W2('f', '*'): end_path(d, 2, 0); break;
    case W1('B'): end_path(d, 1, 1); break;
    case W2('B', '*'): end_path(d, 2, 1); break;
    case W1('b'): c_path_close(&d->path); end_path(d, 1, 1); break;
    case W2('b', '*'): c_path_close(&d->path); end_path(d, 2, 1); break;
    case W1('n'): end_path(d, 0, 0); break;
    case W1('W'): d->clip = 1; break;
    case W2('W', '*'): d->clip = 2; break;
    default: return 0;
    }
    return 1;
}

/* colours and shadings */
static int ops_colour(Draw *d, int op, Obj *v, int n, Obj *res) {
    CPdf *p = d->p;
    State *s = &d->s[d->n];
    float f[6];
    switch (op) {
    case W1('g'): case W1('G'): f[0] = F(0); set_color(d, op == W1('G'), &cs_gray, f); break;
    case W2('r', 'g'): case W2('R', 'G'): HAVE(3); for (int i = 0; i < 3; i++) f[i] = F(i); set_color(d, op == W2('R', 'G'), &cs_rgb, f); break;
    case W1('k'): case W1('K'): HAVE(4); for (int i = 0; i < 4; i++) f[i] = F(i); set_color(d, op == W1('K'), &cs_cmyk, f); break;
    case W2('c', 's'): case W2('C', 'S'): HAVE(1); set_color(d, op == W2('C', 'S'), cs_load(p, &v[0], res, 0), 0); break;
    case W2('s', 'c'): case W2('S', 'C'): case W3('s', 'c', 'n'): case W3('S', 'C', 'N'): {
        int w = op == W2('S', 'C') || op == W3('S', 'C', 'N');
        float x[MOST_OUT];
        for (int i = 0; i < MOST_OUT; i++) x[i] = F(i);
        if (s->cs[w]->kind == CS_PATTERN) {
            if (n && v[n - 1].t == O_NAME) s->pattern[w] = pdf_key(p, pdf_key(p, res, "Pattern"), v[n - 1].v.s);
            if (s->cs[w]->base && n > 1 && !d->plain) s->color[w] = cs_color(s->cs[w]->base, x);
        } else set_color(d, w, s->cs[w], x);
        break;
    }
    case W2('s', 'h'): {
        Run r;
        void *who;
        CShade how;
        HAVE(1);
        if (v[0].t != O_NAME || d->text || d->off) break;
        if (run_load(d, &r, pdf_key(p, pdf_key(p, res, "Shading"), v[0].v.s), s->m, res, 0)) { how = run_how(&r, &who); fill_clip(painter(d, 0), how, who, 0); }
        free(r.mesh.pixels);
        break;
    }
    default: return 0;
    }
    return 1;
}

/* text */
static int ops_text(Draw *d, int op, Obj *v, int n, Obj *res) {
    CPdf *p = d->p;
    State *s = &d->s[d->n];
    switch (op) {
    case W2('B', 'T'): d->tm = d->tl = c_matrix_none; c_path_clear(&d->letters); break;
    case W2('E', 'T'): if (d->letters.ops && !d->text) { c_paint_clip(&s->clip, &d->letters, c_matrix_none, 0); s->soft_ready = 0; } c_path_clear(&d->letters); break;
    case W2('T', 'c'): s->char_space = F(0); break;
    case W2('T', 'w'): s->word_space = F(0); break;
    case W2('T', 'z'): s->squeeze = F(0) / 100; break;
    case W2('T', 'L'): s->leading = F(0); break;
    case W2('T', 'f'): HAVE(2); if (v[0].t == O_NAME) s->font = pdf_font_load(p, pdf_key(p, pdf_key(p, res, "Font"), v[0].v.s)); s->size = F(1); break;
    case W2('T', 'r'): s->mode = (int)within(F(0), 0, 7); break;
    case W2('T', 's'): s->rise = F(0); break;
    case W2('T', 'D'): s->leading = -F(1);      /* fall through */
    case W2('T', 'd'): HAVE(2); d->tm = d->tl = c_matrix_mul((CMatrix){1, 0, 0, 1, F(0), F(1)}, d->tl); break;
    case W2('T', 'm'): HAVE(6); d->tm = d->tl = (CMatrix){F(0), F(1), F(2), F(3), F(4), F(5)}; break;
    case W2('T', '*'): d->tm = d->tl = c_matrix_mul((CMatrix){1, 0, 0, 1, 0, -s->leading}, d->tl); break;
    case W2('T', 'j'): HAVE(1); show(d, &v[0], res); break;
    case W1('"'): HAVE(3); s->word_space = F(0); s->char_space = F(1); v[0] = v[2];     /* fall through */
    case W1('\''): HAVE(1); d->tm = d->tl = c_matrix_mul((CMatrix){1, 0, 0, 1, 0, -s->leading}, d->tl); show(d, &v[0], res); break;
    case W2('T', 'J'):
        HAVE(1);
        for (int i = 0; v[0].t == O_LIST && i < v[0].n; i++) {
            Obj *x = &v[0].v.a[i];
            if (x->t == O_TEXT) show(d, x, res);
            else { s = &d->s[d->n]; d->tm = c_matrix_mul((CMatrix){1, 0, 0, 1, -(float)pdf_num(x, 0) / 1000 * s->size * s->squeeze, 0}, d->tm); }
        }
        break;
    case W2('d', '1'): d->plain = 1; break;             /* (a drawn letter that takes the colour of the text) */
    default: return 0;
    }
    return 1;
}

/* pictures, forms and marked parts (layers that may be off) */
static void ops_other(Draw *d, int op, Obj *v, int n, Obj *res, Lex *l) {
    CPdf *p = d->p;
    switch (op) {
    case W2('D', 'o'): {
        Obj *x, *t;
        HAVE(1);
        x = v[0].t == O_NAME ? pdf_key(p, pdf_key(p, res, "XObject"), v[0].v.s) : 0;
        if (!x || x->t != O_STREAM || d->off || layer_off(p, pdf_key(p, x, "OC"))) break;
        t = pdf_key(p, x, "Subtype");
        if (pdf_is(t, "Form")) form(d, x, res, 0);
        else if (pdf_is(t, "Image") && !d->text) picture(d, pic_load(p, x, res));
        break;
    }
    case W2('B', 'I'): inline_picture(d, l, res); break;
    case W3('B', 'M', 'C'): case W3('B', 'D', 'C'): {
        int off = 0;
        if (op == W3('B', 'D', 'C') && n >= 2 && pdf_is(&v[0], "OC") && v[1].t == O_NAME) off = layer_off(p, pdf_key(p, pdf_key(p, res, "Properties"), v[1].v.s));
        if (d->marks < 64) d->mark_off[d->marks] = (unsigned char)off;
        d->marks++;
        d->off += off && d->marks <= 64;
        break;
    }
    case W3('E', 'M', 'C'): if (d->marks > 0) { d->marks--; if (d->marks < 64 && d->mark_off[d->marks]) d->off--; } break;
    default: break;
    }
}
#undef F
#undef HAVE

static void run(Draw *d, const unsigned char *data, size_t len, Obj *res) {
    CPdf *p = d->p;
    Arena tmp = {0};
    Lex l = {0};
    Obj v[64], o;
    int n = 0, floor_ = d->n;
    tmp.most = (size_t)100 << 20;
    l.d = data; l.n = len; l.a = &tmp; l.pdf = p;
    while (d->orders < 30000000 && pdf_lex_obj(&l, &o)) {
        int op;
        if (o.t != O_WORD) { if (n < 64) v[n++] = o; else { memmove(v, v + 1, 63 * sizeof(Obj)); v[63] = o; } continue; }
        d->orders++;
        op = o.n > 3 ? 0 : (unsigned char)o.v.s[0] << 16 | (o.n > 1 ? (unsigned char)o.v.s[1] << 8 : 0) | (o.n > 2 ? (unsigned char)o.v.s[2] : 0);
        if (!ops_state(d, op, v, n, res, floor_) && !ops_colour(d, op, v, n, res) && !ops_text(d, op, v, n, res)) ops_other(d, op, v, n, res, &l);
        n = 0;
        pdf_arena_clear(&tmp);
    }
    while (d->n > floor_) pop(d);
    pdf_arena_free(&tmp);
}

/* --- A page ------------------------------------------------------------------------------------------------------------ */
static CMatrix page_matrix(const Page *q, float x, float y, float s) {
    const float *b = q->box;
    switch (q->turn) {
    case 1: return (CMatrix){0, s, s, 0, x - b[1] * s, y - b[0] * s};
    case 2: return (CMatrix){-s, 0, 0, s, x + b[2] * s, y - b[1] * s};
    case 3: return (CMatrix){0, -s, -s, 0, x + b[3] * s, y + b[2] * s};
    }
    return (CMatrix){s, 0, 0, -s, x - b[0] * s, y + b[3] * s};
}

static unsigned char *contents(CPdf *p, const Page *q, size_t *n) {          /* the orders may lie in several pieces */
    Obj *c = pdf_key(p, q->page, "Contents");
    unsigned char *all = 0;
    *n = 0;
    if (c->t == O_STREAM) return pdf_data(p, c, n, 0, 0);
    for (int i = 0; c->t == O_LIST && i < c->n; i++) {
        size_t k;
        unsigned char *d = pdf_data(p, pdf_at(p, c, i), &k, 0, 0), *t;
        if (!d) continue;
        if (*n + k > ((size_t)400 << 20) || !(t = realloc(all, *n + k + 1))) { free(d); break; }
        all = t;
        memcpy(all + *n, d, k);
        *n += k;
        all[(*n)++] = '\n';
        free(d);
    }
    return all;
}

static void notes(Draw *d, const Page *q) {                 /* what lies on the page: filled-in forms, stamps, marks */
    CPdf *p = d->p;
    Obj *l = pdf_key(p, q->page, "Annots");
    for (int i = 0; l->t == O_LIST && i < l->n && i < 5000; i++) {
        Obj *a = pdf_at(p, l, i), *ap = pdf_key(p, pdf_key(p, a, "AP"), "N"), *as = pdf_key(p, a, "AS");
        int flags = (int)pdf_num(pdf_key(p, a, "F"), 0);
        float r[4], b[4], v[6], x0, y0, x1, y1;
        CMatrix m = c_matrix_none, fit;
        CPath box = {0};
        if (ap->t == O_DICT && as->t == O_NAME) ap = pdf_key(p, ap, as->v.s);
        if (ap->t != O_STREAM || (flags & (2 | 32)) || pdf_is(pdf_key(p, a, "Subtype"), "Popup") || layer_off(p, pdf_key(p, a, "OC"))) continue;
        if (pdf_numbers(p, pdf_key(p, a, "Rect"), r, 4) < 4 || pdf_numbers(p, pdf_key(p, ap, "BBox"), b, 4) < 4) continue;
        if (r[0] > r[2]) { float t = r[0]; r[0] = r[2]; r[2] = t; }
        if (r[1] > r[3]) { float t = r[1]; r[1] = r[3]; r[3] = t; }
        if (pdf_numbers(p, pdf_key(p, ap, "Matrix"), v, 6) == 6) m = (CMatrix){v[0], v[1], v[2], v[3], v[4], v[5]};
        c_path_rect(&box, b[0], b[1], b[2] - b[0], b[3] - b[1]);
        c_path_box(&box, m, &x0, &y0, &x1, &y1);
        c_path_free(&box);
        if (!(x1 - x0 > 0) || !(y1 - y0 > 0)) continue;
        fit.b = fit.c = 0;
        fit.a = (r[2] - r[0]) / (x1 - x0); fit.d = (r[3] - r[1]) / (y1 - y0);
        fit.e = r[0] - x0 * fit.a; fit.f = r[1] - y0 * fit.d;
        if (!push(d)) return;
        d->s[d->n].m = c_matrix_mul(fit, d->s[d->n].m);
        form(d, ap, 0, 0);
        pop(d);
    }
}

void c_pdf_draw(CPdf *p, int page, CWindow *win, float x, float y, float scale) {
    Draw d;
    const Page *q;
    size_t n;
    unsigned char *data;
    if (page < 1 || page > p->pages || !(scale > 0)) return;
    q = &p->page[page - 1];
    draw_start(&d, p, win, page_matrix(q, x, y, scale));
    if (d.s) {
        CPath box = {0};
        c_path_rect(&box, q->box[0], q->box[1], q->box[2] - q->box[0], q->box[3] - q->box[1]);
        c_paint_clip(&d.s[0].clip, &box, d.s[0].m, 0);
        c_path_free(&box);
        data = contents(p, q, &n);
        if (push(&d)) { if (data) run(&d, data, n, q->res); pop(&d); }
        free(data);
        d.off = d.marks = 0;
        notes(&d, q);
        if (d.orders >= 30000000) pdf_note(p, "This page is too big to be drawn completely.");
    }
    draw_end(&d);
}

CPdfText *c_pdf_text(CPdf *p, int page) {
    Draw d;
    CWindow none;
    CPdfText *t = calloc(1, sizeof(*t));
    const Page *q;
    size_t n;
    unsigned char *data;
    if (!t || page < 1 || page > p->pages) return t;
    q = &p->page[page - 1];
    memset(&none, 0, sizeof(none));
    none.scale = 1;
    draw_start(&d, p, &none, page_matrix(q, 0, 0, 1));
    d.text = t;
    if (d.s) {
        data = contents(p, q, &n);
        if (data) run(&d, data, n, q->res);
        free(data);
        d.off = d.marks = 0;
        notes(&d, q);
    }
    draw_end(&d);
    return t;
}
void c_pdf_text_free(CPdfText *t) { if (t) { free(t->ch); free(t); } }

/* --- Links to other pages ------------------------------------------------------------------------------------------------- */
static Obj *named_place(CPdf *p, const Obj *node, const char *name, int n, int depth) {      /* a tree of names */
    Obj *l = pdf_key(p, node, "Names"), *k = pdf_key(p, node, "Kids");
    if (depth > 20) return 0;
    for (int i = 0; l->t == O_LIST && i + 1 < l->n; i += 2) { Obj *a = pdf_at(p, l, i); if (a->t == O_TEXT && a->n == n && !memcmp(a->v.s, name, (size_t)n)) return pdf_at(p, l, i + 1); }
    for (int i = 0; k->t == O_LIST && i < k->n; i++) {
        Obj *c = pdf_at(p, k, i), *lim = pdf_key(p, c, "Limits"), *lo = pdf_at(p, lim, 0), *hi = pdf_at(p, lim, 1), *r;
        if (lo->t == O_TEXT && hi->t == O_TEXT && (strcmp(name, lo->v.s) < 0 || strcmp(name, hi->v.s) > 0)) continue;
        if ((r = named_place(p, c, name, n, depth + 1))) return r;
    }
    return 0;
}

int c_pdf_links(CPdf *p, int page, CPdfLink *out, int max) {
    Obj *root = pdf_key(p, &p->trailer, "Root"), *l;
    const Page *q;
    CMatrix m;
    int n = 0;
    if (page < 1 || page > p->pages) return 0;
    q = &p->page[page - 1];
    m = page_matrix(q, 0, 0, 1);
    l = pdf_key(p, q->page, "Annots");
    for (int i = 0; l->t == O_LIST && i < l->n && n < max; i++) {
        Obj *a = pdf_at(p, l, i), *to = pdf_key(p, a, "Dest"), *act = pdf_key(p, a, "A"), *target;
        float r[4], x0, y0, x1, y1;
        if (!pdf_is(pdf_key(p, a, "Subtype"), "Link") || pdf_numbers(p, pdf_key(p, a, "Rect"), r, 4) < 4) continue;
        if (to->t == O_NULL && pdf_is(pdf_key(p, act, "S"), "GoTo")) to = pdf_key(p, act, "D");
        if (to->t == O_NAME) to = pdf_key(p, pdf_key(p, root, "Dests"), to->v.s);
        else if (to->t == O_TEXT) to = named_place(p, pdf_key(p, pdf_key(p, root, "Names"), "Dests"), to->v.s, to->n, 0);
        if (to && to->t == O_DICT) to = pdf_key(p, to, "D");
        if (!to || to->t != O_LIST) continue;
        target = pdf_at(p, to, 0);
        c_matrix_point(m, r[0], r[1], &x0, &y0);
        c_matrix_point(m, r[2], r[3], &x1, &y1);
        for (int k = 0; k < p->pages; k++)
            if (p->page[k].page == target || (target->t == O_INT && target->v.i == k)) { out[n++] = (CPdfLink){x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, x0 < x1 ? x1 : x0, y0 < y1 ? y1 : y0, k + 1}; break; }
    }
    return n;
}
