/* PowerBird -- the Designer: ideas for the look of a slide.

   It looks at what is on the slide (title, subtitle, points, pictures) and
   builds finished slides from it: cards, steps, a big picture with a text
   band, a gallery, a coloured side panel ... Only ideas that fit the content
   are offered. Every idea keeps all of the content; it only arranges it and
   adds decoration (role R_DECO, replaced by the next idea). All colours are
   colours of the design (C_TH), so the ideas follow when the design changes.
   Objects the Designer does not know (own shapes, lines, text boxes) stay as
   they are, on top. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "powerbird.h"

#define MAXP 48
typedef struct {
    const Obj *title, *sub, *body;      /* where the texts came from (font, animation) */
    char *para[MAXP];                   /* the points of the list, one by one */
    int npara, longest, chars;
    const Obj *pic[12];
    int npic;
    const Obj *other[MAX_OBJS];
    int nother;
} Content;

static int utf8_len(const char *t) { int n = 0; for (; *t; t++) n += ((unsigned char)*t & 0xC0) != 0x80; return n; }
static int has_text(const Obj *o) { return o && o->text && o->text[0]; }

static void add_para(Content *c, const char *t, int n) {
    char *p;
    int len;
    while (n > 0 && (*t == ' ' || *t == '\t')) { t++; n--; }
    while (n > 0 && (t[n - 1] == ' ' || t[n - 1] == '\r' || t[n - 1] == '\t')) n--;
    if (n <= 0 || c->npara >= MAXP || !(p = malloc(n + 1))) return;
    memcpy(p, t, n);
    p[n] = 0;
    c->para[c->npara++] = p;
    len = utf8_len(p);
    c->chars += len;
    if (len > c->longest) c->longest = len;
}

static void read_content(const Slide *s, Content *c) {
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < s->n; i++) {
        const Obj *o = &s->o[i];
        if (o->role == R_DECO) continue;                         /* the old decoration goes */
        if (o->type == O_IMAGE) { if (c->npic < 12) c->pic[c->npic++] = o; else c->other[c->nother++] = o; continue; }
        if (o->role == R_TITLE && !c->title) { c->title = o; continue; }
        if (o->role == R_SUBTITLE && !c->sub) { c->sub = o; continue; }
        if (o->role == R_BODY || o->role == R_ITEM) {
            const char *t = o->text, *e;
            if (!c->body) c->body = o;
            for (;;) {
                e = strchr(t, '\n');
                add_para(c, t, e ? (int)(e - t) : (int)strlen(t));
                if (!e) break;
                t = e + 1;
            }
            continue;
        }
        c->other[c->nother++] = o;
    }
}

static void free_content(Content *c) { for (int i = 0; i < c->npara; i++) free(c->para[i]); }

int designer_has_content(const Slide *s) {
    Content c;
    int r;
    read_content(s, &c);
    r = has_text(c.title) || has_text(c.sub) || c.npara || c.npic;
    free_content(&c);
    return r;
}

/* --- Measuring text: which size fits into a box ---------------------------------
   Text is measured once at size 40 and scaled; that is close enough and needs
   no extra font sizes (Colibri keeps only a limited number of them). */
static int family_of(const Obj *src, int title) {
    if (src && src->font >= 0 && src->font < family_count) return src->font;
    return title ? themes[theme].title_font : themes[theme].body_font;
}

static int text_height(const char *text, int fam, int bold, int bullets, int w, int size) {
    int ref = 40, f = pb_font(fam, bold, ref), fh = c_font_height(f) * size / ref, lh = fh + fh / 6;
    int avail = w - 20 - (bullets ? fh * 9 / 10 : 0), total = 0, first = 1;
    const char *t = text;
    char buf[1024];
    if (avail < 20) avail = 20;
    for (;;) {
        const char *e = strchr(t, '\n');
        int n = e ? (int)(e - t) : (int)strlen(t), wref, wid, lines;
        if (n > 1023) n = 1023;
        memcpy(buf, t, n);
        buf[n] = 0;
        wref = c_text_width(buf, f);
        wid = (int)((long)wref * size / ref * 106 / 100);       /* a little room for where the lines break */
        lines = wid <= 0 ? 1 : (wid + avail - 1) / avail;
        total += lines * lh + (!first && bullets ? lh / 3 : 0);
        first = 0;
        if (!e) break;
        t = e + 1;
    }
    return total + 20;
}

