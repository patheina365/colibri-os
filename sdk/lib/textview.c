/* Colibri SDK -- text to read: scrolling, marking, searching, colours.

   For long text (code, logs, lists, the bytes of a file). Every character has
   the same width. The lines come either from one text in memory
   (c_textview_text) or one by one from a function of yours (c_textview_lines),
   so a list may be endless without being stored. With C_TEXT_EDIT the text can
   be changed, too: textedit.c has that part, and reading and writing files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include "colibri.h"

#include "textview.h"

#define HITS_MAX 100000

CTextView *c_textview_new(int how) {
    CTextView *t = calloc(1, sizeof(*t));
    if (!t) return 0;
    t->how = how;
    t->buf = malloc(LINE_MAX_ + 1);
    t->kind = malloc(LINE_MAX_ + 1);
    t->buf_line = t->kind_line = -1;
    c_textview_size(t, 14);
    if (!t->buf || !t->kind) { c_textview_free(t); return 0; }
    c_textview_text(t, "", 0, 0);                        /* empty, but ready: typing into it right away works */
    return t;
}

static void forget(CTextView *t) {
    tv_forget_edits(t);
    free(t->start); free(t->state); free(t->row); free(t->hit);
    t->start = 0; t->state = 0; t->row = 0; t->hit = 0;
    t->rows = t->row_cap = t->wrap_cols = t->state_n = t->hits = t->hit_at = t->longest = 0;
    t->buf_line = t->kind_line = -1;
    t->top = 0;
    t->left = 0;
    t->from = t->to = (Place){0, 0};
    t->want_col = -1;
}

void c_textview_free(CTextView *t) {
    if (!t) return;
    forget(t);
    free(t->buf);
    free(t->kind);
    free(t);
}

int c_textview_text(CTextView *t, const char *text, size_t n, const CCodeLang *lang) {
    int lines = 1, k = 1;
    forget(t);
    for (size_t i = 0; i < n; i++) lines += text[i] == '\n';
    t->start = malloc(((size_t)lines + 1) * sizeof(size_t));
    if (!t->start) return -1;
    t->text = text;
    t->n = n;
    t->line = 0;
    t->start[0] = 0;
    for (size_t i = 0; i < n; i++) if (text[i] == '\n') t->start[k++] = i + 1;
    if (lines > 1 && t->start[lines - 1] == n && !(t->how & C_TEXT_EDIT)) lines--;      /* the last "\n" ends a line, it does not start one (but one can write there) */
    t->start[lines] = n + (n && text[n - 1] == '\n' && !(t->how & C_TEXT_EDIT) ? 0 : 1);
    t->line_cap = lines + 1;
    t->lines = lines;
    t->lang = lang;
    if (lang) t->state = malloc(((size_t)lines + 1) * sizeof(int));
    if (t->state) { t->state[0] = 0; t->state_n = 1; }
    return 0;
}

void c_textview_lines(CTextView *t, int lines, int (*line)(void *who, int i, char *out, unsigned char *kind, int max), void *who) {
    forget(t);
    t->text = 0;
    t->lang = 0;
    t->line = line;
    t->who = who;
    t->lines = lines;
}

int c_textview_count(const CTextView *t) { return t->lines; }

void c_textview_size(CTextView *t, int size) {
    size = size < 7 ? 7 : size > 60 ? 60 : size;
    t->font = c_font("JetBrainsMono-Regular", size);
    if (t->font < 0) t->font = C_FONT_MONO;
    t->size = size;
    t->cw = c_mono_width(t->font);
    if (t->cw < 1) t->cw = 8;
    t->lh = c_font_height(t->font) + (size >= 12 ? 4 : 2);
    t->wrap_cols = 0;                                           /* the rows are worked out again */
}
int c_textview_font_size(const CTextView *t) { return t->size; }

