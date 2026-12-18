/* Colibri's file reader -- PDF, part 3: letters.

   A text in a PDF is a row of codes. Its font says which outline a code draws,
   how wide it is, and (often) which letter it means -- needed for searching and
   copying. The font itself usually lies in the file (outline.c reads it). When it
   does not, one of Colibri's own fonts stands in, squeezed to the widths that the
   file gives, so that the lines stay as they were. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "pdf.h"
#include "glyphs.h"
#include "ttf.h"


typedef struct { unsigned lo, hi, to; int bytes, text; } Range;         /* codes lo..hi -> to, to + 1 ...; text: the place of a longer one in texts, else -1 */
typedef struct { Range *r; int n, cap; Range space[16]; int spaces; int (*texts)[4]; int text_n, text_cap; } Map;

struct Font {
    Font *next;
    const Obj *obj;
    int kind;                           /* 1 simple, 2 big (two-byte codes), 3 letters drawn by the page's own orders */
    COutline *o, *o2;                   /* o2: for letters that a standing-in font does not have */
    unsigned char *data, *data2;
    int stands_in, symbolic, truetype;
    float slant, bolder;
    float w[256], dw;
    float *cw; int cw_n;                /* widths of the big kind, by number */
    Map cmap, uni;                      /* code -> number (big kind), code -> Unicode */
    int identity, wide;                 /* codes are the numbers; codes have two bytes */
    unsigned short *to_glyph; int to_glyph_n;
    const char *name[256];              /* the names of the letters, when the file gives them */
    unsigned short letter[256];         /* ... and what they are */
    int glyph[256];
    CPath **path; unsigned char *none; int paths;
    Obj *procs[256], *res;
    CMatrix m;
    float up, down;
};

/* --- Maps from codes to something ----------------------------------------------------- */
static void map_add(Map *m, unsigned lo, unsigned hi, unsigned to, int bytes, int text) {
    if (hi < lo || m->n > 400000) return;
    if (m->n == m->cap) {
        Range *r = realloc(m->r, (size_t)(m->cap * 2 + 64) * sizeof(Range));
        if (!r) return;
        m->r = r;
        m->cap = m->cap * 2 + 64;
    }
    m->r[m->n++] = (Range){lo, hi, to, bytes, text};
}
static int map_text(Map *m, const int *t, int n) {
    if (m->text_n == m->text_cap) {
        int (*q)[4] = m->text_cap > 200000 ? 0 : realloc(m->texts, (size_t)(m->text_cap * 2 + 32) * sizeof(*q));
        if (!q) return -1;
        m->texts = q;
        m->text_cap = m->text_cap * 2 + 32;
    }
    for (int i = 0; i < 4; i++) m->texts[m->text_n][i] = i < n ? t[i] : 0;
    return m->text_n++;
}
static int by_low(const void *a, const void *b) { const Range *p = a, *q = b; return p->bytes != q->bytes ? p->bytes - q->bytes : p->lo < q->lo ? -1 : p->lo > q->lo; }
static const Range *map_find(const Map *m, unsigned code, int bytes) {
    int lo = 0, hi = m->n;
    while (lo < hi) {
        int k = (lo + hi) / 2;
        const Range *r = &m->r[k];
        if (r->bytes < bytes || (r->bytes == bytes && r->hi < code)) lo = k + 1;
        else if (r->bytes > bytes || r->lo > code) hi = k;
        else return r;
    }
    return 0;
}
static unsigned number(const Obj *o) { unsigned v = 0; for (int i = 0; i < o->n && i < 4; i++) v = v << 8 | (unsigned char)o->v.s[i]; return v; }

static int letters(const Obj *o, int *out) {                /* UTF-16 bytes -> characters (at most 4) */
    int k = 0;
    for (int i = 0; i + 1 < o->n && k < 4; i += 2) {
        int c = (unsigned char)o->v.s[i] << 8 | (unsigned char)o->v.s[i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < o->n) { int d = (unsigned char)o->v.s[i + 2] << 8 | (unsigned char)o->v.s[i + 3]; c = 0x10000 + ((c & 0x3FF) << 10) + (d & 0x3FF); i += 2; }
        out[k++] = c;
    }
    if (o->n == 1) out[k++] = (unsigned char)o->v.s[0];
    return k;
}