static const int sizes[] = {96, 88, 80, 72, 66, 60, 54, 48, 44, 40, 36, 32, 30, 28, 26, 24, 22, 20, 18, 16, 15, 14, 13, 12};

static int fit_size(const char *text, int fam, int bold, int bullets, int w, int h, int max, int min) {
    if (!text || !text[0]) return max;
    for (unsigned k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
        if (sizes[k] > max) continue;
        if (sizes[k] < min) break;
        if (text_height(text, fam, bold, bullets, w, sizes[k]) <= h) return sizes[k];
    }
    return min;
}

/* --- Building a slide ------------------------------------------------------------ */
static Slide *out;
static const Content *C;
#define ACC C_TH(TC_ACCENT)
#define ACC2 C_TH(TC_ACCENT2)
#define ON C_TH(TC_ON_ACCENT)
#define WHITE C_RGB(255, 255, 255)

static void take_anim(Obj *o, const Obj *src) {
    if (!src) return;
    o->anim = src->anim;
    o->anim_order = src->anim_order;
    o->anim_start = src->anim_start;
}

static Obj *put_text(const Obj *src, int role, const char *text, int x, int y, int w, int h,
                     int size, int bold, int align, int valign, CColor color, int bullets) {
    Obj *o = obj_add(out, O_TEXT);
    if (!o) return 0;
    obj_set_text(o, text ? text : "");
    if (src) { o->font = src->font; o->underline = src->underline; take_anim(o, src); }
    o->role = role;
    o->x = x; o->y = y; o->w = w; o->h = h;
    o->size = size; o->bold = bold; o->align = align; o->valign = valign;
    o->color = color; o->bullets = bullets;
    if (src && text && src->text && !strcmp(text, src->text)) runs_take(o, src);   /* marked parts keep their look */
    return o;
}

static Obj *deco(int shape, int x, int y, int w, int h, CColor fill) {
    Obj *o = obj_add(out, O_SHAPE);
    if (!o) return 0;
    o->shape = shape;
    o->role = R_DECO;
    o->x = x; o->y = y; o->w = w; o->h = h;
    o->fill = fill;
    o->line = C_NONE;
    o->line_w = 0;
    return o;
}

static Obj *deco_ring(int x, int y, int w, int h, CColor line, int lw) {
    Obj *o = deco(SH_ELLIPSE, x, y, w, h, C_NONE);
    if (o) { o->line = line; o->line_w = lw; }
    return o;
}

static Obj *deco_line(int x0, int y0, int x1, int y1, CColor c, int lw) {
    Obj *o = deco(SH_LINE, x0, y0, x1 - x0, y1 - y0, C_NONE);
    if (o) { o->line = c; o->line_w = lw; }
    return o;
}

/* a numbered circle (decoration with text) */
static void badge(int x, int y, int d, int number, CColor fill, CColor color) {
    Obj *o = deco(SH_ELLIPSE, x, y, d, d, fill);
    char t[8];
    if (!o) return;
    snprintf(t, sizeof(t), "%d", number);
    obj_set_text(o, t);
    o->size = d * 2 / 5;
    o->bold = 1;
    o->align = A_CENTER;
    o->valign = V_MIDDLE;
    o->color = color;
}

static void put_pic(const Obj *src, int x, int y, int w, int h) {
    Obj *o = obj_add(out, O_IMAGE);
    if (!o) return;
    obj_free(o);
    obj_copy(o, src);
    o->x = x; o->y = y; o->w = w; o->h = h;
    o->fit = 1;
    o->role = R_NONE;
    o->sel = 0;
}

