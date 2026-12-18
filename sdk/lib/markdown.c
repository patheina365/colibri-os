/* Colibri SDK -- Markdown to read, drawn. The file reader lays it out for a width (reader/markdown.c) and
   sends the pieces: words with their font and colour, boxes, dots, each with its place. They are checked
   here (c_markdown_unpack), then searched and drawn (a part of it, scrolled). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"
#include "markdown.h"

typedef struct { int x, y, w, h, kind, font, link; CColor color; size_t at, n; } Item;

struct CMarkdown {
    Item *it;
    int items, height;
    char *words;                        /* the text of the items, each with a 0 behind it */
    size_t wn;
    char want[128];                     /* what was searched for: c_markdown_find */
    int *hit, hits, hit_at;             /* hit: the item where each place begins, and how many items it is long (pairs) */
    int font[MD_FONTS];
};

/* the fonts of Markdown, for a zoom: the reader lays out with them, the program draws with them */
void markdown_fonts(int *f, float zoom) {
    static const struct { const char *name; int size, otherwise; } fonts[MD_FONTS] = {
        {"Inter-Regular", 15, C_FONT_NORMAL}, {"Inter-SemiBold", 15, C_FONT_BOLD}, {"JetBrainsMono-Regular", 13, C_FONT_MONO},
        {"InterDisplay-Bold", 30, C_FONT_BOLD}, {"InterDisplay-SemiBold", 24, C_FONT_BOLD}, {"Inter-SemiBold", 19, C_FONT_BOLD}};
    for (int i = 0; i < MD_FONTS; i++) {
        f[i] = c_font(fonts[i].name, (int)(fonts[i].size * zoom + 0.5f));
        if (f[i] < 0) f[i] = fonts[i].otherwise;
    }
}

CMarkdown *c_markdown_unpack(const void *data, size_t n, float zoom) {
    const unsigned char *p = data;
    MdHead h;
    CMarkdown *m;
    if (n < sizeof(h)) return 0;
    memcpy(&h, p, sizeof(h));
    if (h.magic != MD_MAGIC || h.items > (1u << 22) || h.words > (1u << 28) || h.height > (1u << 30) ||
        (uint64_t)h.items * sizeof(MdItem) + h.words + sizeof(h) != n || (h.words && p[n - 1])) return 0;
    if (!(m = calloc(1, sizeof(CMarkdown)))) return 0;
    m->it = malloc((size_t)h.items * sizeof(Item) + 1);
    m->words = malloc((size_t)h.words + 1);
    if (!m->it || !m->words) { c_markdown_free(m); return 0; }
    memcpy(m->words, p + sizeof(h) + (size_t)h.items * sizeof(MdItem), h.words);
    m->words[h.words] = 0;
    m->wn = h.words;
    m->height = (int)h.height;
    markdown_fonts(m->font, zoom);
    for (uint32_t i = 0; i < h.items; i++) {
        MdItem o;
        Item *it = &m->it[m->items];
        memcpy(&o, p + sizeof(h) + (size_t)i * sizeof(o), sizeof(o));
        if (o.kind < MD_TEXT || o.kind > MD_DOT || o.font < 0 || o.font >= MD_FONTS) continue;
        if (o.kind == MD_TEXT && ((uint64_t)o.at + o.n >= h.words || m->words[o.at + o.n])) continue;      /* (each text ends with its 0) */
        it->x = o.x; it->y = o.y; it->w = o.w; it->h = o.h; it->kind = o.kind; it->link = o.link; it->color = o.color;
        it->font = m->font[o.font];
        it->at = o.kind == MD_TEXT ? o.at : 0;
        it->n = o.kind == MD_TEXT ? o.n : 0;
        m->items++;
    }
    return m;
}

int c_markdown_height(const CMarkdown *m) { return m ? m->height : 0; }

void c_markdown_free(CMarkdown *m) {
    if (!m) return;
    free(m->it); free(m->words); free(m->hit); free(m);
}

/* --- Searching: each word of what is searched in one item after the other ---------------------------- */
static int next_text(const CMarkdown *m, int i) { while (i < m->items && m->it[i].kind != MD_TEXT) i++; return i; }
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
            if (it->kind != MD_TEXT || yy + it->h < y || yy > y + h) continue;
            c_round_rect(c, x + it->x - 2, yy - 1, it->w + 4, it->h + 2, 3, k == m->hit_at - 1 ? C_RGBA(255, 150, 0, 170) : C_RGBA(255, 214, 10, 90));
        }
    for (int i = 0; i < m->items; i++) {
        const Item *it = &m->it[i];
        int yy = y + it->y - scroll;
        if (yy + it->h < y || yy > y + h) continue;
        if (it->kind == MD_BOX) c_fill(c, x + it->x, yy, it->w, it->h, it->color);
        else if (it->kind == MD_DOT) c_circle(c, x + it->x + 3, yy + 3, 3, it->color);
        else c_text(c, x + it->x, yy, m->words + it->at, it->font, it->color);
    }
}
