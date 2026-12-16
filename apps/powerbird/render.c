/* PowerBird -- designs, fonts, text layout and drawing a whole slide.
   The same code draws the slide in the editor, in the slide strip and in the
   slide show, only at different sizes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "powerbird.h"

/* --- Designs ----------------------------------------------------------------- */
enum { F_INTER, F_INTER_DISPLAY, F_SERIF, F_NUNITO, F_MONO, F_DEJAVU };

const Theme themes[] = {
    {"Colibri", C_RGB(255, 255, 255), C_RGB(244, 246, 250), C_RGB(20, 24, 36), C_RGB(52, 58, 72),
     C_RGB(10, 132, 255), C_RGB(255, 149, 0), C_RGB(255, 255, 255), F_INTER_DISPLAY, F_INTER, 0},
    {"Midnight", C_RGB(24, 30, 58), C_RGB(8, 10, 26), C_RGB(255, 255, 255), C_RGB(196, 204, 228),
     C_RGB(64, 200, 255), C_RGB(170, 120, 255), C_RGB(8, 20, 40), F_INTER_DISPLAY, F_INTER, 1},
    {"Sunset", C_RGB(255, 112, 98), C_RGB(255, 176, 104), C_RGB(255, 255, 255), C_RGB(255, 246, 238),
     C_RGB(120, 36, 82), C_RGB(255, 226, 120), C_RGB(255, 255, 255), F_NUNITO, F_NUNITO, 2},
    {"Paper", C_RGB(251, 247, 238), C_RGB(244, 237, 222), C_RGB(70, 40, 24), C_RGB(84, 64, 52),
     C_RGB(196, 52, 44), C_RGB(48, 100, 150), C_RGB(255, 255, 255), F_SERIF, F_SERIF, 3},
    {"Forest", C_RGB(26, 66, 50), C_RGB(12, 38, 30), C_RGB(236, 248, 226), C_RGB(196, 222, 200),
     C_RGB(166, 220, 80), C_RGB(250, 200, 90), C_RGB(16, 40, 26), F_NUNITO, F_NUNITO, 4},
    {"Ocean", C_RGB(0, 120, 210), C_RGB(0, 56, 140), C_RGB(255, 255, 255), C_RGB(220, 238, 255),
     C_RGB(120, 226, 255), C_RGB(255, 210, 90), C_RGB(0, 40, 90), F_INTER_DISPLAY, F_INTER, 5},
    {"Mono", C_RGB(18, 18, 18), C_RGB(30, 30, 30), C_RGB(250, 250, 250), C_RGB(200, 200, 200),
     C_RGB(255, 214, 10), C_RGB(255, 255, 255), C_RGB(18, 18, 18), F_MONO, F_MONO, 6},
};
const int theme_count = sizeof(themes) / sizeof(themes[0]);

/* --- Fonts ------------------------------------------------------------------- */
Family families[24] = {
    {"Inter", "Inter-Regular", "Inter-SemiBold"},
    {"Inter Display", "InterDisplay-SemiBold", "InterDisplay-Bold"},
    {"Source Serif", "SourceSerif4-Regular", "SourceSerif4-Bold"},
    {"Nunito", "Nunito-Regular", "Nunito-Bold"},
    {"JetBrains Mono", "JetBrainsMono-Regular", "JetBrainsMono-Bold"},
    {"DejaVu Sans", "DejaVuSans", "DejaVuSans"},
};
int family_count = 6;

/* Every other font in /system/fonts becomes a family of its own */
void fonts_init(void) {
    static char names[48][48];
    int n = c_font_list(names, 48);
    for (int i = 0; i < n && family_count < 24; i++) {
        int known = !strcmp(names[i], "Colibri");
        for (int f = 0; f < family_count && !known; f++)
            if (!strcmp(families[f].regular, names[i]) || !strcmp(families[f].bold, names[i])) known = 1;
        if (known) continue;
        Family *f = &families[family_count++];
        snprintf(f->name, sizeof(f->name), "%s", names[i]);
        snprintf(f->regular, sizeof(f->regular), "%s", names[i]);
        snprintf(f->bold, sizeof(f->bold), "%s", names[i]);
    }
}

/* The SDK keeps a limited number of font sizes, so the ones we got are
   remembered; if no more fit, the closest one we already have is taken. */