/* all pictures in a box, with gaps between them */
static void place_pics(int x, int y, int w, int h, int gap) {
    int n = C->npic;
    if (n <= 0) return;
    if (n == 1) { put_pic(C->pic[0], x, y, w, h); return; }
    if (n == 2) {
        if (w >= h) { int a = (w - gap) / 2; put_pic(C->pic[0], x, y, a, h); put_pic(C->pic[1], x + a + gap, y, w - a - gap, h); }
        else { int a = (h - gap) / 2; put_pic(C->pic[0], x, y, w, a); put_pic(C->pic[1], x, y + a + gap, w, h - a - gap); }
        return;
    }
    if (n == 3) {
        if (w >= h) {                       /* one big one, two small ones beside it */
            int a = (w - gap) * 3 / 5, b = (h - gap) / 2;
            put_pic(C->pic[0], x, y, a, h);
            put_pic(C->pic[1], x + a + gap, y, w - a - gap, b);
            put_pic(C->pic[2], x + a + gap, y + b + gap, w - a - gap, h - b - gap);
        } else {
            int a = (h - gap) * 3 / 5, b = (w - gap) / 2;
            put_pic(C->pic[0], x, y, w, a);
            put_pic(C->pic[1], x, y + a + gap, b, h - a - gap);
            put_pic(C->pic[2], x + b + gap, y + a + gap, w - b - gap, h - a - gap);
        }
        return;
    }
    {
        int cols = n <= 4 ? 2 : n <= 9 ? 3 : 4, rows = (n + cols - 1) / cols;
        int cw = (w - (cols - 1) * gap) / cols, ch = (h - (rows - 1) * gap) / rows;
        for (int i = 0; i < n; i++)
            put_pic(C->pic[i], x + (i % cols) * (cw + gap), y + (i / cols) * (ch + gap), cw, ch);
    }
}

/* the points as one text ("first\nsecond\n...") */
static char *joined(int from, int to) {
    size_t n = 1;
    char *t;
    for (int i = from; i < to; i++) n += strlen(C->para[i]) + 1;
    if (!(t = malloc(n))) return 0;
    t[0] = 0;
    for (int i = from; i < to; i++) { strcat(t, C->para[i]); if (i + 1 < to) strcat(t, "\n"); }
    return t;
}

static int bullets_wanted(void) { return C->body ? (C->body->bullets || C->npara > 1) : C->npara > 1; }

/* the title in a box */
static void title_box(int x, int y, int w, int h, int align, int valign, CColor color, int max, int min) {
    int size;
    if (!C->title) return;
    size = fit_size(C->title->text, family_of(C->title, 1), 1, 0, w, h, max, min);
    if (!has_text(C->title)) size = max < 44 ? max : 44;
    put_text(C->title, R_TITLE, C->title->text, x, y, w, h, size, 1, align, valign, color, 0);
}

/* subtitle (optional) and the points in a box, one below the other */
static void text_box(int x, int y, int w, int h, int align, int valign, CColor color, int max, int min, int with_sub) {
    int sub = with_sub && C->sub, sh = 0, bul = bullets_wanted();
    char *body = joined(0, C->npara);
    if (sub) {
        int size = fit_size(C->sub->text, family_of(C->sub, 0), 0, 0, w, (C->npara ? h / 3 : h), max + 4, min);
        sh = (C->npara || C->body) ? text_height(has_text(C->sub) ? C->sub->text : "X", family_of(C->sub, 0), 0, 0, w, size) : h;
        if (sh > h) sh = h;
        put_text(C->sub, R_SUBTITLE, C->sub->text, x, y, w, sh, size, 0, align, (C->npara || C->body) ? V_TOP : valign, color, 0);
    }
    if (C->npara || C->body) {
        int by = y + sh, bh = h - sh;
        int size = fit_size(body, family_of(C->body, 0), 0, bul, w, bh, max, min);
        if (bh < 40) bh = 40;
        put_text(C->body, R_BODY, body ? body : "", x, by, w, bh, size, 0, align, sub ? V_TOP : valign, color, bul);
    }
    free(body);
}