static void map_read(CPdf *p, Map *m, const Obj *stream, int unicode) {
    size_t n;
    unsigned char *d = pdf_data(p, stream, &n, 0, 0);
    Arena tmp = {0};
    Lex l = {0};
    Obj v[3], o;
    int k = 0, mode = 0;                                    /* 1 codespace, 2 single, 3 range */
    if (!d) return;
    tmp.most = (size_t)200 << 20;
    l.d = d; l.n = n; l.a = &tmp;
    while (pdf_lex_obj(&l, &o)) {
        if (o.t == O_WORD) {
            const char *w = o.v.s;
            mode = !strcmp(w, "begincodespacerange") ? 1 : !strcmp(w, "beginbfchar") || !strcmp(w, "begincidchar") ? 2 : !strcmp(w, "beginbfrange") || !strcmp(w, "begincidrange") ? 3 : !strncmp(w, "end", 3) ? 0 : mode;
            k = 0;
            continue;
        }
        if (!mode) continue;
        v[k++] = o;
        if (mode == 1 && k == 2) {
            if (v[0].t == O_TEXT && v[1].t == O_TEXT && m->spaces < 16 && v[0].n >= 1 && v[0].n <= 4) m->space[m->spaces++] = (Range){number(&v[0]), number(&v[1]), 0, v[0].n, -1};
            k = 0;
        } else if (mode == 2 && k == 2) {
            if (v[0].t == O_TEXT) {
                if (!unicode) map_add(m, number(&v[0]), number(&v[0]), (unsigned)pdf_num(&v[1], 0), v[0].n, -1);
                else if (v[1].t == O_TEXT) { int t[4], c = letters(&v[1], t); if (c) map_add(m, number(&v[0]), number(&v[0]), (unsigned)t[0], v[0].n, c > 1 ? map_text(m, t, c) : -1); }
            }
            k = 0;
        } else if (mode == 3 && k == 3) {
            if (v[0].t == O_TEXT && v[1].t == O_TEXT) {
                unsigned lo = number(&v[0]), hi = number(&v[1]);
                if (!unicode) map_add(m, lo, hi, (unsigned)pdf_num(&v[2], 0), v[0].n, -1);
                else if (v[2].t == O_TEXT) {
                    int t[4], c = letters(&v[2], t);
                    if (c == 1) map_add(m, lo, hi, (unsigned)t[0], v[0].n, -1);
                    else if (c > 1) for (unsigned i = lo; i <= hi && i - lo < 256; i++) { map_add(m, i, i, (unsigned)t[0], v[0].n, map_text(m, t, c)); t[c - 1]++; }
                } else if (v[2].t == O_LIST) for (int i = 0; i < v[2].n && lo + (unsigned)i <= hi; i++) { int t[4], c = v[2].v.a[i].t == O_TEXT ? letters(&v[2].v.a[i], t) : 0; if (c) map_add(m, lo + (unsigned)i, lo + (unsigned)i, (unsigned)t[0], v[0].n, c > 1 ? map_text(m, t, c) : -1); }
            }
            k = 0;
        }
    }
    pdf_arena_free(&tmp);
    free(d);
    if (m->n) qsort(m->r, (size_t)m->n, sizeof(Range), by_low);
}

/* --- Fonts that stand in ----------------------------------------------------------------- */
static const short helvetica[95] = {278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556, 1015,
    667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556, 333,
    556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584};
static const short helvetica_bold[95] = {278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 333, 333, 584, 584, 584, 611, 975,
    722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556, 333,
    556, 611, 556, 611, 556, 333, 611, 611, 278, 278, 556, 278, 889, 611, 611, 611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584};
static const short times[95] = {250, 333, 408, 500, 500, 833, 778, 180, 333, 333, 500, 564, 250, 333, 250, 278, 500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 278, 278, 564, 564, 564, 444, 921,
    722, 667, 667, 722, 611, 556, 722, 722, 333, 389, 722, 611, 889, 722, 722, 556, 722, 667, 556, 611, 722, 722, 944, 722, 722, 611, 333, 278, 333, 469, 500, 333,
    444, 500, 444, 500, 444, 333, 500, 500, 278, 278, 500, 278, 778, 500, 500, 500, 500, 333, 389, 278, 500, 500, 722, 500, 500, 444, 480, 200, 480, 541};
