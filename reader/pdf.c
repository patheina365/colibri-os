/* Colibri's file reader -- PDF, part 1: the file.

   A PDF is a heap of numbered objects (numbers, names, lists, dictionaries,
   streams of packed bytes) and a table at its end that says where each one is.
   This part finds and unpacks them and lists the pages; pdfdraw.c draws.

   The file may be damaged or made to do harm: every number from it is checked,
   memory and nesting have limits. When the table is broken, the file is searched
   for its objects. Protected files are read when they open without a password. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include "pdf.h"
#include "crypt.h"
#include "image.h"

#define MOST_OBJECTS 8000000
#define MOST_PAGES 100000
static Obj nothing;                                         /* what is not there */

/* --- Memory --------------------------------------------------------------------------- */
struct Block { Block *next; size_t n; char d[]; };
void *pdf_arena_get(Arena *a, size_t n) {
    void *r;
    n = (n + 15) & ~(size_t)15;
    if (!a->first || a->used + n > a->first->n) {
        size_t size = n > 65536 ? n : 65536;
        Block *b;
        if (a->all + size > a->most || !(b = malloc(sizeof(Block) + size))) return 0;
        b->next = a->first;
        b->n = size;
        a->first = b;
        a->all += size;
        a->used = 0;
    }
    r = a->first->d + a->used;
    a->used += n;
    memset(r, 0, n);
    return r;
}
void pdf_arena_free(Arena *a) {
    while (a->first) { Block *b = a->first; a->first = b->next; free(b); }
    a->used = a->all = 0;
}

void pdf_arena_clear(Arena *a) {
    if (a->first && !a->first->next && a->first->n <= 65536) a->used = 0; else pdf_arena_free(a);
}

void pdf_note(CPdf *p, const char *t) { if (!p->note[0]) snprintf(p->note, sizeof(p->note), "%s", t); }

