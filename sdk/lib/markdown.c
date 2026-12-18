/* Colibri SDK -- Markdown laid out to read: headings, paragraphs with **bold**, *slanted* (shown in
   colour: there is no slanted font), `code` and links, lists, quotes, code blocks, lines and tables.
   c_markdown_layout places everything for a width, c_markdown_draw draws a part of it (scrolled). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "colibri.h"

enum { I_TEXT, I_BOX, I_DOT };
enum { S_BOLD = 1, S_EM = 2, S_CODE = 4, S_LINK = 8 };
typedef struct { int x, y, w, h, kind, font, link; CColor color; size_t at, n; } Item;

struct CMarkdown {
    char *src;                          /* the text (our own copy) */
    size_t n;
    Item *it;
    int items, cap, height, width;
    char *words;                        /* the text of the items, each with a 0 behind it */
    char want[128];                     /* what was searched for: c_markdown_find */
    int *hit, hits, hit_at;             /* hit: the item where each place begins, and how many items it is long (pairs) */
    size_t wn, wcap;
    float zoom;
    int f_text, f_bold, f_mono, f_h[4];
};

CMarkdown *c_markdown_new(const char *text, size_t n) {
    CMarkdown *m = calloc(1, sizeof(CMarkdown));
    if (!m || !(m->src = malloc(n + 1))) { free(m); return 0; }
    memcpy(m->src, text, n);
    m->src[n] = 0;
    m->n = n;
    m->zoom = 1;
    return m;
}

void c_markdown_free(CMarkdown *m) {
    if (!m) return;
    free(m->src); free(m->it); free(m->words); free(m->hit); free(m);
}

static int add(CMarkdown *m, Item it, const char *s, size_t n) {
    if (m->items == m->cap) {
        Item *q = realloc(m->it, (size_t)(m->cap = m->cap ? m->cap * 2 : 256) * sizeof(Item));
        if (!q) return 0;
        m->it = q;
    }
    it.at = m->wn; it.n = n;
    if (n) {
        if (m->wn + n + 1 > m->wcap) {
            size_t cap = (m->wn + n + 1) * 2;
            char *q = realloc(m->words, cap);
            if (!q) return 0;
            m->words = q; m->wcap = cap;
        }
        memcpy(m->words + m->wn, s, n);
        m->words[m->wn + n] = 0;
        m->wn += n + 1;
    }
    m->it[m->items++] = it;
    return 1;
}
static void box(CMarkdown *m, int x, int y, int w, int h, CColor c) { Item it = {x, y, w, h, I_BOX, 0, 0, c, 0, 0}; add(m, it, 0, 0); }

static CColor text_color(void) { return c_theme.text; }
static CColor dim(void) { return c_theme.text_dim; }

/* --- Inline: words of one paragraph, wrapped -------------------------------------------------------- */
typedef struct { CMarkdown *m; int left, right, x, y, line_h, base; CColor color; } Flow;

static int font_of(CMarkdown *m, int style, int base) {
    if (style & S_CODE) return m->f_mono;
    if (base != m->f_text) return base;                     /* (headings: their own) */
    return style & S_BOLD ? m->f_bold : m->f_text;
}

static void new_line(Flow *f) { f->y += f->line_h; f->x = f->left; }