static const short times_bold[95] = {250, 333, 555, 500, 500, 1000, 833, 278, 333, 333, 500, 570, 250, 333, 250, 278, 500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 333, 333, 570, 570, 570, 500, 930,
    722, 667, 722, 722, 667, 611, 778, 778, 389, 500, 778, 667, 944, 722, 778, 611, 778, 722, 556, 667, 722, 722, 1000, 722, 722, 667, 333, 278, 333, 581, 500, 333,
    500, 556, 444, 556, 444, 333, 500, 556, 278, 333, 556, 278, 833, 556, 500, 556, 556, 444, 389, 333, 556, 500, 722, 500, 500, 444, 394, 220, 394, 520};

static COutline *own_font(const char *name, unsigned char **data) {
    size_t n;
    COutline *o;
    *data = ttf_file(name, 32u << 20, &n);
    o = *data ? c_outline_open(*data, n) : 0;
    if (!o) { free(*data); *data = 0; }
    return o;
}

static int has(const char *s, const char *what) {           /* big or small letters alike */
    size_t l = strlen(what);
    for (; *s; s++) { size_t i = 0; while (i < l && s[i] && (s[i] | 32) == what[i]) i++; if (i == l) return 1; }
    return 0;
}

static void stand_in(Font *f, const char *name, int flags, int no_widths) {
    int bold = has(name, "bold") || has(name, "black") || has(name, "heavy") || has(name, "demi") || (flags & 0x40000);
    int mono = has(name, "cour") || has(name, "mono") || has(name, "consol") || has(name, "menlo") || (flags & 1);
    int serif = has(name, "times") || has(name, "serif") || has(name, "roman") || has(name, "georgia") || has(name, "garamond") || has(name, "palatino") || has(name, "book") || has(name, "cambria") || has(name, "minion") || (flags & 2);
    const short *w;
    if (has(name, "sans") || has(name, "arial") || has(name, "helvetica")) serif = 0;
    f->stands_in = 1;
    f->slant = has(name, "italic") || has(name, "oblique") || (flags & 0x40) ? 0.2f : 0;
    f->o = own_font(mono ? bold ? "JetBrainsMono-Bold" : "JetBrainsMono-Regular" : serif ? bold ? "SourceSerif4-Bold" : "SourceSerif4-Regular" : bold ? "Inter-SemiBold" : "Inter-Regular", &f->data);
    f->o2 = own_font(FONT_STAND_IN, &f->data2);
    if (no_widths) {
        w = serif ? bold ? times_bold : times : bold ? helvetica_bold : helvetica;
        for (int i = 0; i < 256; i++) {
            int c = f->letter[i];
            if (mono) f->w[i] = 0.6f;
            else if (c >= 32 && c < 127) f->w[i] = w[c - 32] / 1000.0f;
            else if (c && f->o) f->w[i] = c_outline_advance(f->o, c_outline_char(f->o, c)) * 0.95f;
        }
    }
}

/* --- Loading ------------------------------------------------------------------------------- */
static void encoding(CPdf *p, Font *f, const Obj *font, const char *base_name) {
    Obj *e = pdf_key(p, font, "Encoding"), *base = e->t == O_DICT ? pdf_key(p, e, "BaseEncoding") : e, *d = pdf_key(p, e, "Differences");
    const unsigned short *t = pdf_is(base, "WinAnsiEncoding") ? glyph_win : pdf_is(base, "MacRomanEncoding") ? glyph_mac : pdf_is(base, "StandardEncoding") ? glyph_standard : 0;
    int at = 0;
    if (!t && has(base_name, "symbol") && f->stands_in) t = glyph_symbol;
    else if (!t && has(base_name, "dingbats") && f->stands_in) t = glyph_dingbats;
    else if (!t && (f->stands_in || (f->truetype && !f->symbolic) || (e->t == O_DICT && !f->symbolic && !f->o))) t = glyph_standard;
    if (t) for (int i = 0; i < 256; i++) { f->letter[i] = t[i]; f->name[i] = t[i] ? glyph_name(t[i]) : 0; }
    for (int i = 0; d->t == O_LIST && i < d->n; i++) {
        Obj *o = pdf_at(p, d, i);
        if (o->t == O_INT) at = (int)o->v.i;
        else if (o->t == O_NAME) {
            if (at >= 0 && at < 256) { f->name[at] = o->v.s; f->letter[at] = (unsigned short)glyph_unicode(o->v.s); }
            at++;
        }
    }
}