/* --- Reading objects -------------------------------------------------------------------- */
static int is_space(int c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
static int is_mark(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
static int hex(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

void pdf_lex_space(Lex *l) {
    while (l->i < l->n) {
        if (is_space(l->d[l->i])) l->i++;
        else if (l->d[l->i] == '%') while (l->i < l->n && l->d[l->i] != '\n' && l->d[l->i] != '\r') l->i++;
        else break;
    }
}

static size_t decipher(CPdf *p, int how, int num, int gen, unsigned char *d, size_t n);

static int lex_text(Lex *l, Obj *o) {                       /* (text) or <hex> */
    size_t i = l->i + 1, k = 0, max;
    char *s;
    if (l->d[l->i] == '<') {
        size_t e = i;
        int half = -1;
        while (e < l->n && l->d[e] != '>') e++;
        s = pdf_arena_get(l->a, (e - i) / 2 + 2);
        if (!s) return 0;
        for (; i < e; i++) { int h = hex(l->d[i]); if (h < 0) continue; if (half < 0) half = h; else { s[k++] = (char)(half << 4 | h); half = -1; } }
        if (half >= 0) s[k++] = (char)(half << 4);
        l->i = e < l->n ? e + 1 : e;
    } else {
        int deep = 1;
        size_t e = i;
        while (e < l->n && deep) { int c = l->d[e]; if (c == '\\') e++; else if (c == '(') deep++; else if (c == ')') deep--; e++; }
        max = e - i;
        s = pdf_arena_get(l->a, max + 2);
        if (!s) return 0;
        deep = 1;
        while (i < l->n) {
            int c = l->d[i++];
            if (c == '\\' && i < l->n) {
                c = l->d[i++];
                if (c >= '0' && c <= '7') {
                    int v = c - '0';
                    for (int q = 0; q < 2 && i < l->n && l->d[i] >= '0' && l->d[i] <= '7'; q++) v = v * 8 + l->d[i++] - '0';
                    c = v;
                } else if (c == '\r') { if (i < l->n && l->d[i] == '\n') i++; continue; }
                else if (c == '\n') continue;
                else c = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
            } else if (c == '(') deep++;
            else if (c == ')') { if (!--deep) break; }
            else if (c == '\r') { if (i < l->n && l->d[i] == '\n') i++; c = '\n'; }
            if (k < max) s[k++] = (char)c;
        }
        l->i = i;
    }
    if (l->num && l->pdf && l->pdf->cipher) k = decipher(l->pdf, l->pdf->cipher_text, l->num, l->gen, (unsigned char *)s, k);
    s[k] = 0;
    o->t = O_TEXT;
    o->v.s = s;
    o->n = (int)k;
    return 1;
}

static int lex_name(Lex *l, Obj *o) {
    size_t e = l->i + 1, k = 0;
    char *s;
    while (e < l->n && !is_space(l->d[e]) && !is_mark(l->d[e])) e++;
    s = pdf_arena_get(l->a, e - l->i + 1);
    if (!s) return 0;
    for (size_t i = l->i + 1; i < e; i++) {
        if (l->d[i] == '#' && i + 2 < e && i + 2 < l->n && hex(l->d[i + 1]) >= 0 && hex(l->d[i + 2]) >= 0) { s[k++] = (char)(hex(l->d[i + 1]) << 4 | hex(l->d[i + 2])); i += 2; }
        else s[k++] = (char)l->d[i];
    }
    s[k] = 0;
    l->i = e;
    o->t = O_NAME;
    o->v.s = s;
    o->n = (int)k;
    return 1;
}

static int lex_number(Lex *l, Obj *o) {
    size_t i = l->i;
    int minus = 0, digits = 0;
    double v = 0, part = 1;
    while (i < l->n && (l->d[i] == '+' || l->d[i] == '-')) { if (l->d[i] == '-') minus = 1; i++; }
    for (; i < l->n && isdigit(l->d[i]); i++, digits++) v = v * 10 + l->d[i] - '0';
    o->t = O_INT;
    if (i < l->n && l->d[i] == '.') {
        o->t = O_REAL;
        for (i++; i < l->n && (isdigit(l->d[i]) || l->d[i] == '-'); i++) { if (l->d[i] == '-') { while (i < l->n && (isdigit(l->d[i]) || l->d[i] == '-')) i++; break; } part /= 10; v += (l->d[i] - '0') * part; digits++; }
    }
    if (!digits) return 0;
    if (minus) v = -v;
    if (v > 1e15 || v < -1e15) { v = 0; }
    if (o->t == O_INT) o->v.i = (long)v; else o->v.r = v;
    l->i = i;
    return 1;
}

static int lex_list(Lex *l, Obj *o, int dict) {             /* [ ... ] or << ... >> */
    Obj *v = 0;
    int n = 0, cap = 0, ok = 1;
    l->i += dict ? 2 : 1;
    if (++l->depth > 60) { l->depth--; return 0; }
    for (;;) {
        Obj x;
        pdf_lex_space(l);
        if (l->i >= l->n) break;
        if (dict ? l->d[l->i] == '>' && l->i + 1 < l->n && l->d[l->i + 1] == '>' : l->d[l->i] == ']') { l->i += dict ? 2 : 1; break; }
        if (!pdf_lex_obj(l, &x)) { ok = 0; break; }
        if (x.t == O_WORD) {
            if (x.n == 1 && x.v.s[0] == 'R' && n >= 2 && v[n - 1].t == O_INT && v[n - 2].t == O_INT) {
                long num = v[n - 2].v.i, gen = v[n - 1].v.i;
                n -= 2;
                memset(&x, 0, sizeof(x));
                x.t = O_REF;
                x.v.i = num;
                x.n = (int)gen;
            } else if (dict && (!strcmp(x.v.s, "endobj") || !strcmp(x.v.s, "stream"))) { l->i -= (size_t)x.n; break; }     /* the end was forgotten */
            else continue;
        }
        if (n == cap) {
            Obj *q = cap > 4000000 ? 0 : realloc(v, (size_t)(cap = cap * 2 + 16) * sizeof(Obj));
            if (!q) { ok = 0; break; }
            v = q;
        }
        v[n++] = x;
    }
    l->depth--;
    o->t = dict ? O_DICT : O_LIST;
    o->n = dict ? n / 2 : n;
    o->v.a = n ? pdf_arena_get(l->a, (size_t)n * sizeof(Obj)) : 0;
    if (o->v.a) memcpy(o->v.a, v, (size_t)n * sizeof(Obj)); else o->n = 0;
    free(v);
    return ok;
}

int pdf_lex_obj(Lex *l, Obj *o) {
    int c;
    size_t e;
    memset(o, 0, sizeof(*o));
    pdf_lex_space(l);
    if (l->i >= l->n) return 0;
    c = l->d[l->i];
    if (c == '/') return lex_name(l, o);
    if (c == '(') return lex_text(l, o);
    if (c == '<') return l->i + 1 < l->n && l->d[l->i + 1] == '<' ? lex_list(l, o, 1) : lex_text(l, o);
    if (c == '[') return lex_list(l, o, 0);
    if ((isdigit(c) || c == '+' || c == '-' || c == '.') && lex_number(l, o)) return 1;
    e = l->i + 1;
    if (!is_mark(c)) while (e < l->n && !is_space(l->d[e]) && !is_mark(l->d[e])) e++;
    o->t = O_WORD;
    o->n = (int)(e - l->i);
    if (o->n > 127) o->n = 127;
    o->v.s = pdf_arena_get(l->a, (size_t)o->n + 1);
    if (!o->v.s) return 0;
    memcpy(o->v.s, l->d + l->i, (size_t)o->n);
    l->i = e;
    if (!strcmp(o->v.s, "true") || !strcmp(o->v.s, "false")) { int yes = o->v.s[0] == 't'; o->t = O_BOOL; o->v.i = yes; }
    else if (!strcmp(o->v.s, "null")) { o->t = O_NULL; o->v.i = 0; }
    return 1;
}

/* --- Looking things up --------------------------------------------------------------------- */
static Obj *load(CPdf *p, int num);
Obj *pdf_get(CPdf *p, const Obj *o) {
    for (int i = 0; o && o->t == O_REF; i++) {
        if (i > 20 || o->v.i <= 0 || o->v.i >= p->count) return &nothing;
        o = load(p, (int)o->v.i);
    }
    return o ? (Obj *)o : &nothing;
}
const Obj *pdf_raw(const Obj *d, const char *key) {
    if (d && (d->t == O_DICT || d->t == O_STREAM)) for (int i = 0; i < d->n; i++) if (d->v.a[2 * i].t == O_NAME && !strcmp(d->v.a[2 * i].v.s, key)) return &d->v.a[2 * i + 1];
    return 0;
}
Obj *pdf_key(CPdf *p, const Obj *d, const char *key) { const Obj *o = pdf_raw(pdf_get(p, d), key); return o ? pdf_get(p, o) : &nothing; }
Obj *pdf_at(CPdf *p, const Obj *l, int i) { return l && l->t == O_LIST && i >= 0 && i < l->n ? pdf_get(p, &l->v.a[i]) : &nothing; }
double pdf_num(const Obj *o, double otherwise) { return o->t == O_INT ? (double)o->v.i : o->t == O_REAL ? o->v.r : otherwise; }
int pdf_is(const Obj *o, const char *name) { return o->t == O_NAME && !strcmp(o->v.s, name); }
int pdf_numbers(CPdf *p, const Obj *l, float *v, int max) {
    int n = l->t == O_LIST ? l->n < max ? l->n : max : 0;
    for (int i = 0; i < n; i++) v[i] = (float)pdf_num(pdf_at(p, l, i), 0);
    return n;
}

/* an object at a place in the file: "12 0 obj ..." */
static Obj *read_at(CPdf *p, size_t at, int num, int encrypted) {
    Lex l = {p->d, p->n, at, &p->a, 0, p, 0, 0};
    Obj a, b, c, *o;
    if (at >= p->n || !pdf_lex_obj(&l, &a) || !pdf_lex_obj(&l, &b) || !pdf_lex_obj(&l, &c) || a.t != O_INT || b.t != O_INT || c.t != O_WORD || strcmp(c.v.s, "obj")) return 0;
    if (num && a.v.i != num) return 0;
    if (encrypted) { l.num = (int)a.v.i; l.gen = (int)b.v.i; }
    o = pdf_arena_get(&p->a, sizeof(Obj));
    if (!o || !pdf_lex_obj(&l, o)) return 0;
    if (o->t == O_INT) {                                    /* "5 0 R" alone */
        Lex m = l;
        Obj g, r;
        if (pdf_lex_obj(&m, &g) && g.t == O_INT && pdf_lex_obj(&m, &r) && r.t == O_WORD && !strcmp(r.v.s, "R")) { o->t = O_REF; o->n = (int)g.v.i; }
    }
    if (o->t == O_DICT) {
        pdf_lex_space(&l);
        if (l.i + 6 <= l.n && !memcmp(l.d + l.i, "stream", 6)) {
            l.i += 6;
            if (l.i < l.n && l.d[l.i] == '\r') l.i++;
            if (l.i < l.n && l.d[l.i] == '\n') l.i++;
            o->t = O_STREAM;
            o->at = l.i;
            o->num = (int)a.v.i;
            o->gen = (int)b.v.i;
        }
    }
    return o;
}

static size_t find_text(const CPdf *p, size_t from, size_t to, const char *what) {        /* -> place, or the size of the file */
    size_t l = strlen(what);
    for (size_t i = from; i + l <= to; i++) if (p->d[i] == (unsigned char)*what && !memcmp(p->d + i, what, l)) return i;
    return p->n;
}

/* how long a stream is: what it says, if its end is really there */
static size_t stream_size(CPdf *p, const Obj *s) {
    long n = (long)pdf_num(pdf_key(p, s, "Length"), -1);
    size_t e;
    if (s->len) return s->len;
    if (n >= 0 && (size_t)n <= p->n - s->at) {
        size_t i = s->at + (size_t)n;
        while (i < p->n && is_space(p->d[i])) i++;
        if (i + 9 <= p->n && !memcmp(p->d + i, "endstream", 9)) return ((Obj *)s)->len = (size_t)n;
    }
    e = find_text(p, s->at, p->n, "endstream");
    if (e > s->at && p->d[e - 1] == '\n') e--;
    if (e > s->at && p->d[e - 1] == '\r') e--;
    return ((Obj *)s)->len = e - s->at;
}

static Obj *from_pack(CPdf *p, int num, int which) {        /* objects packed together in a stream */
    int k;
    Lex l = {0};
    Obj *o;
    for (k = 0; k < p->pack_n && p->packs[k].num != which; k++) ;
    if (k == p->pack_n) {
        Obj ref = {0}, *s, a, b;
        void *q;
        ref.t = O_REF;
        ref.v.i = which;
        if (which <= 0 || which >= p->count || p->x[which].kind != 1) return 0;
        s = pdf_get(p, &ref);
        if (s->t != O_STREAM) return 0;
        q = realloc(p->packs, (size_t)(k + 1) * sizeof(*p->packs));
        if (!q) return 0;
        p->packs = q;
        memset(&p->packs[k], 0, sizeof(p->packs[k]));
        p->packs[k].num = which;
        p->pack_n++;
        p->packs[k].d = pdf_data(p, s, &p->packs[k].n, 0, 0);
        p->packs[k].first = (int)pdf_num(pdf_key(p, s, "First"), 0);
        p->packs[k].count = (int)pdf_num(pdf_key(p, s, "N"), 0);
        if (!p->packs[k].d || p->packs[k].count < 0 || p->packs[k].count > 1000000 || p->packs[k].first < 0) { p->packs[k].count = 0; return 0; }
        p->packs[k].id = pdf_arena_get(&p->a, (size_t)p->packs[k].count * sizeof(int) + 4);
        p->packs[k].at = pdf_arena_get(&p->a, (size_t)p->packs[k].count * sizeof(int) + 4);
        if (!p->packs[k].id || !p->packs[k].at) { p->packs[k].count = 0; return 0; }
        l.d = p->packs[k].d; l.n = p->packs[k].n; l.a = &p->a;
        for (int i = 0; i < p->packs[k].count; i++) {
            if (!pdf_lex_obj(&l, &a) || !pdf_lex_obj(&l, &b) || a.t != O_INT || b.t != O_INT) { p->packs[k].count = i; break; }
            p->packs[k].id[i] = (int)a.v.i;
            p->packs[k].at[i] = (int)b.v.i;
        }
    }
    for (int i = 0; i < p->packs[k].count; i++)
        if (p->packs[k].id[i] == num) {
            long at = (long)p->packs[k].first + p->packs[k].at[i];
            if (at < 0 || (size_t)at >= p->packs[k].n) return 0;
            memset(&l, 0, sizeof(l));
            l.d = p->packs[k].d; l.n = p->packs[k].n; l.i = (size_t)at; l.a = &p->a;
            o = pdf_arena_get(&p->a, sizeof(Obj));
            return o && pdf_lex_obj(&l, o) && o->t != O_WORD ? o : 0;
        }
    return 0;
}

static void rebuild(CPdf *p);
static Obj *load(CPdf *p, int num) {
    Entry *e = &p->x[num];
    Obj *o = 0;
    if (e->o) return e->o;
    if (e->busy || !e->kind) return &nothing;
    e->busy = 1;
    if (e->kind == 1) {
        o = read_at(p, e->at, num, 1);
        if (!o) { rebuild(p); e = &p->x[num]; if (e->kind == 1) o = read_at(p, e->at, num, 1); }        /* the table is wrong: look for yourself */
    } else if (e->kind == 2) o = from_pack(p, num, (int)e->at);
    e = &p->x[num];
    e->busy = 0;
    e->o = o ? o : &nothing;
    return e->o;
}

/* --- The table of objects -------------------------------------------------------------------- */
static int room(CPdf *p, long n) {                          /* for objects up to number n - 1 */
    Entry *x;
    if (n <= p->count) return 1;
    if (n > MOST_OBJECTS) return 0;
    x = realloc(p->x, (size_t)n * sizeof(Entry));
    if (!x) return 0;
    memset(x + p->count, 0, (size_t)(n - p->count) * sizeof(Entry));
    p->x = x;
    p->count = (int)n;
    return 1;
}

static void trailer_add(CPdf *p, const Obj *t) {            /* the newest one counts, older ones fill gaps */
    Obj *v;
    int n = p->trailer.n;
    if (t->t != O_DICT && t->t != O_STREAM) return;
    v = pdf_arena_get(&p->a, (size_t)(n + t->n) * 2 * sizeof(Obj) + 1);
    if (!v) return;
    if (n) memcpy(v, p->trailer.v.a, (size_t)n * 2 * sizeof(Obj));
    for (int i = 0; i < t->n; i++) if (t->v.a[2 * i].t == O_NAME && !pdf_raw(&p->trailer, t->v.a[2 * i].v.s)) { v[2 * n] = t->v.a[2 * i]; v[2 * n + 1] = t->v.a[2 * i + 1]; n++; }
    p->trailer.t = O_DICT;
    p->trailer.v.a = v;
    p->trailer.n = n;
}

static int table_stream(CPdf *p, Obj *s) {                  /* the new kind: the table is a packed stream */
    float w[3] = {0}, idx[2000];
    size_t n = 0, at = 0;
    unsigned char *d;
    int parts, wide;
    if (s->t != O_STREAM || pdf_numbers(p, pdf_key(p, s, "W"), w, 3) < 3) return 0;
    for (int i = 0; i < 3; i++) if (w[i] < 0 || w[i] > 8) return 0;
    wide = (int)(w[0] + w[1] + w[2]);
    if (!wide) return 0;
    parts = pdf_numbers(p, pdf_key(p, s, "Index"), idx, 2000) / 2;
    if (!parts) { idx[0] = 0; idx[1] = (float)pdf_num(pdf_key(p, s, "Size"), 0); parts = 1; }
    d = pdf_data(p, s, &n, 0, 0);
    if (!d) return 0;
    for (int k = 0; k < parts; k++) {
        long first = (long)idx[2 * k], c = (long)idx[2 * k + 1];
        if (first < 0 || c < 0 || !room(p, first + (c < (long)(n / (size_t)wide) ? c : (long)(n / (size_t)wide)))) break;
        for (long i = 0; i < c && at + (size_t)wide <= n; i++) {
            unsigned long long f[3] = {1, 0, 0};
            for (int j = 0; j < 3; j++) { if (w[j] > 0) f[j] = 0; for (int b = 0; b < (int)w[j]; b++) f[j] = f[j] << 8 | d[at++]; }
            if (first + i < p->count && !p->x[first + i].kind && (f[0] == 1 || f[0] == 2)) { p->x[first + i].kind = (unsigned char)f[0]; p->x[first + i].at = (size_t)f[1]; p->x[first + i].gen = (unsigned)f[2]; }
            else if (first + i < p->count && !p->x[first + i].kind && f[0] == 0) p->x[first + i].kind = 3;          /* free: an older table must not bring it back */
        }
    }
    free(d);
    trailer_add(p, s);
    return 1;
}

static int read_table(CPdf *p, size_t at) {
    long next[64];
    int n = 0;
    size_t seen[256];
    int seens = 0;
    next[n++] = (long)at;
    while (n && seens < 256) {
        Lex l = {p->d, p->n, 0, &p->a, 0, p, 0, 0};
        Obj o, *t;
        at = (size_t)next[--n];
        for (int i = 0; i < seens; i++) if (seen[i] == at) goto skip;
        seen[seens++] = at;
        if (at >= p->n) return seens > 1;
        l.i = at;
        pdf_lex_space(&l);
        if (l.i + 4 <= l.n && !memcmp(l.d + l.i, "xref", 4)) {
            l.i += 4;
            for (;;) {
                Obj a, b;
                if (!pdf_lex_obj(&l, &a)) return 0;
                if (a.t == O_WORD) { if (strcmp(a.v.s, "trailer")) return 0; break; }
                if (a.t != O_INT || !pdf_lex_obj(&l, &b) || b.t != O_INT || a.v.i < 0 || b.v.i < 0 || (size_t)b.v.i > p->n / 10 || !room(p, a.v.i + b.v.i)) return 0;
                for (long i = a.v.i; i < a.v.i + b.v.i; i++) {
                    Obj x, g, k;
                    if (!pdf_lex_obj(&l, &x) || !pdf_lex_obj(&l, &g) || !pdf_lex_obj(&l, &k) || x.t != O_INT || k.t != O_WORD) return 0;
                    if (p->x[i].kind) continue;
                    if (k.v.s[0] == 'n' && x.v.i > 0) { p->x[i].kind = 1; p->x[i].at = (size_t)x.v.i; p->x[i].gen = (unsigned)g.v.i; } else p->x[i].kind = 3;
                }
            }
            if (!pdf_lex_obj(&l, &o) || o.t != O_DICT) return 0;
            trailer_add(p, &o);
            t = &o;
        } else {
            t = read_at(p, at, 0, 0);
            if (!t || !table_stream(p, t)) return 0;
        }
        { const Obj *q = pdf_raw(t, "Prev"); if (q && pdf_num(q, 0) > 0 && n < 62) next[n++] = (long)pdf_num(q, 0); }
        { const Obj *q = pdf_raw(t, "XRefStm"); if (q && pdf_num(q, 0) > 0 && n < 62) next[n++] = (long)pdf_num(q, 0); }
    skip:;
    }
    return 1;
}

static void rebuild(CPdf *p) {                              /* go through the whole file and note every "12 0 obj" */
    static const char word[] = "obj";
    if (p->x && p->count && p->x[0].busy == 77) return;     /* done before */
    for (int i = 0; i < p->count; i++) if (!p->x[i].o) p->x[i].kind = 0;
    for (size_t i = 3; i + 3 <= p->n; i++) {
        size_t k = i;
        long num = 0, f = 1;
        if (p->d[i] != 'o' || memcmp(p->d + i, word, 3) || (i + 3 < p->n && isalpha(p->d[i + 3])) || p->d[i - 1] == 'd') continue;
        while (k > 0 && is_space(p->d[k - 1])) k--;
        if (k == 0 || !isdigit(p->d[k - 1])) continue;
        while (k > 0 && isdigit(p->d[k - 1])) k--;
        if (k == 0 || !is_space(p->d[k - 1])) continue;
        while (k > 0 && is_space(p->d[k - 1])) k--;
        if (k == 0 || !isdigit(p->d[k - 1])) continue;
        while (k > 0 && isdigit(p->d[k - 1]) && f <= 100000000) { k--; num += (p->d[k] - '0') * f; f *= 10; }
        if (num <= 0 || !room(p, num + 1)) continue;
        if (!p->x[num].o) { p->x[num].kind = 1; p->x[num].at = k; }
    }
    for (size_t i = find_text(p, 0, p->n, "trailer"); i < p->n; i = find_text(p, i + 7, p->n, "trailer")) {
        Lex l = {p->d, p->n, i + 7, &p->a, 0, p, 0, 0};
        Obj o;
        if (pdf_lex_obj(&l, &o) && o.t == O_DICT) trailer_add(p, &o);
    }
    room(p, 1);
    if (p->count) p->x[0].busy = 77;
    for (int i = 1; i < p->count; i++) {                    /* objects inside object streams, and tables that know the root */
        Obj *o;
        if (p->x[i].kind != 1 || p->x[i].o) continue;
        o = read_at(p, p->x[i].at, i, 0);
        if (!o || o->t != O_STREAM) { if (o && o->t == O_DICT && pdf_raw(o, "Type") && pdf_is(pdf_raw(o, "Type"), "Catalog") && !pdf_raw(&p->trailer, "Root")) {
                Obj t = {0}, kv[2];
                memset(kv, 0, sizeof(kv));
                kv[0].t = O_NAME; kv[0].v.s = "Root";
                kv[1].t = O_REF; kv[1].v.i = i;
                t.t = O_DICT; t.n = 1; t.v.a = kv;
                trailer_add(p, &t);
            }
            continue;
        }
        if (pdf_raw(o, "Type") && pdf_is(pdf_raw(o, "Type"), "XRef")) trailer_add(p, o);
        if (pdf_raw(o, "Type") && pdf_is(pdf_raw(o, "Type"), "ObjStm") && !p->cipher) {
            from_pack(p, -1, i);
            for (int k = 0; k < p->pack_n; k++) if (p->packs[k].num == i)
                for (int j = 0; j < p->packs[k].count; j++) { int id = p->packs[k].id[j]; if (id > 0 && room(p, id + 1) && !p->x[id].kind) { p->x[id].kind = 2; p->x[id].at = (size_t)i; } }
        }
    }
}

/* --- Protected files ---------------------------------------------------------------------------- */
static size_t decipher(CPdf *p, int how, int num, int gen, unsigned char *d, size_t n) {
    unsigned char k[48], h[16];
    int l = p->key_n;
    if (!how) return n;
    if (how == 3) { if (n < 16) return 0; memcpy(h, d, 16); n = crypt_aes_decrypt(p->key, 256, h, d + 16, n - 16, 1); memmove(d, d + 16, n); return n; }
    memcpy(k, p->key, (size_t)l);
    k[l++] = (unsigned char)num; k[l++] = (unsigned char)(num >> 8); k[l++] = (unsigned char)(num >> 16);
    k[l++] = (unsigned char)gen; k[l++] = (unsigned char)(gen >> 8);
    if (how == 2) { memcpy(k + l, "sAlT", 4); l += 4; }
    crypt_md5(k, (size_t)l, h);
    l = p->key_n + 5 > 16 ? 16 : p->key_n + 5;
    if (how == 1) { crypt_rc4(h, l, d, n); return n; }
    if (n < 16) return 0;
    { unsigned char iv[16]; memcpy(iv, d, 16); n = crypt_aes_decrypt(h, 128, iv, d + 16, n - 16, 1); memmove(d, d + 16, n); }
    return n;
}

static void hash_r6(const unsigned char *in, int n, unsigned char out[32], int r) {       /* the slow way from a password to a key (AES-256); the password is empty */
    unsigned char k[64], *e;
    int kn = 32;
    crypt_sha2(256, in, (size_t)n, k);
    if (r >= 6 && (e = malloc(64 * 64))) {
        for (int i = 0; ; i++) {
            int sum = 0;
            for (int j = 0; j < 64; j++) memcpy(e + j * kn, k, (size_t)kn);
            crypt_aes_encrypt(k, 128, k + 16, e, (size_t)(64 * kn));
            for (int j = 0; j < 16; j++) sum += e[j];
            sum %= 3;
            {
                int last = e[64 * kn - 1], was = 64 * kn;
                kn = sum == 0 ? 32 : sum == 1 ? 48 : 64;
                crypt_sha2(kn * 8, e, (size_t)was, k);
                if (i >= 63 && last <= i - 32) break;
            }
        }
        free(e);
    }
    memcpy(out, k, 32);
}

static int unlock(CPdf *p) {                                /* 0 = it can be read, -1 = a password is needed, -2 = an unknown cipher */
    static const unsigned char pad[33] = "\x28\xBF\x4E\x5E\x4E\x75\x8A\x41\x64\x00\x4E\x56\xFF\xFA\x01\x08\x2E\x2E\x00\xB6\xD0\x68\x3E\x80\x2F\x0C\xA9\xFE\x64\x53\x69\x7A";
    Obj *e = pdf_key(p, &p->trailer, "Encrypt"), *o, *u, *id, *cf;
    int v, r, bits, how;
    long perm;
    if (e->t != O_DICT) return 0;
    if (!pdf_is(pdf_key(p, e, "Filter"), "Standard")) return -2;
    v = (int)pdf_num(pdf_key(p, e, "V"), 0);
    r = (int)pdf_num(pdf_key(p, e, "R"), 0);
    bits = (int)pdf_num(pdf_key(p, e, "Length"), 40);
    perm = (long)pdf_num(pdf_key(p, e, "P"), 0);
    o = pdf_key(p, e, "O");
    u = pdf_key(p, e, "U");
    if (o->t != O_TEXT || u->t != O_TEXT) return -2;
    how = v == 1 || v == 2 ? 1 : 0;
    if (v == 4 || v == 5) {
        cf = pdf_key(p, pdf_key(p, e, "CF"), "StdCF");
        for (int k = 0; k < 2; k++) {
            Obj *which = pdf_key(p, e, k ? "StrF" : "StmF"), *m = pdf_key(p, which->t == O_NAME && strcmp(which->v.s, "StdCF") ? pdf_key(p, pdf_key(p, e, "CF"), which->v.s) : cf, "CFM");
            int h = which->t != O_NAME || pdf_is(which, "Identity") ? 0 : pdf_is(m, "V2") ? 1 : pdf_is(m, "AESV2") ? 2 : pdf_is(m, "AESV3") ? 3 : -1;
            if (h < 0) return -2;
            if (k) p->cipher_text = h; else how = h;
        }
        if (v == 4) bits = 128;
    } else p->cipher_text = how;
    if (v < 1 || v == 3 || v > 5) return -2;
    if (v == 5) {
        unsigned char in[16], k[32], iv[16] = {0};
        Obj *ue = pdf_key(p, e, "UE");
        if (u->n < 48 || ue->t != O_TEXT || ue->n < 32) return -2;
        memcpy(in, u->v.s + 32, 8);
        hash_r6(in, 8, k, r);
        if (memcmp(k, u->v.s, 32)) return -1;
        memcpy(in, u->v.s + 40, 8);
        hash_r6(in, 8, k, r);
        memcpy(p->key, ue->v.s, 32);
        crypt_aes_decrypt(k, 256, iv, p->key, 32, 0);
        p->key_n = 32;
    } else {
        unsigned char in[256], h[16], t[16], *q = in;
        if (o->n < 32 || u->n < 16) return -2;
        if (v == 1) bits = 40;
        if (bits < 40 || bits > 128) bits = 128;
        p->key_n = bits / 8;
        memcpy(q, pad, 32); q += 32;
        memcpy(q, o->v.s, 32); q += 32;
        for (int i = 0; i < 4; i++) *q++ = (unsigned char)(perm >> (8 * i));
        id = pdf_at(p, pdf_key(p, &p->trailer, "ID"), 0);
        if (id->t == O_TEXT) { int n = id->n > 64 ? 64 : id->n; memcpy(q, id->v.s, (size_t)n); q += n; }
        { Obj *meta = pdf_key(p, e, "EncryptMetadata"); if (r >= 4 && meta->t == O_BOOL && !meta->v.i) { memset(q, 0xFF, 4); q += 4; } }
        crypt_md5(in, (size_t)(q - in), h);
        if (r >= 3) for (int i = 0; i < 50; i++) crypt_md5(h, (size_t)p->key_n, h);
        memcpy(p->key, h, (size_t)p->key_n);
        /* does the empty password fit? */
        if (r == 2) { unsigned char x[32]; memcpy(x, pad, 32); crypt_rc4(p->key, p->key_n, x, 32); if (u->n < 32 || memcmp(x, u->v.s, 32)) return -1; }
        else {
            memcpy(in, pad, 32);
            if (id->t == O_TEXT) { int n = id->n > 64 ? 64 : id->n; memcpy(in + 32, id->v.s, (size_t)n); crypt_md5(in, (size_t)(32 + n), t); } else crypt_md5(in, 32, t);
            for (int i = 0; i < 20; i++) { unsigned char k[16]; for (int j = 0; j < p->key_n; j++) k[j] = p->key[j] ^ (unsigned char)i; crypt_rc4(k, p->key_n, t, 16); }
            if (memcmp(t, u->v.s, 16)) return -1;
        }
    }
    p->cipher = how ? how : p->cipher_text ? 9 : 0;         /* 9: only the texts */
    for (int i = 0; i < p->count; i++) if (p->x[i].o != e) p->x[i].o = 0;       /* what was read before had no key */
    return 0;
}

/* --- Unpacking ------------------------------------------------------------------------------------ */
#define MOST_DATA ((size_t)400 << 20)
/* The value of bits bits (1 ... 32) at bit number at of d (n bytes; behind them: 0), the highest first */
unsigned long long pdf_bits(const unsigned char *d, size_t n, size_t at, int bits) {
    unsigned long long v = 0;
    if (!(at & 7) && !(bits & 7)) {                             /* whole bytes: quicker */
        for (size_t i = at >> 3, e = i + (size_t)(bits >> 3); i < e; i++) v = v << 8 | (i < n ? d[i] : 0);
        return v;
    }
    for (int b = 0; b < bits; b++, at++) v = v << 1 | (at / 8 < n ? d[at / 8] >> (7 - at % 8) & 1 : 0);
    return v;
}
static void bits_put(unsigned char *d, size_t at, int bits, unsigned v) {
    for (int b = bits - 1; b >= 0; b--, at++) {
        unsigned char m = (unsigned char)(0x80 >> (at % 8));
        d[at / 8] = (unsigned char)(v >> b & 1 ? d[at / 8] | m : d[at / 8] & ~m);
    }
}

static unsigned char *predictor(CPdf *p, unsigned char *d, size_t *n, const Obj *how) {
    int kind = (int)pdf_num(pdf_key(p, how, "Predictor"), 1), colors = (int)pdf_num(pdf_key(p, how, "Colors"), 1);
    int bits = (int)pdf_num(pdf_key(p, how, "BitsPerComponent"), 8), cols = (int)pdf_num(pdf_key(p, how, "Columns"), 1);
    size_t row, rows, bpp, w = 0;
    unsigned char *out;
    if (kind < 2 || colors < 1 || colors > 32 || bits < 1 || bits > 16 || cols < 1 || cols > 1000000) return d;
    row = ((size_t)colors * (size_t)bits * (size_t)cols + 7) / 8;
    bpp = ((size_t)colors * (size_t)bits + 7) / 8;
    if (kind == 2) {                                        /* TIFF: each value is the difference to the same one on its left */
        size_t values = (size_t)colors * (size_t)cols;
        unsigned mask = (unsigned)((1ull << bits) - 1);
        for (size_t r = 0; r + row <= *n; r += row) {
            unsigned char *q = d + r;
            if (bits == 8) { for (size_t i = bpp; i < row; i++) q[i] = (unsigned char)(q[i] + q[i - bpp]); continue; }
            for (size_t i = (size_t)colors; i < values; i++)
                bits_put(q, i * (size_t)bits, bits, (unsigned)(pdf_bits(q, row, i * (size_t)bits, bits) + pdf_bits(q, row, (i - (size_t)colors) * (size_t)bits, bits)) & mask);
        }
        return d;
    }
    rows = (*n + row) / (row + 1);
    out = calloc(rows + 1, row);
    if (!out) return d;
    for (size_t r = 0; r < rows; r++) {                     /* PNG: each row says how it is made from the one above */
        const unsigned char *s = d + r * (row + 1);
        unsigned char *o = out + r * row;
        size_t have = *n - r * (row + 1);
        if (have < 2) break;
        have = have - 1 < row ? have - 1 : row;             /* (a short last row: as much as there is) */
        memcpy(o, s + 1, have);
        image_unfilter_row(o, r ? o - row : 0, have, (int)bpp, s[0]);
        w += have;
    }
    free(d);
    *n = w;
    return out;
}

typedef struct { unsigned char *d; size_t n, cap; } Out;
static int put(Out *o, int c) {
    if (o->n == o->cap) {
        size_t cap = o->cap * 2 + 4096;
        unsigned char *d = cap > MOST_DATA ? 0 : realloc(o->d, cap);
        if (!d) return 0;
        o->d = d;
        o->cap = cap;
    }
    o->d[o->n++] = (unsigned char)c;
    return 1;
}

static unsigned char *lzw(const unsigned char *in, size_t n, size_t *out_n, int early) {
    Out o = {0};
    struct { unsigned short before; unsigned char c; unsigned short len; } *t = calloc(4097, sizeof(*t));
    unsigned bits = 0;
    int nb = 0, size = 9, next = 258, old = -1;
    size_t i = 0;
    if (!t) return 0;
    for (int k = 0; k < 256; k++) { t[k].c = (unsigned char)k; t[k].len = 1; }
    for (;;) {
        int code, c, len;
        while (nb < size && i < n) { bits = bits << 8 | in[i++]; nb += 8; }
        if (nb < size) break;
        code = (int)(bits >> (nb - size) & ((1u << size) - 1));
        nb -= size;
        if (code == 257) break;
        if (code == 256) { size = 9; next = 258; old = -1; continue; }
        if (code > next || (code == next && old < 0) || (code >= 256 && code < 258)) break;
        c = code == next ? old : code;
        len = t[c].len + (code == next);
        for (int k = 0; k < len; k++) if (!put(&o, 0)) goto out;
        { size_t w = o.n - 1; int q = c; if (code == next) w--; for (int k = t[c].len; k > 0; k--, w--) { o.d[w] = t[q].c; if (k > 1) q = t[q].before; } if (code == next) o.d[o.n - 1] = t[q].c; }
        if (old >= 0 && next < 4096) { t[next].before = (unsigned short)old; t[next].c = o.d[o.n - (size_t)len]; t[next].len = (unsigned short)(t[old].len + 1); next++; }
        old = code;
        if (next + early >= 1 << size && size < 12) size++;
    }
out:
    free(t);
    *out_n = o.n;
    return o.d ? o.d : malloc(1);
}

static unsigned char *plain_filter(const char *f, const unsigned char *in, size_t n, size_t *out_n) {      /* the simple ones */
    Out o = {0};
    if (!strcmp(f, "ASCIIHexDecode") || !strcmp(f, "AHx")) {
        int half = -1;
        for (size_t i = 0; i < n && in[i] != '>'; i++) { int h = hex(in[i]); if (h < 0) continue; if (half < 0) half = h; else { put(&o, half << 4 | h); half = -1; } }
        if (half >= 0) put(&o, half << 4);
    } else if (!strcmp(f, "ASCII85Decode") || !strcmp(f, "A85")) {
        unsigned long v = 0;
        int k = 0;
        for (size_t i = 0; i < n && in[i] != '~'; i++) {
            if (is_space(in[i])) continue;
            if (in[i] == 'z' && !k) { for (int j = 0; j < 4; j++) put(&o, 0); continue; }
            if (in[i] < '!' || in[i] > 'u') continue;
            v = v * 85 + in[i] - '!';
            if (++k == 5) { for (int j = 3; j >= 0; j--) put(&o, (int)(v >> (8 * j) & 255)); v = 0; k = 0; }
        }
        if (k > 1) { for (int j = k; j < 5; j++) v = v * 85 + 84; for (int j = 0; j < k - 1; j++) put(&o, (int)(v >> (24 - 8 * j) & 255)); }
    } else {                                                /* RunLengthDecode */
        for (size_t i = 0; i < n && in[i] != 128;) {
            int c = in[i++];
            if (c < 128) { for (int k = 0; k <= c && i < n; k++) if (!put(&o, in[i++])) break; }
            else if (i < n) { for (int k = 0; k < 257 - c; k++) if (!put(&o, in[i])) break; i++; }
        }
    }
    *out_n = o.n;
    return o.d ? o.d : malloc(1);
}

unsigned char *pdf_data(CPdf *p, const Obj *s, size_t *out_n, const char **last, Obj **how) {
    Obj *f, *parms;
    unsigned char *d;
    size_t n;
    int count;
    if (last) *last = 0;
    *out_n = 0;
    if (s->t != O_STREAM || s->at > p->n) return 0;
    n = stream_size(p, s);
    d = malloc(n + 1);
    if (!d) return 0;
    memcpy(d, p->d + s->at, n);
    f = pdf_key(p, s, "Filter");
    if (f->t == O_NULL) f = pdf_key(p, s, "F");
    parms = pdf_key(p, s, "DecodeParms");
    if (parms->t == O_NULL) parms = pdf_key(p, s, "DP");
    if (p->cipher && p->cipher != 9 && s->num && !pdf_is(pdf_key(p, s, "Type"), "XRef")) n = decipher(p, p->cipher, s->num, s->gen, d, n);
    count = f->t == O_LIST ? f->n : f->t == O_NAME;
    for (int i = 0; i < count && i < 10; i++) {
        Obj *name = f->t == O_LIST ? pdf_at(p, f, i) : f, *set = parms->t == O_LIST ? pdf_at(p, parms, i) : i == 0 ? parms : &nothing;
        const char *w = name->t == O_NAME ? name->v.s : "";
        unsigned char *q = 0;
        size_t m = 0;
        if (!strcmp(w, "FlateDecode") || !strcmp(w, "Fl")) { q = c_inflate_zlib(d, n, &m); if (!q) q = calloc(1, 1); if (q) q = predictor(p, q, &m, set); }
        else if (!strcmp(w, "LZWDecode") || !strcmp(w, "LZW")) { q = lzw(d, n, &m, (int)pdf_num(pdf_key(p, set, "EarlyChange"), 1) != 0); if (q) q = predictor(p, q, &m, set); }
        else if (!strcmp(w, "ASCIIHexDecode") || !strcmp(w, "AHx") || !strcmp(w, "ASCII85Decode") || !strcmp(w, "A85") || !strcmp(w, "RunLengthDecode") || !strcmp(w, "RL")) q = plain_filter(w, d, n, &m);
        else if (!strcmp(w, "Crypt")) continue;
        else {                                              /* a packing for pictures: the drawing part knows it */
            if (last) { *last = w; if (how) *how = set; break; }
            free(d);
            return 0;
        }
        free(d);
        d = q;
        n = m;
        if (!d) return 0;
    }
    *out_n = n;
    return d;
}

/* --- Opening, pages ---------------------------------------------------------------------------------- */
static void add_page(CPdf *p, Obj *page, Obj *res, const float *box, const float *crop, int turn, int *cap) {
    Page *q;
    if (p->pages >= MOST_PAGES) return;
    if (p->pages == *cap) {
        Page *n = realloc(p->page, (size_t)(*cap * 2 + 64) * sizeof(Page));
        if (!n) return;
        p->page = n;
        *cap = *cap * 2 + 64;
    }
    q = &p->page[p->pages++];
    q->page = page;
    q->res = res;
    q->turn = (turn % 360 + 360) % 360 / 90;
    for (int k = 0; k < 4; k++) q->box[k] = box[k];
    {
        float b[4] = {crop[0], crop[1], crop[2], crop[3]};
        if (b[2] > b[0] && b[3] > b[1]) {                   /* only the part that is meant to be seen, within the paper */
            if (b[0] > q->box[0]) q->box[0] = b[0];
            if (b[1] > q->box[1]) q->box[1] = b[1];
            if (b[2] < q->box[2]) q->box[2] = b[2];
            if (b[3] < q->box[3]) q->box[3] = b[3];
        }
    }
    if (!(q->box[2] - q->box[0] >= 1) || !(q->box[3] - q->box[1] >= 1) || q->box[2] - q->box[0] > 20000 || q->box[3] - q->box[1] > 20000) { q->box[0] = q->box[1] = 0; q->box[2] = 612; q->box[3] = 792; }
}
static void box_of(CPdf *p, const Obj *o, float *box) {
    float v[4];
    if (pdf_numbers(p, o, v, 4) < 4) return;
    for (int k = 0; k < 4; k++) if (!(v[k] > -1e6f && v[k] < 1e6f)) return;
    box[0] = v[0] < v[2] ? v[0] : v[2]; box[2] = v[0] < v[2] ? v[2] : v[0];
    box[1] = v[1] < v[3] ? v[1] : v[3]; box[3] = v[1] < v[3] ? v[3] : v[1];
}
static void walk(CPdf *p, Obj *node, Obj *res, const float *media, const float *crop, int turn, int depth, int *cap, int *steps) {
    Obj *kids, *r = pdf_key(p, node, "Resources"), *t = pdf_key(p, node, "Rotate");
    float m[4], c[4];
    memcpy(m, media, sizeof(m));
    memcpy(c, crop, sizeof(c));
    if (depth > 50 || ++*steps > 2 * MOST_PAGES || node->t != O_DICT) return;
    if (r->t == O_DICT) res = r;
    if (t->t == O_INT) turn = (int)(t->v.i % 360);
    box_of(p, pdf_key(p, node, "MediaBox"), m);
    box_of(p, pdf_key(p, node, "CropBox"), c);
    kids = pdf_key(p, node, "Kids");
    if (kids->t == O_LIST && !pdf_is(pdf_key(p, node, "Type"), "Page")) { for (int i = 0; i < kids->n; i++) walk(p, pdf_at(p, kids, i), res, m, c, turn, depth + 1, cap, steps); return; }
    add_page(p, node, res, m, c, turn, cap);
}

static int find_pages(CPdf *p) {
    static const float letter[4] = {0, 0, 612, 792}, none[4] = {0};
    int cap = 0, steps = 0;
    Obj *root = pdf_key(p, &p->trailer, "Root");
    p->pages = 0;
    free(p->page);
    p->page = 0;
    walk(p, pdf_key(p, root, "Pages"), &nothing, letter, none, 0, 0, &cap, &steps);
    for (int i = 1; !p->pages && i < p->count; i++) {       /* the list of pages is gone: take every page there is */
        Obj ref = {0}, *o;
        ref.t = O_REF;
        ref.v.i = i;
        if (p->x[i].kind != 1 && p->x[i].kind != 2) continue;
        o = pdf_get(p, &ref);
        if (o->t == O_DICT && pdf_is(pdf_key(p, o, "Type"), "Page")) walk(p, o, &nothing, letter, none, 0, 0, &cap, &steps);
        steps = 0;
    }
    return p->pages;
}

CPdf *c_pdf_open(const void *data, size_t n, char *why, int max) {
    CPdf *p = calloc(1, sizeof(*p));
    size_t at = 0, e;
    int r;
    if (!p) return 0;
    p->d = data;
    p->n = n;
    p->a.most = (size_t)500 << 20;
    if (find_text(p, 0, n < 2048 ? n : 2048, "%PDF-") == n) { snprintf(why, (size_t)max, "This is not a PDF file."); c_pdf_close(p); return 0; }
    for (e = n > 2048 ? n - 2048 : 0; (e = find_text(p, e, n, "startxref")) < n; e += 9) at = e;
    if (at) {
        Lex l = {p->d, n, at + 9, &p->a, 0, p, 0, 0};
        Obj o;
        size_t start = find_text(p, 0, n < 2048 ? n : 2048, "%PDF-");       /* (some have something before it, and count from there) */
        if (!pdf_lex_obj(&l, &o) || o.t != O_INT || o.v.i < 0 || !read_table(p, (size_t)o.v.i) || !pdf_raw(&p->trailer, "Root")) {
            if (start && o.t == O_INT && o.v.i >= 0) read_table(p, (size_t)o.v.i + start);
            if (!pdf_raw(&p->trailer, "Root")) { memset(&p->trailer, 0, sizeof(p->trailer)); rebuild(p); }
        }
    } else rebuild(p);
    r = unlock(p);
    if (r < 0) { snprintf(why, (size_t)max, "%s", r == -1 ? "This PDF is protected with a password. Colibri cannot open it." : "This PDF is protected in a way that Colibri does not know."); c_pdf_close(p); return 0; }
    if (!find_pages(p)) { rebuild(p); find_pages(p); }
    if (!p->pages) { snprintf(why, (size_t)max, "The file is damaged: no page was found in it."); c_pdf_close(p); return 0; }
    {                                                       /* layers that are off */
        Obj *oc = pdf_key(p, pdf_key(p, pdf_key(p, &p->trailer, "Root"), "OCProperties"), "D");
        p->hidden = pdf_key(p, oc, "OFF");
    }
    return p;
}

void c_pdf_close(CPdf *p) {
    if (!p) return;
    pdf_fonts_free(p);
    pdf_pics_free(p);
    for (int i = 0; i < p->pack_n; i++) free(p->packs[i].d);
    free(p->packs);
    free(p->x);
    free(p->page);
    pdf_arena_free(&p->a);
    free(p);
}
int c_pdf_pages(const CPdf *p) { return p->pages; }
const char *c_pdf_note(const CPdf *p) { return p->note; }
void c_pdf_size(const CPdf *p, int page, float *w, float *h) {
    const Page *q;
    *w = 612; *h = 792;
    if (page < 1 || page > p->pages) return;
    q = &p->page[page - 1];
    *w = q->box[2] - q->box[0];
    *h = q->box[3] - q->box[1];
    if (q->turn & 1) { float t = *w; *w = *h; *h = t; }
}

/* a text of the file (title, author): UTF-16 with a mark, UTF-8 with a mark, or old bytes */
/* PDFDocEncoding, of texts without a byte order mark: Latin 1 but for these */
static int doc_char(int b) {
    static const unsigned short low[8] = {0x2D8, 0x2C7, 0x2C6, 0x2D9, 0x2DD, 0x2DB, 0x2DA, 0x2DC};       /* 0x18 ... 0x1F */
    static const unsigned short high[33] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030,
        0x201E, 0x201C, 0x201D, 0x2018, 0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x141, 0x152, 0x160, 0x178, 0x17D, 0x131, 0x142, 0x153,
        0x161, 0x17E, 0, 0x20AC};                                                                       /* 0x80 ... 0xA0 */
    if (b >= 0x18 && b <= 0x1F) return low[b - 0x18];
    if (b >= 0x80 && b <= 0xA0) return high[b - 0x80];
    return b;
}

int c_pdf_about(CPdf *p, const char *key, char *out, int max) {
    Obj *o = pdf_key(p, pdf_key(p, &p->trailer, "Info"), key);
    int k = 0;
    out[0] = 0;
    if (o->t != O_TEXT) return 0;
    if (o->n >= 2 && (((unsigned char)o->v.s[0] == 0xFE && (unsigned char)o->v.s[1] == 0xFF) || ((unsigned char)o->v.s[0] == 0xEF && (unsigned char)o->v.s[1] == 0xBB))) {
        size_t n;
        char *t = c_text_to_utf8(o->v.s, (size_t)o->n, &n);
        if (t) snprintf(out, (size_t)max, "%s", t);
        free(t);
    } else {
        for (int i = 0; i < o->n && k < max - 5; i++) { int c = doc_char((unsigned char)o->v.s[i]); if (c) k += c_utf8_encode(out + k, c); }
        out[k] = 0;
    }
    for (char *c = out; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
    return out[0] != 0;
}