/* line i -> its bytes (not ended with 0) */
const char *tv_get(CTextView *t, int i, int *n) {
    if (i < 0 || i >= t->lines) { *n = 0; return ""; }
    if (t->text) {
        size_t a = t->start[i], len = t->start[i + 1] - 1 - a;
        if (a + len > t->n) len = t->n - a;
        if (len && t->text[a + len - 1] == '\r' && !(t->how & C_TEXT_EDIT)) len--;
        *n = len > LINE_MAX_ ? LINE_MAX_ : (int)len;
        return t->text + a;
    }
    if (t->buf_line != i) {
        memset(t->kind, 0, 256);
        t->buf_n = t->line(t->who, i, t->buf, t->kind, LINE_MAX_);
        if (t->buf_n < 0) t->buf_n = 0;
        t->buf_line = t->kind_line = i;
    }
    *n = t->buf_n;
    return t->buf;
}

/* the colours of line i (0 = it has none) */
static const unsigned char *kinds(CTextView *t, int i, const char *s, int n) {
    if (!t->text) return t->kind;
    if (!t->state) return 0;
    if (t->kind_line == i) return t->kind;
    while (t->state_n <= i) {                                   /* the lines before it, once */
        int k, m = t->state_n - 1;
        const char *p = tv_get(t, m, &k);
        t->state[t->state_n++] = c_code_line(t->lang, t->state[m], p, k, t->kind);
    }
    {
        int after = c_code_line(t->lang, t->state[i], s, n, t->kind);
        if (t->state_n == i + 1) t->state[t->state_n++] = after;
    }
    t->kind_line = i;
    return t->kind;
}

static int step(const char *s, int n, int i) { return c_utf8_next(s, n, i); }
static int wide(const char *s, int i, int col) { return s[i] == '\t' ? TAB - col % TAB : 1; }
/* character column of byte `at`, counted from byte `a` (the start of the row) */
static int col_of(const char *s, int n, int a, int at) {
    int col = 0;
    for (int i = a; i < at && i < n; i = step(s, n, i)) col += wide(s, i, col);
    return col;
}

static int row_room(CTextView *t, int more) {                   /* room for so many more rows */
    if (t->rows + more > t->row_cap) {
        int cap = t->row_cap * 2 + more + 1024;
        Place *p = realloc(t->row, (size_t)cap * sizeof(Place));
        if (!p) return 0;
        t->row = p;
        t->row_cap = cap;
    }
    return 1;
}
static int row_add(CTextView *t, int line, int at) {
    if (!row_room(t, 1)) return 0;
    t->row[t->rows++] = (Place){line, at};
    return 1;
}

static int gutter(const CTextView *t) {
    char b[16];
    if (!(t->how & C_TEXT_NUMBERS)) return 12;
    return (int)(snprintf(b, sizeof(b), "%d", t->lines < 100 ? 100 : t->lines) * t->cw) + 26;
}

/* the rows of line l, added at the end of the list */
static int line_rows(CTextView *t, int l) {
    int n, a = 0, col = 0, space = -1, cols = t->wrap_cols;
    const char *s = tv_get(t, l, &n);
    if (!row_add(t, l, 0)) return 0;
    for (int i = 0; i < n; i = step(s, n, i)) {
        int w = wide(s, i, col);
        if (col + w > cols && i > a) {
            int b = space > a ? space : i;
            if (!row_add(t, l, b)) return 0;
            a = b;
            col = col_of(s, n, a, i);
            space = -1;
        }
        col += wide(s, i, col);
        if (s[i] == ' ' || s[i] == '\t') space = step(s, n, i);
    }
    return 1;
}

void tv_lay_out(CTextView *t) {
    int cols = (int)((t->w - gutter(t) - BAR - 4) / t->cw);
    Place first = t->row && t->top < t->rows ? t->row[t->top] : (Place){(int)t->top, 0};
    if (!(t->how & C_TEXT_WRAP)) { t->rows = t->lines; return; }
    if (cols < 10) cols = 10;
    if (cols == t->wrap_cols && t->row) return;
    t->wrap_cols = cols;
    t->rows = 0;
    for (int l = 0; l < t->lines; l++) if (!line_rows(t, l)) break;
    for (t->top = 0; t->top + 1 < t->rows && (t->row[t->top + 1].line < first.line ||          /* the same text stays at the top */
         (t->row[t->top + 1].line == first.line && t->row[t->top + 1].at <= first.at)); t->top++) ;
}