static struct { int fam, bold, size, slot; } cache[96];
static int cached;

int pb_font(int fam, int bold, int size) {
    int i, best = -1, bd = 1 << 30, slot;
    if (fam < 0 || fam >= family_count) fam = 0;
    if (size < 4) size = 4;
    if (size > 300) size = 300;
    for (i = 0; i < cached; i++)
        if (cache[i].fam == fam && cache[i].bold == bold && cache[i].size == size) return cache[i].slot;
    slot = c_font(bold ? families[fam].bold : families[fam].regular, size);
    if (slot < 0 && bold) slot = c_font(families[fam].regular, size);
    if (slot >= 0) {
        if (cached < 96) { cache[cached].fam = fam; cache[cached].bold = bold; cache[cached].size = size; cache[cached].slot = slot; cached++; }
        return slot;
    }
    for (i = 0; i < cached; i++) {
        int d = abs(cache[i].size - size) + (cache[i].fam != fam) * 1000 + (cache[i].bold != bold) * 10;
        if (d < bd) { bd = d; best = cache[i].slot; }
    }
    return best >= 0 ? best : C_FONT_NORMAL;
}

/* --- Names ----------------------------------------------------------------- */
const char *trans_name(int t) {
    static const char *n[T_COUNT] = {"None", "Fade", "Push", "Wipe", "Split", "Cover", "Shrink", "Zoom", "Circle", "Blinds",
                                     "Cube", "Flip", "Dissolve", "Via Black", "Clock"};
    return t >= 0 && t < T_COUNT ? n[t] : "?";
}
const char *layout_name(int l) {
    static const char *n[L_COUNT] = {"Title Slide", "Title and Content", "Section Header", "Two Content", "Title Only", "Blank"};
    return l >= 0 && l < L_COUNT ? n[l] : "?";
}
const char *shape_name(int s) {
    static const char *n[SH_COUNT] = {"Rectangle", "Rounded Rectangle", "Oval", "Triangle", "Right Triangle", "Diamond",
                                      "Pentagon", "Hexagon", "Star", "Arrow", "Chevron", "Heart", "Line", "Arrow Line"};
    return s >= 0 && s < SH_COUNT ? n[s] : "?";
}

/* --- Colours of the design ----------------------------------------------------- */
int is_th_color(CColor c) { return (c & 0xFFFFFF00u) == 0x00FFFF00u && (c & 15) < TC_COUNT; }

CColor th_color(CColor c) {
    const Theme *t = &themes[theme];
    CColor base;
    int lvl;
    if (!is_th_color(c)) return c;
    switch (c & 15) {
    case TC_BG1: base = t->bg1; break;
    case TC_BG2: base = t->bg2; break;
    case TC_TITLE: base = t->title; break;
    case TC_TEXT: base = t->text; break;
    case TC_ACCENT: base = t->accent; break;
    case TC_ACCENT2: base = t->accent2; break;
    case TC_ON_ACCENT: base = t->on_accent; break;
    case TC_ACCENT_DARK: base = c_shade(t->accent, -35); break;
    default: base = c_shade(t->accent, 70); break;
    }
    lvl = (c >> 4) & 15;
    return ((uint32_t)(lvl ? lvl * 16 : 255) << 24) | (base & 0xFFFFFF);
}

/* --- Colours of an object ----------------------------------------------------- */
int obj_family(const Obj *o) {
    if (o->font >= 0 && o->font < family_count) return o->font;
    return o->role == R_TITLE ? themes[theme].title_font : themes[theme].body_font;
}

static int is_dark(CColor c) { return ((c >> 16) & 255) * 3 + ((c >> 8) & 255) * 6 + (c & 255) < 1280; }

/* the colour the design gives to text in this object (without its own colour) */
static CColor auto_text_color(const Obj *o, const Slide *s) {
    const Theme *t = &themes[theme];
    if (o->type == O_SHAPE) return t->on_accent;
    if (s && s->bg != C_AUTO) return is_dark(th_color(s->bg)) ? C_RGB(255, 255, 255) : C_RGB(24, 26, 32);
    return o->role == R_TITLE ? t->title : t->text;
}

