/* Browser -- layout: DOM + styles -> display list.

   Everything is measured in points (CSS pixels). The result is a flat list
   of items (boxes, text runs, pictures) in page coordinates. It is made once
   per page and window width; scrolling only paints a different part of it.

   What it does: block flow with margins (sibling collapsing), line breaking
   with mixed fonts, text-align, white-space, inline backgrounds, floats,
   inline-blocks, lists, tables (colspan/rowspan, auto widths), flexbox (rows
   with grow/shrink/wrap/justify/align, columns), simple grids, relative
   positioning, absolute/fixed positioning (fixed boxes scroll with the
   page), z-index, translate(), overflow clipping, grids with areas and
   placement. Not: rotations/scaling, sticky (acts like relative). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#include "browser.h"

/* --- Fonts ---------------------------------------------------------------------- */
static const char *font_files[4][2] = {
    {"Inter-Regular", "Inter-SemiBold"},
    {"SourceSerif4-Regular", "SourceSerif4-Bold"},
    {"JetBrainsMono-Regular", "JetBrainsMono-Bold"},
    {"Nunito-Regular", "Nunito-Bold"},
};
static const float ascent_ratio[4] = {0.801f, 0.756f, 0.773f, 0.741f};

typedef struct { unsigned char fam, bold; short size; short font; } FontSlot;
static FontSlot font_slots[64];
static int nfont_slots;

static int quantize_size(int s) {
    if (s < 6) return 6;
    if (s <= 20) return s;
    if (s <= 32) return s & ~1;
    if (s <= 48) return (s + 2) & ~3;
    if (s <= 96) return (s + 4) & ~7;
    return 96;
}

int font_for(int fam, int bold, int size) {
    size = quantize_size(size);
    if (fam < 0 || fam > 3) fam = 0;
    bold = !!bold;
    for (int i = 0; i < nfont_slots; i++)
        if (font_slots[i].fam == fam && font_slots[i].bold == bold && font_slots[i].size == size) return font_slots[i].font;
    const char *file = font_files[fam][bold];
    if (fam == FAM_SANS && size >= 22) file = bold ? "InterDisplay-Bold" : "InterDisplay-SemiBold";
    if (fam == FAM_SANS && size >= 22 && !bold) file = "Inter-Regular";
    int f = nfont_slots < 64 ? c_font(file, size) : -1;
    if (f < 0) {
        /* out of font slots: the closest one we have */
        int best = -1, bd = 1 << 30;
        for (int i = 0; i < nfont_slots; i++) {
            int d = abs(font_slots[i].size - size) + (font_slots[i].fam != fam) * 100 + (font_slots[i].bold != bold) * 50;
            if (d < bd) { bd = d; best = font_slots[i].font; }
        }
        return best >= 0 ? best : C_FONT_NORMAL;
    }
    font_slots[nfont_slots++] = (FontSlot){(unsigned char)fam, (unsigned char)bold, (short)size, (short)f};
    return f;
}

int font_ascent_pt(int fam, int size, int font) {
    (void)size;
    return (int)(c_font_height(font) * ascent_ratio[fam & 3] + 0.5f);
}

static int style_font(const Style *s) { return font_for(s->family, s->bold, s->font_size); }

/* --- Context ----------------------------------------------------------------------- */
typedef struct { int x0, y0, x1, y1; } Rect;
typedef struct {
    Rect left[64], right[64];
    int nl, nr;
} Floats;

typedef struct {
    Layout *l;
    Document *d;
    int view_w, view_h;
    Floats *fl;
    Node *link;
    Node *owner;                    /* the element being laid out (where a click goes, for scripts) */
    int last_box;                   /* the box item of the last layout_block, -1 = none */
    int last_baseline;              /* baseline of the last line made (page y) */
    Node *bg_owner;                 /* whose background became the page background */
    int depth;
    int atomic;                     /* inside a float / inline-block / flex item: painted as one unit */
    struct AbsList *abs;            /* positioned boxes waiting for their containing block */
    struct AbsList *fixed;          /* position: fixed (the viewport is their containing block) */
    int run_x, run_y;               /* where the inline run being collected starts (static positions) */
    int force_h;                    /* the next layout_block gets this border-box height (-1 = none) */
} Ctx;

typedef struct AbsList {
    struct { Node *n; int sx, sy; } *v;
    int n, cap;
} AbsList;

/* an absolutely positioned box: remembered with where it would have been, laid out
   once its containing block (the nearest positioned ancestor) has its size */
static void abs_add(Ctx *c, Node *n, int sx, int sy) {
    AbsList *l = n->style->position == POS_FIXED ? c->fixed : c->abs;
    if (!l) return;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        void *nv = realloc(l->v, sizeof(l->v[0]) * cap);
        if (!nv) return;
        l->v = nv;
        l->cap = cap;
    }
    l->v[l->n].n = n;
    l->v[l->n].sx = sx;
    l->v[l->n].sy = sy;
    l->n++;
}

static int add_item(Ctx *c, Item *it) {
    Layout *l = c->l;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 1024;
        Item *ni = realloc(l->items, sizeof(Item) * cap);
        if (!ni) return -1;
        l->items = ni;
        l->cap = cap;
    }
    l->items[l->n] = *it;
    l->items[l->n].layer = it->kind == IT_BOX && !c->atomic ? 0 : 1;
    return l->n++;
}

static void translate(Ctx *c, int from, int to, int dx, int dy) {
    for (int i = from; i < to; i++) {
        Item *it = &c->l->items[i];
        it->x += dx;
        it->y += dy;
        if (it->clipped) { it->clip[0] += dx; it->clip[2] += dx; it->clip[1] += dy; it->clip[3] += dy; }
    }
}

/* --- Lengths ------------------------------------------------------------------------- */
static int resolve(Len l, int base, int fallback) {
    if (l.v != l.v || l.add != l.add) return fallback;    /* NaN (e.g. "NaNpx" written by a script) */
    switch (l.u) {
    case U_PX: return (int)(l.v + (l.v >= 0 ? 0.5f : -0.5f));
    case U_PCT: return base < 0 ? fallback : (int)(l.v * base / 100 + l.add + 0.5f);
    default: return fallback;
    }
}

static int hpad(const Style *s, int cw) {
    return resolve(s->padding[1], cw, 0) + resolve(s->padding[3], cw, 0) + s->border_w[1] + s->border_w[3];
}
static int vpad(const Style *s, int cw) {
    return resolve(s->padding[0], cw, 0) + resolve(s->padding[2], cw, 0) + s->border_w[0] + s->border_w[2];
}
static int margin_px(const Style *s, int side, int cw) { return resolve(s->margin[side], cw, 0); }

static int line_height_of(const Style *s, int font) {
    if (s->line_height > 0) return s->line_height;
    return c_font_height(font);
}

/* --- Floats ----------------------------------------------------------------------------- */
static void float_edges(Floats *f, int y, int h, int x0, int x1, int *l, int *r) {
    *l = x0;
    *r = x1;
    if (!f) return;
    if (h < 1) h = 1;
    for (int i = 0; i < f->nl; i++)
        if (f->left[i].y0 < y + h && f->left[i].y1 > y && f->left[i].x1 > *l) *l = f->left[i].x1;
    for (int i = 0; i < f->nr; i++)
        if (f->right[i].y0 < y + h && f->right[i].y1 > y && f->right[i].x0 < *r) *r = f->right[i].x0;
}

static int float_next_bottom(Floats *f, int y) {      /* the nearest float end below y */
    int best = INT_MAX;
    if (!f) return best;
    for (int i = 0; i < f->nl; i++) if (f->left[i].y1 > y && f->left[i].y1 < best && f->left[i].y0 <= y) best = f->left[i].y1;
    for (int i = 0; i < f->nr; i++) if (f->right[i].y1 > y && f->right[i].y1 < best && f->right[i].y0 <= y) best = f->right[i].y1;
    return best;
}

static int float_clear(Floats *f, int which) {       /* 1 left 2 right 3 both */
    int y = INT_MIN;
    if (!f) return y;
    if (which & 1) for (int i = 0; i < f->nl; i++) if (f->left[i].y1 > y) y = f->left[i].y1;
    if (which & 2) for (int i = 0; i < f->nr; i++) if (f->right[i].y1 > y) y = f->right[i].y1;
    return y;
}

/* --- Display types -------------------------------------------------------------------------- */
static int is_replaced(const Node *n) {
    return n->type == N_ELEMENT && (n->tag == T_IMG || n->tag == T_INPUT || n->tag == T_SELECT ||
                                     n->tag == T_TEXTAREA || n->tag == T_SVG || n->tag == T_CANVAS || n->tag == T_VIDEO);
}

static int has_block_inside(Node *n) {
    if (n->flags & NF_CHECKED_BLOCK) return (n->flags & NF_HAS_BLOCK) != 0;
    int r = 0;
    for (Node *c = n->first; c && !r; c = c->next) {
        if (c->type != N_ELEMENT || !c->style) continue;
        int d = c->style->display;
        if (d == D_NONE || c->style->position == POS_ABSOLUTE || c->style->position == POS_FIXED || c->style->floating) continue;
        if (d == D_INLINE && !is_replaced(c)) r = has_block_inside(c);
        else if (d != D_INLINE && d != D_INLINE_BLOCK && d != D_INLINE_TABLE && d != D_INLINE_FLEX) r = 1;
    }
    n->flags |= NF_CHECKED_BLOCK;
    if (r) n->flags |= NF_HAS_BLOCK;
    return r;
}

static int out_of_flow(const Node *n) {
    return n->type == N_ELEMENT && n->style &&
           (n->style->position == POS_ABSOLUTE || n->style->position == POS_FIXED);
}

/* Absolutely positioned boxes are mostly menus, pop-ups and screen-reader
   helpers; a few are real content. Keep the big visible ones in the flow. */
static int keep_positioned(const Node *n) {
    const Style *s = n->style;
    if (s->position == POS_FIXED) return 0;
    if (s->width.u == U_PX && s->width.v <= 2) return 0;
    if (s->height.u == U_PX && s->height.v <= 2) return 0;
    if ((s->inset[3].u == U_PX && s->inset[3].v < -500) || (s->inset[0].u == U_PX && s->inset[0].v < -500)) return 0;
    return 0;
}

static int is_inline_level(Node *n) {
    if (n->type == N_TEXT) return 1;
    if (n->type != N_ELEMENT || !n->style) return 1;
    const Style *s = n->style;
    if (s->display == D_NONE) return 1;
    if (out_of_flow(n) && !keep_positioned(n)) return 1;
    if (s->floating) return 1;
    switch (s->display) {
    case D_INLINE: return is_replaced(n) || !has_block_inside(n);
    case D_INLINE_BLOCK: case D_INLINE_TABLE: case D_INLINE_FLEX: return 1;
    }
    return 0;
}

static int is_space_text(const Node *n) {
    if (n->type != N_TEXT) return 0;
    for (int i = 0; i < n->text_len; i++) if (!isspace((unsigned char)n->text[i])) return 0;
    return 1;
}

/* is the run [a, b) only white space (and things that are not shown)? */
static int run_is_empty(Node *a, Node *b) {
    for (Node *n = a; n && n != b; n = n->next) {
        if (n->type == N_TEXT) { if (!is_space_text(n) && n->style && n->style->white_space != WS_PRE) return 0; if (!is_space_text(n)) return 0; continue; }
        if (n->type != N_ELEMENT) continue;
        if (n->style && (n->style->display == D_NONE || n->style->floating || (out_of_flow(n) && !keep_positioned(n)))) continue;
        return 0;
    }
    return 1;
}

/* --- Intrinsic widths (min-content / max-content) ------------------------------------------------ */
static void intrinsic(Ctx *c, Node *n, int *mn, int *mx);
static int layout_block(Ctx *c, Node *n, int x, int y, int cw, int force_w);
static int layout_flow(Ctx *c, Node *n, int x, int y, int w);

/* --- Inline formatting: atoms --------------------------------------------------------------------- */
enum { A_TEXT, A_BOX, A_BREAK, A_PAD, A_FLOAT, A_WBR };

typedef struct {
    unsigned char kind;
    unsigned char spaces;           /* spaces before it */
    unsigned char glue;             /* no line break allowed before it */
    unsigned char valign;
    short font;
    const Style *s;
    Node *link, *bgnode, *node, *owner;
    const char *text;
    int len;
    int w, wmin;
    int h, asc;
    int i0, i1;                     /* box: its items (laid out at 0,0) */
    int spacew;
} Atom;

typedef struct {
    Atom *a;
    int n, cap;
    int pending_space;              /* white space was seen and not yet used */
    int pending_break;              /* that space may break the line (it was not inside white-space: nowrap) */
    int started;                    /* something visible came before (line start rules) */
    int measure;                    /* only widths, nothing laid out */
    int cw;
    Ctx *c;
    Node *bgnode;
} Atoms;

static Atom *new_atom(Atoms *at, int kind) {
    if (at->n == at->cap) {
        int cap = at->cap ? at->cap * 2 : 256;
        Atom *na = realloc(at->a, sizeof(Atom) * cap);
        if (!na) return 0;
        at->a = na;
        at->cap = cap;
    }
    Atom *a = &at->a[at->n++];
    memset(a, 0, sizeof(*a));
    a->kind = (unsigned char)kind;
    a->link = at->c->link;
    a->owner = at->c->owner;
    a->bgnode = at->bgnode;
    return a;
}

static int space_width(int font) {
    static short cache[64];
    static short cache_font[64];
    int k = font & 63;
    if (cache_font[k] != font + 1) { cache[k] = (short)c_text_width(" ", font); cache_font[k] = (short)(font + 1); }
    return cache[k];
}

/* text transform into a temporary buffer */
static const char *transform(Arena *a, const char *s, int len, int tt, int *at_word_start) {
    char *o = arena_alloc(a, len * 2 + 1);
    int k = 0;
    for (int i = 0; i < len;) {
        unsigned char ch = (unsigned char)s[i];
        if (ch < 0x80) {
            int up = tt == TT_UPPER || (tt == TT_CAPITALIZE && *at_word_start);
            o[k++] = (char)(up ? toupper(ch) : tt == TT_LOWER ? tolower(ch) : ch);
            *at_word_start = isspace(ch) || ch == '-';
            i++;
            continue;
        }
        const char *p = s + i;
        int code = c_utf8_decode(&p);
        int n = (int)(p - (s + i));
        if (tt == TT_UPPER || (tt == TT_CAPITALIZE && *at_word_start)) {
            if ((code >= 0xE0 && code <= 0xFE && code != 0xF7)) code -= 0x20;
            else if (code >= 0x3B1 && code <= 0x3C9 && code != 0x3C2) code -= 0x20;
        } else if (tt == TT_LOWER) {
            if (code >= 0xC0 && code <= 0xDE && code != 0xD7) code += 0x20;
        }
        k += c_utf8_encode(o + k, code);
        i += n;
        *at_word_start = 0;
    }
    o[k] = 0;
    return o;
}

static void add_word(Atoms *at, const Style *s, int font, const char *w, int len, int spaces, int glue) {
    Atom *a = new_atom(at, A_TEXT);
    if (!a) return;
    a->s = s;
    a->font = (short)font;
    a->text = w;
    a->len = len;
    a->spaces = (unsigned char)(spaces > 255 ? 255 : spaces);
    a->glue = (unsigned char)glue;
    a->spacew = space_width(font);
    char tmp[512];
    if (len < 511) {
        memcpy(tmp, w, len);
        tmp[len] = 0;
        a->w = c_text_width(tmp, font);
    } else {
        char *t = malloc(len + 1);
        memcpy(t, w, len);
        t[len] = 0;
        a->w = c_text_width(t, font);
        free(t);
    }
    if (s->letter_spacing) a->w += s->letter_spacing * len;
    a->wmin = a->w;
    a->valign = s->valign;
    at->started = 1;
}

