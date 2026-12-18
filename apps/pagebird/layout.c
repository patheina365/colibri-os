/* PageBird -- fonts, breaking paragraphs into lines, pages and drawing text.
   Lines are only worked out again for paragraphs that changed (Para.valid);
   placing lines on pages is a quick pass over the cached lines. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pagebird.h"

int zoom = 100;
int npages = 1;
static int layout_gen;

static const char *const fam_file[FAM_COUNT][2] = {
    {"Inter-Regular", "Inter-SemiBold"}, {"SourceSerif4-Regular", "SourceSerif4-Bold"},
    {"Nunito-Regular", "Nunito-Bold"}, {"JetBrainsMono-Regular", "JetBrainsMono-Bold"},
};

int page_w(void) { return Z(PAGE_W); }
int page_h(void) { return Z(PAGE_H); }
int page_top(int page) { return PAGE_GAP + page * (page_h() + PAGE_GAP); }
int doc_height(void) { return PAGE_GAP + npages * (page_h() + PAGE_GAP); }
int text_width(void) { return Z(PAGE_W - 2 * MARGIN_X); }
int para_indent(const Para *p) { return Z(p->indent * 36) + (p->list ? Z(LIST_INDENT) : 0); }

/* raised (superscript) or lowered (subscript) text: how far its baseline moves (+ = down) */
static int script_shift(int style, int fa) {
    if (styles[style].flags & ST_SUPER) return -fa * 3 / 5;
    if (styles[style].flags & ST_SUB) return fa / 4;
    return 0;
}

/* --- Fonts ------------------------------------------------------------------------
   The system keeps at most 64 font sizes. If none is left, take the nearest one
   already loaded, so the text still shows (a little bigger or smaller). */
typedef struct { short fam, bold, px, slot; } FontEnt;
static FontEnt fents[96];
static int nfents;
static short sfont[MAX_STYLES];         /* style -> font slot + 1 (0 = not yet), for the current zoom */
static short asc_of[256];               /* font slot -> ascent + 1 */
static int sfont_zoom;

int font_get(int fam, int bold, int px) {
    int best = -1, bd = 1 << 30, slot;
    for (int i = 0; i < nfents; i++)
        if (fents[i].fam == fam && fents[i].bold == bold && fents[i].px == px) return fents[i].slot;
    slot = c_font(fam_file[fam][bold], px);
    if (slot < 0) {
        for (int i = 0; i < nfents; i++) {
            int d = abs(fents[i].px - px) + (fents[i].fam != fam) * 1000 + (fents[i].bold != bold) * 500;
            if (d < bd) { bd = d; best = i; }
        }
        slot = best >= 0 ? fents[best].slot : C_FONT_NORMAL;
    }
    if (nfents < (int)(sizeof(fents) / sizeof(fents[0]))) {
        FontEnt e = {(short)fam, (short)bold, (short)px, (short)slot};
        fents[nfents++] = e;
    }
    return slot;
}

int font_for(int style) {
    const Style *s = &styles[style];
    int px;
    if (sfont_zoom != zoom) { memset(sfont, 0, sizeof(sfont)); sfont_zoom = zoom; }
    if (sfont[style]) return sfont[style] - 1;
    px = (s->size * 4 * zoom + 150) / 300;          /* pt -> points (96 dpi), with the zoom */
    if (s->flags & (ST_SUPER | ST_SUB)) px = px * 13 / 20;     /* raised and lowered text is smaller */
    if (px < 4) px = 4;
    if (px > 190) px = 190;
    sfont[style] = (short)(font_get(s->family < FAM_COUNT ? s->family : 0, (s->flags & ST_BOLD) != 0, px) + 1);
    return sfont[style] - 1;
}

/* The SDK draws text from its top edge; to put different sizes on one baseline
   we need the ascent. Measured once per font: the bottom of a drawn "H". */