/* the first row of a line (or after all rows) */
static long row_of_line(const CTextView *t, int line) {
    long lo = 0, hi = t->rows;
    if (!(t->how & C_TEXT_WRAP)) return line;
    while (lo < hi) { long m = (lo + hi) / 2; if (t->row[m].line < line) lo = m + 1; else hi = m; }
    return lo;
}

/* The lines from a on are new: `was` of them were there before, `now` are there now (textedit.c) */
void tv_lines_changed(CTextView *t, int a, int was, int now) {
    t->buf_line = t->kind_line = -1;
    if (t->state_n > a + 1) t->state_n = a + 1;                  /* line a still starts the same */
    if (!(t->how & C_TEXT_WRAP)) { t->rows = t->lines; return; }
    if (!t->row) return;
    {
        long r0 = row_of_line(t, a), r1 = row_of_line(t, a + was), tail = t->rows - r1, made;
        Place *keep = malloc((size_t)(tail + 1) * sizeof(Place));
        if (!keep) { t->wrap_cols = 0; return; }                 /* (everything again, next time) */
        memcpy(keep, t->row + r1, (size_t)tail * sizeof(Place));
        t->rows = (int)r0;
        for (int l = a; l < a + now; l++) if (!line_rows(t, l)) break;
        made = t->rows;
        if (row_room(t, (int)tail)) {
            memcpy(t->row + made, keep, (size_t)tail * sizeof(Place));
            for (long i = made; i < made + tail; i++) t->row[i].line += now - was;
            t->rows = (int)(made + tail);
        } else t->wrap_cols = 0;
        free(keep);
    }
}

static Place row_start(const CTextView *t, long r) { return t->how & C_TEXT_WRAP ? t->row[r] : (Place){(int)r, 0}; }
static int row_end(const CTextView *t, long r, int n) {         /* n: bytes of its line */
    return (t->how & C_TEXT_WRAP) && r + 1 < t->rows && t->row[r + 1].line == t->row[r].line ? t->row[r + 1].at : n;
}
static int before(Place a, Place b) { return tv_before(a, b); }

static int visible(const CTextView *t) { return t->h / t->lh > 0 ? t->h / t->lh : 1; }
static void keep_inside(CTextView *t) {
    long most = t->rows - visible(t) + 1;
    float wide_ = t->longest * t->cw - (t->w - gutter(t) - BAR - 8);
    if (t->top > most) t->top = most;
    if (t->top < 0) t->top = 0;
    if (t->left > wide_) t->left = wide_;
    if (t->left < 0 || (t->how & C_TEXT_WRAP)) t->left = 0;
}

static Place place_at(CTextView *t, int mx, int my) {
    long r = t->top + (my - t->y < 0 ? -1 : (my - t->y - 4) / t->lh);
    Place p;
    const char *s;
    int n, end, col = 0, want, i;
    if (t->rows < 1) return (Place){0, 0};
    if (r < 0) return row_start(t, 0);
    if (r >= t->rows) { p.line = t->lines - 1; tv_get(t, p.line, &p.at); return p; }
    p = row_start(t, r);
    s = tv_get(t, p.line, &n);
    end = row_end(t, r, n);
    want = (int)((mx - t->x - gutter(t) + t->left) / t->cw + 0.5f);
    for (i = p.at; i < end && col < want; i = step(s, n, i)) col += wide(s, i, col);
    p.at = i;
    return p;
}

float c_mono_width(int font) {
    char m[101];
    memset(m, 'M', 100);
    m[100] = 0;
    return c_text_width(m, font) / 100.0f;
}