static void collect_text(Atoms *at, Node *n) {
    const Style *s = n->style;
    if (!s) return;
    int font = style_font(s);
    const char *t = n->text;
    int len = n->text_len;
    int wstart = 1;
    if (s->text_transform) t = transform(&at->c->l->text, t, len, s->text_transform, &wstart), len = (int)strlen(t);
    int ws = s->white_space;
    if (ws == WS_PRE || ws == WS_PRE_WRAP) {
        int i = 0;
        while (i <= len) {
            int j = i;
            while (j < len && t[j] != '\n') j++;
            /* one line: expand tabs, keep spaces */
            int k = i;
            int first = 1;
            while (k < j) {
                int sp = 0;
                if (ws != WS_PRE)
                    while (k < j && (t[k] == ' ' || t[k] == '\t' || t[k] == '\r')) { sp += t[k] == '\t' ? 4 : t[k] == ' ' ? 1 : 0; k++; }
                int e = k;
                if (ws == WS_PRE) e = j;                 /* pre: the whole line is one piece (with its spaces) */
                else while (e < j && t[e] != ' ' && t[e] != '\t') e++;
                if (e > k) {
                    if (ws == WS_PRE) {
                        /* keep inner spaces: copy with tabs made into spaces */
                        CBuf b = {0};
                        for (int q = k; q < e; q++) {
                            if (t[q] == '\t') c_buf_add(&b, "    ", 4);
                            else if (t[q] != '\r') c_buf_addc(&b, t[q]);
                        }
                        const char *w = arena_strndup(&at->c->l->text, b.data ? b.data : "", b.len);
                        add_word(at, s, font, w, (int)b.len, 0, at->started);
                        c_buf_free(&b);
                    } else add_word(at, s, font, t + k, e - k, sp, sp == 0 && !first ? 1 : (sp == 0 && at->started));
                    first = 0;
                } else if (sp && ws == WS_PRE_WRAP) {
                    add_word(at, s, font, "", 0, sp, 0);
                }
                k = e;
            }
            if (j < len) { Atom *a = new_atom(at, A_BREAK); if (a) { a->s = s; a->font = (short)font; } }
            i = j + 1;
            if (j >= len) break;
        }
        at->pending_space = 0;
        return;
    }
    int i = 0;
    while (i < len) {
        int sp = 0;
        while (i < len && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r' || t[i] == '\f')) {
            if (t[i] == '\n' && ws == WS_PRE_LINE) {
                Atom *a = new_atom(at, A_BREAK);
                if (a) { a->s = s; a->font = (short)font; }
                at->pending_space = 0;
                sp = 0;
            } else sp = 1;
            i++;
        }
        if (sp) { at->pending_space = 1; at->pending_break = ws != WS_NOWRAP; }
        int j = i;
        while (j < len && t[j] != ' ' && t[j] != '\t' && t[j] != '\n' && t[j] != '\r' && t[j] != '\f') j++;
        if (j > i) {
            int spaces = at->pending_space && at->started ? 1 : 0;
            int glue = !at->pending_space && at->started;
            /* nowrap: no breaks inside, but a space before it from outside ("<b>x</b> <nobr>y</nobr>") still breaks */
            if (ws == WS_NOWRAP) glue = at->started && !(at->pending_space && at->pending_break);
            add_word(at, s, font, t + i, j - i, spaces, glue);
            at->pending_space = 0;
        }
        i = j;
    }
}

static int text_input_kind(const Node *n) {
    const char *t = node_attr(n, "type");
    if (!t || !t[0]) return 0;
    if (str_ieq(t, "submit") || str_ieq(t, "button") || str_ieq(t, "reset")) return 1;
    if (str_ieq(t, "checkbox")) return 2;
    if (str_ieq(t, "radio")) return 3;
    if (str_ieq(t, "hidden")) return 9;
    if (str_ieq(t, "image")) return 8;
    return 0;
}

/* size of a replaced element's content box */
static void replaced_size(Ctx *c, Node *n, int cw, int *w, int *h) {
    const Style *s = n->style;
    int W = -1, H = -1;
    int nw = 0, nh = 0;
    if (n->tag == T_IMG || (n->tag == T_INPUT && text_input_kind(n) == 8)) {
        if (!n->img) {
            const char *src = node_attr(n, "src");
            const char *lazy = node_attr(n, "data-src");
            if (!lazy) lazy = node_attr(n, "data-lazy-src");
            if (!lazy) lazy = node_attr(n, "data-original");
            if (!lazy) lazy = node_attr(n, "data-srcset");
            /* a wrapper element that carries the real address (<a-img src=...><img src=data:...>) */
            if (!lazy && n->parent && n->parent->type == N_ELEMENT && n->parent->tag == T_UNKNOWN) {
                lazy = node_attr(n->parent, "src");
                if (!lazy) lazy = node_attr(n->parent, "data-src");
            }
            if ((!src || !src[0] || !strncmp(src, "data:", 5)) && lazy && lazy[0]) {
                static char first[1024];
                snprintf(first, sizeof(first), "%s", lazy);
                char *e = first;
                while (*e && *e != ' ' && *e != ',') e++;     /* the first of a srcset */
                *e = 0;
                src = first;
            }
            if ((!src || !src[0]) && node_attr(n, "srcset")) {
                static char first[1024];
                snprintf(first, sizeof(first), "%s", node_attr(n, "srcset"));
                char *sp = first;
                while (*sp == ' ') sp++;
                char *e = sp;
                while (*e && *e != ' ' && *e != ',') e++;
                *e = 0;
                src = sp;
            }
            if (src && src[0]) {
                char abs[2048];
                c_url_resolve(c->d->base_url, src, abs, sizeof(abs));
                n->img = image_get(abs);
            }
        }
        if (n->img && n->img->state == IMG_OK) { nw = n->img->nat_w ? n->img->nat_w : n->img->w; nh = n->img->nat_h ? n->img->nat_h : n->img->h; }
        else {
            /* not here (yet): width/height attributes give the shape, like browsers do */
            const char *aw = node_attr(n, "width"), *ah = node_attr(n, "height");
            if (aw && ah && atoi(aw) > 0 && atoi(ah) > 0) { nw = atoi(aw); nh = atoi(ah); }
            else if (s->aspect > 0) { nw = 1000; nh = (int)(1000 / s->aspect); }
        }
    } else if (n->tag == T_SVG) {
        const char *vb = node_attr(n, "viewbox");
        if (!vb) vb = node_attr(n, "viewBox");
        float a, b, vw, vh;
        if (vb && sscanf(vb, "%f %f %f %f", &a, &b, &vw, &vh) == 4 && vw > 0 && vh > 0) { nw = (int)vw; nh = (int)vh; }
    } else if (n->tag == T_CANVAS || n->tag == T_VIDEO) { nw = 300; nh = 150; }
    if (s->width.u == U_PX || (s->width.u == U_PCT && cw > 0)) W = resolve(s->width, cw, -1) - (s->border_box ? hpad(s, cw) : 0);
    if (s->height.u == U_PX) H = resolve(s->height, -1, -1) - (s->border_box ? vpad(s, cw) : 0);
    /* a picture still loading whose size is not given: lay out again once it is here */
    if (n->img && n->img->state != IMG_OK && n->img->state != IMG_FAILED && (W < 0 || H < 0)) n->img->relayout = 1;
    if (W < 0 && H < 0) {
        if (nw && nh) { W = nw; H = nh; }
        else if (n->tag == T_SVG) { W = 0; H = 0; }
        else { W = 0; H = 0; }
    } else if (W < 0) W = nh ? H * nw / nh : (n->tag == T_SVG ? H : 0);
    else if (H < 0) H = nw ? W * nh / nw : (n->tag == T_SVG ? W : 0);
    /* max-width: 100% (responsive pictures) keeps the shape */
    int maxw = s->max_w.u == U_NONE ? -1 : resolve(s->max_w, cw, -1);
    if (maxw >= 0) {
        maxw -= s->border_box ? hpad(s, cw) : 0;
        if (W > maxw) { if (s->height.u == U_AUTO && W > 0) H = H * maxw / W; W = maxw; }
    }
    int minw = resolve(s->min_w, cw, 0);
    if (W < minw) W = minw;
    int maxh = s->max_h.u == U_PX ? resolve(s->max_h, -1, -1) : -1;
    if (maxh >= 0 && H > maxh) { if (s->width.u == U_AUTO && H > 0) W = W * maxh / H; H = maxh; }
    if (W < 0) W = 0;
    if (H < 0) H = 0;
    *w = W;
    *h = H;
}

/* form fields: their size from attributes */
static void field_size(Node *n, int *w, int *h) {
    const Style *s = n->style;
    int fs = s->font_size;
    int font = style_font(s);
    int fh = c_font_height(font);
    if (n->tag == T_TEXTAREA) {
        const char *cols = node_attr(n, "cols"), *rows = node_attr(n, "rows");
        *w = (cols ? atoi(cols) : 20) * fs * 6 / 10;
        *h = (rows ? atoi(rows) : 2) * fh;
        return;
    }
    if (n->tag == T_SELECT) {
        char text[128] = "";
        for (Node *o = n->first; o; o = o->next) {
            if (o->type == N_ELEMENT && o->tag == T_OPTION) {
                char t[128];
                node_text(o, t, sizeof(t));
                if (c_text_width(t, font) > c_text_width(text, font)) snprintf(text, sizeof(text), "%s", t);
            }
        }
        *w = c_text_width(text, font) + 24;         /* room for the arrow */
        *h = fh;
        return;
    }
    int k = text_input_kind(n);
    if (k == 2 || k == 3) { *w = 13; *h = 13; return; }
    if (k == 1) {                                   /* (padding and border come from the style sheet) */
        const char *v = node_attr(n, "value");
        if (!v) { const char *t = node_attr(n, "type"); v = t && str_ieq(t, "reset") ? c_tr("Reset") : c_tr("Submit"); }   /* (the browser's own words) */
        *w = c_text_width(v, font);
        *h = fh;
        return;
    }
    const char *ty = node_attr(n, "type");
    if (ty && str_ieq(ty, "file")) {                /* "Choose File" button + the file's name */
        *w = c_text_width(c_tr("Choose File"), font) + 16 + 6 + c_text_width(c_tr("No file chosen"), font) + 60;
        *h = fh + 6;
        return;
    }
    const char *sz = node_attr(n, "size");
    int chars = sz && atoi(sz) > 0 ? atoi(sz) : 20;
    *w = chars * fs * 55 / 100;
    *h = fh + 2;
}

/* content-box size of a replaced element (pictures and fields) */
static void replaced_box(Ctx *c, Node *n, int cw, int *w, int *h) {
    if (n->tag == T_INPUT || n->tag == T_SELECT || n->tag == T_TEXTAREA) {
        int k = n->tag == T_INPUT ? text_input_kind(n) : 0;
        if (k == 8) { replaced_size(c, n, cw, w, h); return; }
        field_size(n, w, h);
        const Style *s = n->style;
        /* box-sizing: border-box (buttons have it from the browser's style sheet) */
        int ex = 0, ey = 0;
        if (s->border_box) {
            ex = s->border_w[1] + s->border_w[3] + resolve(s->padding[1], cw, 0) + resolve(s->padding[3], cw, 0);
            ey = s->border_w[0] + s->border_w[2] + resolve(s->padding[0], cw, 0) + resolve(s->padding[2], cw, 0);
        }
        if (s->width.u == U_PX || (s->width.u == U_PCT && cw > 0)) { *w = resolve(s->width, cw, *w) - ex; if (*w < 0) *w = 0; }
        if (s->height.u == U_PX) { *h = resolve(s->height, -1, *h) - ey; if (*h < 0) *h = 0; }
        if (s->max_w.u != U_NONE) { int mw = resolve(s->max_w, cw, *w); if (*w > mw) *w = mw; }
        return;
    }
    replaced_size(c, n, cw, w, h);
}

static void collect(Atoms *at, Node *n);

static void collect_children(Atoms *at, Node *first, Node *stop) {
    for (Node *n = first; n && n != stop; n = n->next) collect(at, n);
}

/* shrink-to-fit width (border box) of a float / inline-block */
static int shrink_width(Ctx *c, Node *n, int avail) {
    const Style *s = n->style;
    int ml = margin_px(s, 3, avail), mr = margin_px(s, 1, avail);
    if (s->width.u == U_PX || (s->width.u == U_PCT && avail > 0)) {
        int w = resolve(s->width, avail, 0);
        if (!s->border_box) w += hpad(s, avail);
        if (s->display == D_TABLE || s->display == D_INLINE_TABLE) {
            int mn, mx;
            intrinsic(c, n, &mn, &mx);
            if (w < mn - ml - mr) w = mn - ml - mr;
        }
        return w;
    }
    int mn, mx;
    intrinsic(c, n, &mn, &mx);
    mn -= ml + mr;
    mx -= ml + mr;
    int a = avail - ml - mr;
    int w = mx < a ? mx : a;
    if (w < mn) w = mn;
    return w;
}

static void collect(Atoms *at, Node *n) {
    Ctx *c = at->c;
    if (n->type == N_TEXT) { collect_text(at, n); return; }
    if (n->type != N_ELEMENT || !n->style) return;
    const Style *s = n->style;
    if (s->display == D_NONE) return;
    if (out_of_flow(n) && !keep_positioned(n)) { if (!at->measure) abs_add(c, n, c->run_x, c->run_y); return; }
    if (n->tag == T_INPUT && text_input_kind(n) == 9) return;
    if (s->floating) {
        Atom *a = new_atom(at, A_FLOAT);
        if (!a) return;
        a->node = n;
        if (at->measure) {
            int mn, mx;
            intrinsic(c, n, &mn, &mx);
            a->w = mx;
            a->wmin = mn;
        }
        return;
    }
    if (n->tag == T_BR) {
        Atom *a = new_atom(at, A_BREAK);
        if (a) { a->s = s; a->font = (short)style_font(s); }
        at->pending_space = 0;
        at->started = 0;
        return;
    }
    if (n->tag == T_WBR) { Atom *a = new_atom(at, A_WBR); (void)a; return; }
    Node *saved_link = c->link, *saved_owner = c->owner;
    if ((n->tag == T_A && node_attr(n, "href")) || n->tag == T_BUTTON) c->link = n;
    c->owner = n;
    int atomic = s->display == D_INLINE_BLOCK || s->display == D_INLINE_TABLE || s->display == D_INLINE_FLEX || is_replaced(n);
    if (atomic) {
        int ml = margin_px(s, 3, at->cw), mr = margin_px(s, 1, at->cw);
        int mt = margin_px(s, 0, at->cw), mb = margin_px(s, 2, at->cw);
        Atom *a = new_atom(at, A_BOX);
        if (!a) { c->link = saved_link; c->owner = saved_owner; return; }
        a->node = n;
        a->s = s;
        a->valign = s->valign;
        a->spaces = at->pending_space && at->started ? 1 : 0;
        a->spacew = space_width(style_font(n->parent && n->parent->style ? n->parent->style : s));
        at->pending_space = 0;
        at->started = 1;
        int idx = at->n - 1;
        if (at->measure) {
            int mn, mx;
            intrinsic(c, n, &mn, &mx);
            at->a[idx].w = mx;
            at->a[idx].wmin = mn;
        } else {
            int bw = shrink_width(c, n, at->cw);
            int i0 = c->l->n;
            c->last_baseline = INT_MIN;
            c->atomic++;
            int bh = layout_block(c, n, 0, mt, at->cw, bw);
            c->atomic--;
            Atom *b = &at->a[idx];
            b->i0 = i0;
            b->i1 = c->l->n;
            b->w = ml + bw + mr;
            b->wmin = b->w;
            b->h = mt + bh + mb;
            b->asc = (c->last_baseline != INT_MIN && !is_replaced(n) && s->display != D_INLINE_TABLE) ? c->last_baseline : mt + bh;
            if (n->tag == T_INPUT || n->tag == T_SELECT || n->tag == T_BUTTON) b->asc = mt + bh - (bh - c_font_height(style_font(s))) / 2 - c_font_height(style_font(s)) / 5;
        }
        c->link = saved_link;
        c->owner = saved_owner;
        return;
    }
    /* an inline element: its children, with padding/margin at both ends */
    Node *saved_bg = at->bgnode;
    if ((s->bg >> 24) || (s->border_w[2] && s->border_s[2])) at->bgnode = n;
    int left = margin_px(s, 3, at->cw) + resolve(s->padding[3], at->cw, 0) + s->border_w[3];
    int right = margin_px(s, 1, at->cw) + resolve(s->padding[1], at->cw, 0) + s->border_w[1];
    if (left > 0) {
        Atom *a = new_atom(at, A_PAD);
        if (a) {
            a->w = a->wmin = left;
            a->spaces = at->pending_space && at->started ? 1 : 0;
            a->spacew = space_width(style_font(s));
            a->glue = at->started && !a->spaces;
            a->s = s;
            at->pending_space = 0;
        }
    }
    collect_children(at, n->first, 0);
    if (right > 0) {
        Atom *a = new_atom(at, A_PAD);
        if (a) { a->w = a->wmin = right; a->glue = 1; a->s = s; }
    }
    at->bgnode = saved_bg;
    c->link = saved_link;
    c->owner = saved_owner;
}