static int has_words(void) { return (C->sub && has_text(C->sub)) || C->npara > 0 || C->body; }

/* --- The ideas ---------------------------------------------------------------------- */
static void idea_classic(void) {
    title_box(60, 30, 840, 92, A_LEFT, V_MIDDLE, C_AUTO, 44, 24);
    deco(SH_ROUND, 62, 126, 84, 6, ACC);
    if (C->npic && has_words()) { text_box(60, 154, 420, 350, A_LEFT, V_TOP, C_AUTO, 26, 12, 1); place_pics(510, 154, 390, 340, 12); }
    else if (C->npic) place_pics(60, 154, 840, 340, 14);
    else text_box(60, 154, 840, 350, A_LEFT, V_TOP, C_AUTO, 28, 12, 1);
}

static void idea_side_panel(void) {
    deco(SH_RECT, 0, 0, 340, 540, ACC);
    deco(SH_RECT, 340, 0, 8, 540, ACC2);
    title_box(44, 60, 262, 300, A_LEFT, V_BOTTOM, ON, 48, 20);
    deco(SH_ROUND, 46, 374, 60, 5, ON);
    if (C->sub) {
        int size = fit_size(C->sub->text, family_of(C->sub, 0), 0, 0, 262, 120, 24, 12);
        put_text(C->sub, R_SUBTITLE, C->sub->text, 44, 392, 262, 120, size, 0, A_LEFT, V_TOP, ON, 0);
    }
    if (C->npic && (C->npara || C->body)) { text_box(392, 50, 520, 210, A_LEFT, V_TOP, C_AUTO, 24, 12, 0); place_pics(392, 278, 520, 214, 12); }
    else if (C->npic) place_pics(348, 0, 612, 540, 6);
    else text_box(392, 60, 520, 420, A_LEFT, V_MIDDLE, C_AUTO, 28, 12, 0);
}

static void idea_banner(void) {
    deco(SH_RECT, 0, 0, 960, 162, ACC);
    deco(SH_RECT, 0, 162, 960, 6, ACC2);
    title_box(60, 22, 840, 118, A_LEFT, V_MIDDLE, ON, 48, 22);
    if (C->npic && has_words()) { text_box(60, 200, 420, 310, A_LEFT, V_TOP, C_AUTO, 24, 12, 1); place_pics(510, 200, 390, 300, 12); }
    else if (C->npic) place_pics(60, 200, 840, 300, 14);
    else text_box(60, 200, 840, 310, A_LEFT, V_TOP, C_AUTO, 28, 12, 1);
}

static void picture_half(int pic_left) {
    int tx = pic_left ? 524 : 60;
    place_pics(pic_left ? 0 : 480, 0, 480, 540, 6);
    title_box(tx, 50, 380, 236, A_LEFT, V_BOTTOM, C_AUTO, 48, 22);
    deco(SH_ROUND, tx + 2, 298, 70, 6, ACC);
    text_box(tx, 318, 390, 196, A_LEFT, V_TOP, C_AUTO, 24, 11, 1);
}
static void idea_pic_right(void) { picture_half(0); }
static void idea_pic_left(void) { picture_half(1); }

static void idea_full_picture(void) {
    place_pics(0, 0, 960, 540, 4);
    deco(SH_RECT, 0, 336, 960, 204, C_RGBA(0, 0, 0, 150));
    deco(SH_RECT, 60, 356, 70, 5, ACC);
    title_box(60, 366, 840, 80, A_LEFT, V_MIDDLE, WHITE, 44, 20);
    text_box(60, 446, 840, 84, A_LEFT, V_TOP, WHITE, 22, 11, 1);
}