int font_asc(int font) {
    int S = c_scale(), h, w, bottom = -1;
    CWindow o;
    if (font < 0 || font > 255) return 0;
    if (asc_of[font]) return asc_of[font] - 1;
    h = c_font_height(font) + 2;
    w = c_text_width("H", font) + 4;
    memset(&o, 0, sizeof(o));
    o.id = -1; o.w = w; o.h = h; o.scale = S; o.pw = w * S; o.ph = h * S;
    o.pixels = o.shown = malloc((size_t)o.pw * o.ph * 4);
    if (!o.pixels) return h * 3 / 4;
    for (int i = 0; i < o.pw * o.ph; i++) o.pixels[i] = 0xFFFFFFFFu;
    c_clip(&o, 0, 0, 0, 0);
    c_text(&o, 1, 0, "H", font, C_RGB(0, 0, 0));
    for (int y = 0; y < o.ph; y++)
        for (int x = 0; x < o.pw; x++)
            if ((o.pixels[y * o.pw + x] & 0xFF) < 128) { bottom = y; break; }
    free(o.pixels);
    h = bottom < 0 ? (h * 3 / 4) : (bottom + 1 + S / 2) / S;
    asc_of[font] = (short)(h + 1);
    return h;
}

/* --- Measuring ----------------------------------------------------------------------- */
static char *tbuf;
static int tbuf_cap;
static const char *zstr(const char *t, int n) {
    if (n + 1 > tbuf_cap) { tbuf_cap = n + 256; tbuf = realloc(tbuf, tbuf_cap); }
    memcpy(tbuf, t, n);
    tbuf[n] = 0;
    return tbuf;
}

int measure(const Para *p, int a, int b) {
    int w = 0;
    while (a < b) {
        int e = a, st = p->st[a];
        while (e < b && p->st[e] == st) e++;
        w += c_text_width(zstr(p->t + a, e - a), font_for(st));
        a = e;
    }
    return w;
}

static int count_spaces(const Para *p, int a, int b) {
    int n = 0;
    for (int i = a; i < b; i++) if (p->t[i] == ' ') n++;
    return n;
}

static int trim_end(const Para *p, int a, int b) {
    while (b > a && p->t[b - 1] == ' ') b--;
    return b;
}

int x_at(const Para *p, const Line *l, int b) {
    int x = para_indent(p) + l->x + measure(p, l->start, b);
    if (l->extra) {
        int e = trim_end(p, l->start, l->end);
        x += (count_spaces(p, l->start, b < e ? b : e) * l->extra) >> 8;
    }
    return x;
}

int line_of(const Para *p, int b) {
    for (int i = 0; i < p->nln; i++) if (b < p->ln[i].end) return i;
    return p->nln - 1;
}

int hit_line(const Para *p, const Line *l, int x) {
    int last = l == &p->ln[p->nln - 1];
    int maxb = last || l->end <= l->start ? l->end : prev_char(p, l->end);
    int best = l->start, prevx = x_at(p, l, l->start);
    if (x <= prevx) return l->start;
    for (int b = l->start; b < maxb; ) {
        int nb = next_char(p, b), nx = x_at(p, l, nb);
        if (x < nx) return (x - prevx < nx - x) ? b : nb;
        prevx = nx;
        b = nb;
        best = b;
    }
    return best;
}

/* --- Lines of one paragraph --------------------------------------------------------- */
static void add_line(Para *p, int start, int end, int avail) {
    Line *l;
    int asc = 0, desc = 0, e = trim_end(p, start, end), full;
    if (p->nln == p->lncap) { p->lncap = p->lncap * 2 + 4; p->ln = realloc(p->ln, p->lncap * sizeof(Line)); }
    l = &p->ln[p->nln++];
    memset(l, 0, sizeof(*l));
    l->start = start;
    l->end = end;
    if (start == end) {                             /* empty: the look it would have when typing */
        int f = font_for(p->n ? p->st[start < p->n ? start : p->n - 1] : p->pstyle);
        asc = font_asc(f);
        desc = c_font_height(f) - asc;
    }
    for (int a = start; a < end; ) {                /* the tallest font on the line */
        int st = p->st[a], f = font_for(st), fa = font_asc(f), fh = c_font_height(f), sh = script_shift(st, fa);
        if (fa - sh > asc) asc = fa - sh;
        if (fh - fa + sh > desc) desc = fh - fa + sh;
        while (a < end && p->st[a] == st) a++;
    }
    full = asc + desc;
    l->h = full * spacing_pct[p->spacing < 4 ? p->spacing : 0] / 100;
    l->asc = asc + (l->h - full) / 3;
    l->w = measure(p, start, e);
    switch (p->align) {
    case AL_CENTER: l->x = (avail - l->w) / 2; break;
    case AL_RIGHT: l->x = avail - l->w; break;
    }
    if (l->x < 0) l->x = 0;
}