/* --- Inline layout: lines ----------------------------------------------------------------------- */
typedef struct {
    int atom;
    const char *text;
    int len;
    int w;
    int spaces;
} Frag;

typedef struct {
    Ctx *c;
    Atoms *at;
    const Style *cs;                /* the container */
    int x0, x1;                     /* content box */
    int y;                          /* top of the next line */
    Frag *f;
    int nf, capf;
    int width;                      /* width used on this line */
    int first_line;
    int pending_floats[32];
    int npending;
} Lines;

static void place_float(Ctx *c, Node *n, int y, int x0, int x1);

static void push_frag(Lines *L, int atom, const char *text, int len, int w, int spaces) {
    if (L->nf == L->capf) {
        int cap = L->capf ? L->capf * 2 : 64;
        Frag *nf = realloc(L->f, sizeof(Frag) * cap);
        if (!nf) return;
        L->f = nf;
        L->capf = cap;
    }
    L->f[L->nf++] = (Frag){atom, text, len, w, spaces};
}

static void text_metrics(const Style *s, int font, int *above, int *below) {
    int fh = c_font_height(font);
    int asc = font_ascent_pt(s->family, s->font_size, font);
    int lh = line_height_of(s, font);
    int half = (lh - fh) / 2;
    *above = asc + half;
    *below = lh - *above;
}

static void line_edges(Lines *L, int h, int *l, int *r) {
    float_edges(L->c->fl, L->y, h, L->x0, L->x1, l, r);
}

/* the height of the line above and below its baseline: above/below come in as the strut */
static void line_height_parts(Lines *L, int strut_above, int *above, int *below) {
    for (int i = 0; i < L->nf; i++) {
        Atom *a = &L->at->a[L->f[i].atom];
        int ab, be;
        if (a->kind == A_TEXT) {
            text_metrics(a->s, a->font, &ab, &be);
            if (a->valign == VA_SUB) { ab -= a->s->font_size / 4; be += a->s->font_size / 4; }
            else if (a->valign == VA_SUPER) { ab += a->s->font_size * 2 / 5; be -= a->s->font_size * 2 / 5; }
        } else if (a->kind == A_BOX) {
            if (a->valign == VA_MIDDLE) { ab = a->h / 2 + strut_above / 3; be = a->h - ab; }
            else if (a->valign == VA_TOP || a->valign == VA_TEXT_TOP || a->valign == VA_BOTTOM || a->valign == VA_TEXT_BOTTOM) { ab = 0; be = 0; }
            else { ab = a->asc; be = a->h - a->asc; }
        } else continue;
        if (ab > *above) *above = ab;
        if (be > *below) *below = be;
    }
    for (int i = 0; i < L->nf; i++) {         /* top/bottom aligned boxes stretch the line last */
        Atom *a = &L->at->a[L->f[i].atom];
        if (a->kind != A_BOX) continue;
        if ((a->valign == VA_TOP || a->valign == VA_TEXT_TOP) && a->h > *above + *below) *below = a->h - *above;
        if ((a->valign == VA_BOTTOM || a->valign == VA_TEXT_BOTTOM) && a->h > *above + *below) *above = a->h - *below;
    }
}

/* a piece of a line: frags [from, to); text is set for merged words (else a box or a padding) */
typedef struct { int from, to; int w; const char *text; int lead; } Run;

/* runs: merge words of the same look into one piece of text. Returns how many; *total gets their width */
static int line_runs(Lines *L, Run *runs, int max, int *total) {
    Ctx *c = L->c;
    int nr = 0;
    *total = 0;
    for (int i = 0; i < L->nf && nr < max;) {
        Atom *a = &L->at->a[L->f[i].atom];
        if (a->kind != A_TEXT) {
            int sp = L->f[i].spaces * a->spacew;
            if (i == 0) sp = 0;
            runs[nr++] = (Run){i, i + 1, sp + L->f[i].w, 0, 0};
            *total += sp + L->f[i].w;
            i++;
            continue;
        }
        int j = i;
        CBuf b = {0};
        int lead = i > 0 ? L->f[i].spaces * a->spacew : 0;      /* the space before belongs to nobody */
        while (j < L->nf) {
            Atom *x = &L->at->a[L->f[j].atom];
            if (x->kind != A_TEXT) break;
            if (j > i && (x->font != a->font || x->s->color != a->s->color || x->s->decoration != a->s->decoration ||
                          x->link != a->link || x->bgnode != a->bgnode || x->valign != a->valign || x->s->letter_spacing)) break;
            int sp = L->f[j].spaces;
            if (j == 0 || j == i) sp = 0;
            for (int k = 0; k < sp; k++) c_buf_addc(&b, ' ');
            c_buf_add(&b, L->f[j].text, L->f[j].len);
            j++;
        }
        const char *text = arena_strndup(&c->l->text, b.data ? b.data : "", b.len);
        c_buf_free(&b);
        int w = c_text_width(text, a->font);
        if (a->s->letter_spacing) w += a->s->letter_spacing * (int)strlen(text);
        runs[nr++] = (Run){i, j, w, text, lead};
        *total += lead + w;
        i = j;
    }
    return nr;
}

/* a run that is no text at x: an inline box moves to its place, a padding gets its background */
static void place_line_atom(Lines *L, const Run *ru, int x, int baseline, int lh, int strut_above) {
    Ctx *c = L->c;
    Atom *a = &L->at->a[L->f[ru->from].atom];
    int sp = ru->w - L->f[ru->from].w;
    int fx = x + sp;
    if (a->kind == A_BOX) {
        int top;
        if (a->valign == VA_MIDDLE) top = baseline - (a->h / 2 + strut_above / 3);
        else if (a->valign == VA_TOP || a->valign == VA_TEXT_TOP) top = L->y;
        else if (a->valign == VA_BOTTOM || a->valign == VA_TEXT_BOTTOM) top = L->y + lh - a->h;
        else top = baseline - a->asc;
        translate(c, a->i0, a->i1, fx, top);
        if (a->node) a->node->y = top;
    } else if (a->kind == A_PAD && a->bgnode && (a->bgnode->style->bg >> 24) && !a->bgnode->style->visibility) {
        const Style *bs = a->bgnode->style;
        int f = style_font(bs);
        int ab, be;
        text_metrics(bs, f, &ab, &be);
        int fh = c_font_height(f);
        int asc = font_ascent_pt(bs->family, bs->font_size, f);
        Item it = {0};
        it.kind = IT_BOX;
        it.x = fx; it.w = L->f[ru->from].w;
        it.y = baseline - asc - resolve(bs->padding[0], -1, 0);
        it.h = fh + resolve(bs->padding[0], -1, 0) + resolve(bs->padding[2], -1, 0);
        it.bg = bs->bg;
        it.link = a->link;
        it.owner = a->owner;
        add_item(c, &it);
    }
}

/* a run of text at x: the background of its inline element, then the text */
static void place_line_text(Lines *L, const Run *ru, int x, int baseline) {
    Ctx *c = L->c;
    Atom *a = &L->at->a[L->f[ru->from].atom];
    const Style *s = a->s;
    int asc = font_ascent_pt(s->family, s->font_size, a->font);
    int shift = a->valign == VA_SUB ? s->font_size / 4 : a->valign == VA_SUPER ? -s->font_size * 2 / 5 : 0;
    int lead = 0;
    if (a->bgnode && (a->bgnode->style->bg >> 24) && !a->bgnode->style->visibility) {
        const Style *bs = a->bgnode->style;
        Item it = {0};
        it.kind = IT_BOX;
        it.x = x;
        it.w = ru->w;
        it.y = baseline + shift - asc - resolve(bs->padding[0], -1, 0);
        it.h = c_font_height(a->font) + resolve(bs->padding[0], -1, 0) + resolve(bs->padding[2], -1, 0);
        it.bg = bs->bg;
        it.radius = bs->radius;
        it.link = a->link;
        it.owner = a->owner;
        add_item(c, &it);
    }
    if (!s->visibility) {
        Item it = {0};
        it.kind = IT_TEXT;
        it.x = x + lead;
        it.y = baseline + shift - asc;
        it.w = ru->w;
        it.h = c_font_height(a->font);
        it.base = (short)asc;
        it.font = a->font;
        it.color = s->color;
        it.decoration = s->decoration;
        it.text = ru->text;
        it.link = a->link;
        it.owner = a->owner;
        add_item(c, &it);
    }
}

/* put the frags of the current line on the page */
static void finish_line(Lines *L, int force) {
    Ctx *c = L->c;
    if (!L->nf && !force) return;
    const Style *cs = L->cs;
    int cfont = style_font(cs);
    int above, below;
    text_metrics(cs, cfont, &above, &below);       /* the strut */
    int strut_above = above;
    if (!L->nf) { L->y += above + below; return; }
    line_height_parts(L, strut_above, &above, &below);
    int lh = above + below;
    int baseline = L->y + above;
    /* where the line may go (floats) */
    int lx, rx;
    line_edges(L, lh, &lx, &rx);
    int indent = L->first_line ? cs->text_indent : 0;
    Run runs[512];
    int total;
    int nr = line_runs(L, runs, 512, &total);
    /* trailing spaces do not count for alignment */
    int avail = rx - lx - indent;
    int off = 0;
    int ta = cs->text_align;
    if (ta == TA_CENTER) off = (avail - total) / 2;
    else if (ta == TA_RIGHT) off = avail - total;
    if (off < 0) off = 0;
    int x = lx + indent + off;
    for (int r = 0; r < nr; r++) {
        Run *ru = &runs[r];
        if (!ru->text) {
            place_line_atom(L, ru, x, baseline, lh, strut_above);
            x += ru->w;
            continue;
        }
        x += ru->lead;
        place_line_text(L, ru, x, baseline);
        x += ru->w;
    }
    c->last_baseline = baseline;
    L->y += lh;
    L->nf = 0;
    L->width = 0;
    L->first_line = 0;
    /* floats that waited for this line */
    for (int i = 0; i < L->npending; i++) place_float(c, L->at->a[L->pending_floats[i]].node, L->y, L->x0, L->x1);
    L->npending = 0;
}

/* a single word (atom i) wider than the line (long links): break it anywhere, avail wide on the first line */
static void break_word(Lines *L, int i, const Atom *a, int strut, int avail) {
    int lx, rx;
    const char *t = a->text;
    int len = a->len;
    while (len > 0) {
        int k = 0, fit = 0;
        char tmp[1024];
        while (k < len && k < 1000) {
            const char *p = t + k;
            c_utf8_decode(&p);
            int nk = (int)(p - t);
            memcpy(tmp, t, nk);
            tmp[nk] = 0;
            if (c_text_width(tmp, a->font) > avail && k > 0) break;
            k = nk;
            fit = c_text_width(tmp, a->font);
        }
        push_frag(L, i, t, k, fit, 0);
        L->width += fit;
        t += k;
        len -= k;
        if (len > 0) {
            finish_line(L, 0);
            line_edges(L, strut, &lx, &rx);
            avail = rx - lx;
        }
    }
}

/* lay out the inline run [first, stop) of container n into the box (x, y, w). Returns the height */
static int layout_inline(Ctx *c, Node *n, Node *first, Node *stop, int x, int y, int w) {
    Atoms at;
    memset(&at, 0, sizeof(at));
    at.c = c;
    at.cw = w;
    at.bgnode = 0;
    int srx = c->run_x, sry = c->run_y;
    c->run_x = x; c->run_y = y;
    collect_children(&at, first, stop);
    c->run_x = srx; c->run_y = sry;
    Lines L;
    memset(&L, 0, sizeof(L));
    L.c = c;
    L.at = &at;
    L.cs = n->style;
    L.x0 = x;
    L.x1 = x + w;
    L.y = y;
    L.first_line = 1;
    int cfont = style_font(n->style);
    int strut = line_height_of(n->style, cfont);
    int nowrap = n->style->white_space == WS_NOWRAP || n->style->white_space == WS_PRE;
    int any = 0;
    for (int i = 0; i < at.n; i++) {
        Atom *a = &at.a[i];
        if (a->kind == A_FLOAT) {
            if (L.nf == 0) place_float(c, a->node, L.y, x, x + w);
            else if (L.npending < 32) L.pending_floats[L.npending++] = i;
            continue;
        }
        if (a->kind == A_BREAK) {
            finish_line(&L, 1);
            any = 1;
            continue;
        }
        if (a->kind == A_WBR) continue;
        /* width of the unbreakable group starting here */
        int gw = a->w;
        if (!a->glue || L.nf == 0) {
            for (int j = i + 1; j < at.n && at.a[j].glue && at.a[j].kind != A_BREAK && at.a[j].kind != A_FLOAT; j++)
                gw += at.a[j].w + at.a[j].spaces * at.a[j].spacew;
        }
        int sp = (L.nf ? a->spaces * a->spacew : 0);
        int lx, rx;
        line_edges(&L, strut, &lx, &rx);
        int avail = rx - lx - (L.first_line ? n->style->text_indent : 0);
        if (L.nf && !a->glue && !nowrap && L.width + sp + gw > avail) {
            finish_line(&L, 0);
            sp = 0;
            line_edges(&L, strut, &lx, &rx);
            avail = rx - lx;
        }
        if (!L.nf) {
            /* the line is narrowed by floats and the piece does not fit: go below the float */
            int guard = 0;
            while (gw > avail && (lx > x || rx < x + w) && guard++ < 64) {
                int nb = float_next_bottom(c->fl, L.y);
                if (nb == INT_MAX) break;
                L.y = nb;
                line_edges(&L, strut, &lx, &rx);
                avail = rx - lx;
            }
        }
        if (a->kind == A_TEXT && !nowrap && a->w > avail && avail > 20 && a->len > 1 && L.nf == 0) {
            break_word(&L, i, a, strut, avail);
            any = 1;
            continue;
        }
        push_frag(&L, i, a->text, a->len, a->w, L.nf ? a->spaces : 0);
        L.width += sp + a->w;
        any = 1;
    }
    finish_line(&L, 0);
    for (int i = 0; i < L.npending; i++) place_float(c, at.a[L.pending_floats[i]].node, L.y, x, x + w);
    (void)any;
    free(L.f);
    free(at.a);
    return L.y - y;
}

/* min/max-content of an inline run */
static void measure_inline(Ctx *c, Node *first, Node *stop, int *mn, int *mx) {
    Atoms at;
    memset(&at, 0, sizeof(at));
    at.c = c;
    at.measure = 1;
    at.cw = -1;
    Node *saved_link = c->link;
    collect_children(&at, first, stop);
    c->link = saved_link;
    int line = 0, best = 0, minw = 0, group = 0;
    for (int i = 0; i < at.n; i++) {
        Atom *a = &at.a[i];
        if (a->kind == A_BREAK) { if (line > best) best = line; line = 0; group = 0; continue; }
        if (a->kind == A_FLOAT) { if (a->wmin > minw) minw = a->wmin; line += a->w; continue; }
        int sp = line ? a->spaces * a->spacew : 0;
        line += sp + a->w;
        if (a->glue) group += sp + a->wmin;
        else group = a->wmin;
        if (group > minw) minw = group;
    }
    if (line > best) best = line;
    *mn = minw;
    *mx = best;
    free(at.a);
}

/* --- Intrinsic widths of block boxes ---------------------------------------------------------------- */
static void measure_flow(Ctx *c, Node *n, int *mn, int *mx);
static void measure_table(Ctx *c, Node *n, int *mn, int *mx);

/* display:table with rows or cells inside (otherwise its children are laid out like a block's) */
static int real_table(const Node *n) {
    for (const Node *k = n->first; k; k = k->next)
        if (k->type == N_ELEMENT && k->style) {
            int d = k->style->display;
            if (d == D_TABLE_ROW || d == D_TABLE_ROW_GROUP || d == D_TABLE_CELL) return 1;
        }
    return 0;
}