CColor obj_text_color(const Obj *o, const Slide *s) {
    if (o->color != C_AUTO) return th_color(o->color);
    return auto_text_color(o, s);
}
CColor obj_fill(const Obj *o) {
    if (o->fill != C_AUTO) return th_color(o->fill);
    return o->type == O_SHAPE ? themes[theme].accent : C_NONE;
}
CColor obj_line(const Obj *o) {
    if (o->line != C_AUTO) return th_color(o->line);
    if (o->type == O_SHAPE && (o->shape == SH_LINE || o->shape == SH_ARROWLINE)) return themes[theme].accent;
    return c_shade(themes[theme].accent, -35);
}

/* --- Text layout ------------------------------------------------------------- */
int text_measure(const char *t, int n, int font) {
    char buf[1024];
    if (n <= 0) return 0;
    if (n > 1023) n = 1023;
    memcpy(buf, t, n);
    buf[n] = 0;
    return c_text_width(buf, font);
}

/* The font of the character at byte i, and where its look changes next */
static int font_at(const Obj *o, int i, int dw, int *seg_end) {
    TStyle st;
    int fam, size, len = (int)strlen(o->text);
    obj_style_at(o, i, &st);
    fam = st.font >= 0 && st.font < family_count ? st.font
        : o->role == R_TITLE ? themes[theme].title_font : themes[theme].body_font;
    if (o->font >= 0 && o->font < family_count && st.font == o->font) fam = o->font;
    size = (st.size * dw + SLIDE_W / 2) / SLIDE_W;
    if (seg_end) {
        *seg_end = len;
        for (int k = 0; k < o->nruns; k++) if (o->runs[k].at > i) { *seg_end = o->runs[k].at; break; }
    }
    return pb_font(fam, st.bold, size < 1 ? 1 : size);
}

/* width of bytes a..b-1, each part in its own font */
static int width_between(const Obj *o, int a, int b, int dw) {
    int w = 0;
    while (a < b) {
        int end, f = font_at(o, a, dw, &end);
        if (end > b) end = b;
        if (end <= a) end = b;
        w += text_measure(o->text + a, end - a, f);
        a = end;
    }
    return w;
}

/* height and baseline of the line with bytes a..b-1 (the tallest part counts) */
static void line_metrics(const Obj *o, int a, int b, int dw, int *h, int *asc) {
    int top = 0, low = 0, len = (int)strlen(o->text);
    if (b <= a) { a = a < len ? a : (len > 0 ? len - 1 : 0); b = a + 1; }    /* empty line: the look there */
    while (a < b) {
        int end, f = font_at(o, a, dw, &end), fh = c_font_height(f), as = fh * 4 / 5, de = fh + fh / 6 - as;
        if (as > top) top = as;
        if (de > low) low = de;
        if (end > b || end <= a) end = b;
        a = end;
    }
    *asc = top;
    *h = top + low;
}

void text_layout(const Obj *o, int ox, int oy, int dw, TLayout *L) {
    const char *t = o->text;
    int size = (o->size * dw + SLIDE_W / 2) / SLIDE_W, fh, pad, bx, by, bw, bh, indent, avail, ps = 0, total, i, off;
    int len = (int)strlen(t), gap;
    L->font = pb_font(obj_family(o), o->bold, size < 1 ? 1 : size);
    L->dw = dw;
    fh = c_font_height(L->font);
    L->lh = fh + fh / 6;
    L->ascent = fh * 4 / 5;
    L->n = 0;
    pad = 10 * dw / SLIDE_W;
    bx = ox + o->x * dw / SLIDE_W + pad;
    by = oy + o->y * dw / SLIDE_W + pad;
    bw = o->w * dw / SLIDE_W - 2 * pad;
    bh = o->h * dw / SLIDE_W - 2 * pad;
    if (bw < 4) bw = 4;
    indent = o->bullets ? fh * 9 / 10 : 0;
    avail = bw - indent;
    if (avail < 4) avail = 4;
    gap = o->bullets ? L->lh / 3 : 0;
    total = 0;
    for (;;) {                                      /* one paragraph after the other */
        int pe = ps, pos;
        while (pe < len && t[pe] != '\n') pe++;
        pos = ps;
        do {
            int w = 0, last_space = -1, j = pos, end, seg = pos, f = 0;
            while (j < pe) {
                int k = c_utf8_next(t, pe, j) - j, cw;
                if (j >= seg) f = font_at(o, j, dw, &seg);
                cw = text_measure(t + j, k, f);
                if (w + cw > avail && j > pos) break;
                w += cw;
                j += k;
                if (t[j - k] == ' ') last_space = j;
            }
            end = (j < pe && last_space > pos) ? last_space : j;
            if (L->n < MAX_LINES) {
                TLine *l = &L->l[L->n++];
                int e = end;
                while (e > pos && t[e - 1] == ' ') e--;     /* spaces at the end don't count for centring */
                l->start = pos;
                l->end = end;
                l->w = width_between(o, pos, e, dw);
                line_metrics(o, pos, end, dw, &l->h, &l->asc);
                l->bullet = o->bullets && pos == ps;
                l->y = total + (l->bullet && ps > 0 ? gap : 0);
                total = l->y + l->h;
            }
            pos = end;
        } while (pos < pe);
        if (pe >= len) break;
        ps = pe + 1;
    }
    off = o->valign == V_MIDDLE ? (bh - total) / 2 : o->valign == V_BOTTOM ? bh - total : 0;
    for (i = 0; i < L->n; i++) {
        TLine *l = &L->l[i];
        l->y += by + off;
        l->x = bx + indent + (o->align == A_CENTER ? (avail - l->w) / 2 : o->align == A_RIGHT ? avail - l->w : 0);
    }
}