static void idea_framed(void) {
    Pic *p = pic_get(C->pic[0]->image);
    int pw = p && !p->failed ? p->w : 16, ph = p && !p->failed ? p->h : 9;
    int words = has_words(), bx = 110, by = 112, bw = 740, bh = words ? 290 : 380, w, h, x, y;
    title_box(60, 22, 840, 76, A_CENTER, V_MIDDLE, C_AUTO, 40, 20);
    w = bw; h = w * ph / pw;
    if (h > bh) { h = bh; w = h * pw / ph; }
    x = bx + (bw - w) / 2; y = by + (bh - h) / 2;
    deco(SH_RECT, x - 2, y + 4, w + 20, h + 20, C_RGBA(0, 0, 0, 70));       /* shadow */
    deco(SH_RECT, x - 10, y - 10, w + 20, h + 20, WHITE);                   /* frame */
    put_pic(C->pic[0], x, y, w, h);
    if (words) text_box(110, y + h + 24, 740, 520 - (y + h + 24), A_CENTER, V_TOP, C_AUTO, 22, 11, 1);
}

static void idea_cards(void) {
    int n = C->npara, cols = n <= 4 ? n : 3, rows = n <= 4 ? 1 : 2, gap = 22, size = 40;
    int ax = 60, ay = rows == 1 ? 168 : 146, aw = 840, ah = rows == 1 ? 310 : 362;
    int cw = (aw - (cols - 1) * gap) / cols, ch = (ah - (rows - 1) * gap) / rows, fam = family_of(C->body, 0);
    title_box(60, 28, 840, 92, A_CENTER, V_MIDDLE, C_AUTO, 44, 22);
    for (int k = 0; k < n; k++) {
        int s = fit_size(C->para[k], fam, 0, 0, cw - 16, ch - 70, 26, 11);
        if (s < size) size = s;
    }
    for (int k = 0; k < n; k++) {
        int cx = ax + (k % cols) * (cw + gap), cy = ay + (k / cols) * (ch + gap);
        deco(SH_ROUND, cx, cy, cw, ch, C_THA(TC_ACCENT, 2));
        badge(cx + 16, cy + 16, 38, k + 1, k % 2 ? ACC2 : ACC, ON);
        put_text(C->body, R_ITEM, C->para[k], cx + 8, cy + 62, cw - 16, ch - 70, size, 0, A_LEFT, V_TOP, C_AUTO, 0);
    }
}

static void idea_steps(void) {
    int n = C->npara, fam = family_of(C->body, 0), size = 40, cw = 840 / n - 16;
    title_box(60, 28, 840, 92, A_LEFT, V_MIDDLE, C_AUTO, 44, 22);
    deco(SH_ROUND, 62, 124, 84, 6, ACC);
    deco_line(60 + 840 / (2 * n), 248, 900 - 840 / (2 * n), 248, C_THA(TC_ACCENT, 8), 4);
    for (int k = 0; k < n; k++) {
        int s = fit_size(C->para[k], fam, 0, 0, cw, 200, 24, 11);
        if (s < size) size = s;
    }
    for (int k = 0; k < n; k++) {
        int cx = 60 + 840 * (2 * k + 1) / (2 * n);
        badge(cx - 38, 210, 76, k + 1, k == n - 1 ? ACC2 : ACC, ON);
        put_text(C->body, R_ITEM, C->para[k], cx - cw / 2, 304, cw, 210, size, 0, A_CENTER, V_TOP, C_AUTO, 0);
    }
}

static void idea_two_columns(void) {
    int half = (C->npara + 1) / 2, fam = family_of(C->body, 0), s1, s2;
    char *a = joined(0, half), *b = joined(half, C->npara);
    title_box(60, 30, 840, 92, A_LEFT, V_MIDDLE, C_AUTO, 44, 24);
    deco(SH_ROUND, 62, 126, 84, 6, ACC);
    s1 = fit_size(a, fam, 0, 1, 400, 350, 26, 11);
    s2 = fit_size(b, fam, 0, 1, 400, 350, 26, 11);
    put_text(C->body, R_BODY, a, 60, 154, 400, 350, s1 < s2 ? s1 : s2, 0, A_LEFT, V_TOP, C_AUTO, 1);
    put_text(C->body, R_BODY, b, 500, 154, 400, 350, s1 < s2 ? s1 : s2, 0, A_LEFT, V_TOP, C_AUTO, 1);
    deco_line(480, 164, 480, 484, C_THA(TC_TEXT, 3), 2);
    free(a);
    free(b);
}