/* bytes a..b of a line of n: pieces of one colour each */
static void draw_row(CWindow *win, const char *s, const unsigned char *kind, int n, int a, int b, int x0, int y, int font, float cw) {
    char out[512];
    int col = 0, k = 0, start_col = 0, color = 0, right = win->cx1 / win->scale;
    for (int i = a; i <= b; i = i < b ? step(s, n, i) : b + 1) {
        int kd = i < b && kind ? kind[i] : 0, end = i == b || s[i] == '\t';
        if (k && (end || kd != color || k > 500)) {
            int px = x0 + (int)(start_col * cw + 0.5f);
            out[k] = 0;
            if (px + (col - start_col) * cw >= win->cx0 / win->scale - 8) c_text(win, px, y, out, font, c_code_color(color));
            k = 0;
        }
        if (i == b) break;
        if (x0 + col * cw > right) {                    /* the rest is beyond the edge: what was gathered is drawn first */
            if (k) { out[k] = 0; c_text(win, x0 + (int)(start_col * cw + 0.5f), y, out, font, c_code_color(color)); }
            return;
        }
        if (s[i] != '\t') {
            int len = step(s, n, i) - i;
            if (!k) { start_col = col; color = kd; }
            if (len > 4) len = 4;
            if ((unsigned char)s[i] < 32 || s[i] == 127) { memcpy(out + k, "\xC2\xB7", 2); k += 2; }   /* (a control character: a dot) */
            else { memcpy(out + k, s + i, (size_t)len); k += len; }
        }
        col += wide(s, i, col);
    }
}

void c_code_text(CWindow *win, int x, int y, const char *text, int n, const unsigned char *kind, int font) {
    draw_row(win, text, kind, n, 0, n, x, y, font, c_mono_width(font));
}

void c_textview_draw(CTextView *t, CWindow *win, CUi *ui, int x, int y, int w, int h) {
    int g, old[4] = {win->cx0, win->cy0, win->cx1, win->cy1};
    Place a = before(t->from, t->to) ? t->from : t->to, b = before(t->from, t->to) ? t->to : t->from;
    t->x = x; t->y = y; t->w = w; t->h = h;
    tv_lay_out(t);
    keep_inside(t);
    g = gutter(t);
    c_clip(win, x, y, w, h);
    c_fill(win, x, y, w, h, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(255, 255, 255));
    if (t->how & C_TEXT_NUMBERS) c_fill(win, x + g - 9, y, 1, h, c_theme.line);
    for (long r = t->top; r < t->rows && (r - t->top) * t->lh < h; r++) {
        Place p = row_start(t, r);
        int n, end, ry = y + 4 + (int)(r - t->top) * t->lh, x0 = x + g - (int)t->left;
        const char *s = tv_get(t, p.line, &n);
        const unsigned char *kind;
        end = row_end(t, r, n);
        if (t->how & C_TEXT_EDIT && p.line == t->to.line && !before(a, b)) c_fill(win, x, ry, w, t->lh, c_theme.dark ? C_RGBA(255, 255, 255, 12) : C_RGBA(0, 0, 0, 10));
        if (t->how & C_TEXT_NUMBERS && p.at == 0) {
            char num[16];
            snprintf(num, sizeof(num), "%d", p.line + 1);
            c_clip(win, x, y, g - 9, h);
            c_text(win, x + g - 16 - c_text_width(num, t->font), ry + 1, num, t->font, c_theme.text_dim);
        }
        c_clip(win, x + (t->how & C_TEXT_NUMBERS ? g - 8 : 0), y, w - (t->how & C_TEXT_NUMBERS ? g - 8 : 0), h);
        if (p.at == 0 && !(t->how & C_TEXT_WRAP) && n < 100000) { int c = col_of(s, n, 0, n); if (c > t->longest) t->longest = c; }
        {                                                       /* found places, then what is marked */
            int lo = 0, hi = t->hits;
            while (lo < hi) { int m = (lo + hi) / 2; if (t->hit[m].line < p.line) lo = m + 1; else hi = m; }
            for (; lo < t->hits && t->hit[lo].line == p.line; lo++) {
                int c0 = t->hit[lo].at, c1 = c0 + t->hit_len;
                if (c1 <= p.at || c0 >= end) continue;
                c0 = col_of(s, n, p.at, c0 < p.at ? p.at : c0);
                c1 = col_of(s, n, p.at, c1 > end ? end : c1);
                c_round_rect(win, x0 + (int)(c0 * t->cw), ry, (int)((c1 - c0) * t->cw) + 1, t->lh, 3,
                             lo == t->hit_at - 1 ? C_RGBA(255, 150, 0, 170) : C_RGBA(255, 214, 10, 90));
            }
        }
        if (before(a, b) && p.line >= a.line && p.line <= b.line) {
            int c0 = p.line == a.line && a.at > p.at ? a.at : p.at, c1 = p.line == b.line && b.at < end ? b.at : end;
            if (c1 > c0 || (c1 == c0 && p.line < b.line && c1 == n && !(p.line == a.line && a.at > c1))) {
                int k0 = col_of(s, n, p.at, c0), k1 = col_of(s, n, p.at, c1) + (p.line < b.line && c1 == n);
                c_fill(win, x0 + (int)(k0 * t->cw), ry, (int)((k1 - k0) * t->cw) + 1, t->lh, (c_theme.accent & 0xFFFFFF) | 0x50000000u);
            }
        }
        kind = kinds(t, p.line, s, n);
        draw_row(win, s, kind, n, p.at, end, x0, ry + 1, t->font, t->cw);
        if (t->how & C_TEXT_EDIT && t->to.line == p.line && t->to.at >= p.at && (t->to.at < end || end == n) && (c_millis() - t->typed) % 1060 < 530)
            c_fill(win, x0 + (int)(col_of(s, n, p.at, t->to.at) * t->cw), ry, 2, t->lh, c_theme.accent);
    }
    c_clip(win, x, y, w, h);
    c_scrollbar(win, ui, x + w - BAR, y, BAR, h, t->rows, visible(t), &t->top);
    win->cx0 = old[0]; win->cy0 = old[1]; win->cx1 = old[2]; win->cy1 = old[3];
}