int text_x_at(const Obj *o, const TLayout *L, int line, int byte) {
    const TLine *l = &L->l[line];
    return l->x + width_between(o, l->start, byte, L->dw);
}

/* Which byte of the text lies under the mouse */
int text_hit(const Obj *o, const TLayout *L, int mx, int my) {
    int line = 0, i, best, bd = 1 << 30;
    const TLine *l;
    for (i = 0; i < L->n; i++) if (my >= L->l[i].y) line = i;
    l = &L->l[line];
    best = l->start;
    for (i = l->start; ; ) {
        int x = text_x_at(o, L, line, i), d = abs(x - mx);
        if (d < bd) { bd = d; best = i; }
        if (i >= l->end) break;
        i = c_utf8_next(o->text, -1, i);
    }
    return best;
}

/* --- Drawing ------------------------------------------------------------------- */
/* color: the object's own text colour, autoc: the colour of the design (for parts set to "automatic") */
static void draw_text(CWindow *d, const Obj *o, int ox, int oy, int dw, CColor color, CColor autoc) {
    TLayout *L = malloc(sizeof(TLayout));
    char buf[1024];
    if (!L) return;
    text_layout(o, ox, oy, dw, L);
    for (int i = 0; i < L->n; i++) {
        const TLine *l = &L->l[i];
        int x = l->x, p = l->start, e = l->end;
        while (e > p && o->text[e - 1] == ' ') e--;
        if (l->bullet) {
            int fh = c_font_height(L->font);
            c_text(d, l->x - fh * 9 / 10, l->y + l->asc - L->ascent, "\xE2\x80\xA2", L->font,
                   (o->color == C_AUTO && o->role == R_BODY) ? themes[theme].accent : color);
        }
        while (p < l->end) {                          /* one part with the same look after the other */
            TStyle st;
            int end, f = font_at(o, p, L->dw, &end), n, pw;
            CColor c;
            if (end > l->end || end <= p) end = l->end;
            obj_style_at(o, p, &st);
            c = st.color == o->color ? color : st.color == C_AUTO ? autoc : th_color(st.color);
            n = end - p;
            if (n > 1023) n = 1023;
            memcpy(buf, o->text + p, n);
            buf[n] = 0;
            c_text(d, x, l->y + l->asc - c_font_height(f) * 4 / 5, buf, f, c);
            pw = text_measure(o->text + p, n, f);
            if (st.underline) {
                int uw = end > e ? text_measure(o->text + p, (e > p ? e : p) - p, f) : pw;
                int th = c_font_height(f) / 16;
                if (uw > 0) c_fill(d, x, l->y + l->asc + 2, uw, th < 1 ? 1 : th, c);
            }
            x += pw;
            p = end;
        }
    }
    free(L);
}

static void dashed_rect(CWindow *d, int x, int y, int w, int h, CColor c) {
    for (int i = 0; i < w; i += 8) { int n = w - i < 4 ? w - i : 4; c_fill(d, x + i, y, n, 1, c); c_fill(d, x + i, y + h - 1, n, 1, c); }
    for (int i = 0; i < h; i += 8) { int n = h - i < 4 ? h - i : 4; c_fill(d, x, y + i, 1, n, c); c_fill(d, x + w - 1, y + i, 1, n, c); }
}