static void idea_statement(void) {
    deco_ring(-150, -190, 460, 460, C_THA(TC_ACCENT, 6), 12);
    deco(SH_ELLIPSE, 820, 390, 200, 200, C_THA(TC_ACCENT2, 5));
    title_box(100, 120, 760, 230, A_CENTER, V_MIDDLE, C_AUTO, 80, 32);
    deco(SH_ROUND, 440, 366, 80, 6, ACC);
    text_box(140, 390, 680, 110, A_CENTER, V_TOP, C_AUTO, 26, 13, 1);
}

static void idea_spotlight(void) {
    deco(SH_ELLIPSE, 560, -70, 560, 560, ACC);
    deco(SH_ELLIPSE, 500, 370, 150, 150, C_THA(TC_ACCENT2, 12));
    title_box(60, 110, 500, 230, A_LEFT, V_BOTTOM, C_AUTO, 60, 26);
    text_box(60, 352, 440, 150, A_LEFT, V_TOP, C_AUTO, 24, 12, 1);
}

static void idea_bottom_band(void) {
    deco(SH_RECT, 0, 300, 960, 240, ACC);
    deco(SH_RECT, 0, 300, 960, 6, ACC2);
    deco_ring(700, -120, 380, 380, C_THA(TC_ACCENT, 5), 10);
    title_box(60, 318, 840, 104, A_LEFT, V_MIDDLE, ON, 48, 22);
    text_box(60, 422, 840, 100, A_LEFT, V_TOP, ON, 22, 11, 1);
}

static void idea_gallery(void) {
    int y = 108;
    title_box(60, 22, 840, 74, A_CENTER, V_MIDDLE, C_AUTO, 40, 20);
    if (C->sub) {
        int size = fit_size(C->sub->text, family_of(C->sub, 0), 0, 0, 840, 40, 20, 12);
        put_text(C->sub, R_SUBTITLE, C->sub->text, 60, 94, 840, 40, size, 0, A_CENTER, V_TOP, C_AUTO, 0);
        y = 140;
    }
    place_pics(60, y, 840, 510 - y, 14);
}

static void idea_title_center(void) {
    title_box(80, 130, 800, 186, A_CENTER, V_BOTTOM, C_AUTO, 64, 28);
    deco(SH_ROUND, 440, 330, 80, 6, ACC);
    text_box(140, 352, 680, 110, A_CENTER, V_TOP, C_AUTO, 28, 13, 1);
    deco(SH_RECT, 0, 520, 960, 20, C_THA(TC_ACCENT, 4));
}

static void idea_title_left(void) {
    deco(SH_ELLIPSE, 690, 250, 360, 360, C_THA(TC_ACCENT2, 3));
    deco_ring(760, -80, 260, 260, C_THA(TC_ACCENT, 7), 8);
    deco(SH_RECT, 60, 150, 10, 250, ACC);
    title_box(96, 130, 700, 180, A_LEFT, V_BOTTOM, C_AUTO, 64, 28);
    text_box(96, 318, 640, 100, A_LEFT, V_TOP, C_AUTO, 28, 13, 1);
}

/* --- The user's own objects (shapes, lines, text boxes) --------------------------------
   They move together, as one group, into the biggest free place of the new
   slide - smaller if needed, never over text or pictures. */
#define CELL 12
#define GW (SLIDE_W / CELL)
#define GH (SLIDE_H / CELL)
static unsigned char busy[GH][GW];

static void mark(int x, int y, int w, int h) {
    int x0 = (x - 14) / CELL, y0 = (y - 14) / CELL, x1 = (x + w + 14 + CELL - 1) / CELL, y1 = (y + h + 14 + CELL - 1) / CELL;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > GW) x1 = GW;
    if (y1 > GH) y1 = GH;
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) busy[j][i] = 1;
}