static void intrinsic(Ctx *c, Node *n, int *mn, int *mx) {
    if (n->min_w >= 0) { *mn = n->min_w; *mx = n->max_w; return; }
    const Style *s = n->style;
    int margins = margin_px(s, 1, -1) + margin_px(s, 3, -1);
    int pad = hpad(s, -1);
    int a = 0, b = 0;
    if (++c->depth > 200) { c->depth--; *mn = *mx = 0; return; }
    if (is_replaced(n)) {
        int w, h;
        replaced_box(c, n, -1, &w, &h);
        a = b = w;
        if (s->max_w.u == U_PCT) a = 0;            /* max-width: 100% pictures can shrink */
    } else if ((s->display == D_TABLE || s->display == D_INLINE_TABLE) && real_table(n)) {
        measure_table(c, n, &a, &b);
    } else if ((s->display == D_FLEX || s->display == D_INLINE_FLEX) && s->flex_row) {
        int gap = s->gap_col, cnt = 0;
        for (Node *k = n->first; k; k = k->next) {
            int x, y;
            if (k->type == N_TEXT) { if (is_space_text(k)) continue; measure_inline(c, k, k->next, &x, &y); }
            else if (k->type != N_ELEMENT || !k->style || k->style->display == D_NONE || out_of_flow(k)) continue;
            else intrinsic(c, k, &x, &y);
            if (s->flex_wrap) { if (x > a) a = x; } else a += x;
            b += y;
            cnt++;
        }
        if (cnt > 1) { b += gap * (cnt - 1); if (!s->flex_wrap) a += gap * (cnt - 1); }
    } else if (s->display == D_GRID && s->grid_cols > 0) {
        int cols = s->grid_cols, i = 0;
        int colmax[16] = {0}, colmin[16] = {0};
        for (Node *k = n->first; k; k = k->next) {
            if (k->type != N_ELEMENT || !k->style || k->style->display == D_NONE || out_of_flow(k)) continue;
            int x, y;
            intrinsic(c, k, &x, &y);
            if (x > colmin[i % cols]) colmin[i % cols] = x;
            if (y > colmax[i % cols]) colmax[i % cols] = y;
            i++;
        }
        for (int k = 0; k < cols; k++) {
            int t = s->grid_track[k].u == U_PX ? (int)s->grid_track[k].v : -1;
            a += t >= 0 ? t : colmin[k];
            b += t >= 0 ? t : colmax[k];
        }
        b += s->gap_col * (cols - 1);
        a += s->gap_col * (cols - 1);
    } else if (s->display == D_TABLE || s->display == D_INLINE_TABLE) {
        /* a table without rows: its captions only count with their narrowest width */
        int capmin = 0, ncap = 0;
        Node *caps[8];
        for (Node *k = n->first; k && ncap < 8; k = k->next)
            if (k->type == N_ELEMENT && k->style && k->style->display == D_TABLE_CAPTION) {
                int x, y;
                intrinsic(c, k, &x, &y);
                if (x > capmin) capmin = x;
                ((Style *)k->style)->display = D_NONE;     /* hidden while measuring the rest */
                caps[ncap++] = k;
            }
        measure_flow(c, n, &a, &b);
        for (int i = 0; i < ncap; i++) ((Style *)caps[i]->style)->display = D_TABLE_CAPTION;
        if (capmin > a) a = capmin;
        if (capmin > b) b = capmin;
    } else {
        measure_flow(c, n, &a, &b);
    }
    if (s->width.u == U_PX && !is_replaced(n)) {
        int w = resolve(s->width, -1, 0);
        if (s->border_box) w -= pad;
        if (w < 0) w = 0;
        int tbl = s->display == D_TABLE || s->display == D_INLINE_TABLE;
        if (tbl && w < a) w = a;                     /* a table is never narrower than its content */
        a = b = w;
    }
    if (s->max_w.u == U_PX) {
        int m = resolve(s->max_w, -1, 0) - (s->border_box ? pad : 0);
        if (b > m) b = m;
        if (a > m) a = m;
    }
    if (s->min_w.u == U_PX) {
        int m = resolve(s->min_w, -1, 0) - (s->border_box ? pad : 0);
        if (a < m) a = m;
        if (b < m) b = m;
    }
    if (b < a) b = a;
    *mn = a + pad + margins;
    *mx = b + pad + margins;
    n->min_w = *mn;
    n->max_w = *mx;
    c->depth--;
}

static void measure_flow(Ctx *c, Node *n, int *mn, int *mx) {
    int a = 0, b = 0;
    Node *k = n->first;
    while (k) {
        if (is_inline_level(k)) {
            Node *first = k;
            while (k && is_inline_level(k)) k = k->next;
            if (run_is_empty(first, k)) {
                /* only floats (and white space): they still need their width, side by side */
                int fb = 0;
                for (Node *q = first; q != k; q = q->next) {
                    if (q->type != N_ELEMENT || !q->style || !q->style->floating || q->style->display == D_NONE) continue;
                    int x, y;
                    intrinsic(c, q, &x, &y);
                    if (x > a) a = x;
                    fb += y;
                }
                if (fb > b) b = fb;
                continue;
            }
            int x, y;
            measure_inline(c, first, k, &x, &y);
            if (x > a) a = x;
            if (y > b) b = y;
            continue;
        }
        if (k->type == N_ELEMENT && k->style && k->style->display != D_NONE && !out_of_flow(k)) {
            int x, y;
            if (k->style->display == D_CONTENTS) measure_flow(c, k, &x, &y);
            else intrinsic(c, k, &x, &y);
            if (x > a) a = x;
            if (y > b) b = y;
        }
        k = k->next;
    }
    *mn = a;
    *mx = b;
}

/* --- Floats --------------------------------------------------------------------------------------------- */
static void place_float(Ctx *c, Node *n, int y, int x0, int x1) {
    if (!c->fl) return;
    const Style *s = n->style;
    int avail = x1 - x0;
    int bw = shrink_width(c, n, avail);
    int ml = margin_px(s, 3, avail), mr = margin_px(s, 1, avail);
    int mt = margin_px(s, 0, avail), mb = margin_px(s, 2, avail);
    int mw = ml + bw + mr;
    if (s->clear) { int cy = float_clear(c->fl, s->clear); if (cy > y) y = cy; }
    /* go down until it fits next to the other floats */
    int l, r, guard = 0;
    for (;;) {
        float_edges(c->fl, y, 1, x0, x1, &l, &r);
        if (r - l >= mw || (l == x0 && r == x1) || guard++ > 64) break;
        int nb = float_next_bottom(c->fl, y);
        if (nb == INT_MAX) break;
        y = nb;
    }
    int x = s->floating == FL_LEFT ? l : r - mw;
    if (x < x0 && s->floating == FL_RIGHT) x = x0;
    Floats *saved = c->fl;
    Floats inner;
    memset(&inner, 0, sizeof(inner));
    c->fl = &inner;
    c->atomic++;
    int bh = layout_block(c, n, x, y + mt, avail, bw);
    c->atomic--;
    c->fl = saved;
    Rect rc = {x, y, x + mw, y + mt + bh + mb};
    if (s->floating == FL_LEFT) { if (c->fl->nl < 64) c->fl->left[c->fl->nl++] = rc; }
    else if (c->fl->nr < 64) c->fl->right[c->fl->nr++] = rc;
}

/* --- Tables ---------------------------------------------------------------------------------------------- */
#define MAX_COLS 64
typedef struct {
    Node *node;
    int row, col, colspan, rowspan;
    int y, h;                       /* laid out */
    int item0, item1, box;
} Cell;

typedef struct {
    Node *rows[1024];
    int nrows;
    Node *captions[4];
    int ncaptions;
    Cell *cells;
    int ncells, capcells;
    int ncols;
} TableInfo;

static void table_add_row(TableInfo *t, Node *r) { if (t->nrows < 1024) t->rows[t->nrows++] = r; }

static void table_collect(TableInfo *t, Node *n) {
    Node *head[256], *foot[256];
    int nh = 0, nf = 0;
    for (Node *k = n->first; k; k = k->next) {
        if (k->type != N_ELEMENT || !k->style) continue;
        int d = k->style->display;
        if (d == D_TABLE_ROW) table_add_row(t, k);
        else if (d == D_TABLE_ROW_GROUP) {
            for (Node *r = k->first; r; r = r->next)
                if (r->type == N_ELEMENT && r->style && r->style->display == D_TABLE_ROW) {
                    if (k->tag == T_THEAD && nh < 256) head[nh++] = r;
                    else if (k->tag == T_TFOOT && nf < 256) foot[nf++] = r;
                    else table_add_row(t, r);
                }
        } else if (d == D_TABLE_CAPTION && t->ncaptions < 4) t->captions[t->ncaptions++] = k;
        else if (d == D_TABLE_CELL) table_add_row(t, n);           /* cells directly in the table: one row */
    }
    if (nh) {                                       /* <thead> first, <tfoot> last */
        int total = nh + t->nrows;
        if (total > 1024) total = 1024;
        memmove(t->rows + nh, t->rows, sizeof(Node *) * (total - nh));
        memcpy(t->rows, head, sizeof(Node *) * nh);
        t->nrows = total;
    }
    for (int i = 0; i < nf; i++) table_add_row(t, foot[i]);
    /* remove duplicates (a table with cells directly in it was added per cell) */
    int o = 0;
    for (int i = 0; i < t->nrows; i++) if (!o || t->rows[o - 1] != t->rows[i]) t->rows[o++] = t->rows[i];
    t->nrows = o;
}

static void table_cells(TableInfo *t) {
    static unsigned char occupied[1024][MAX_COLS];
    int nr = t->nrows;
    for (int r = 0; r < nr; r++) memset(occupied[r], 0, MAX_COLS);
    t->ncols = 0;
    for (int r = 0; r < nr; r++) {
        int col = 0;
        for (Node *k = t->rows[r]->first; k; k = k->next) {
            if (k->type != N_ELEMENT || !k->style || k->style->display != D_TABLE_CELL) continue;
            while (col < MAX_COLS && occupied[r][col]) col++;
            if (col >= MAX_COLS) break;
            const char *cs = node_attr(k, "colspan"), *rs = node_attr(k, "rowspan");
            int colspan = cs ? atoi(cs) : 1, rowspan = rs ? atoi(rs) : 1;
            if (colspan < 1) colspan = 1;
            if (colspan > MAX_COLS - col) colspan = MAX_COLS - col;
            if (rowspan < 1) rowspan = rowspan == 0 ? nr - r : 1;
            if (rowspan > nr - r) rowspan = nr - r;
            for (int i = 0; i < rowspan; i++)
                for (int j = 0; j < colspan; j++) occupied[r + i][col + j] = 1;
            if (t->ncells == t->capcells) {
                int cap = t->capcells ? t->capcells * 2 : 64;
                Cell *nc = realloc(t->cells, sizeof(Cell) * cap);
                if (!nc) return;
                t->cells = nc;
                t->capcells = cap;
            }
            t->cells[t->ncells++] = (Cell){k, r, col, colspan, rowspan, 0, 0, 0, 0, -1};
            col += colspan;
            if (col > t->ncols) t->ncols = col;
        }
    }
}

static int table_spacing(const Style *s) { return s->border_collapse ? 0 : s->border_spacing; }

/* column min/max widths */
static void table_columns(Ctx *c, TableInfo *t, int *cmin, int *cmax, int *cfix, int *cpct) {
    for (int i = 0; i < t->ncols; i++) { cmin[i] = 0; cmax[i] = 0; cfix[i] = -1; cpct[i] = 0; }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < t->ncells; i++) {
            Cell *cl = &t->cells[i];
            if ((pass == 0) != (cl->colspan == 1)) continue;
            int mn, mx;
            intrinsic(c, cl->node, &mn, &mx);
            const Style *s = cl->node->style;
            if (s->width.u == U_PX) {
                int w = resolve(s->width, -1, 0) + (s->border_box ? 0 : hpad(s, -1));
                if (w > mx) mx = w;
                if (cl->colspan == 1) { if (w > cfix[cl->col]) cfix[cl->col] = w; if (mx > w && mn <= w) mx = w; }
            } else if (s->width.u == U_PCT && cl->colspan == 1) {
                if ((int)s->width.v > cpct[cl->col]) cpct[cl->col] = (int)s->width.v;
            }
            if (cl->colspan == 1) {
                if (mn > cmin[cl->col]) cmin[cl->col] = mn;
                if (mx > cmax[cl->col]) cmax[cl->col] = mx;
            } else {
                int smin = 0, smax = 0;
                for (int k = 0; k < cl->colspan; k++) { smin += cmin[cl->col + k]; smax += cmax[cl->col + k]; }
                if (mn > smin) { int extra = (mn - smin) / cl->colspan + 1; for (int k = 0; k < cl->colspan; k++) cmin[cl->col + k] += extra; }
                if (mx > smax) {
                    int extra = mx - smax;
                    for (int k = 0; k < cl->colspan; k++) {
                        int share = smax ? (int)((long)extra * cmax[cl->col + k] / smax) : extra / cl->colspan;
                        cmax[cl->col + k] += share;
                    }
                }
            }
        }
    }
    for (int i = 0; i < t->ncols; i++) if (cmax[i] < cmin[i]) cmax[i] = cmin[i];
}

static void measure_table(Ctx *c, Node *n, int *mn, int *mx) {
    TableInfo *t = calloc(1, sizeof(TableInfo));
    if (!t) { *mn = *mx = 0; return; }
    table_collect(t, n);
    table_cells(t);
    int cmin[MAX_COLS], cmax[MAX_COLS], cfix[MAX_COLS], cpct[MAX_COLS];
    table_columns(c, t, cmin, cmax, cfix, cpct);
    int sp = table_spacing(n->style);
    int a = sp * (t->ncols + 1), b = a;
    for (int i = 0; i < t->ncols; i++) { a += cmin[i]; b += cmax[i]; }
    for (int i = 0; i < t->ncaptions; i++) { int x, y; intrinsic(c, t->captions[i], &x, &y); if (x > a) a = x; }
    *mn = a;
    *mx = b;
    free(t->cells);
    free(t);
}

static int cell_valign(Node *cell) {
    int v = cell->style->valign;
    if (v == VA_TOP || v == VA_BOTTOM || v == VA_MIDDLE) return v;
    Node *row = cell->parent;
    if (row && row->style) {
        v = row->style->valign;
        if (v == VA_TOP || v == VA_BOTTOM || v == VA_MIDDLE) return v;
        Node *g = row->parent;
        if (g && g->style && g->style->display == D_TABLE_ROW_GROUP) {
            v = g->style->valign;
            if (v == VA_TOP || v == VA_BOTTOM || v == VA_MIDDLE) return v;
        }
    }
    if (cell->style->valign == VA_BASELINE && row && row->style && row->style->valign == VA_BASELINE &&
        cell->style->valign == VA_BASELINE) return VA_MIDDLE;
    return VA_MIDDLE;
}

/* the column widths cw[] for the inner width (percentage columns first, then the rest by content) */
static void table_widths(const TableInfo *t, const int *cmin, const int *cmax, const int *cfix, const int *cpct, int inner, int *cw) {
    int fixed_total = 0;
    for (int i = 0; i < t->ncols; i++) cw[i] = -1;
    for (int i = 0; i < t->ncols; i++)
        if (cpct[i]) { cw[i] = inner * cpct[i] / 100; if (cw[i] < cmin[i]) cw[i] = cmin[i]; fixed_total += cw[i]; }
    int rest = inner - fixed_total;
    int rmin = 0, rmax = 0, nrest = 0;
    for (int i = 0; i < t->ncols; i++) if (cw[i] < 0) { rmin += cmin[i]; rmax += cmax[i]; nrest++; }
    if (nrest) {
        if (rmax <= rest) {
            /* everything fits: spread what is left (only if the table is wider than its content) */
            int extra = rest - rmax;
            int auto_cols = 0, auto_max = 0;
            for (int i = 0; i < t->ncols; i++) if (cw[i] < 0 && cfix[i] < 0) { auto_cols++; auto_max += cmax[i]; }
            for (int i = 0; i < t->ncols; i++) {
                if (cw[i] >= 0) continue;
                cw[i] = cmax[i];
                if (auto_cols) { if (cfix[i] < 0) cw[i] += auto_max ? (int)((long)extra * cmax[i] / auto_max) : extra / auto_cols; }
                else cw[i] += rmax ? (int)((long)extra * cmax[i] / rmax) : extra / nrest;
            }
        } else if (rmin >= rest) {
            for (int i = 0; i < t->ncols; i++) if (cw[i] < 0) cw[i] = cmin[i];
        } else {
            int extra = rest - rmin, span = rmax - rmin;
            for (int i = 0; i < t->ncols; i++)
                if (cw[i] < 0) cw[i] = cmin[i] + (span ? (int)((long)extra * (cmax[i] - cmin[i]) / span) : 0);
        }
    }
}