static int simple_glyph(const Font *f, int code) {
    const COutline *o = f->o;
    const char *name = f->name[code];
    int g = -1, u = f->letter[code];
    if (!o) return -1;
    if (f->stands_in) { g = u ? c_outline_char(o, u) : 0; return g > 0 ? g : -1; }
    if (c_outline_kind(o) != C_OUTLINE_TRUETYPE) {
        if (name) g = c_outline_named(o, name);
        if (g < 0 && name && u) { const char *q = glyph_name(u); if (q && strcmp(q, name)) g = c_outline_named(o, q); }
        if (g < 0 && !name) g = c_outline_code(o, code);
        if (g < 0 && name && strcmp(name, ".notdef")) g = c_outline_code(o, code);
        return g;
    }
    if (!f->symbolic || name) {
        if (u) g = c_outline_mapped(o, 3, 1, u);
        if (g <= 0 && u) for (int m = 0; m < 256; m++) if (glyph_mac[m] == u) { g = c_outline_mapped(o, 1, 0, m); break; }
        if (g <= 0 && name) g = c_outline_named(o, name);
    }
    if (g <= 0) g = c_outline_mapped(o, 3, 0, code);
    if (g <= 0) g = c_outline_mapped(o, 3, 0, 0xF000 + code);
    if (g <= 0) g = c_outline_mapped(o, 1, 0, code);
    if (g <= 0) g = c_outline_mapped(o, 3, 1, u ? u : code);
    if (g <= 0) g = c_outline_mapped(o, 0, -1, u ? u : code);
    return g;
}

static void open_file(CPdf *p, Font *f, Obj *d) {           /* the font that lies in the file */
    static const char *const keys[] = {"FontFile2", "FontFile3", "FontFile"};
    for (int i = 0; i < 3 && !f->o; i++) {
        Obj *s = pdf_key(p, d, keys[i]);
        size_t n;
        if (s->t != O_STREAM) continue;
        f->data = pdf_data(p, s, &n, 0, 0);
        f->o = f->data ? c_outline_open(f->data, n) : 0;
        if (!f->o) { free(f->data); f->data = 0; }
    }
    if (f->o) f->truetype = c_outline_kind(f->o) == C_OUTLINE_TRUETYPE;
}

static void load_big(CPdf *p, Font *f, const Obj *font) {
    Obj *e = pdf_key(p, font, "Encoding"), *sub = pdf_at(p, pdf_key(p, font, "DescendantFonts"), 0), *d = pdf_key(p, sub, "FontDescriptor"), *w = pdf_key(p, sub, "W"), *map = pdf_key(p, sub, "CIDToGIDMap");
    Obj *name = pdf_key(p, sub, "BaseFont");
    f->kind = 2;
    f->wide = 1;
    f->identity = 1;
    if (e->t == O_STREAM) { f->identity = 0; map_read(p, &f->cmap, e, 0); }
    else if (e->t == O_NAME && strncmp(e->v.s, "Identity", 8)) pdf_note(p, "Some letters use a table that Colibri does not have; they may be wrong.");
    open_file(p, f, d);
    f->dw = (float)pdf_num(pdf_key(p, sub, "DW"), 1000) / 1000;
    for (int i = 0; w->t == O_LIST && i < w->n;) {
        int a = (int)pdf_num(pdf_at(p, w, i++), -1), b = -1;
        Obj *next = pdf_at(p, w, i++);
        float one = 0;
        if (next->t == O_LIST) b = a + next->n - 1; else { b = (int)pdf_num(next, -1); one = (float)pdf_num(pdf_at(p, w, i++), 0) / 1000; }
        if (a < 0 || b < a || b > 70000) continue;
        if (b >= f->cw_n) {
            float *q = realloc(f->cw, (size_t)(b + 257) * sizeof(float));
            if (!q) break;
            for (int k = f->cw_n; k < b + 257; k++) q[k] = f->dw;
            f->cw = q;
            f->cw_n = b + 257;
        }
        for (int k = a; k <= b; k++) f->cw[k] = next->t == O_LIST ? (float)pdf_num(pdf_at(p, next, k - a), 0) / 1000 : one;
    }
    if (map->t == O_STREAM) {
        size_t n;
        unsigned char *m = pdf_data(p, map, &n, 0, 0);
        if (m && (f->to_glyph = malloc(n + 2))) { f->to_glyph_n = (int)(n / 2); for (int i = 0; i < f->to_glyph_n; i++) f->to_glyph[i] = (unsigned short)(m[2 * i] << 8 | m[2 * i + 1]); }
        free(m);
    }
    if (!f->o) stand_in(f, name->t == O_NAME ? name->v.s : "", (int)pdf_num(pdf_key(p, d, "Flags"), 0), 0);
}