static void word(Flow *f, const char *w, size_t n, int style, int space_before) {
    char t[400];
    int font = font_of(f->m, style, f->base), tw, sw;
    CColor c = style & S_CODE ? (c_theme.dark ? C_RGB(255, 160, 120) : C_RGB(190, 60, 40)) : style & (S_EM | S_LINK) ? (c_theme.dark ? C_RGB(190, 200, 255) : C_RGB(70, 80, 160)) : f->color;
    if (n >= sizeof(t)) n = sizeof(t) - 1;
    memcpy(t, w, n); t[n] = 0;
    tw = c_text_width(t, font);
    sw = space_before ? c_text_width(" ", f->m->f_text) : 0;
    if (tw > f->right - f->left && n > 1) {                 /* wider than a whole line (a long link ...): in pieces */
        size_t cut = 0;
        for (size_t k = 0; k < n;) {
            size_t next = (size_t)c_utf8_next(t, (int)n, (int)k);
            char save = t[next];
            int pw;
            t[next] = 0;
            pw = c_text_width(t, font);
            t[next] = save;
            if (pw > (f->x > f->left ? f->right - f->x - sw : f->right - f->left) && cut) break;
            cut = next;
            k = next;
        }
        if (cut && cut < n) { word(f, t, cut, style, space_before); new_line(f); word(f, t + cut, n - cut, style, 0); return; }
    }
    if (f->x > f->left && f->x + sw + tw > f->right) new_line(f);
    else f->x += f->x > f->left ? sw : 0;
    {
        Item it = {f->x, f->y + (f->line_h - c_font_height(font)) / 2, tw, c_font_height(font), I_TEXT, font, (style & S_LINK) != 0, c, 0, 0};
        if (style & S_CODE) box(f->m, f->x - 2, f->y + 2, tw + 4, f->line_h - 4, c_theme.dark ? C_RGBA(255, 255, 255, 18) : C_RGBA(0, 0, 0, 14));
        add(f->m, it, t, n);                                /* (links: emphasis only; nothing can be opened from a viewer) */
    }
    f->x += tw;
}

/* the inline marks of a piece of text: **b** __b__ *e* _e_ `c` [t](u) ![t](u) <http..> \x */
static void flow(Flow *f, const char *s, size_t n, int style, int space) {   /* space: one before the first word */
    char w[400];
    size_t k = 0;
    int wstyle = style;
#define FLUSH() do { if (k) { word(f, w, k, wstyle, space); space = 0; k = 0; } } while (0)
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (style & S_CODE) {                               /* in `code`: everything as it is, till the next ` */
            if (c == '`') { FLUSH(); style &= ~S_CODE; continue; }
            if (c == ' ') { FLUSH(); space = 1; continue; }
            if (!k) wstyle = style;
            if (k >= sizeof(w) - 8 && ((unsigned char)c & 0xC0) != 0x80) { FLUSH(); wstyle = style; }    /* (a very long word: in pieces) */
            w[k++] = c;
            continue;
        }
        if (c == '\\' && i + 1 < n && ispunct((unsigned char)s[i + 1])) { if (!k) wstyle = style; if (k >= sizeof(w) - 8) FLUSH(); w[k++] = s[++i]; continue; }
        if (c == ' ' || c == '\t' || c == '\n') { FLUSH(); space = 1; continue; }
        if (c == '`') { FLUSH(); style |= S_CODE; continue; }
        if ((c == '*' || c == '_') && i + 1 < n && s[i + 1] == c) { FLUSH(); style ^= S_BOLD; i++; continue; }
        if ((c == '*' || c == '_') && (style & S_EM || (i + 1 < n && s[i + 1] != ' ' && (c == '*' || i == 0 || !isalnum((unsigned char)s[i - 1]))))) { FLUSH(); style ^= S_EM; continue; }
        if ((c == '[' || (c == '!' && i + 1 < n && s[i + 1] == '[')) ) {   /* [text](url): the text, as a link */
            size_t a = i + (c == '!') + 1, b = a, e;
            int picture = c == '!';
            while (b < n && s[b] != ']') b++;
            if (b + 1 < n && s[b + 1] == '(' && (e = b + 2, 1)) {
                while (e < n && s[e] != ')') e++;
                if (e < n) {
                    FLUSH();
                    if (picture) { word(f, "[", 1, S_EM, space); space = 0; }
                    flow(f, s + a, b - a, style | (picture ? S_EM : S_LINK), space && !picture);
                    space = 0;
                    if (picture) word(f, "]", 1, S_EM, 0);
                    i = e;
                    continue;
                }
            }
        }
        if (c == '<' && i + 8 < n && (!strncmp(s + i + 1, "http", 4) || !strncmp(s + i + 1, "mailto:", 7))) {
            const char *e = memchr(s + i, '>', n - i);
            if (e) { FLUSH(); word(f, s + i + 1, (size_t)(e - s - i - 1), S_LINK, space); space = 0; i = (size_t)(e - s); continue; }
        }
        if (!k) wstyle = style;
        if (k >= sizeof(w) - 8 && ((unsigned char)c & 0xC0) != 0x80) { FLUSH(); wstyle = style; }        /* (a very long word: in pieces, never a letter cut) */
        w[k++] = c;
    }
    FLUSH();