static void deco(CWindow *d, int ox, int oy, int dw, int dh, int kind, const Theme *t) {
    float k = (float)dw / SLIDE_W;
#define FX(v) (ox + (v) * k)
#define FY(v) (oy + (v) * k)
    switch (kind) {
    case 0: c_fill(d, ox, oy + dh - (int)(10 * k + 1), dw, (int)(10 * k + 1), t->accent);
            c_fill(d, ox, oy + dh - (int)(10 * k + 1), dw / 4, (int)(10 * k + 1), t->accent2); break;
    case 1: gfx_ellipse(d, FX(880), FY(40), 260 * k, 260 * k, (t->accent & 0xFFFFFF) | 0x16000000u);
            gfx_ellipse(d, FX(930), FY(500), 140 * k, 140 * k, (t->accent2 & 0xFFFFFF) | 0x20000000u);
            gfx_ellipse(d, FX(60), FY(560), 120 * k, 120 * k, (t->accent & 0xFFFFFF) | 0x10000000u); break;
    case 2: gfx_ellipse(d, FX(40), FY(560), 300 * k, 300 * k, 0x22FFFFFFu);
            gfx_ellipse(d, FX(900), FY(-20), 180 * k, 180 * k, 0x1AFFFFFFu);
            gfx_ellipse(d, FX(760), FY(520), 90 * k, 90 * k, 0x16FFFFFFu); break;
    case 3: c_fill(d, (int)FX(36), oy, (int)(2 * k + 1), dh, (t->accent & 0xFFFFFF) | 0x90000000u);
            c_fill(d, (int)FX(42), oy, (int)(1 * k + 1), dh, (t->accent & 0xFFFFFF) | 0x50000000u); break;
    case 4: c_fill(d, ox, oy, (int)(16 * k + 1), dh, t->accent);
            c_fill(d, ox + (int)(16 * k + 1), oy, (int)(5 * k + 1), dh, (t->accent2 & 0xFFFFFF) | 0xC0000000u); break;
    case 5: {
        Pt p[4];
        int n = 4, S = d->scale;
        p[0].x = FX(560) * S; p[0].y = FY(0) * S; p[1].x = FX(960) * S; p[1].y = FY(0) * S;
        p[2].x = FX(960) * S; p[2].y = FY(540) * S; p[3].x = FX(760) * S; p[3].y = FY(540) * S;
        gfx_poly(d, p, &n, 1, 0x18FFFFFFu, 0);
        p[0].x = FX(700) * S; p[2].x = FX(960) * S; p[3].x = FX(860) * S;
        gfx_poly(d, p, &n, 1, 0x14FFFFFFu, 0);
        break;
    }
    case 6: c_fill(d, ox + dw - (int)(70 * k), oy + dh - (int)(70 * k), (int)(70 * k), (int)(70 * k), t->accent);
            c_fill(d, ox + (int)(24 * k), oy + (int)(24 * k), (int)(40 * k), (int)(4 * k + 1), t->accent); break;
    }
#undef FX
#undef FY
}

static void draw_background(CWindow *d, int ox, int oy, int dw, int dh, const Slide *s) {
    const Theme *t = &themes[theme];
    if (s && s->bg != C_AUTO) { c_fill(d, ox, oy, dw, dh, th_color(s->bg) | 0xFF000000u); return; }
    c_gradient(d, ox, oy, dw, dh, t->bg1, t->bg2);
    deco(d, ox, oy, dw, dh, t->deco, t);
}

int (*render_skip)(const Obj *o);