Font *pdf_font_load(CPdf *p, const Obj *font) {
    Font *f;
    Obj *sub = pdf_key(p, font, "Subtype"), *d = pdf_key(p, font, "FontDescriptor"), *w = pdf_key(p, font, "Widths"), *u = pdf_key(p, font, "ToUnicode"), *bn = pdf_key(p, font, "BaseFont");
    const char *name = bn->t == O_NAME ? bn->v.s : "";
    int first = (int)pdf_num(pdf_key(p, font, "FirstChar"), 0), flags = (int)pdf_num(pdf_key(p, d, "Flags"), 0);
    if (font->t != O_DICT) return 0;
    for (f = p->fonts; f; f = f->next) if (f->obj == font) return f;
    f = calloc(1, sizeof(*f));
    if (!f) return 0;
    f->next = p->fonts;
    p->fonts = f;
    f->obj = font;
    f->kind = 1;
    f->m = (CMatrix){0.001f, 0, 0, 0.001f, 0, 0};
    if (u->t == O_STREAM) map_read(p, &f->uni, u, 1);
    if (pdf_is(sub, "Type0")) load_big(p, f, font);
    else {
        float miss = (float)pdf_num(pdf_key(p, d, "MissingWidth"), 0) / 1000;
        f->symbolic = (flags & 4) != 0 && !(flags & 32);
        if (pdf_is(sub, "Type3")) {
            Obj *procs = pdf_key(p, font, "CharProcs");
            float v[6];
            f->kind = 3;
            if (pdf_numbers(p, pdf_key(p, font, "FontMatrix"), v, 6) == 6) f->m = (CMatrix){v[0], v[1], v[2], v[3], v[4], v[5]};
            f->res = pdf_key(p, font, "Resources");
            encoding(p, f, font, "");
            for (int i = 0; i < 256; i++) if (f->name[i]) { Obj *o = pdf_key(p, procs, f->name[i]); if (o->t == O_STREAM) f->procs[i] = o; }
        } else {
            open_file(p, f, d);
            if (!f->o) { f->stands_in = 1; encoding(p, f, font, name); stand_in(f, name, flags, w->t != O_LIST); }
            else encoding(p, f, font, name);
            for (int i = 0; i < 256; i++) f->glyph[i] = simple_glyph(f, i);
        }
        if (w->t == O_LIST) {
            for (int i = 0; i < 256; i++) f->w[i] = miss;
            for (int i = 0; i < w->n; i++) if (first + i >= 0 && first + i < 256) f->w[first + i] = (float)pdf_num(pdf_at(p, w, i), 0) * (f->kind == 3 ? 1 : 0.001f);
        } else if (!f->stands_in && f->o) for (int i = 0; i < 256; i++) f->w[i] = f->glyph[i] >= 0 ? c_outline_advance(f->o, f->glyph[i]) : 0;
    }
    f->up = (float)pdf_num(pdf_key(p, d, "Ascent"), 0) / 1000;
    f->down = (float)pdf_num(pdf_key(p, d, "Descent"), 0) / 1000;
    if (f->kind == 2) { Obj *q = pdf_key(p, pdf_at(p, pdf_key(p, font, "DescendantFonts"), 0), "FontDescriptor"); f->up = (float)pdf_num(pdf_key(p, q, "Ascent"), 0) / 1000; f->down = (float)pdf_num(pdf_key(p, q, "Descent"), 0) / 1000; }
    if (!(f->up > 0.3f && f->up < 1.5f)) f->up = 0.8f;
    if (f->down > 0) f->down = -f->down;
    if (!(f->down < -0.05f && f->down > -0.8f)) f->down = -0.2f;
    return f;
}

void pdf_fonts_free(CPdf *p) {
    while (p->fonts) {
        Font *f = p->fonts;
        p->fonts = f->next;
        c_outline_free(f->o);
        c_outline_free(f->o2);
        for (int i = 0; i < f->paths; i++) if (f->path[i]) { c_path_free(f->path[i]); free(f->path[i]); }
        free(f->path); free(f->data); free(f->data2); free(f->cw); free(f->to_glyph);
        free(f->cmap.r); free(f->cmap.texts); free(f->uni.r); free(f->uni.texts);
        free(f);
    }
}