#undef FLUSH
}

static int paragraph(CMarkdown *m, const char *s, size_t n, int left, int right, int y, int font, CColor color) {
    Flow f = {m, left, right, left, y, c_font_height(font) * 3 / 2, font, color};
    if (font == m->f_text) f.line_h = c_font_height(font) * 155 / 100;
    flow(&f, s, n, 0, 0);
    return f.y + f.line_h;
}

/* --- Blocks ----------------------------------------------------------------------------------------- */
typedef struct { const char *s; size_t n; } Line;
static int blank(Line l) { for (size_t i = 0; i < l.n; i++) if (!isspace((unsigned char)l.s[i])) return 0; return 1; }
static size_t lead(Line l) { size_t i = 0; while (i < l.n && l.s[i] == ' ') i++; return i; }
static int is_rule(Line l) {
    int c = 0, k = 0;
    for (size_t i = 0; i < l.n; i++) { if (l.s[i] == ' ') continue; if (!c) c = l.s[i]; if (l.s[i] != c || (c != '-' && c != '*' && c != '_')) return 0; k++; }
    return k >= 3;
}
static int list_mark(Line l, size_t *text, int *number) {    /* "- x", "* x", "1. x": where the text starts */
    size_t i = lead(l);
    *number = 0;
    if (i + 1 < l.n && (l.s[i] == '-' || l.s[i] == '*' || l.s[i] == '+') && l.s[i + 1] == ' ') { *text = i + 2; return 1; }
    if (i < l.n && isdigit((unsigned char)l.s[i])) {
        size_t j = i;
        while (j < l.n && isdigit((unsigned char)l.s[j]) && j - i < 9) j++;
        if (j + 1 < l.n && (l.s[j] == '.' || l.s[j] == ')') && l.s[j + 1] == ' ') { *number = atoi(l.s + i); *text = j + 2; return 1; }
    }
    return 0;
}
static int table_cells(Line l, Line *cells, int max) {
    size_t i = lead(l), e = l.n;
    int n = 0;
    while (e > i && (l.s[e - 1] == ' ' || l.s[e - 1] == '\r')) e--;
    if (i < e && l.s[i] == '|') i++;
    if (e > i && l.s[e - 1] == '|') e--;
    while (i <= e && n < max) {
        size_t j = i;
        while (j < e && l.s[j] != '|') j++;
        cells[n].s = l.s + i; cells[n].n = j - i;
        while (cells[n].n && cells[n].s[0] == ' ') { cells[n].s++; cells[n].n--; }
        while (cells[n].n && cells[n].s[cells[n].n - 1] == ' ') cells[n].n--;
        n++;
        i = j + 1;
        if (j >= e) break;
    }
    return n;
}
static int is_table_rule(Line l) {
    int dash = 0;
    for (size_t i = 0; i < l.n; i++) { char c = l.s[i]; if (c == '-') dash = 1; else if (c != '|' && c != ':' && c != ' ' && c != '\r') return 0; }
    return dash;
}