/* lay out the cells row by row from cy; rowy[]/rowh[] get each row's top and height. Returns the new cy */
static int table_rows(Ctx *c, TableInfo *t, int x, int cy, int w, int sp, const int *colx, int *rowy, int *rowh) {
    int ci = 0;
    Floats *saved = c->fl;
    for (int r = 0; r < t->nrows; r++) {
        rowy[r] = cy;
        int h = 0;
        const Style *rs = t->rows[r]->style;
        if (rs->height.u == U_PX) h = resolve(rs->height, -1, 0);
        /* a row's background: drawn behind its cells */
        int row_bg = -1;
        if ((rs->bg >> 24) && !rs->visibility) {
            Item it = {0};
            it.kind = IT_BOX;
            it.bg = rs->bg;
            it.x = x;
            it.y = cy;
            it.w = w;
            row_bg = add_item(c, &it);
        }
        for (; ci < t->ncells && t->cells[ci].row == r; ci++) {
            Cell *cl = &t->cells[ci];
            int cwidth = colx[cl->col + cl->colspan] - colx[cl->col] - sp;
            Floats inner_fl;
            memset(&inner_fl, 0, sizeof(inner_fl));
            c->fl = &inner_fl;
            cl->item0 = c->l->n;
            cl->h = layout_block(c, cl->node, colx[cl->col], cy, cwidth, cwidth);
            int fb = float_clear(&inner_fl, 3);
            if (fb != INT_MIN && fb - cy > cl->h) cl->h = fb - cy;
            cl->box = c->last_box;
            cl->item1 = c->l->n;
            cl->y = cy;
            if (cl->node->style->height.u == U_PX) {
                int hh = resolve(cl->node->style->height, -1, 0) + (cl->node->style->border_box ? 0 : vpad(cl->node->style, cwidth));
                if (hh > cl->h) cl->h = hh;
            }
            if (cl->rowspan == 1 && cl->h > h) h = cl->h;
        }
        rowh[r] = h;
        if (row_bg >= 0) c->l->items[row_bg].h = h;
        cy += h + sp;
    }
    c->fl = saved;
    return cy;
}

/* cells spanning rows: make the rows tall enough. Returns how much taller the table got */
static int table_rowspans(Ctx *c, TableInfo *t, int *rowy, int *rowh) {
    int grown = 0;
    for (int i = 0; i < t->ncells; i++) {
        Cell *cl = &t->cells[i];
        if (cl->rowspan <= 1) continue;
        int last = cl->row + cl->rowspan - 1;
        int span = rowy[last] + rowh[last] - rowy[cl->row];
        if (cl->h > span) {
            int extra = cl->h - span;
            rowh[last] += extra;
            for (int r = last + 1; r < t->nrows; r++) rowy[r] += extra;
            /* move the later rows' items */
            for (int k = 0; k < t->ncells; k++)
                if (t->cells[k].row > last) { translate(c, t->cells[k].item0, t->cells[k].item1, 0, extra); t->cells[k].y += extra; }
            grown += extra;
        }
    }
    return grown;
}

/* final cell heights, vertical alignment, collapsed borders */
static void table_cells_finish(Ctx *c, TableInfo *t, const Style *ts, const int *rowy, const int *rowh) {
    for (int i = 0; i < t->ncells; i++) {
        Cell *cl = &t->cells[i];
        int last = cl->row + cl->rowspan - 1;
        int full = rowy[last] + rowh[last] - rowy[cl->row];
        int dy = cl->y - rowy[cl->row];
        if (dy) translate(c, cl->item0, cl->item1, 0, -dy);
        int va = cell_valign(cl->node);
        int free_h = full - cl->h;
        int start = cl->box >= cl->item0 && cl->box >= 0 && cl->box < cl->item1 ? cl->box + 1 : cl->item0;
        if (free_h > 0 && va != VA_TOP) translate(c, start, cl->item1, 0, va == VA_MIDDLE ? free_h / 2 : free_h);
        if (cl->box >= cl->item0 && cl->box >= 0 && cl->box < cl->item1) {
            Item *b = &c->l->items[cl->box];
            b->h = full;
            if (ts->border_collapse) {
                if (cl->col > 0) b->bw[3] = 0;
                if (cl->row > 0) b->bw[0] = 0;
            }
        }
    }
}

/* the table's content (inside its border/padding) at (x, y), width w (definite). Returns height */
static int layout_table_content(Ctx *c, Node *n, int x, int y, int w) {
    TableInfo *t = calloc(1, sizeof(TableInfo));
    if (!t) return 0;
    const Style *ts = n->style;
    table_collect(t, n);
    table_cells(t);
    int sp = table_spacing(ts);
    int cy = y;
    for (int i = 0; i < t->ncaptions; i++) {
        int mt = margin_px(t->captions[i]->style, 0, w);
        cy += mt;
        cy += layout_block(c, t->captions[i], x, cy, w, -1);
        cy += margin_px(t->captions[i]->style, 2, w);
    }
    if (!t->ncols) { free(t->cells); free(t); return cy - y; }
    int cmin[MAX_COLS], cmax[MAX_COLS], cfix[MAX_COLS], cpct[MAX_COLS], cw[MAX_COLS];
    table_columns(c, t, cmin, cmax, cfix, cpct);
    int inner = w - sp * (t->ncols + 1);
    if (inner < 0) inner = 0;
    table_widths(t, cmin, cmax, cfix, cpct, inner, cw);
    int colx[MAX_COLS + 1];
    colx[0] = x + sp;
    for (int i = 0; i < t->ncols; i++) colx[i + 1] = colx[i] + cw[i] + sp;
    /* rows */
    int *rowy = calloc(t->nrows + 1, sizeof(int)), *rowh = calloc(t->nrows + 1, sizeof(int));
    if (!rowy || !rowh) { free(rowy); free(rowh); free(t->cells); free(t); return cy - y; }
    cy += sp;
    cy = table_rows(c, t, x, cy, w, sp, colx, rowy, rowh);
    cy += table_rowspans(c, t, rowy, rowh);
    table_cells_finish(c, t, ts, rowy, rowh);
    free(rowy);
    free(rowh);
    free(t->cells);
    free(t);
    return cy - y;
}

/* --- Flexbox ------------------------------------------------------------------------------------------------ */
typedef struct {
    Node *node;
    int order, idx;
    int basis, main, minw, maxw_;
    int ml, mr, mt, mb;
    int auto_l, auto_r;
    int x, y, h;
    int i0, i1, box;
} FlexItem;

static int flex_cmp(const void *a, const void *b) {
    const FlexItem *x = a, *y = b;
    if (x->order != y->order) return x->order - y->order;
    return x->idx - y->idx;
}

static int collect_flex_items(Node *n, FlexItem **out) {
    int cap = 16, cnt = 0;
    FlexItem *it = malloc(sizeof(FlexItem) * cap);
    if (!it) return 0;
    for (Node *k = n->first; k; k = k->next) {
        if (k->type == N_TEXT) { if (is_space_text(k)) continue; }
        else if (k->type != N_ELEMENT || !k->style || k->style->display == D_NONE || out_of_flow(k)) continue;
        if (cnt == cap) { cap *= 2; FlexItem *ni = realloc(it, sizeof(FlexItem) * cap); if (!ni) break; it = ni; }
        memset(&it[cnt], 0, sizeof(FlexItem));
        it[cnt].node = k;
        it[cnt].idx = cnt;
        it[cnt].order = k->type == N_ELEMENT ? k->style->order : 0;
        cnt++;
    }
    qsort(it, cnt, sizeof(FlexItem), flex_cmp);
    *out = it;
    return cnt;
}

/* lay out one flex item (element or bare text) with border-box width w at (x, y) */
static int flex_item_layout(Ctx *c, FlexItem *f, int x, int y, int w, int cw) {
    Floats inner;
    memset(&inner, 0, sizeof(inner));
    Floats *saved = c->fl;
    c->fl = &inner;
    int h;
    f->i0 = c->l->n;
    c->atomic++;
    if (f->node->type == N_TEXT) {
        h = layout_inline(c, f->node->parent, f->node, f->node->next, x, y, w);
        f->box = -1;
    } else {
        h = layout_block(c, f->node, x, y, cw, w);
        f->box = c->last_box;
        int fb = float_clear(&inner, 3);
        if (fb != INT_MIN && fb - y > h) h = fb - y;
    }
    f->i1 = c->l->n;
    c->atomic--;
    c->fl = saved;
    return h;
}

static void abs_children(Ctx *c, Node *n, int x, int y) {
    for (Node *k = n->first; k; k = k->next)
        if (k->type == N_ELEMENT && k->style && k->style->display != D_NONE && out_of_flow(k)) abs_add(c, k, x, y);
}

/* flex-direction: column: the items one below the other. Returns the height used */
static int flex_column(Ctx *c, const Style *s, FlexItem *items, int cnt, int x, int y, int w, int def_h) {
    int gap_r = s->gap_row;
    int cy = y;
    int start_items = c->l->n;
    for (int i = 0; i < cnt; i++) {
        FlexItem *f = &items[i];
        int bw = w, ml = 0, mr = 0, mt = 0, mb = 0;
        if (f->node->type == N_ELEMENT) {
            const Style *is = f->node->style;
            ml = margin_px(is, 3, w); mr = margin_px(is, 1, w);
            mt = margin_px(is, 0, w); mb = margin_px(is, 2, w);
            int al = is->align_self != 255 ? is->align_self : s->align_items;
            int auto_lr = is->margin[3].u == U_AUTO || is->margin[1].u == U_AUTO;
            if (is->width.u != U_AUTO || al != AI_STRETCH || auto_lr) bw = shrink_width(c, f->node, w);
            else bw = w - ml - mr;
            int fx = x + ml;
            if (is->margin[3].u == U_AUTO && is->margin[1].u == U_AUTO) fx = x + (w - bw) / 2;
            else if (is->margin[3].u == U_AUTO) fx = x + w - bw - mr;
            else if (al == AI_CENTER) fx = x + (w - bw) / 2;
            else if (al == AI_END) fx = x + w - bw - mr;
            cy += mt;
            f->h = flex_item_layout(c, f, fx, cy, bw, w);
        } else f->h = flex_item_layout(c, f, x, cy, w, w);
        cy += f->h + mb;
        if (i + 1 < cnt) cy += gap_r;
    }
    int used = cy - y;
    if (def_h > used && (s->justify == JC_CENTER || s->justify == JC_END)) {
        int dy = s->justify == JC_CENTER ? (def_h - used) / 2 : def_h - used;
        translate(c, start_items, c->l->n, 0, dy);
    }
    return used;
}

/* row: each item's basis, min and max width and margins */
static void flex_sizes(Ctx *c, FlexItem *items, int cnt, int w) {
    for (int i = 0; i < cnt; i++) {
        FlexItem *f = &items[i];
        if (f->node->type == N_TEXT) {
            int mn, mx;
            measure_inline(c, f->node, f->node->next, &mn, &mx);
            f->basis = mx;
            f->minw = mn;
            continue;
        }
        const Style *is = f->node->style;
        f->ml = margin_px(is, 3, w); f->mr = margin_px(is, 1, w);
        f->mt = margin_px(is, 0, w); f->mb = margin_px(is, 2, w);
        f->auto_l = is->margin[3].u == U_AUTO;
        f->auto_r = is->margin[1].u == U_AUTO;
        int mn, mx;
        intrinsic(c, f->node, &mn, &mx);
        mn -= f->ml + f->mr;
        mx -= f->ml + f->mr;
        int pad = hpad(is, w);
        if (is->basis.u == U_PX || (is->basis.u == U_PCT)) {
            f->basis = resolve(is->basis, w, 0);
            if (!is->border_box) f->basis += pad;
            if (is->basis.u == U_PCT && is->basis.v == 0) f->basis = 0 + pad;
        } else if (is->width.u == U_PX || is->width.u == U_PCT) {
            f->basis = resolve(is->width, w, 0) + (is->border_box ? 0 : pad);
        } else f->basis = mx;
        f->minw = is->overflow_hidden ? pad : mn;
        if (is->min_w.u == U_PX || is->min_w.u == U_PCT) { int m = resolve(is->min_w, w, 0) + (is->border_box ? 0 : pad); f->minw = m; }
        if (is->width.u == U_PX && f->minw > f->basis) f->minw = f->basis;
        if (is->width.u == U_PCT && w >= 0 && is->min_w.u != U_PX && is->min_w.u != U_PCT) {
            /* width: 100% and the like: the content cannot push the item wider than that (CSS "specified size suggestion") */
            int spec = resolve(is->width, w, 0) + (is->border_box ? 0 : pad);
            if (f->minw > spec) f->minw = spec;
        }
        f->maxw_ = is->max_w.u == U_NONE ? INT_MAX : resolve(is->max_w, w, INT_MAX - pad) + (is->border_box ? 0 : pad);
        if (f->basis > f->maxw_) f->basis = f->maxw_;
        if (f->basis < f->minw && is->basis.u == U_AUTO) f->basis = f->minw;
    }
}

/* the items [start, end) of one line: how many fit; *used gets their width */
static int flex_line_end(const Style *s, FlexItem *items, int start, int cnt, int w, int gap_c, int *used_out) {
    int end = start, used = 0;
    while (end < cnt) {
        FlexItem *f = &items[end];
        int need = f->basis + f->ml + f->mr + (end > start ? gap_c : 0);
        if (s->flex_wrap && end > start && used + need > w) break;
        used += need;
        end++;
    }
    *used_out = used;
    return end;
}

/* grow / shrink the items of a line into the free space */
static void flex_grow_shrink(FlexItem *items, int start, int end, int free_space) {
    float tg = 0, ts = 0;
    for (int i = start; i < end; i++) {
        FlexItem *f = &items[i];
        const Style *is = f->node->type == N_ELEMENT ? f->node->style : 0;
        f->main = f->basis;
        if (is) { tg += is->grow; ts += is->shrink * f->basis; }
        else ts += f->basis;
    }
    if (free_space > 0 && tg > 0) {
        float unit = free_space / (tg < 1 ? 1 : tg);
        if (tg < 1) unit = (float)free_space;
        for (int i = start; i < end; i++) {
            FlexItem *f = &items[i];
            if (f->node->type != N_ELEMENT) continue;
            int add = (int)(f->node->style->grow * unit);
            f->main += add;
            if (f->main > f->maxw_) f->main = f->maxw_;
        }
    } else if (free_space < 0 && ts > 0) {
        /* shrink, but never below min-content; repeat for the ones that hit it */
        for (int round = 0; round < 3 && free_space < 0; round++) {
            float tot = 0;
            for (int i = start; i < end; i++) {
                FlexItem *f = &items[i];
                float sh = f->node->type == N_ELEMENT ? f->node->style->shrink : 1;
                if (f->main > f->minw) tot += sh * f->basis;
            }
            if (tot <= 0) break;
            int deficit = -free_space;
            int taken = 0;
            for (int i = start; i < end; i++) {
                FlexItem *f = &items[i];
                float sh = f->node->type == N_ELEMENT ? f->node->style->shrink : 1;
                if (f->main <= f->minw) continue;
                int cut = (int)(deficit * (sh * f->basis) / tot + 0.5f);
                int nm = f->main - cut;
                if (nm < f->minw) nm = f->minw;
                taken += f->main - nm;
                f->main = nm;
            }
            free_space += taken;
            if (!taken) break;
        }
    }
}