/* --- Pictures ------------------------------------------------------------------------ */
/* shown size: its width, but never wider than the column or taller than a page */
void pic_size(const Para *p, int *w, int *h) {
    int avail = text_width() - para_indent(p), maxh = page_h() - 2 * Z(MARGIN_Y) - Z(12);
    long dw = Z(p->pic_w), dh;
    if (dw > avail) dw = avail;
    if (dw < 4) dw = 4;
    dh = dw * p->pic->h / p->pic->w;
    if (dh > maxh) { dh = maxh; dw = dh * p->pic->w / p->pic->h; }
    *w = (int)(dw < 1 ? 1 : dw);
    *h = (int)(dh < 1 ? 1 : dh);
}

/* scale pixels: smaller = the average of every source pixel under it, bigger = smooth (bilinear) */
uint32_t *pic_scale(const uint32_t *src, int sw, int sh, int dw, int dh) {
    uint32_t *d = malloc((size_t)dw * dh * 4);
    if (!d) return 0;
    if (dw <= sw && dh <= sh) {
        for (int y = 0; y < dh; y++) {
            int y0 = (int)((long)y * sh / dh), y1 = (int)((long)(y + 1) * sh / dh);
            if (y1 <= y0) y1 = y0 + 1;
            for (int x = 0; x < dw; x++) {
                int x0 = (int)((long)x * sw / dw), x1 = (int)((long)(x + 1) * sw / dw);
                unsigned a = 0, r = 0, g = 0, b = 0, n;
                if (x1 <= x0) x1 = x0 + 1;
                for (int j = y0; j < y1; j++) {
                    const uint32_t *row = src + (long)j * sw;
                    for (int i = x0; i < x1; i++) {
                        uint32_t v = row[i];
                        a += v >> 24; r += (v >> 16) & 255; g += (v >> 8) & 255; b += v & 255;
                    }
                }
                n = (unsigned)((y1 - y0) * (x1 - x0));
                d[(long)y * dw + x] = ((a / n) << 24) | ((r / n) << 16) | ((g / n) << 8) | (b / n);
            }
        }
        return d;
    }
    for (int y = 0; y < dh; y++) {
        long fy = ((2L * y + 1) * sh * 32768) / dh - 32768;      /* 16.16, centre of the pixel */
        int y0, wy;
        if (fy < 0) fy = 0;
        y0 = (int)(fy >> 16); wy = (int)((fy >> 8) & 255);
        if (y0 >= sh - 1) { y0 = sh - 1; wy = 0; }
        for (int x = 0; x < dw; x++) {
            long fx = ((2L * x + 1) * sw * 32768) / dw - 32768;
            int x0, wx, x1, y1;
            uint32_t p00, p01, p10, p11, out = 0;
            if (fx < 0) fx = 0;
            x0 = (int)(fx >> 16); wx = (int)((fx >> 8) & 255);
            if (x0 >= sw - 1) { x0 = sw - 1; wx = 0; }
            x1 = x0 + (wx ? 1 : 0); y1 = y0 + (wy ? 1 : 0);
            p00 = src[(long)y0 * sw + x0]; p01 = src[(long)y0 * sw + x1];
            p10 = src[(long)y1 * sw + x0]; p11 = src[(long)y1 * sw + x1];
            for (int sh8 = 0; sh8 < 32; sh8 += 8) {
                int c00 = (p00 >> sh8) & 255, c01 = (p01 >> sh8) & 255, c10 = (p10 >> sh8) & 255, c11 = (p11 >> sh8) & 255;
                int top = c00 * (256 - wx) + c01 * wx, bot = c10 * (256 - wx) + c11 * wx;
                out |= (uint32_t)(((top * (256 - wy) + bot * wy) >> 16) & 255) << sh8;
            }
            d[(long)y * dw + x] = out;
        }
    }
    return d;
}