/* the part of a text box that the text really uses */
static void mark_text(const Obj *o) {
    int fam = family_of(o, o->role == R_TITLE), used, y = o->y;
    if (!o->text || !o->text[0]) { if (o->role != R_DECO) mark(o->x, o->y, o->w, o->h); return; }
    used = text_height(o->text, fam, o->bold, o->bullets, o->w, o->size);
    if (used > o->h) used = o->h;
    if (o->valign == V_MIDDLE) y += (o->h - used) / 2;
    else if (o->valign == V_BOTTOM) y += o->h - used;
    mark(o->x, y, o->w, used);
}

static int place_others(Slide *s, const Content *c) {
    static int sum[GH + 1][GW + 1];
    int bx0 = 1 << 30, by0 = 1 << 30, bx1 = -(1 << 30), by1 = -(1 << 30), best_d = -1, px = 0, py = 0;
    float sc;
    if (!c->nother) return 1;
    for (int i = 0; i < c->nother; i++) {
        const Obj *o = c->other[i];
        int x0 = o->w < 0 ? o->x + o->w : o->x, y0 = o->h < 0 ? o->y + o->h : o->y;
        if (x0 < bx0) bx0 = x0;
        if (y0 < by0) by0 = y0;
        if (x0 + abs(o->w) > bx1) bx1 = x0 + abs(o->w);
        if (y0 + abs(o->h) > by1) by1 = y0 + abs(o->h);
    }
    if (bx1 - bx0 < 1) bx1 = bx0 + 1;
    if (by1 - by0 < 1) by1 = by0 + 1;
    memset(busy, 0, sizeof(busy));
    for (int i = 0; i < s->n; i++) {
        const Obj *o = &s->o[i];
        if (o->type == O_IMAGE || (o->role == R_DECO && o->shape == SH_ROUND && o->h >= 40)) mark(o->x, o->y, o->w, o->h);   /* pictures and cards */
        else if (o->type == O_TEXT || (o->role == R_DECO && o->text && o->text[0])) mark_text(o);
    }
    for (int j = 0; j < GH; j++) { busy[j][0] = busy[j][1] = busy[j][GW - 1] = busy[j][GW - 2] = 1; }
    for (int i = 0; i < GW; i++) { busy[0][i] = busy[1][i] = busy[GH - 1][i] = busy[GH - 2][i] = 1; }
    for (int j = 0; j < GH; j++)
        for (int i = 0; i < GW; i++) sum[j + 1][i + 1] = busy[j][i] + sum[j][i + 1] + sum[j + 1][i] - sum[j][i];
    for (sc = 1.0f; sc >= 0.34f; sc -= 0.06f) {
        int cw = (int)((bx1 - bx0) * sc + CELL - 1) / CELL, ch = (int)((by1 - by0) * sc + CELL - 1) / CELL;
        int ox = bx0 + (int)((bx1 - bx0) * (1 - sc) / 2), oy = by0 + (int)((by1 - by0) * (1 - sc) / 2);
        if (cw > GW || ch > GH) continue;
        for (int j = 0; j + ch <= GH; j++)
            for (int i = 0; i + cw <= GW; i++) {
                int d;
                if (sum[j + ch][i + cw] - sum[j][i + cw] - sum[j + ch][i] + sum[j][i]) continue;
                d = abs(i * CELL - ox) + abs(j * CELL - oy);           /* close to where they were */
                if (best_d < 0 || d < best_d) { best_d = d; px = i * CELL; py = j * CELL; }
            }
        if (best_d >= 0) break;
    }
    if (best_d < 0) return 0;
    {   /* the group fills its cells from the middle */
        int cw = (int)((bx1 - bx0) * sc), ch = (int)((by1 - by0) * sc);
        int gw = ((cw + CELL - 1) / CELL) * CELL, gh = ((ch + CELL - 1) / CELL) * CELL;
        px += (gw - cw) / 2; py += (gh - ch) / 2;
    }
    for (int i = 0; i < c->nother; i++) {
        Obj *o = obj_add(s, O_TEXT);
        if (!o) break;
        obj_free(o);
        obj_copy(o, c->other[i]);
        o->sel = 0;
        o->x = px + (int)((o->x - bx0) * sc);
        o->y = py + (int)((o->y - by0) * sc);
        o->w = (int)(o->w * sc);
        o->h = (int)(o->h * sc);
        if (sc < 0.999f) {
            if (o->size) { o->size = (int)(o->size * sc); if (o->size < 8) o->size = 8; }
            runs_scale(o, sc);
            if (o->line_w) { o->line_w = (int)(o->line_w * sc + 0.5f); if (o->line_w < 1) o->line_w = 1; }
        }
    }
    return 1;
}