/* the x of each item of a line: auto margins, then justify-content */
static void flex_place_line(const Style *s, FlexItem *items, int start, int end, int x, int w, int gap_c) {
    int total = 0;
    for (int i = start; i < end; i++) total += items[i].main + items[i].ml + items[i].mr + (i > start ? gap_c : 0);
    int leftover = w - total;
    int nauto = 0;
    for (int i = start; i < end; i++) nauto += items[i].auto_l + items[i].auto_r;
    int off = 0, between = 0;
    if (leftover > 0 && nauto) {
        int share = leftover / nauto;
        for (int i = start; i < end; i++) {
            if (items[i].auto_l) items[i].ml += share;
            if (items[i].auto_r) items[i].mr += share;
        }
    } else if (leftover > 0) {
        int k = end - start;
        switch (s->justify) {
        case JC_CENTER: off = leftover / 2; break;
        case JC_END: off = leftover; break;
        case JC_BETWEEN: between = k > 1 ? leftover / (k - 1) : 0; break;
        case JC_AROUND: between = leftover / k; off = between / 2; break;
        case JC_EVENLY: between = leftover / (k + 1); off = between; break;
        }
    }
    if (s->col_reverse) { /* row-reverse: from the right */
        int xx = x + w - off;
        for (int i = start; i < end; i++) {
            FlexItem *f = &items[i];
            xx -= f->mr + f->main;
            f->x = xx;
            xx -= f->ml + gap_c + between;
        }
    } else {
        int xx = x + off;
        for (int i = start; i < end; i++) {
            FlexItem *f = &items[i];
            xx += f->ml;
            f->x = xx;
            xx += f->main + f->mr + gap_c + between;
        }
    }
}

/* cross axis: align-items / align-self within the line's height */
static void flex_cross_align(Ctx *c, const Style *s, FlexItem *items, int start, int end, int line_h) {
    for (int i = start; i < end; i++) {
        FlexItem *f = &items[i];
        int al = s->align_items;
        const Style *is = f->node->type == N_ELEMENT ? f->node->style : 0;
        if (is && is->align_self != 255) al = is->align_self;
        int space = line_h - (f->mt + f->h + f->mb);
        if (is && is->margin[0].u == U_AUTO && is->margin[2].u == U_AUTO) { translate(c, f->i0, f->i1, 0, space / 2); continue; }
        if (space <= 0) continue;
        if (al == AI_CENTER) translate(c, f->i0, f->i1, 0, space / 2);
        else if (al == AI_END) translate(c, f->i0, f->i1, 0, space);
        else if (al == AI_STRETCH && is && is->height.u == U_AUTO && f->box >= f->i0 && f->box >= 0 && f->box < f->i1)
            c->l->items[f->box].h += space;
    }
}

static int layout_flex(Ctx *c, Node *n, int x, int y, int w, int def_h) {
    const Style *s = n->style;
    abs_children(c, n, x, y);
    FlexItem *items;
    int cnt = collect_flex_items(n, &items);
    if (!cnt) { free(items); return 0; }
    int gap_c = s->gap_col, gap_r = s->gap_row;
    if (!s->flex_row) {
        int used = flex_column(c, s, items, cnt, x, y, w, def_h);
        free(items);
        return used;
    }
    /* row: sizes first */
    flex_sizes(c, items, cnt, w);
    /* lines */
    int cy = y;
    int start = 0;
    int lines_start_items = c->l->n;
    int first_line = 1;
    while (start < cnt) {
        int used;
        int end = flex_line_end(s, items, start, cnt, w, gap_c, &used);
        /* grow / shrink */
        flex_grow_shrink(items, start, end, w - used);
        flex_place_line(s, items, start, end, x, w, gap_c);
        if (!first_line) cy += gap_r;
        first_line = 0;
        int line_h = 0;
        for (int i = start; i < end; i++) {
            FlexItem *f = &items[i];
            f->y = cy + f->mt;
            f->h = flex_item_layout(c, f, f->x, f->y, f->main, w);
            int hh = f->mt + f->h + f->mb;
            if (hh > line_h) line_h = hh;
        }
        if (def_h > line_h && start == 0 && end == cnt) line_h = def_h;
        flex_cross_align(c, s, items, start, end, line_h);
        cy += line_h;
        start = end;
    }
    (void)lines_start_items;
    free(items);
    return cy - y;
}

/* --- Grid (simple: columns from grid-template-columns, items row by row) -------------------------------------- */
/* grid-template-areas: the rectangle of one named area, and the size of the map */
typedef struct { int c0, c1, r0, r1; } GArea;

static int areas_size(const char *a, int *ncols) {
    int rows = 0, cols = 0;
    for (const char *q = a; (q = strchr(q, '"')); ) {
        const char *e = strchr(q + 1, '"');
        if (!e) break;
        int k = 0, inw = 0;
        for (const char *t = q + 1; t < e; t++) {
            if (*t == ' ' || *t == '\t' || *t == '\n') inw = 0;
            else if (!inw) { inw = 1; k++; }
        }
        if (k > cols) cols = k;
        rows++;
        q = e + 1;
    }
    *ncols = cols > 16 ? 16 : cols;
    return rows;
}

static int area_find(const char *a, const char *name, int nlen, GArea *out) {
    int r = 0, found = 0;
    out->c0 = out->r0 = 1 << 20;
    out->c1 = out->r1 = -1;
    for (const char *q = a; (q = strchr(q, '"')); r++) {
        const char *e = strchr(q + 1, '"');
        if (!e) break;
        int col = 0;
        const char *t = q + 1;
        while (t < e) {
            while (t < e && (*t == ' ' || *t == '\t' || *t == '\n')) t++;
            if (t >= e) break;
            const char *ws = t;
            while (t < e && *t != ' ' && *t != '\t' && *t != '\n') t++;
            if (t - ws == nlen && !strncmp(ws, name, (size_t)nlen)) {
                found = 1;
                if (col < out->c0) out->c0 = col;
                if (col + 1 > out->c1) out->c1 = col + 1;
                if (r < out->r0) out->r0 = r;
                if (r + 1 > out->r1) out->r1 = r + 1;
            }
            col++;
        }
        q = e + 1;
    }
    return found;
}

/* one side of a placement as a 0-based line, -1 = auto; *span gets "span n" */
static int grid_line_of(const Style *s, const char *areas, int part, int ntracks, int *span) {
    int v = s->grid_line[part];
    const char *name = s->grid_name[part];
    if (name) {
        if (!areas) return -1;
        char nm[64];
        int k = 0;
        while (name[k] && name[k] != ' ' && k < 63) { nm[k] = name[k]; k++; }
        nm[k] = 0;
        int end_side = part == 1 || part == 3;
        if (k > 6 && !strcmp(nm + k - 6, "-start")) { k -= 6; end_side = 0; }
        else if (k > 4 && !strcmp(nm + k - 4, "-end")) { k -= 4; end_side = 1; }
        GArea a;
        if (!area_find(areas, nm, k, &a)) return -1;
        if (part < 2) return end_side ? a.c1 : a.c0;
        return end_side ? a.r1 : a.r0;
    }
    if (v >= GRID_SPAN) { *span = v - GRID_SPAN; return -1; }
    if (v > 0) return v - 1;
    if (v < 0) { int l = ntracks + 1 + v; return l < 0 ? 0 : l; }
    return -1;
}

/* the start and span of an item on one axis (start -1 = to be placed automatically) */
static void grid_axis(const Style *s, const char *areas, int axis, int ntracks, int *start, int *span) {
    int sp1 = 0, sp2 = 0;
    int a = grid_line_of(s, areas, axis * 2, ntracks, &sp1);
    int b = grid_line_of(s, areas, axis * 2 + 1, ntracks, &sp2);
    int sp = sp1 ? sp1 : sp2 ? sp2 : 1;
    if (a >= 0 && b >= 0) {
        if (b < a) { int t = a; a = b; b = t; }
        if (b == a) b = a + 1;
        *start = a; *span = b - a;
    } else if (a >= 0) { *start = a; *span = sp; }
    else if (b >= 0) { *start = b - sp < 0 ? 0 : b - sp; *span = b - *start > 0 ? b - *start : 1; }
    else { *start = -1; *span = sp; }
}

typedef struct { int c0, cs, r0, rs; } GPlace;

/* the column tracks: auto-fill makes as many as fit, the areas map may add some. Returns how many */
static int grid_tracks(const Style *s, int w, int acols, Len *tracks) {
    int cols = s->grid_cols;
    if (cols < 0) {
        int minw = -cols;
        cols = (w + s->gap_col) / (minw + s->gap_col);
        if (cols < 1) cols = 1;
        if (cols > 16) cols = 16;
        for (int i = 0; i < cols; i++) tracks[i] = s->grid_track[0];
        if (tracks[0].u == U_PX && tracks[0].v * cols + s->gap_col * (cols - 1) < w) {
            /* auto-fill with fixed tracks: they stay that wide */
        }
    } else if (cols == 0) {
        cols = acols ? acols : 1;
        for (int i = 0; i < cols; i++) tracks[i] = (Len){1, 0, U_FR};
    } else memcpy(tracks, s->grid_track, sizeof(Len) * cols);
    if (acols > cols) { for (int i = cols; i < acols; i++) tracks[i] = (Len){0, 0, U_AUTO}; cols = acols; }
    return cols;
}

/* where each item goes (pl[]): explicit places first, then the rest in reading order.
   Returns the number of rows, -1 if out of memory */
static int grid_place(const Style *s, FlexItem *items, int cnt, int cols, int arows, GPlace *pl) {
    int occ_rows = 64;
    unsigned short *occ = calloc((size_t)occ_rows, sizeof(unsigned short));   /* one bit per column */
    char *placed = calloc((size_t)cnt, 1);
    if (!occ || !placed) { free(occ); free(placed); return -1; }
    for (int i = 0; i < cnt; i++) {
        Node *k = items[i].node;
        if (k->type != N_ELEMENT) { pl[i].c0 = pl[i].r0 = -1; pl[i].cs = pl[i].rs = 1; continue; }
        grid_axis(k->style, s->grid_areas, 0, cols, &pl[i].c0, &pl[i].cs);
        grid_axis(k->style, s->grid_areas, 1, arows, &pl[i].r0, &pl[i].rs);
        if (pl[i].cs > cols) pl[i].cs = cols;
        if (pl[i].c0 >= 0 && pl[i].c0 + pl[i].cs > cols) pl[i].c0 = cols - pl[i].cs;
        if (pl[i].rs > 32) pl[i].rs = 32;
    }
#define OCC_GROW(r) do { while ((r) >= occ_rows) { unsigned short *no = realloc(occ, sizeof(unsigned short) * occ_rows * 2); \
        if (!no) break; memset(no + occ_rows, 0, sizeof(unsigned short) * occ_rows); occ = no; occ_rows *= 2; } } while (0)
    int rows = arows;
    for (int pass = 0; pass < 3; pass++) {
        int cr = 0, cc = 0;                      /* the auto-placement cursor */
        for (int i = 0; i < cnt; i++) {
            GPlace *g = &pl[i];
            if (placed[i]) continue;
            int defr = g->r0 >= 0, defc = g->c0 >= 0;
            if (pass == 0 && !(defr && defc)) continue;
            if (pass == 1 && !(defr && !defc)) continue;
            if (pass == 2 && defr) continue;
            int mask = ((1 << g->cs) - 1);
            if (pass == 0) { /* fixed */ }
            else if (pass == 1) {
                int r = g->r0, found = -1;
                OCC_GROW(r + g->rs);
                for (int col = 0; col + g->cs <= cols && found < 0; col++) {
                    int ok = 1;
                    for (int rr = r; rr < r + g->rs && ok; rr++) if (rr < occ_rows && (occ[rr] & (mask << col))) ok = 0;
                    if (ok) found = col;
                }
                g->c0 = found >= 0 ? found : 0;
            } else {
                for (;;) {
                    OCC_GROW(cr + g->rs + 1);
                    if (cr + g->rs >= occ_rows) break;
                    int col0 = defc ? g->c0 : cc;
                    if (defc && cc > g->c0) { cr++; cc = 0; continue; }
                    int found = -1;
                    for (int col = col0; col + g->cs <= cols; col++) {
                        int ok = 1;
                        for (int rr = cr; rr < cr + g->rs && ok; rr++) if (occ[rr] & (mask << col)) ok = 0;
                        if (ok) { found = col; break; }
                        if (defc) break;
                    }
                    if (found >= 0) { g->c0 = found; g->r0 = cr; cc = found + g->cs; break; }
                    cr++; cc = 0;
                }
                if (g->r0 < 0) { g->r0 = cr; g->c0 = defc ? g->c0 : 0; }
            }
            OCC_GROW(g->r0 + g->rs);
            for (int rr = g->r0; rr < g->r0 + g->rs && rr < occ_rows; rr++) occ[rr] |= (unsigned short)(mask << g->c0);
            placed[i] = 1;
            int end = g->r0 + g->rs;
            if (end > rows) rows = end;
        }
    }
#undef OCC_GROW
    free(occ);
    free(placed);
    return rows;
}

/* column widths: fixed ones, auto ones (max-content, may shrink to min-content), fr share the rest */
static void grid_columns(Ctx *c, const Style *s, FlexItem *items, const GPlace *pl, int cnt, int cols, const Len *tracks, int w, int *cw) {
    int cmin[16], cmax[16], fixed = s->gap_col * (cols - 1);
    float fr = 0;
    for (int i = 0; i < cols; i++) { cmin[i] = cmax[i] = 0; cw[i] = -1; }
    for (int i = 0; i < cnt; i++) {
        if (pl[i].cs != 1 || items[i].node->type != N_ELEMENT) continue;
        int k = pl[i].c0;
        if (tracks[k].u != U_AUTO) continue;
        int a, b;
        intrinsic(c, items[i].node, &a, &b);
        if (a > cmin[k]) cmin[k] = a;
        if (b > cmax[k]) cmax[k] = b;
    }
    int autow = 0, automin = 0;
    for (int i = 0; i < cols; i++) {
        if (tracks[i].u == U_PX || tracks[i].u == U_PCT) { cw[i] = resolve(tracks[i], w, 0); fixed += cw[i]; }
        else if (tracks[i].u == U_FR) fr += tracks[i].v;
        else { autow += cmax[i]; automin += cmin[i]; }
    }
    int room = w - fixed;
    for (int i = 0; i < cols; i++) {
        if (tracks[i].u != U_AUTO) continue;
        if (autow <= room || autow == automin) cw[i] = cmax[i];
        else {
            /* not enough room: between min- and max-content, by the same share */
            int extra = room - automin;
            if (extra < 0) extra = 0;
            cw[i] = cmin[i] + (int)((long long)(cmax[i] - cmin[i]) * extra / (autow - automin));
        }
        fixed += cw[i];
    }
    int rest = w - fixed;
    if (rest < 0) rest = 0;
    if (fr > 0 && fr < 1) fr = 1;                 /* fractions under 1 leave space free */
    for (int i = 0; i < cols; i++) if (cw[i] < 0) cw[i] = fr > 0 ? (int)(rest * tracks[i].v / fr) : 0;
}

/* lay out the items row by row; rowy[]/rh[] get each row's top and height */
static void grid_rows(Ctx *c, const Style *s, FlexItem *items, const GPlace *pl, int cnt, int rows, const int *colx, int y, int *rowy, int *rh) {
    for (int r = 0; r < rows; r++) {
        rowy[r] = r ? rowy[r - 1] + rh[r - 1] + s->gap_row : y;
        for (int i = 0; i < cnt; i++) {
            if (pl[i].r0 != r) continue;
            FlexItem *f = &items[i];
            int aw = colx[pl[i].c0 + pl[i].cs] - colx[pl[i].c0] - s->gap_col;
            int ml = 0, mr = 0, mt = 0, mb = 0, bw = aw, fx = colx[pl[i].c0];
            if (f->node->type == N_ELEMENT) {
                const Style *is = f->node->style;
                ml = margin_px(is, 3, aw); mr = margin_px(is, 1, aw); mt = margin_px(is, 0, aw); mb = margin_px(is, 2, aw);
                int js = is->justify_self != 255 ? is->justify_self : s->justify_items != 255 ? s->justify_items : AI_STRETCH;
                int auto_lr = is->margin[3].u == U_AUTO || is->margin[1].u == U_AUTO;
                if (is->width.u != U_AUTO || js != AI_STRETCH || auto_lr || is_replaced(f->node)) {
                    bw = shrink_width(c, f->node, aw);
                    if (bw > aw - ml - mr && !is_replaced(f->node)) bw = aw - ml - mr;
                    int space = aw - ml - mr - bw;
                    if (space < 0) space = 0;
                    if (is->margin[3].u == U_AUTO && is->margin[1].u == U_AUTO) fx += space / 2;
                    else if (is->margin[3].u == U_AUTO) fx += space;
                    else if (js == AI_CENTER) fx += space / 2;
                    else if (js == AI_END) fx += space;
                } else bw = aw - ml - mr;
            }
            f->y = rowy[r] + mt;
            f->h = flex_item_layout(c, f, fx + ml, f->y, bw, aw) + mt + mb;
            if (pl[i].rs == 1 && f->h > rh[r]) rh[r] = f->h;
        }
        for (int i = 0; i < cnt; i++) {
            if (pl[i].rs < 2 || pl[i].r0 + pl[i].rs - 1 != r) continue;
            int have = rowy[r] + rh[r] - rowy[pl[i].r0];
            if (items[i].h > have) rh[r] += items[i].h - have;
        }
    }
}