static inline void blend(uint32_t *d, CColor c, int a);

/* draw the picture (real pixels, inside the clip); scaled once and kept */
static void draw_pic(CWindow *w, Para *p, int x, int y, int pw, int ph) {
    Pic *pc = p->pic;
    int S = w->scale, cw = pw * S, ch = ph * S, X = x * S, Y = y * S;
    if (!pc->cache || pc->cw != cw || pc->ch != ch) {
        free(pc->cache);
        pc->cache = pic_scale(pc->px, pc->w, pc->h, cw, ch);
        pc->cw = cw; pc->ch = ch;
        if (!pc->cache) return;
    }
    for (int j = 0; j < ch; j++) {
        int yy = Y + j;
        uint32_t *row, *src = pc->cache + (long)j * cw;
        if (yy < w->cy0 || yy >= w->cy1) continue;
        row = w->pixels + (long)yy * w->pw;
        for (int i = 0; i < cw; i++) {
            int xx = X + i;
            uint32_t v = src[i], a = v >> 24;
            if (xx < w->cx0 || xx >= w->cx1 || !a) continue;
            if (a == 255) row[xx] = v;
            else blend(&row[xx], v, (int)a);
        }
    }
}

static void layout_para(Para *p) {
    int avail = text_width() - para_indent(p), pos = 0, n = p->n, inword = 0;
    p->nln = 0;
    if (p->pic) {                           /* a picture: one "line" as tall as the picture */
        Line *l;
        int pw, ph;
        pic_size(p, &pw, &ph);
        if (!p->lncap) { p->lncap = 4; p->ln = realloc(p->ln, p->lncap * sizeof(Line)); }
        l = &p->ln[p->nln++];
        memset(l, 0, sizeof(*l));
        l->w = pw;
        l->h = ph + Z(12);
        l->asc = ph + Z(6);
        if (p->align == AL_CENTER) l->x = (avail - pw) / 2;
        if (p->align == AL_RIGHT) l->x = avail - pw;
        if (l->x < 0) l->x = 0;
        p->before = 0;
        p->after = Z(4);
        p->words = p->chars = 0;
        p->valid = 1;
        p->ver = ++layout_gen;
        return;
    }
    do {
        int start = pos, j = pos, w = 0;
        while (j < n) {
            int we = j, se, ww;
            while (we < n && p->t[we] != ' ') we++;
            se = we;
            while (se < n && p->t[se] == ' ') se++;
            ww = measure(p, j, we);
            if (w + ww > avail && j > start) break;           /* the word goes onto the next line */
            if (ww > avail) {                                 /* one word longer than the line: cut it */
                int k = j, acc = 0;
                while (k < we) {
                    int nk = next_char(p, k), c = measure(p, k, nk);
                    if (acc + c > avail && k > j) break;
                    acc += c;
                    k = nk;
                }
                j = k;
                if (k == we) j = se;
                break;
            }
            w += ww + measure(p, we, se);
            j = se;
        }
        add_line(p, start, j, avail);
        if (p->align == AL_JUSTIFY && j < n) {               /* not the last line: stretch it */
            Line *l = &p->ln[p->nln - 1];
            int e = trim_end(p, start, j), sp = count_spaces(p, start, e);
            if (sp && avail > l->w) l->extra = ((avail - l->w) << 8) / sp;
        }
        pos = j;
    } while (pos < n);
    /* spacing (pt -> points) and counts */
    {
        static const int before[PK_COUNT] = {0, 0, 18, 14, 10}, after[PK_COUNT] = {8, 12, 6, 4, 4};
        int a = p->list ? 3 : after[p->kind];
        p->before = Z(before[p->kind] * 4 / 3);
        p->after = Z(a * 4 / 3);
    }
    p->words = p->chars = 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)p->t[i];
        if ((c & 0xC0) != 0x80) p->chars++;
        if (c == ' ') inword = 0;
        else if (!inword) { inword = 1; p->words++; }
    }
    p->valid = 1;
    p->ver = ++layout_gen;
}

void layout_invalidate_all(void) {
    for (int i = 0; i < npara; i++) paras[i].valid = 0;
}