/* Which row and which column of the screen is this place in? */
static long row_of(CTextView *t, Place p, int *col) {
    int n;
    const char *s = tv_get(t, p.line, &n);
    long r = row_of_line(t, p.line);
    while ((t->how & C_TEXT_WRAP) && r + 1 < t->rows && t->row[r + 1].line == p.line && t->row[r + 1].at <= p.at) r++;
    *col = col_of(s, n, row_start(t, r).at, p.at);
    return r;
}

void tv_show_cursor(CTextView *t) {
    int col;
    long r = row_of(t, t->to, &col);
    float x = col * t->cw, room = t->w - gutter(t) - BAR - 24;
    if (r < t->top) t->top = r;
    if (r > t->top + visible(t) - 2) t->top = r - visible(t) + 2;
    if (x < t->left) t->left = x - room / 4;
    if (x > t->left + room) t->left = x - room * 3 / 4;
    if (col > t->longest) t->longest = col + 1;
    keep_inside(t);
}

/* The cursor some rows up or down, in the column it came from */
void tv_cursor_rows(CTextView *t, int by) {
    int col, n, end, c = 0, i;
    long r = row_of(t, t->to, &col);
    const char *s;
    Place p;
    if (t->want_col < 0) t->want_col = col;
    r += by;
    if (r < 0) { t->to = (Place){0, 0}; return; }
    if (r >= t->rows) { t->to.line = t->lines - 1; tv_get(t, t->to.line, &t->to.at); return; }
    p = row_start(t, r);
    s = tv_get(t, p.line, &n);
    end = row_end(t, r, n);
    for (i = p.at; i < end && c < t->want_col; i = step(s, n, i)) c += wide(s, i, c);
    if (i == end && end < n && i > p.at) i = c_utf8_prev(s, i);      /* (the end of a wrapped row is the start of the next one) */
    t->to = (Place){p.line, i};
}

static void word_at(CTextView *t, Place p) {                    /* double click */
    int n, a, b;
    const char *s = tv_get(t, p.line, &n);
    for (a = p.at; a > 0 && TV_WORD(s[a - 1]); a--) ;
    for (b = p.at; b < n && TV_WORD(s[b]); b++) ;
    t->from = (Place){p.line, a};
    t->to = (Place){p.line, b};
}