/* each item fills its area (stretch) or sits in it (align-self) */
static void grid_align(Ctx *c, const Style *s, FlexItem *items, const GPlace *pl, int cnt, const int *rowy, const int *rh) {
    for (int i = 0; i < cnt; i++) {
        FlexItem *f = &items[i];
        if (f->node->type != N_ELEMENT) continue;
        int r1 = pl[i].r0 + pl[i].rs - 1;
        int areah = rowy[r1] + rh[r1] - rowy[pl[i].r0];
        int space = areah - f->h;
        if (space <= 0) continue;
        const Style *is = f->node->style;
        int al = is->align_self != 255 ? is->align_self : s->align_items;
        if (al == AI_STRETCH && is->height.u == U_AUTO && f->box >= f->i0 && f->box >= 0 && f->box < f->i1)
            c->l->items[f->box].h += space;
        else if (al == AI_CENTER) translate(c, f->i0, f->i1, 0, space / 2);
        else if (al == AI_END) translate(c, f->i0, f->i1, 0, space);
    }
}

static int layout_grid(Ctx *c, Node *n, int x, int y, int w) {
    const Style *s = n->style;
    abs_children(c, n, x, y);
    int acols = 0, arows = s->grid_areas ? areas_size(s->grid_areas, &acols) : 0;
    Len tracks[16];
    int cols = grid_tracks(s, w, acols, tracks);
    FlexItem *items;
    int cnt = collect_flex_items(n, &items);
    if (!cnt) { free(items); return 0; }
    GPlace *pl = calloc((size_t)cnt, sizeof(GPlace));
    int rows = pl ? grid_place(s, items, cnt, cols, arows, pl) : -1;
    if (rows < 0) { free(pl); free(items); return 0; }
    if (rows < 1) rows = 1;
    int cw[16];
    grid_columns(c, s, items, pl, cnt, cols, tracks, w, cw);
    int colx[17];
    colx[0] = x;
    for (int i = 0; i < cols; i++) colx[i + 1] = colx[i] + cw[i] + s->gap_col;
    /* rows: one after the other; an item spanning rows makes its last row taller if needed */
    int *rowy = calloc((size_t)rows + 1, sizeof(int)), *rh = calloc((size_t)rows + 1, sizeof(int));
    if (!rowy || !rh) { free(rowy); free(rh); free(pl); free(items); return 0; }
    for (int r = 0; r < rows; r++)
        if (r < s->grid_rows && s->grid_row_track[r].u == U_PX) rh[r] = resolve(s->grid_row_track[r], -1, 0);
    grid_rows(c, s, items, pl, cnt, rows, colx, y, rowy, rh);
    grid_align(c, s, items, pl, cnt, rowy, rh);
    int total = rowy[rows - 1] + rh[rows - 1] - y;
    free(rowy); free(rh); free(pl); free(items);
    return total;
}

/* --- Block boxes ---------------------------------------------------------------------------------------------- */
static int box_visible(const Style *s) {
    if (s->visibility) return 0;
    if (s->bg >> 24) return 1;
    for (int i = 0; i < 4; i++) if (s->border_w[i] && (s->border_c[i] >> 24)) return 1;
    return 0;
}

static void list_marker(Ctx *c, Node *n, int cx, int cy) {
    const Style *s = n->style;
    if (s->list_style == LS_NONE || s->visibility) return;
    int font = style_font(s);
    int fh = c_font_height(font);
    int lh = line_height_of(s, font);
    int top = cy + (lh - fh) / 2;
    Item it = {0};
    it.link = c->link;
    it.owner = c->owner;
    if (s->list_style <= LS_SQUARE) {
        int r = s->font_size / 6 + 1;
        it.kind = IT_BULLET;
        it.sub = s->list_style;
        it.w = it.h = r * 2;
        it.x = cx - 8 - r * 2 - (s->list_inside ? 0 : 4);
        it.y = top + font_ascent_pt(s->family, s->font_size, font) - fh / 4 - r - 1;
        it.color = s->color;
        if (s->list_inside) it.x = cx;
        add_item(c, &it);
        return;
    }
    /* numbers: count the <li> before this one */
    int num = 1;
    Node *list = n->parent;
    if (list && list->tag == T_OL) { const char *st = node_attr(list, "start"); if (st) num = atoi(st); }
    for (Node *p = n->prev; p; p = p->prev)
        if (p->type == N_ELEMENT && p->style && p->style->display == D_LIST_ITEM) {
            const char *v = node_attr(p, "value");
            if (v) { num += atoi(v); break; }
            num++;
        }
    const char *v = node_attr(n, "value");
    if (v) num = atoi(v);
    char text[32];
    int k = s->list_style;
    if (k == LS_LOWER_ALPHA || k == LS_UPPER_ALPHA) {
        char base = k == LS_LOWER_ALPHA ? 'a' : 'A';
        int nn = num - 1;
        if (nn < 26) snprintf(text, sizeof(text), "%c.", base + (nn < 0 ? 0 : nn));
        else snprintf(text, sizeof(text), "%c%c.", base + nn / 26 - 1, base + nn % 26);
    } else if (k == LS_LOWER_ROMAN || k == LS_UPPER_ROMAN) {
        static const char *r1[] = {"", "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix"};
        static const char *r10[] = {"", "x", "xx", "xxx", "xl", "l", "lx", "lxx", "lxxx", "xc"};
        int nn = num % 100;
        snprintf(text, sizeof(text), "%s%s.", r10[nn / 10], r1[nn % 10]);
        if (k == LS_UPPER_ROMAN) for (char *p = text; *p; p++) *p = (char)toupper((unsigned char)*p);
    } else snprintf(text, sizeof(text), "%d.", num);
    it.kind = IT_TEXT;
    it.font = (short)font;
    it.text = arena_strdup(&c->l->text, text);
    it.w = c_text_width(text, font);
    it.h = fh;
    it.base = (short)font_ascent_pt(s->family, s->font_size, font);
    it.x = s->list_inside ? cx : cx - it.w - 6;
    it.y = top;
    it.color = s->color;
    add_item(c, &it);
}

/* A block box. x = left of its margin box, y = top of its border box, cw = width of the
   containing block; force_w >= 0: use this border-box width. Returns the border-box height. */

/* the paint layer of a positioned box: above the normal flow, higher z-index higher */
static unsigned char z_layer(const Style *s) {
    if (s->z_auto || s->z_index == 0) return 2;
    if (s->z_index < 0) return 0;
    if (s->z_index <= 200) return (unsigned char)(2 + s->z_index);
    int lg = 0;
    for (int z = s->z_index; z > 1; z >>= 1) lg++;
    return (unsigned char)(lg + 195 > 255 ? 255 : 195 + lg + 8);
}

static void lift_items(Ctx *c, int from, int to, unsigned char layer) {
    for (int i = from; i < to; i++) {
        Item *it = &c->l->items[i];
        if (it->layer < 2) it->layer = layer;
        else if (layer > it->layer) it->layer = layer;
    }
}

/* lay out the absolutely positioned boxes of one containing block (its padding box) */
static void layout_abs(Ctx *c, AbsList *l, int cbx, int cby, int cbw, int cbh) {
    for (int i = 0; i < l->n; i++) {
        Node *a = l->v[i].n;
        const Style *s = a->style;
        if (s->sr_only) continue;
        /* 1x1 helpers and boxes parked far outside the page */
        if ((s->width.u == U_PX && s->width.v <= 1) || (s->height.u == U_PX && s->height.v <= 1)) continue;
        if ((s->inset[3].u == U_PX && s->inset[3].v < -2000) || (s->inset[0].u == U_PX && s->inset[0].v < -2000) ||
            (s->inset[1].u == U_PX && s->inset[1].v < -2000)) continue;
        int L = s->inset[3].u == U_AUTO ? INT_MIN : resolve(s->inset[3], cbw, 0);
        int R = s->inset[1].u == U_AUTO ? INT_MIN : resolve(s->inset[1], cbw, 0);
        int T = s->inset[0].u == U_AUTO ? INT_MIN : resolve(s->inset[0], cbh, 0);
        int B = s->inset[2].u == U_AUTO ? INT_MIN : resolve(s->inset[2], cbh, 0);
        int ml = margin_px(s, 3, cbw), mr = margin_px(s, 1, cbw), mt = margin_px(s, 0, cbw), mb = margin_px(s, 2, cbw);
        int force = -1, bw;
        if (s->width.u == U_PX || s->width.u == U_PCT) {
            bw = resolve(s->width, cbw, 0);
            if (!s->border_box) bw += hpad(s, cbw);
            int maxw = s->max_w.u == U_NONE ? -1 : resolve(s->max_w, cbw, -1);
            if (maxw >= 0) { if (!s->border_box) maxw += hpad(s, cbw); if (bw > maxw) bw = maxw; }
            int minw = resolve(s->min_w, cbw, 0);
            if (minw > 0) { if (!s->border_box) minw += hpad(s, cbw); if (bw < minw) bw = minw; }
            force = bw;
        } else if (L != INT_MIN && R != INT_MIN && !is_replaced(a)) {
            bw = cbw - L - R - ml - mr;
            if (bw < 0) bw = 0;
            force = bw;
        } else {
            int avail = cbw - (L != INT_MIN ? L : 0) - (R != INT_MIN ? R : 0);
            if (L == INT_MIN && R == INT_MIN) avail = cbx + cbw - l->v[i].sx;
            if (avail < 0) avail = 0;
            bw = shrink_width(c, a, avail);
            int maxw = s->max_w.u == U_NONE ? -1 : resolve(s->max_w, cbw, -1);
            if (maxw >= 0) { if (!s->border_box) maxw += hpad(s, cbw); if (bw > maxw) bw = maxw; }
            int minw = resolve(s->min_w, cbw, 0);
            if (minw > 0) { if (!s->border_box) minw += hpad(s, cbw); if (bw < minw) bw = minw; }
            force = bw;
        }
        int x;
        if (L != INT_MIN) x = cbx + L + ml;
        else if (R != INT_MIN) x = cbx + cbw - R - mr - bw;
        else x = l->v[i].sx + ml;
        if (L != INT_MIN && R != INT_MIN && s->margin[3].u == U_AUTO && s->margin[1].u == U_AUTO) {
            int space = cbw - L - R - bw;
            if (space > 0) x = cbx + L + space / 2;
        }
        int y = T != INT_MIN ? cby + T + mt : l->v[i].sy + mt;
        if (T != INT_MIN && B != INT_MIN && s->height.u == U_AUTO) {
            int h = cbh - T - B - mt - mb;
            c->force_h = h > 0 ? h : 0;
        }
        int i0 = c->l->n;
        Floats fl, *saved = c->fl;
        memset(&fl, 0, sizeof(fl));
        c->fl = &fl;
        c->atomic++;
        Node *saved_link = c->link;
        c->link = 0;
        for (Node *p = a->parent; p; p = p->parent) if (p->type == N_ELEMENT && p->tag == T_A && node_attr(p, "href")) { c->link = p; break; }
        int h = layout_block(c, a, x - ml, y - mt, bw + ml + mr, force);
        c->link = saved_link;
        c->force_h = -1;
        c->atomic--;
        c->fl = saved;
        if (T == INT_MIN && B != INT_MIN) translate(c, i0, c->l->n, 0, cby + cbh - B - mb - h - y);
        lift_items(c, i0, c->l->n, z_layer(s));
    }
    free(l->v);
    l->v = 0;
    l->n = l->cap = 0;
}

/* the border-box width of a block (ml, mr: its margins; edges: borders and paddings left and right) */
static int block_width(Ctx *c, Node *n, int cw, int force_w, int replaced, int is_table, int ml, int mr, int edges) {
    const Style *s = n->style;
    int bw;
    if (force_w >= 0) bw = force_w;
    else if (replaced) {
        int w, h;
        replaced_box(c, n, cw, &w, &h);
        bw = w + edges;
    } else if (s->width.u == U_PX || (s->width.u == U_PCT && cw >= 0)) {
        bw = resolve(s->width, cw, 0);
        if (!s->border_box) bw += edges;
        if (is_table) {
            int mn, mx;
            intrinsic(c, n, &mn, &mx);
            if (bw < mn - ml - mr) bw = mn - ml - mr;
        }
    } else if (is_table) {
        int mn, mx;
        intrinsic(c, n, &mn, &mx);
        int avail = cw - ml - mr;
        mn -= ml + mr;
        mx -= ml + mr;
        bw = mx < avail ? mx : avail;
        if (bw < mn) bw = mn;
    } else bw = cw - ml - mr;
    if (force_w < 0 && !replaced) {
        int maxw = s->max_w.u == U_NONE ? -1 : resolve(s->max_w, cw, -1);
        if (maxw >= 0) { if (!s->border_box) maxw += edges; if (bw > maxw) bw = maxw; }
        int minw = resolve(s->min_w, cw, 0);
        if (minw > 0) { if (!s->border_box) minw += edges; if (bw < minw) bw = minw; }
    }
    if (bw < edges) bw = edges;
    return bw;
}

/* the left edge of a block: auto margins, <center> and align=center centre a box narrower than its space */
static int block_x(Node *n, int x, int cw, int bw, int ml, int mr, int force_w, int is_table) {
    const Style *s = n->style;
    int bx = x + ml;
    if (force_w < 0 && cw >= 0) {
        int space = cw - bw - ml - mr;
        int auto_l = s->margin[3].u == U_AUTO, auto_r = s->margin[1].u == U_AUTO;
        if (space > 0) {
            if (auto_l && auto_r) bx = x + (cw - bw) / 2;
            else if (auto_l) bx = x + cw - bw - mr;
            else if (n->parent && n->parent->style && n->parent->style->text_align == TA_CENTER && n->tag == T_TABLE && 0) bx = x + (cw - bw) / 2;
        }
        /* <center> and align=center centre tables and blocks with a width */
        if (space > 0 && !auto_l && !auto_r && n->parent && n->parent->style && (n->parent->tag == T_CENTER ||
            (node_attr(n->parent, "align") && str_ieq(node_attr(n->parent, "align"), "center"))) && (is_table || s->width.u != U_AUTO))
            bx = x + (cw - bw) / 2;
    }
    return bx;
}

/* the background and border of a block (the height comes later). Returns the item, -1 = none */
static int block_box_item(Ctx *c, Node *n, int bx, int y, int bw) {
    const Style *s = n->style;
    int bt = s->border_w[0], br = s->border_w[1], bb = s->border_w[2], bl = s->border_w[3];
    int box = -1;
    int show_box = box_visible(s);
    if (show_box && n == c->bg_owner) {
        int any_border = bt || br || bb || bl;
        show_box = any_border;
    }
    if (show_box) {
        Item it = {0};
        it.kind = IT_BOX;
        it.x = bx;
        it.y = y;
        it.w = bw;
        it.bg = n == c->bg_owner ? 0 : s->bg;
        it.radius = s->radius;
        for (int i = 0; i < 4; i++) { it.bw[i] = s->border_w[i]; it.bc[i] = s->border_c[i]; }
        /* the whole box of a link or button is clickable, not only its words */
        it.link = n->tag == T_BUTTON || (n->tag == T_A && node_attr(n, "href")) ? n : c->link;
        it.owner = n;
        box = add_item(c, &it);
    }
    return box;
}