void relayout(void) {
    int page = 0, top = page_top(0) + Z(MARGIN_Y), bottom = page_top(0) + page_h() - Z(MARGIN_Y), y = top, nums[MAX_INDENT + 1] = {0};
    for (int i = 0; i < npara; i++) {
        Para *p = &paras[i];
        if (!p->valid) layout_para(p);
        if (p->list == LS_NUMBER) {                /* numbers count per level; a level out starts the deeper ones again */
            int lv = p->indent < MAX_INDENT ? p->indent : MAX_INDENT;
            nums[lv]++;
            for (int k = lv + 1; k <= MAX_INDENT; k++) nums[k] = 0;
            p->num = nums[lv];
        } else {
            if (!p->list) memset(nums, 0, sizeof(nums));
            p->num = 0;
        }
        if (p->pbreak && i > 0 && y > top) {
            page++;
            top = page_top(page) + Z(MARGIN_Y); bottom = page_top(page) + page_h() - Z(MARGIN_Y); y = top;
        }
        if (y > top) y += p->before;
        for (int k = 0; k < p->nln; k++) {
            Line *l = &p->ln[k];
            if (y + l->h > bottom && y > top) {
                page++;
                top = page_top(page) + Z(MARGIN_Y); bottom = page_top(page) + page_h() - Z(MARGIN_Y); y = top;
            }
            l->page = page;
            l->y = y;
            y += l->h;
        }
        y += p->after;
    }
    npages = page + 1;
}

int total_words(void) {
    int n = 0;
    for (int i = 0; i < npara; i++) n += paras[i].words;
    return n;
}

/* x from the left edge of the page, y absolute */
Pos hit_doc(int x, int y) {
    Pos r = {npara - 1, paras[npara - 1].n};
    for (int i = 0; i < npara; i++) {
        Para *p = &paras[i];
        for (int k = 0; k < p->nln; k++) {
            Line *l = &p->ln[k];
            if (y < l->y + l->h) {
                r.p = i;
                r.b = hit_line(p, l, x - Z(MARGIN_X));
                return r;
            }
        }
    }
    return r;
}

/* --- Drawing ---------------------------------------------------------------------- */
static uint32_t *ibuf;
static long ibuf_cap;

static inline void blend(uint32_t *d, CColor c, int a) {
    uint32_t v = *d;
    int dr = (v >> 16) & 255, dg = (v >> 8) & 255, db = v & 255;
    int cr = (c >> 16) & 255, cg = (c >> 8) & 255, cb = c & 255;
    dr += ((cr - dr) * a + 127) / 255;
    dg += ((cg - dg) * a + 127) / 255;
    db += ((cb - db) * a + 127) / 255;
    *d = (v & 0xFF000000u) | ((uint32_t)dr << 16) | ((uint32_t)dg << 8) | (uint32_t)db;
}

/* There are no italic font files: italic text is drawn upright out of sight and
   then slanted row by row (with smooth sub-pixel steps). */
void draw_text_run(CWindow *w, int x, int y, const char *t, int n, int font, CColor c, int italic, int fasc) {
    const char *s = zstr(t, n);
    int S = w->scale, tw, fh, pad, ow, oh, basepx, alpha = (int)(c >> 24);
    CWindow o;
    if (!italic) { c_text(w, x, y, s, font, c); return; }
    tw = c_text_width(s, font);
    fh = c_font_height(font);
    pad = fh / 4 + 2;
    ow = tw + 2 * pad; oh = fh;
    memset(&o, 0, sizeof(o));
    o.id = -1; o.w = ow; o.h = oh; o.scale = S; o.pw = ow * S; o.ph = oh * S;
    if ((long)o.pw * o.ph > ibuf_cap) {
        ibuf_cap = (long)o.pw * o.ph + 4096;
        free(ibuf);
        ibuf = malloc(ibuf_cap * 4);
        if (!ibuf) { ibuf_cap = 0; c_text(w, x, y, s, font, c); return; }
    }
    o.pixels = o.shown = ibuf;
    for (long i = 0; i < (long)o.pw * o.ph; i++) ibuf[i] = 0xFFFFFFFFu;
    c_clip(&o, 0, 0, 0, 0);
    c_text(&o, pad, 0, s, font, C_RGB(0, 0, 0));
    basepx = fasc * S;
    for (int r = 0; r < o.ph; r++) {
        int dy = y * S + r, shift = (basepx - r) * 54;     /* 54/256: about 12 degrees */
        const uint32_t *row = ibuf + (long)r * o.pw;
        if (dy < w->cy0 || dy >= w->cy1) continue;
        for (int d = 0; d < o.pw; d++) {
            int dx = (x - pad) * S + d, sp = (d << 8) - shift, i0 = sp >> 8, f = sp & 255, c0 = 0, c1 = 0, cov;
            if (dx < w->cx0 || dx >= w->cx1) continue;
            if (i0 >= 0 && i0 < o.pw) c0 = 255 - (int)(row[i0] & 0xFF);
            if (i0 + 1 >= 0 && i0 + 1 < o.pw) c1 = 255 - (int)(row[i0 + 1] & 0xFF);
            cov = (c0 * (256 - f) + c1 * f) >> 8;
            if (cov > 0) blend(&w->pixels[(long)dy * w->pw + dx], c, cov * alpha / 255);
        }
    }
}