int c_markdown_layout(CMarkdown *m, int width, float zoom) {
    Line *lines;
    int nl = 0, y = 16, left = 20, right;
    if (width == m->width && zoom == m->zoom && m->items) return m->height;
    m->width = width; m->zoom = zoom; m->items = 0; m->wn = 0; m->hits = 0;
    right = width - 20;
    m->f_text = c_font("Inter-Regular", (int)(15 * zoom + 0.5f));
    m->f_bold = c_font("Inter-SemiBold", (int)(15 * zoom + 0.5f));
    m->f_mono = c_font("JetBrainsMono-Regular", (int)(13 * zoom + 0.5f));
    m->f_h[0] = c_font("InterDisplay-Bold", (int)(30 * zoom + 0.5f));
    m->f_h[1] = c_font("InterDisplay-SemiBold", (int)(24 * zoom + 0.5f));
    m->f_h[2] = c_font("Inter-SemiBold", (int)(19 * zoom + 0.5f));
    m->f_h[3] = m->f_bold;
    for (int i = 0; i < 4; i++) if (m->f_h[i] < 0) m->f_h[i] = C_FONT_BOLD;
    if (m->f_text < 0) m->f_text = C_FONT_NORMAL;
    if (m->f_bold < 0) m->f_bold = C_FONT_BOLD;
    if (m->f_mono < 0) m->f_mono = C_FONT_MONO;
    {   /* the lines */
        size_t cap = 1;
        for (size_t i = 0; i < m->n; i++) cap += m->src[i] == '\n';
        if (!(lines = malloc(cap * sizeof(Line)))) return m->height = 0;
        for (size_t i = 0, s = 0; i <= m->n; i++)
            if (i == m->n || m->src[i] == '\n') { size_t e = i; if (e > s && m->src[e - 1] == '\r') e--; lines[nl].s = m->src + s; lines[nl++].n = e - s; s = i + 1; }
    }
    for (int i = 0; i < nl;) {
        Line l = lines[i];
        size_t at = lead(l), text;
        int number;
        if (blank(l)) { i++; continue; }
        if (at + 3 <= l.n && (!strncmp(l.s + at, "```", 3) || !strncmp(l.s + at, "~~~", 3))) {      /* a code block */
            int end = i + 1, k, lh = c_font_height(m->f_mono) * 135 / 100;
            char fence = l.s[at];
            while (end < nl && !(lines[end].n - lead(lines[end]) >= 3 && lines[end].s[lead(lines[end])] == fence && lines[end].s[lead(lines[end]) + 1] == fence)) end++;
            box(m, left, y, right - left, 20 + (end - i - 1) * lh, c_theme.dark ? C_RGBA(255, 255, 255, 14) : C_RGBA(0, 0, 0, 10));     /* (first: under the text) */
            y += 10;
            for (k = i + 1; k < end; k++) {
                char t[600];
                size_t n = lines[k].n < sizeof(t) - 1 ? lines[k].n : sizeof(t) - 1, o = 0;
                for (size_t j = 0; j < n && o < sizeof(t) - 8; j++) { if (lines[k].s[j] == '\t') { memcpy(t + o, "    ", 4); o += 4; } else t[o++] = lines[k].s[j]; }
                { Item it = {left + 14, y, 0, c_font_height(m->f_mono), I_TEXT, m->f_mono, 0, text_color(), 0, 0}; add(m, it, t, o); }
                y += lh;
            }
            y += 22;
            i = end + 1;
            continue;
        }
        if (l.s[at] == '#') {                               /* # heading */
            int level = 0;
            while (at < l.n && l.s[at] == '#' && level < 6) { at++; level++; }
            if (at >= l.n || l.s[at] == ' ') {
                int f = m->f_h[level > 4 ? 3 : level - 1];
                size_t e = l.n;
                while (e > at && (l.s[e - 1] == '#' || l.s[e - 1] == ' ')) e--;
                y += level <= 2 ? 14 : 8;
                y = paragraph(m, l.s + at, e > at ? e - at : 0, left, right, y, f, text_color());
                if (level <= 2) { box(m, left, y - 2, right - left, 1, c_theme.line); y += 6; }
                i++;
                continue;
            }
        }
        if (is_rule(l)) { y += 10; box(m, left, y, right - left, 1, c_theme.line); y += 14; i++; continue; }
        if (l.s[at] == '>') {                               /* > quote: its lines together */
            char *q = malloc(m->n + 1);
            size_t qn = 0;
            int top = y;
            while (i < nl && !blank(lines[i]) && lines[i].s[lead(lines[i])] == '>') {
                size_t a = lead(lines[i]) + 1;
                if (a < lines[i].n && lines[i].s[a] == ' ') a++;
                if (q) { memcpy(q + qn, lines[i].s + a, lines[i].n - a); qn += lines[i].n - a; q[qn++] = ' '; }
                i++;
            }
            if (q) { y = paragraph(m, q, qn, left + 18, right, y, m->f_text, dim()); free(q); }
            box(m, left + 2, top + 2, 3, y - top - 4, c_theme.line);
            y += 6;
            continue;
        }
        if (i + 1 < nl && memchr(l.s, '|', l.n) && is_table_rule(lines[i + 1])) {      /* a table */
            Line cells[32];
            int cols = table_cells(l, cells, 32), widths[32] = {0}, rows = 0, top = y, x;
            for (int k = i; k < nl && !blank(lines[k]) && memchr(lines[k].s, '|', lines[k].n); k++, rows++) {
                Line c2[32];
                int n = table_cells(lines[k], c2, 32);
                if (k == i + 1) continue;
                for (int c = 0; c < n && c < cols; c++) {
                    char t[300];
                    size_t tn = c2[c].n < sizeof(t) - 1 ? c2[c].n : sizeof(t) - 1;
                    memcpy(t, c2[c].s, tn); t[tn] = 0;
                    int w = c_text_width(t, k == i ? m->f_bold : m->f_text) + 24;
                    if (w > widths[c]) widths[c] = w;
                }
            }
            for (int c = 0, all = 0; c < cols; c++) { if (widths[c] > (right - left) / 2) widths[c] = (right - left) / 2; all += widths[c]; (void)all; }
            for (int k = i, r = 0; r < rows; k++, r++) {
                Line c2[32];
                int n = table_cells(lines[k], c2, 32), bottom = y;
                if (k == i + 1) continue;
                x = left;
                for (int c = 0; c < cols; c++) {
                    int yy = c < n ? paragraph(m, c2[c].s, c2[c].n, x + 10, x + widths[c] - 8, y + 4, k == i ? m->f_bold : m->f_text, text_color()) : y;
                    if (yy > bottom) bottom = yy;
                    x += widths[c];
                }
                box(m, left, bottom, x - left, 1, c_theme.line);
                y = bottom + 1;
            }
            box(m, left, top, 1, y - top, c_theme.line);
            for (int c = 0, xx = left; c < cols; c++) { xx += widths[c]; box(m, xx, top, 1, y - top, c_theme.line); }
            box(m, left, top, x - left, 1, c_theme.line);
            y += 14;
            i += rows;
            continue;
        }
        if (list_mark(l, &text, &number)) {                 /* a list: its items, a dot or a number before each */
            while (i < nl && !blank(lines[i]) && list_mark(lines[i], &text, &number)) {
                int indent = (int)lead(lines[i]) / 2 * 22, x = left + 22 + indent, mine = number;     /* (number: this item's; the loop below asks the next lines) */
                char *t = malloc(m->n + 1);
                size_t tn = 0;
                if (t) { memcpy(t, lines[i].s + text, lines[i].n - text); tn = lines[i].n - text; }
                for (i++; i < nl && !blank(lines[i]) && !list_mark(lines[i], &text, &number) && lead(lines[i]) >= 2 && t; i++) {
                    t[tn++] = ' ';
                    memcpy(t + tn, lines[i].s + lead(lines[i]), lines[i].n - lead(lines[i])); tn += lines[i].n - lead(lines[i]);
                }
                if (mine) {
                    char num[16];
                    int nw;
                    snprintf(num, sizeof(num), "%d.", mine);
                    nw = c_text_width(num, m->f_text);
                    { Item it = {x - 6 - nw, y + (c_font_height(m->f_text) * 155 / 100 - c_font_height(m->f_text)) / 2, nw, c_font_height(m->f_text), I_TEXT, m->f_text, 0, dim(), 0, 0}; add(m, it, num, strlen(num)); }
                } else { Item d = {x - 13, y + c_font_height(m->f_text) * 155 / 200 - 3, 6, 6, I_DOT, 0, 0, dim(), 0, 0}; add(m, d, 0, 0); }
                if (t) { y = paragraph(m, t, tn, x, right, y, m->f_text, text_color()); free(t); }
            }
            y += 8;
            continue;
        }
        if (at >= 4) {                                      /* indented: code */
            int k = i, lh = c_font_height(m->f_mono) * 135 / 100;
            while (k < nl && (blank(lines[k]) || lead(lines[k]) >= 4)) k++;
            while (k > i && blank(lines[k - 1])) k--;
            box(m, left, y, right - left, 16 + (k - i) * lh, c_theme.dark ? C_RGBA(255, 255, 255, 14) : C_RGBA(0, 0, 0, 10));
            y += 8;
            for (; i < k; i++) {
                if (!blank(lines[i])) { Item it = {left + 14, y, 0, c_font_height(m->f_mono), I_TEXT, m->f_mono, 0, text_color(), 0, 0}; add(m, it, lines[i].s + 4, lines[i].n - 4); }
                y += lh;
            }
            y += 8;
            y += 10;
            continue;
        }
        {                                                   /* a paragraph: its lines together */
            char *p = malloc(m->n + 1);
            size_t pn = 0;
            while (i < nl && !blank(lines[i])) {
                Line k = lines[i];
                size_t a2 = lead(k), t2;
                int n2;
                if (pn && (k.s[a2] == '#' || k.s[a2] == '>' || is_rule(k) || list_mark(k, &t2, &n2) || (k.n - a2 >= 3 && !strncmp(k.s + a2, "```", 3)))) break;
                if (p) { memcpy(p + pn, k.s + a2, k.n - a2); pn += k.n - a2; p[pn++] = ' '; }
                i++;
            }
            if (p) { y = paragraph(m, p, pn, left, right, y, m->f_text, text_color()); free(p); }
            y += 8;
        }
    }
    free(lines);
    m->height = y + 20;
    if (m->want[0]) { int at = m->hit_at; c_markdown_find(m, m->want); if (at <= m->hits) m->hit_at = at; }      /* (the places again, at their new places) */
    return m->height;
}