void render_part(CWindow *d, int ox, int oy, int dw, const Slide *s, int mode, int bg, int from, int to) {
    int dh = dw * SLIDE_H / SLIDE_W, i;
    int c0 = d->cx0, c1 = d->cy0, c2 = d->cx1, c3 = d->cy1;
    float k = (float)dw / SLIDE_W;
    c_clip(d, ox, oy, dw, dh);
    /* keep inside what the caller allowed, too */
    if (d->cx0 < c0) d->cx0 = c0;
    if (d->cy0 < c1) d->cy0 = c1;
    if (d->cx1 > c2) d->cx1 = c2;
    if (d->cy1 > c3) d->cy1 = c3;
    if (bg) draw_background(d, ox, oy, dw, dh, s);
    if (from < 0) from = 0;
    if (to > s->n) to = s->n;
    for (i = from; i < to; i++) {
        const Obj *o = &s->o[i];
        float fx = ox + o->x * k, fy = oy + o->y * k, fw = o->w * k, fh = o->h * k, lw = o->line_w * k;
        CColor tc = obj_text_color(o, s);
        if (render_skip && render_skip(o)) continue;
        if (o->type == O_SHAPE && (o->shape == SH_LINE || o->shape == SH_ARROWLINE)) {
            c_thick_line(d, fx, fy, fx + fw, fy + fh, lw < 1 ? 1 : lw, obj_line(o), o->shape == SH_ARROWLINE);
            continue;
        }
        if (o->type == O_IMAGE) {
            Pic *p = pic_get(o->image);
            if (p && !p->failed) c_image_scaled(d, (int)fx, (int)fy, (int)fw, (int)fh, p->px, p->w, p->h, o->fit);
            else if (mode != RM_SHOW) {
                c_fill(d, (int)fx, (int)fy, (int)fw, (int)fh, C_RGBA(128, 128, 128, 90));
                if (mode == RM_EDIT) c_text(d, (int)fx + 8, (int)fy + 6, "Picture not found", C_FONT_NORMAL, tc);
            }
            if (o->line != C_NONE && o->line_w > 0) gfx_shape(d, SH_RECT, fx, fy, fw, fh, C_NONE, obj_line(o), lw);
            continue;
        }
        gfx_shape(d, o->type == O_SHAPE ? o->shape : SH_RECT, fx, fy, fw, fh, obj_fill(o),
                  o->line_w > 0 ? obj_line(o) : C_NONE, lw);
        if (o->text[0]) draw_text(d, o, ox, oy, dw, tc, o->color == C_AUTO ? tc : auto_text_color(o, s));
    }
    d->cx0 = c0; d->cy0 = c1; d->cx1 = c2; d->cy1 = c3;
}

void render_slide(CWindow *d, int ox, int oy, int dw, const Slide *s, int mode) {
    render_part(d, ox, oy, dw, s, mode, 1, 0, s->n);
}

/* "Click to add title" in empty placeholders (editor only, drawn on top) */
void render_hints(CWindow *d, int ox, int oy, int dw, const Slide *s, int skip) {
    float k = (float)dw / SLIDE_W;
    for (int i = 0; i < s->n; i++) {
        const Obj *o = &s->o[i];
        CColor tc;
        Obj hint;
        if (!o->role || o->role == R_DECO || o->text[0] || i == skip) continue;
        tc = obj_text_color(o, s);
        hint = *o;
        hint.nruns = 0;
        hint.text = (char *)(o->role == R_TITLE ? "Click to add title" : o->role == R_SUBTITLE ? "Click to add subtitle" : "Click to add text");
        draw_text(d, &hint, ox, oy, dw, (tc & 0xFFFFFF) | 0x80000000u, (tc & 0xFFFFFF) | 0x80000000u);
        dashed_rect(d, (int)(ox + o->x * k), (int)(oy + o->y * k), (int)(o->w * k), (int)(o->h * k), (tc & 0xFFFFFF) | 0x70000000u);
    }
}

/* A small preview of a design for the Design tab */
void render_theme_preview(CWindow *d, int x, int y, int w, int h, int t) {
    const Theme *th = &themes[t];
    int old = theme, f;
    int c0 = d->cx0, c1 = d->cy0, c2 = d->cx1, c3 = d->cy1;
    c_clip(d, x, y, w, h);
    c_gradient(d, x, y, w, h, th->bg1, th->bg2);
    theme = t;
    deco(d, x, y, w, h, th->deco, th);
    theme = old;
    f = pb_font(th->title_font, 1, h * 2 / 5);
    c_text(d, x + w / 8 + (th->deco == 4 ? w / 12 : 0), y + h / 5, "Aa", f, th->title);
    c_fill(d, x + w / 8 + (th->deco == 4 ? w / 12 : 0), y + h * 7 / 10, w / 2, h / 14 + 1, th->accent);
    d->cx0 = c0; d->cy0 = c1; d->cx1 = c2; d->cy1 = c3;
}