/* a line in points (c_line of the SDK can run forever on some slants: it measures the
   error again after the first step; here it is measured once per step) */
void line(CWindow *w, int x0, int y0, int x1, int y1, CColor c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        int e2 = 2 * e;
        c_fill(w, x0, y0, 1, 1, c);
        if (x0 == x1 && y0 == y1) break;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

/* the bullet, number or tick box in front of the first line of a list paragraph */
static void draw_list_mark(CWindow *w, Para *p, int colx, int base) {
    int st = p->n ? p->st[0] : p->pstyle, f, mx = colx + para_indent(p) - Z(8);
    Style ms = styles[st];
    char mark[16];
    ms.flags &= ~(ST_UNDER | ST_STRIKE | ST_ITALIC | ST_SUPER | ST_SUB);
    ms.hl = 0;
    f = font_for(style_id(ms));
    if (p->list == LS_CHECK) {
        int sz = font_asc(f) * 9 / 10, bx = mx - sz, by = base - sz;
        if (p->checked) {
            c_round_rect(w, bx, by, sz, sz, sz / 5 + 1, C_RGB(47, 120, 230));
            for (int t = 0; t < 2; t++) {       /* a tick */
                line(w, bx + sz / 5, by + sz / 2 + t, bx + sz * 2 / 5, by + sz * 3 / 4 + t, C_RGB(255, 255, 255));
                line(w, bx + sz * 2 / 5, by + sz * 3 / 4 + t, bx + sz * 4 / 5, by + sz / 4 + t, C_RGB(255, 255, 255));
            }
        } else c_round_outline(w, bx, by, sz, sz, sz / 5 + 1, C_RGB(120, 126, 138));
    } else {
        static const char *const bullets[3] = {"\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA"};
        if (p->list == LS_BULLET) snprintf(mark, sizeof(mark), "%s", bullets[p->indent % 3]);
        else if (p->indent % 3 == 1) snprintf(mark, sizeof(mark), "%c)", 'a' + (p->num - 1) % 26);
        else snprintf(mark, sizeof(mark), "%d.", p->num);
        c_text(w, mx - c_text_width(mark, f), base - font_asc(f), mark, f, ms.color);
    }
}

/* the text of one line, in runs of one style (and word by word when justified) */
static void draw_line_text(CWindow *w, Para *p, Line *l, int colx, int base) {
    for (int a = l->start; a < l->end; ) {
        int st, e, f, fa, x, tw, sh, done = p->list == LS_CHECK && p->checked;
        const Style *s;
        CColor col;
        if (l->extra && p->t[a] == ' ') {           /* justified: spaces only make room */
            while (a < l->end && p->t[a] == ' ') a++;
            continue;
        }
        st = p->st[a]; e = a; f = font_for(st); fa = font_asc(f);
        s = &styles[st];
        sh = script_shift(st, fa);
        col = done ? C_RGB(150, 154, 162) : s->color;
        while (e < l->end && p->st[e] == st) {
            if (l->extra && e > a && p->t[e] == ' ' && p->t[e - 1] != ' ') break;
            e++;
        }
        if (l->extra) while (e < l->end && p->st[e] == st && p->t[e] == ' ') e++;
        x = colx + x_at(p, l, a);
        draw_text_run(w, x, base - fa + sh, p->t + a, e - a, f, col, s->flags & ST_ITALIC, fa);
        if ((s->flags & (ST_UNDER | ST_STRIKE)) || done) {
            int te = trim_end(p, a, e), th = c_font_height(f) / 14 + 1;
            if (te == a && e < l->end) te = e;              /* spaces between underlined words */
            tw = measure(p, a, te);
            if (s->flags & ST_UNDER) c_fill(w, x, base + sh + th + 1, tw, th, col);
            if ((s->flags & ST_STRIKE) || done) c_fill(w, x, base + sh - fa * 3 / 10 - th / 2, tw, th, col);
        }
        a = e;
    }
}

void draw_para_lines(CWindow *w, int ox, int oy, int pi, int y0, int y1, Pos s0, Pos s1, CColor selcol) {
    Para *p = &paras[pi];
    int colx = ox + Z(MARGIN_X);
    if (p->pic && p->nln) {
        Line *l = &p->ln[0];
        int pw, ph, x = colx + para_indent(p) + l->x, y = l->y + oy + Z(6);
        pic_size(p, &pw, &ph);
        if (y + ph < y0 || y > y1) return;
        draw_pic(w, p, x, y, pw, ph);
        if (pos_cmp(s0, s1) < 0 && pi >= s0.p && pi <= s1.p && !(pi == s1.p && s1.b == 0 && s1.p != s0.p))
            c_fill(w, x, y, pw, ph, selcol);            /* part of the selection */
        if (cur.p == pi && !has_sel()) {                /* marked: a frame with a handle to resize it */
            CColor a = c_theme.accent;
            c_fill(w, x - 2, y - 2, pw + 4, 2, a); c_fill(w, x - 2, y + ph, pw + 4, 2, a);
            c_fill(w, x - 2, y, 2, ph, a); c_fill(w, x + pw, y, 2, ph, a);
            c_fill(w, x + pw - 5, y + ph - 5, 10, 10, C_RGB(255, 255, 255));
            c_fill(w, x + pw - 4, y + ph - 4, 8, 8, a);
        }
        return;
    }
    for (int k = 0; k < p->nln; k++) {
        Line *l = &p->ln[k];
        int sy = l->y + oy, base = sy + l->asc;
        if (sy + l->h <= y0) continue;
        if (sy >= y1) break;
        /* highlighter behind the text */
        for (int a = l->start; a < l->end; ) {
            int st = p->st[a], e = a;
            while (e < l->end && p->st[e] == st) e++;
            if (styles[st].hl) {
                int te = e == l->end ? trim_end(p, a, e) : e, xa = x_at(p, l, a), xb = x_at(p, l, te);
                int f = font_for(st), fa = font_asc(f), fh = c_font_height(f), sh = script_shift(st, fa);
                if (xb > xa) c_fill(w, colx + xa, base - fa + sh - 1, xb - xa, fh + 2, styles[st].hl);   /* as tall as the letters */
            }
            a = e;
        }
        /* selection behind the text */
        if (pos_cmp(s0, s1) < 0 && pi >= s0.p && pi <= s1.p) {
            int a = pi == s0.p ? s0.b : 0, b = pi == s1.p ? s1.b : p->n, more = 0;
            if (a < l->start) a = l->start;
            if (b > l->end) { b = l->end; more = 1; }
            if (k == p->nln - 1 && pi < s1.p) more = 1;
            if (a <= b && (a < b || more) && !(a == l->end && k < p->nln - 1)) {
                int xa = x_at(p, l, a), xb = x_at(p, l, b) + (more ? Z(6) : 0);
                c_fill(w, colx + xa, sy, xb - xa, l->h, selcol);
            }
        }
        /* bullet, number or box in front of the first line */
        if (k == 0 && p->list) draw_list_mark(w, p, colx, base);
        /* the text, in runs of one style (and word by word when justified) */
        draw_line_text(w, p, l, colx, base);
    }
}