/* --- Searching: each word of what is searched in one item after the other ---------------------------- */
static int next_text(const CMarkdown *m, int i) { while (i < m->items && m->it[i].kind != I_TEXT) i++; return i; }
int c_markdown_find(CMarkdown *m, const char *what) {
    char words[16][128];
    int nw = 0, cap = 0;
    snprintf(m->want, sizeof(m->want), "%s", what);
    m->hits = m->hit_at = 0;
    for (const char *s = what; *s && nw < 16;) {
        int k = 0;
        while (*s == ' ') s++;
        while (*s && *s != ' ' && k < 127) words[nw][k++] = *s++;
        words[nw][k] = 0;
        if (k) nw++;
    }
    if (!nw) return 0;
    for (int i = next_text(m, 0); i < m->items; i = next_text(m, i + 1)) {
        int j = i, w = 0;
        while (w < nw && j < m->items && c_text_find(m->words + m->it[j].at, words[w])) { w++; if (w < nw) j = next_text(m, j + 1); }
        if (w < nw) continue;
        if (m->hits * 2 + 2 > cap) { int *q = realloc(m->hit, (size_t)(cap = cap * 2 + 64) * sizeof(int)); if (!q) break; m->hit = q; }
        m->hit[2 * m->hits] = i;
        m->hit[2 * m->hits + 1] = j;
        m->hits++;
    }
    if (m->hits) m->hit_at = 1;
    return m->hits;
}
int c_markdown_found(CMarkdown *m, int which, int *y) {
    if (which < 1 || which > m->hits) return 0;
    m->hit_at = which;
    *y = m->it[m->hit[2 * which - 2]].y;
    return which;
}

void c_markdown_draw(CMarkdown *m, CWindow *c, int x, int y, int scroll, int h) {
    for (int k = 0; k < m->hits; k++)                       /* the places found, under the letters */
        for (int i = m->hit[2 * k]; i <= m->hit[2 * k + 1] && i < m->items; i++) {
            const Item *it = &m->it[i];
            int yy = y + it->y - scroll;
            if (it->kind != I_TEXT || yy + it->h < y || yy > y + h) continue;
            c_round_rect(c, x + it->x - 2, yy - 1, it->w + 4, it->h + 2, 3, k == m->hit_at - 1 ? C_RGBA(255, 150, 0, 170) : C_RGBA(255, 214, 10, 90));
        }
    for (int i = 0; i < m->items; i++) {
        const Item *it = &m->it[i];
        int yy = y + it->y - scroll;
        if (yy + it->h < y || yy > y + h) continue;
        if (it->kind == I_BOX) c_fill(c, x + it->x, yy, it->w, it->h, it->color);
        else if (it->kind == I_DOT) c_circle(c, x + it->x + 3, yy + 3, 3, it->color);
        else c_text(c, x + it->x, yy, m->words + it->at, it->font, it->color);
    }
}