/* --- Using them --------------------------------------------------------------------------------- */
int pdf_font_next(Font *f, const unsigned char *s, int n, Char *c) {
    const Range *r;
    memset(c, 0, sizeof(*c));
    if (f->kind != 2) {
        int code = s[0];
        c->code = code;
        c->bytes = 1;
        c->width = f->kind == 3 ? f->w[code] * f->m.a : f->w[code];
        c->glyph = f->kind == 3 ? code : f->glyph[code];
        c->uni[0] = f->letter[code] ? f->letter[code] : f->symbolic || f->kind == 3 ? 0 : code;
    } else {
        unsigned code = 0;
        int bytes = f->identity ? 2 : 0, cid;
        if (!bytes) for (int k = 1; k <= 4 && k <= n && !bytes; k++) { code = code << 8 | s[k - 1]; for (int i = 0; i < f->cmap.spaces; i++) if (f->cmap.space[i].bytes == k && code >= f->cmap.space[i].lo && code <= f->cmap.space[i].hi) bytes = k; }
        if (!bytes) bytes = n < 2 ? n : 2;
        if (bytes > n) bytes = n;
        code = 0;
        for (int k = 0; k < bytes; k++) code = code << 8 | s[k];
        c->code = (int)code;
        c->bytes = bytes;
        r = f->identity ? 0 : map_find(&f->cmap, code, bytes);
        cid = f->identity ? (int)code : r ? (int)(r->to + (code - r->lo)) : 0;
        c->width = cid >= 0 && cid < f->cw_n ? f->cw[cid] : f->dw;
        c->glyph = f->to_glyph ? cid < f->to_glyph_n ? f->to_glyph[cid] : 0 : f->o && !f->stands_in ? c_outline_cid(f->o, cid) : cid;
    }
    c->unis = c->uni[0] != 0;
    r = f->uni.n ? map_find(&f->uni, (unsigned)c->code, c->bytes) : 0;
    if (!r && f->uni.n && f->kind != 2) r = map_find(&f->uni, (unsigned)c->code, 2);
    if (r) {
        c->uni[0] = (int)(r->to + ((unsigned)c->code - r->lo));
        c->unis = 1;
        if (r->text >= 0) { memcpy(c->uni, f->uni.texts[r->text], sizeof(c->uni)); for (c->unis = 0; c->unis < 4 && c->uni[c->unis]; c->unis++) ; }
        if (c->uni[0] >= 0xE000 && c->uni[0] < 0xF900) c->unis = 0;         /* (a private letter: means nothing to others) */
    }
    if (f->kind == 2 && f->stands_in) c->glyph = c->unis && f->o ? c_outline_char(f->o, c->uni[0]) : 0;
    return c->bytes;
}

const CPath *pdf_font_path(Font *f, const Char *c, CMatrix *m) {
    COutline *o = f->o;
    int g = c->glyph, slot;
    *m = c_matrix_none;
    if (f->kind == 3 || !o) return 0;
    if (f->stands_in && g <= 0) {                           /* the other font has more kinds of letters */
        int u = c->uni[0];
        o = f->o2;
        if (!o || u <= 32 || (g = c_outline_char(o, u)) <= 0) return 0;
        g += 1000000;
    }
    if (g < 0) return 0;
    if (f->stands_in) {
        int k = g >= 1000000 ? g - 1000000 : g;
        float w = c_outline_advance(o, k), s = w > 0 && c->width > 0 ? c->width / w : 1;
        m->a = s < 0.5f ? 0.5f : s > 1.6f ? 1.6f : s;
        m->c = f->slant;
    }
    slot = g >= 1000000 ? g - 1000000 + 65536 : g;
    if (slot < 0 || slot >= 131072) return 0;
    if (slot >= f->paths) {
        int n = slot + 256;
        CPath **q = realloc(f->path, (size_t)n * sizeof(*q));
        if (!q) return 0;
        memset(q + f->paths, 0, (size_t)(n - f->paths) * sizeof(*q));
        f->path = q;
        f->paths = n;
    }
    if (!f->path[slot]) {
        CPath *q = calloc(1, sizeof(CPath));
        if (!q) return 0;
        c_outline_glyph(o, g >= 1000000 ? g - 1000000 : g, q, c_matrix_none);
        f->path[slot] = q;
    }
    return f->path[slot]->ops ? f->path[slot] : 0;
}

int pdf_font_type3(Font *f, const Char *c, Obj **proc, Obj **res, CMatrix *m) {
    if (f->kind != 3) return 0;
    *proc = f->procs[c->code & 255];
    *res = f->res;
    *m = f->m;
    return 1;
}
void pdf_font_lines(Font *f, float *up, float *down) { *up = f->up; *down = f->down; }