int c_textview_event(CTextView *t, const CEvent *e) {
    static uint64_t last;
    if (e->type == EV_KEY && (t->how & C_TEXT_EDIT) && tv_edit_key(t, e)) return 1;
    switch (e->type) {
    case EV_WHEEL:
        if (e->mods & MOD_SHIFT) t->left -= e->wheel * 60; else t->top -= e->wheel * 3;
        keep_inside(t);
        return 1;
    case EV_MOUSE_DOWN: {
        Place p;
        if (e->x >= t->x + t->w - BAR || e->x < t->x || e->y < t->y || e->y >= t->y + t->h) return 1;
        p = place_at(t, e->x, e->y);
        if (c_millis() - last < C_DOUBLE_CLICK && p.line == t->to.line && t->from.line == t->to.line) { word_at(t, p); last = 0; return 1; }
        last = t->typed = c_millis();
        t->want_col = -1;
        t->to = p;
        if (!(e->mods & MOD_SHIFT)) t->from = p;
        t->marking = 1;
        return 1;
    }
    case EV_MOUSE_MOVE:
        if (!t->marking) return e->buttons & 1;                 /* (the scroll bar) */
        if (e->y < t->y) t->top--;
        if (e->y > t->y + t->h) t->top++;
        keep_inside(t);
        t->to = place_at(t, e->x, e->y);
        return 1;
    case EV_MOUSE_UP: t->marking = 0; return 1;
    case EV_KEY:
        switch (e->key) {
        case K_UP: t->top--; break;
        case K_DOWN: t->top++; break;
        case K_PAGE_UP: t->top -= visible(t) - 1; break;
        case K_PAGE_DOWN: t->top += visible(t) - 1; break;
        case K_HOME: t->top = 0; t->left = 0; break;
        case K_END: t->top = t->rows; break;
        case K_LEFT: t->left -= 4 * t->cw; break;
        case K_RIGHT: t->left += 4 * t->cw; break;
        case K_ESC: t->to = t->from; break;
        default: return 0;
        }
        keep_inside(t);
        return 1;
    }
    return 0;
}

void c_textview_go(CTextView *t, int line) {                    /* line (from 0) into view */
    long r;
    tv_lay_out(t);
    r = row_of_line(t, line);
    if (r < t->top || r >= t->top + visible(t) - 1) t->top = r - visible(t) / 3;
    keep_inside(t);
}

static void show_hit(CTextView *t) {
    Place p = t->hit[t->hit_at - 1];
    int n, c;
    if (t->how & C_TEXT_EDIT) t->from = t->to = p;               /* writing goes on there */
    const char *s = tv_get(t, p.line, &n);
    c_textview_go(t, p.line);
    if (t->how & C_TEXT_WRAP) while (t->top + visible(t) - 1 < t->rows && t->row[t->top + visible(t) - 2].line == p.line && t->row[t->top + visible(t) - 2].at < p.at) t->top++;
    c = col_of(s, n, 0, p.at);
    if (c * t->cw < t->left || c * t->cw > t->left + t->w - gutter(t) - 80) t->left = c * t->cw - t->w / 3.0f;
    keep_inside(t);
}

/* one character of s (n bytes) at *i, small (c_char_lower); *i moves on. Broken UTF-8: the byte itself */
static int small_char(const char *s, int n, int *i) {
    unsigned c = (unsigned char)s[*i];
    int k = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0, v = (int)(k == 3 ? c & 7 : k == 2 ? c & 15 : k ? c & 31 : c);
    if (*i + k >= n + (k ? 0 : 1)) k = 0, v = (int)c;
    for (int j = 1; j <= k; j++) {
        unsigned d = (unsigned char)s[*i + j];
        if ((d & 0xC0) != 0x80) { k = 0; v = (int)c; break; }
        v = v << 6 | (int)(d & 63);
    }
    *i += k + 1;
    return c_char_lower(v);
}
/* does s (n bytes) hold what (small letters, wn of them) at i, byte for byte as long? (big and small letters alike) */
static int matches(const char *s, int n, int i, const int *what, int wn, int len) {
    int at = i;
    for (int k = 0; k < wn; k++) if (at >= n || small_char(s, n, &at) != what[k]) return 0;
    return at - i == len;
}