/* the content height a block must have: >= 0 exactly that, < -1 at least -2 - it, -1 = by its content.
   cwid: content width; vedges: borders and paddings at the top and bottom */
static int block_def_h(Node *n, int force_h, int bw, int cwid, int vedges, int replaced) {
    const Style *s = n->style;
    int def_h = -1;
    if (s->height.u == U_PX) {
        def_h = resolve(s->height, -1, 0);
        if (s->border_box) def_h -= vedges;
        if (def_h < 0) def_h = 0;
    } else if (s->height.u == U_PCT && n->parent && n->parent->style && n->parent->style->height.u == U_PX) {
        def_h = (int)(n->parent->style->height.v * s->height.v / 100);
    }
    if (force_h >= 0 && def_h < 0) { def_h = force_h - vedges; if (def_h < 0) def_h = 0; }
    if (s->aspect > 0 && def_h < 0 && !replaced) {
        /* aspect-ratio: the height follows the width (content may still make it taller) */
        int ah = (int)((s->border_box ? bw : cwid) / s->aspect + 0.5f) - (s->border_box ? vedges : 0);
        if (ah > 0) def_h = -2 - ah;
    }
    if (s->min_h.u == U_PX && def_h < 0) { int m = resolve(s->min_h, -1, 0); if (s->border_box) m -= vedges; if (m > 0) def_h = -2 - m; }
    return def_h;
}

/* the picture of an <img> (or its alt text) or a form field, w x h at (cx, cy) */
static void replaced_items(Ctx *c, Node *n, int cx, int cy, int w, int h) {
    const Style *s = n->style;
    if (n->tag == T_IMG || (n->tag == T_INPUT && text_input_kind(n) == 8)) {
        if (n->img && !s->visibility) {
            Item it = {0};
            it.kind = IT_IMAGE;
            it.x = cx; it.y = cy; it.w = w; it.h = h;
            it.img = n->img;
            it.link = c->link;
            it.owner = c->owner;
            add_item(c, &it);
        }
        if ((!n->img || n->img->state == IMG_FAILED) && w > 0 && h > 0) {
            const char *alt = node_attr(n, "alt");
            if (alt && alt[0] && h >= 14) {
                Item it = {0};
                it.kind = IT_TEXT;
                it.font = (short)font_for(FAM_SANS, 0, 12);
                it.text = arena_strdup(&c->l->text, alt);
                it.x = cx + 2; it.y = cy + 2; it.w = w - 4; it.h = c_font_height(it.font);
                it.base = (short)font_ascent_pt(FAM_SANS, 12, it.font);
                it.color = C_RGB(110, 110, 110);
                it.clipped = 1;
                it.clip[0] = cx; it.clip[1] = cy; it.clip[2] = cx + w; it.clip[3] = cy + h;
                add_item(c, &it);
            }
        }
    } else if (n->tag == T_INPUT || n->tag == T_SELECT || n->tag == T_TEXTAREA) {
        if (!s->visibility) {
            Item it = {0};
            it.kind = IT_FIELD;
            it.x = cx; it.y = cy; it.w = w; it.h = h;
            it.node = n;
            it.font = (short)style_font(s);
            it.color = s->color;
            it.bg = s->bg;
            it.sub = (unsigned char)(n->tag == T_SELECT ? 4 : n->tag == T_TEXTAREA ? 5 : text_input_kind(n));
            it.base = (short)font_ascent_pt(s->family, s->font_size, it.font);
            it.radius = s->radius;
            it.link = c->link;
            it.owner = c->owner;
            /* frame and background come from the style (the browser's sheet gives Chrome's look) */
            add_item(c, &it);
        }
    }
}

/* a replaced element (picture, form field ...). Returns its content height */
static int layout_replaced(Ctx *c, Node *n, int cw, int force_w, int cwid, int cx, int cy) {
    const Style *s = n->style;
    int w, h;
    replaced_box(c, n, cw, &w, &h);
    if (force_w >= 0) {
        int nw = cwid;
        if (w > 0 && s->height.u == U_AUTO) h = h * nw / w;
        w = nw;
    }
    replaced_items(c, n, cx, cy, w, h);
    return h;
}

/* the content of a block that is not replaced: table, flex, grid or a flow. Returns its height */
static int block_content(Ctx *c, Node *n, int cx, int cy, int cwid, int def_h, int is_table, Floats *own) {
    const Style *s = n->style;
    int ch;
    int d = s->display;
    if (is_table && real_table(n)) ch = layout_table_content(c, n, cx, cy, cwid);
    else if (d == D_FLEX || d == D_INLINE_FLEX) ch = layout_flex(c, n, cx, cy, cwid, def_h >= 0 ? def_h : def_h < -1 ? -2 - def_h : -1);
    else if (d == D_GRID) ch = layout_grid(c, n, cx, cy, cwid);
    else {
        if (d == D_LIST_ITEM) list_marker(c, n, cx, cy);
        ch = layout_flow(c, n, cx, cy, cwid);
    }
    if (own) {
        int fb = float_clear(own, 3);
        if (fb != INT_MIN && fb - cy > ch) ch = fb - cy;
    }
    return ch;
}

/* overflow: hidden with a fixed height cuts off what sticks out (the items from start, not the box itself) */
static void block_clip(Ctx *c, const Style *s, int start, int box, int bx, int y, int bw, int bh, int def_h) {
    if (s->overflow_hidden && (s->clip_x || def_h >= 0 || s->max_h.u == U_PX)) {
        /* sideways always (carousels: a row of slides with only one shown); downwards when the height is set */
        int yclip = s->clip_y && (def_h >= 0 || s->max_h.u == U_PX);
        int x0 = s->clip_x ? bx : -1000000, x1 = s->clip_x ? bx + bw : 1000000;
        int y0 = yclip ? y : -1000000, y1 = yclip ? y + bh : 100000000;
        for (int i = start; i < c->l->n; i++) {
            Item *it = &c->l->items[i];
            if (i == box) continue;
            if (it->clipped) {
                if (it->clip[0] < x0) it->clip[0] = x0;
                if (it->clip[1] < y0) it->clip[1] = y0;
                if (it->clip[2] > x1) it->clip[2] = x1;
                if (it->clip[3] > y1) it->clip[3] = y1;
            } else { it->clipped = 1; it->clip[0] = x0; it->clip[1] = y0; it->clip[2] = x1; it->clip[3] = y1; }
        }
    }
}

/* position: relative / sticky and transform: translate() move the box's items; a z-index lifts them */
static void block_shift(Ctx *c, const Style *s, int start, int cw, int bw, int bh) {
    if (s->position == POS_RELATIVE || s->position == POS_STICKY) {
        int dx = 0, dy = 0;
        if (s->inset[3].u != U_AUTO) dx = resolve(s->inset[3], cw, 0);
        else if (s->inset[1].u != U_AUTO) dx = -resolve(s->inset[1], cw, 0);
        if (s->position == POS_RELATIVE) {
            if (s->inset[0].u == U_PX) dy = resolve(s->inset[0], -1, 0);
            else if (s->inset[2].u == U_PX) dy = -resolve(s->inset[2], -1, 0);
        }
        if (dx || dy) translate(c, start, c->l->n, dx, dy);
    }
    if (s->has_transform) {
        int dx = resolve(s->tx, bw, 0), dy = resolve(s->ty, bh, 0);
        if (dx || dy) translate(c, start, c->l->n, dx, dy);
    }
    if ((s->position == POS_RELATIVE || s->position == POS_STICKY) && !s->z_auto) lift_items(c, start, c->l->n, z_layer(s));
}

static int layout_block(Ctx *c, Node *n, int x, int y, int cw, int force_w) {
    const Style *s = n->style;
    int force_h = c->force_h;
    c->force_h = -1;
    if (++c->depth > 300) { c->depth--; c->last_box = -1; return 0; }
    int ml = margin_px(s, 3, cw), mr = margin_px(s, 1, cw);
    int bl = s->border_w[3], br = s->border_w[1], bt = s->border_w[0], bb = s->border_w[2];
    int pl = resolve(s->padding[3], cw, 0), pr = resolve(s->padding[1], cw, 0);
    int pt = resolve(s->padding[0], cw, 0), pb = resolve(s->padding[2], cw, 0);
    int is_table = s->display == D_TABLE || s->display == D_INLINE_TABLE;
    int replaced = is_replaced(n);
    int bw = block_width(c, n, cw, force_w, replaced, is_table, ml, mr, bl + br + pl + pr);
    int bx = block_x(n, x, cw, bw, ml, mr, force_w, is_table);
    n->y = y;
    int start = c->l->n;
    int box = block_box_item(c, n, bx, y, bw);
    Node *saved_link = c->link, *saved_owner = c->owner;
    if ((n->tag == T_A && node_attr(n, "href")) || n->tag == T_BUTTON) c->link = n;   /* clicks go to it */
    c->owner = n;
    int cx = bx + bl + pl, cy = y + bt + pt, cwid = bw - bl - br - pl - pr;
    int def_h = block_def_h(n, force_h, bw, cwid, bt + bb + pt + pb, replaced);
    /* a positioned box is the containing block of the absolutely positioned boxes inside */
    AbsList own_abs = {0}, *saved_abs = c->abs;
    int is_cb = s->position != POS_STATIC || n->tag == T_HTML || s->has_transform;
    if (is_cb) c->abs = &own_abs;
    /* a new block formatting context keeps its floats inside */
    int new_bfc = s->overflow_hidden || s->floating || s->display == D_INLINE_BLOCK || s->display == D_TABLE_CELL ||
                  s->display == D_FLEX || s->display == D_GRID || is_table || n->tag == T_HTML || n->tag == T_BODY;
    Floats *saved_fl = c->fl;
    Floats *own = 0;
    if (new_bfc) {
        own = calloc(1, sizeof(Floats));
        if (own) c->fl = own;
    }
    int ch = replaced ? layout_replaced(c, n, cw, force_w, cwid, cx, cy) : block_content(c, n, cx, cy, cwid, def_h, is_table, own);
    if (own) { c->fl = saved_fl; free(own); }
    if (def_h >= 0) ch = def_h;
    else if (def_h < -1 && ch < -2 - def_h) ch = -2 - def_h;
    if (s->max_h.u == U_PX) { int m = resolve(s->max_h, -1, 0); if (ch > m) ch = m; }
    int bh = bt + pt + ch + pb + bb;
    if (box >= 0) c->l->items[box].h = bh;
    if (is_cb) {
        c->abs = saved_abs;
        if (own_abs.n && n->tag == T_HTML) layout_abs(c, &own_abs, 0, 0, c->view_w, c->view_h);   /* the first screen */
        else if (own_abs.n) layout_abs(c, &own_abs, bx + bl, y + bt, bw - bl - br, bh - bt - bb);
    }
    block_clip(c, s, start, box, bx, y, bw, bh, def_h);
    block_shift(c, s, start, cw, bw, bh);
    if (s->transparent || (s->sr_only && !out_of_flow(n))) {
        /* opacity: 0 and the like: keeps its place, shows nothing */
        c->l->n = start;
        box = -1;
    }
    n->lx = bx;                     /* for scripts: getBoundingClientRect, offsetWidth, ... */
    n->lw = bw;
    n->lh = bh;
    c->link = saved_link;
    c->owner = saved_owner;
    c->last_box = box;
    c->depth--;
    return bh;
}

/* children of a block container: blocks one below the other, inline content in lines */
static int layout_flow(Ctx *c, Node *n, int x, int y, int w) {
    int cy = y;
    int pm = 0;                     /* bottom margin still pending (collapses with the next top margin) */
    Node *k = n->first;
    while (k) {
        if (is_inline_level(k)) {
            Node *first = k;
            while (k && is_inline_level(k)) k = k->next;
            if (run_is_empty(first, k)) {
                /* only white space and floats: the floats still need a place */
                for (Node *q = first; q != k; q = q->next) {
                    if (q->type == N_ELEMENT && q->style && q->style->floating && q->style->display != D_NONE) place_float(c, q, cy + pm, x, x + w);
                    else if (q->type == N_ELEMENT && q->style && q->style->display != D_NONE && out_of_flow(q)) abs_add(c, q, x, cy + pm);
                }
                continue;
            }
            cy += pm;
            pm = 0;
            cy += layout_inline(c, n, first, k, x, cy, w);
            continue;
        }
        const Style *s = k->style;
        if (s->display == D_TABLE_COLUMN) { k = k->next; continue; }
        if (s->display == D_CONTENTS) {
            cy += pm; pm = 0;
            cy += layout_flow(c, k, x, cy, w);
            k = k->next;
            continue;
        }
        int mt = margin_px(s, 0, w), mb = margin_px(s, 2, w);
        int gap = (pm >= 0 && mt >= 0) ? (pm > mt ? pm : mt) : (pm < 0 && mt < 0) ? (pm < mt ? pm : mt) : pm + mt;
        if (s->clear) {
            int fb = float_clear(c->fl, s->clear);
            if (fb != INT_MIN && fb > cy + gap) { cy = fb; gap = 0; }
        }
        int top = cy + gap;
        int start_n = c->l->n;
        int h = layout_block(c, k, x, top, w, -1);
        int empty = h == 0 && c->l->n == start_n;
        if (empty) {
            /* an empty block: its margins collapse into one */
            int m = mt > mb ? mt : mb;
            pm = pm > m ? pm : m;
        } else {
            cy = top + h;
            pm = mb;
        }
        k = k->next;
    }
    if (pm > 0) cy += pm;
    return cy - y;
}

static void reset_memo(Node *n) {
    for (Node *c = n->first; c; c = c->next) {
        c->min_w = -1;
        c->max_w = -1;
        c->flags &= ~(NF_CHECKED_BLOCK | NF_HAS_BLOCK);
        if (c->first) reset_memo(c);
    }
}

void layout_free(Layout *l) {
    free(l->items);
    l->items = 0;
    l->n = l->cap = 0;
    arena_free(&l->text);
}

void layout_document(Document *d, Layout *l, int view_w, int view_h) {
    layout_free(l);
    memset(l, 0, sizeof(*l));
    Ctx c;
    memset(&c, 0, sizeof(c));
    c.l = l;
    c.d = d;
    c.view_w = view_w;
    c.view_h = view_h;
    c.last_box = -1;
    c.force_h = -1;
    AbsList fixed = {0};
    c.fixed = &fixed;
    Floats fl;
    memset(&fl, 0, sizeof(fl));
    c.fl = &fl;
    reset_memo(d->root);
    /* the page background: from <html>, else from <body> */
    l->page_bg = C_RGB(255, 255, 255);
    Node *html = d->html;
    if (html && html->style && (html->style->bg >> 24)) { l->page_bg = html->style->bg | 0xFF000000u; c.bg_owner = html; }
    else if (d->body && d->body->style && (d->body->style->bg >> 24)) { l->page_bg = d->body->style->bg | 0xFF000000u; c.bg_owner = d->body; }
    int h;
    if (html && html->style) {
        int mt = margin_px(html->style, 0, view_w);
        h = mt + layout_block(&c, html, 0, mt, view_w, -1) + margin_px(html->style, 2, view_w);
    } else h = layout_flow(&c, d->root, 0, 0, view_w);
    int fb = float_clear(&fl, 3);
    if (fb > h) h = fb;
    /* fixed boxes: placed against the first screen; they scroll with the page */
    if (fixed.n) layout_abs(&c, &fixed, 0, 0, view_w, view_h);
    /* paint order: stable sort by layer (block backgrounds, flow, positioned by z-index) */
    if (l->n) {
        int count[257] = {0};
        for (int i = 0; i < l->n; i++) count[l->items[i].layer + 1]++;
        for (int k = 1; k < 257; k++) count[k] += count[k - 1];
        Item *sorted = malloc(sizeof(Item) * l->n);
        if (sorted) {
            for (int i = 0; i < l->n; i++) sorted[count[l->items[i].layer]++] = l->items[i];
            free(l->items);
            l->items = sorted;
            l->cap = l->n;
        }
    }
    /* the real height: the lowest item */
    int maxy = h;
    for (int i = 0; i < l->n; i++) {
        Item *it = &l->items[i];
        int b = it->clipped ? (it->clip[3] < it->y + it->h ? it->clip[3] : it->y + it->h) : it->y + it->h;
        if (b > maxy) maxy = b;
    }
    l->height = maxy;
    l->width = view_w;
}