/* --- Which ideas fit, best first ----------------------------------------------------- */
typedef struct { const char *name; void (*build)(void); } Idea;

static void build_idea(const Slide *src, const Content *c, const Idea *idea, Slide **res, int keep_place) {
    Slide *s = calloc(1, sizeof(Slide));
    if (!s) { *res = 0; return; }
    s->layout = src->layout;
    s->trans = src->trans;
    s->trans_ms = src->trans_ms;
    s->bg = src->bg;
    memcpy(s->notes, src->notes, NOTES_MAX);
    s->thumb_dirty = 1;
    out = s;
    C = c;
    idea->build();
    if (keep_place)                                       /* the rest stays as it was */
        for (int i = 0; i < c->nother; i++) {
            Obj *o = obj_add(s, O_TEXT);
            if (!o) break;
            obj_free(o);
            obj_copy(o, c->other[i]);
            o->sel = 0;
        }
    else if (!place_others(s, c)) { slide_free(s); *res = 0; return; }   /* no room: not a good idea */
    anim_renumber(s);
    *res = s;
}

int designer_ideas(const Slide *src, Slide **res, const char **names, int max) {
    Content c;
    Idea list[16];
    int n = 0, k = 0, title_text;
    read_content(src, &c);
    title_text = has_text(c.title);
    if (!(title_text || has_text(c.sub) || c.npara || c.npic)) { free_content(&c); return 0; }
#define ADD(nm, fn) (list[n].name = nm, list[n].build = fn, n++)
    if (c.npic) {
        ADD("Picture Right", idea_pic_right);
        ADD("Picture Left", idea_pic_left);
        if (c.npara <= 4 && c.chars <= 320) ADD("Full Picture", idea_full_picture);
        if (c.npic == 1 && c.npara <= 3) ADD("Framed", idea_framed);
        if (c.npic >= 2 && c.npara == 0) ADD("Gallery", idea_gallery);
        ADD("Side Panel", idea_side_panel);
        ADD("Banner", idea_banner);
        ADD("Classic", idea_classic);
    } else if (c.npara >= 2) {
        if (c.npara <= 6 && c.longest <= 140) ADD("Cards", idea_cards);
        if (c.npara <= 5 && c.longest <= 90) ADD("Steps", idea_steps);
        ADD("Side Panel", idea_side_panel);
        ADD("Banner", idea_banner);
        if (c.npara >= 6) ADD("Two Columns", idea_two_columns);
        ADD("Classic", idea_classic);
        if (c.npara <= 3 && c.chars <= 220) ADD("Bottom Band", idea_bottom_band);
    } else {
        if (c.sub || !c.body) ADD("Title Center", idea_title_center);
        if (title_text) ADD("Big Statement", idea_statement);
        if (title_text) ADD("Spotlight", idea_spotlight);
        ADD("Title Left", idea_title_left);
        ADD("Bottom Band", idea_bottom_band);
        ADD("Side Panel", idea_side_panel);
        ADD("Banner", idea_banner);
        if (c.body) ADD("Classic", idea_classic);
    }
#undef ADD
    for (int i = 0; i < n && k < max; i++) {
        build_idea(src, &c, &list[i], &res[k], 0);
        if (res[k]) names[k++] = list[i].name;
    }
    if (!k)                                               /* nothing has room: own objects stay where they are */
        for (int i = 0; i < n && k < max; i++) {
            build_idea(src, &c, &list[i], &res[k], 1);
            if (res[k]) names[k++] = list[i].name;
        }
    free_content(&c);
    return k;
}