int c_textview_find(CTextView *t, const char *what) {
    int len = (int)strlen(what), cap = 0, want[256], wn = 0;
    int start = t->rows && t->top < t->rows ? row_start(t, t->top).line : 0;
    free(t->hit);
    t->hit = 0;
    t->hits = t->hit_at = 0;
    t->hit_len = len;
    if (!len) return 0;
    for (int i = 0; i < len && wn < 256;) want[wn++] = small_char(what, len, &i);
    for (int l = 0; l < t->lines && t->hits < HITS_MAX; l++) {
        int n;
        const char *s = tv_get(t, l, &n);
        for (int i = 0; i + len <= n; i++) {
            if (((unsigned char)s[i] & 0xC0) == 0x80 || !matches(s, n, i, want, wn, len)) continue;     /* (only where a character begins) */
            if (t->hits == cap) {
                Place *p = realloc(t->hit, (size_t)(cap = cap * 2 + 64) * sizeof(Place));
                if (!p) return t->hits;
                t->hit = p;
            }
            t->hit[t->hits++] = (Place){l, i};
            if (!t->hit_at && l >= start) t->hit_at = t->hits;
            i += len - 1;
            if (t->hits == HITS_MAX) break;
        }
    }
    if (t->hits && !t->hit_at) t->hit_at = 1;
    if (t->hits) show_hit(t);
    return t->hits;
}

int c_textview_find_next(CTextView *t, int dir) {
    if (!t->hits) return 0;
    t->hit_at = (t->hit_at - 1 + (dir < 0 ? t->hits - 1 : 1)) % t->hits + 1;
    show_hit(t);
    return t->hit_at;
}

void c_textview_found(const CTextView *t, int *count, int *at) { *count = t->hits; *at = t->hit_at; }

void c_textview_find_bar(CTextView *t, const CFindBar *f, int what) {
    if (what == C_FINDBAR_NEW) c_textview_find(t, f->text);
    else if (what == C_FINDBAR_NEXT || what == C_FINDBAR_BEFORE) {
        if (t->hits) c_textview_find_next(t, what == C_FINDBAR_BEFORE ? -1 : 1);
        else c_textview_find(t, f->text);                   /* (changed meanwhile) */
    } else if (what == C_FINDBAR_DONE) c_textview_find(t, "");
}

void c_textview_mark_all(CTextView *t) {
    t->from = (Place){0, 0};
    t->to.line = t->lines - 1;
    tv_get(t, t->to.line, &t->to.at);
}

/* The commands of c_view (zoom, search, mark) for a text area */
int c_textview_do(CTextView *t, int what, int number, const char *text) {
    int size = t->size;
    switch (what) {
    case C_VIEW_ZOOM_IN: c_textview_size(t, size + (size >= 20 ? 3 : 1)); return 1;
    case C_VIEW_ZOOM_OUT: c_textview_size(t, size - (size > 20 ? 3 : 1)); return 1;
    case C_VIEW_ZOOM_FIT: case C_VIEW_ZOOM_REAL: c_textview_size(t, 14); return 1;
    case C_VIEW_FIND: c_textview_find(t, text); return 1;
    case C_VIEW_FIND_NEXT: c_textview_find_next(t, number); return 1;
    case C_VIEW_SELECT_ALL: c_textview_mark_all(t); return 1;
    case C_VIEW_COPY: {
        size_t n;
        char *m = c_textview_marked(t, &n);
        if (m) c_copy_text(m, n);
        free(m);
        return 0;
    }
    }
    return 0;
}

char *c_textview_marked(CTextView *t, size_t *n) {
    Place a = before(t->from, t->to) ? t->from : t->to, b = before(t->from, t->to) ? t->to : t->from;
    char *out = 0;
    size_t k = 0, cap = 0;
    *n = 0;
    if (!before(a, b)) return 0;
    for (int l = a.line; l <= b.line; l++) {
        int len;
        const char *s = tv_get(t, l, &len);
        int c0 = l == a.line ? a.at : 0, c1 = l == b.line ? b.at : len;
        if (c1 > len) c1 = len;
        if (c0 > c1) c0 = c1;
        if (k + (size_t)(c1 - c0) + 2 > cap) {
            char *p = realloc(out, cap = (k + (size_t)(c1 - c0) + 2) * 2);
            if (!p) { free(out); return 0; }
            out = p;
        }
        memcpy(out + k, s + c0, (size_t)(c1 - c0));
        k += (size_t)(c1 - c0);
        if (l < b.line) out[k++] = '\n';
        if (k > C_CLIPBOARD_MAX) break;
    }
    out[k] = 0;
    *n = k;
    return out;
}
