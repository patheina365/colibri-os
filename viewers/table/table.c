/* Viewer for tables in text (CSV, TSV): a grid, the first row as the heads, numbers on the right.
   The wheel scrolls (with Shift: sideways), so do the arrow keys. (To change it: CountBird.) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <colibri.h>

#define ROW 26
#define NUM_W 54                        /* the row numbers on the left */
static CTable *table;
static int rows, cols, *width, W, H, left, top, all_w;
static char *raw;                       /* the text itself (Copy without a marked cell) */
static size_t raw_n;
static int sel_r = -1, sel_c = -1;      /* the marked cell */
static int *hit, hits, hit_at;          /* cells found: row, column pairs */

static int is_number(const char *s) {
    const char *e;
    while (*s == ' ') s++;
    if (!*s) return 0;
    c_number_read(s, s + strlen(s), &e);
    while (*e == ' ' || *e == '%') e++;
    return e != s && !*e;
}

static void inside(void) {
    if (left > all_w + NUM_W - W) left = all_w + NUM_W - W;
    if (left < 0) left = 0;
    if (top > rows * ROW + 8 - H) top = rows * ROW + 8 - H;
    if (top < 0) top = 0;
}

static int open_(const char *path, int w, int h, CViewInfo *info) {
    size_t n, un;
    char *d = c_file_load(path, 64u << 20, &n, 0), *u, size[32];
    const char *e = strrchr(path, '.');
    W = w; H = h;
    if (!d) { snprintf(info->why, sizeof(info->why), "The file cannot be read, or it is too big."); return -1; }
    u = c_text_to_utf8(d, n, &un);
    free(d);
    table = u ? c_table_read(u, un, e && (!strcasecmp(e, ".tsv") || !strcasecmp(e, ".tab")) ? '\t' : 0) : 0;
    raw = u;
    raw_n = un;
    if (!table) { snprintf(info->why, sizeof(info->why), "The table is too big for the memory."); return -1; }
    c_table_size(table, &rows, &cols);
    if (!(width = calloc((size_t)cols + 1, sizeof(int)))) return -1;
    for (int c = 0; c < cols; c++) {                        /* as wide as the first 500 rows need, not wider than 320 */
        width[c] = 60;
        for (int r = 0; r < rows && r < 500; r++) {
            int tw = c_text_width(c_table_cell(table, r, c), r ? C_FONT_NORMAL : C_FONT_BOLD) + 20;
            if (tw > width[c]) width[c] = tw > 320 ? 320 : tw;
        }
        all_w += width[c];
    }
    c_size_text(size, sizeof(size), n);
    snprintf(info->kind, sizeof(info->kind), "Table, %d rows, %d columns", rows, cols);
    snprintf(info->facts, sizeof(info->facts), "Rows\t%d\nColumns\t%d\nFile size\t%s\n", rows, cols, size);
    return 0;
}

static void draw(CWindow *c, CUi *ui) {
    CColor line = c_theme.line, head = c_theme.dark ? C_RGB(40, 43, 52) : C_RGB(242, 244, 248);
    int first = top / ROW;
    (void)ui;
    W = c->w; H = c->h;
    inside();
    first = top / ROW;
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(255, 255, 255));
    for (int r = first; r < rows && (r - first) * ROW < H + ROW; r++) {
        int y = r * ROW - top, x = NUM_W - left;
        char num[16];
        if (r == 0) c_fill(c, 0, y, W, ROW, head);
        for (int col = 0, xx = x; col < cols && xx < W; xx += width[col], col++) {      /* marked, found: under the letters */
            CColor mark = 0;
            if (r == sel_r && col == sel_c) mark = (c_theme.accent & 0xFFFFFF) | 0x50000000u;
            for (int k = 0; k < hits && !mark; k++) if (hit[2 * k] == r && hit[2 * k + 1] == col) mark = k == hit_at - 1 ? C_RGBA(255, 150, 0, 170) : C_RGBA(255, 214, 10, 90);
            if (mark && xx + width[col] > NUM_W) c_fill(c, xx > NUM_W ? xx : NUM_W, y, xx > NUM_W ? width[col] : width[col] - (NUM_W - xx), ROW - 1, mark);
        }
        for (int col = 0; col < cols && x < W; col++) {
            const char *cell = c_table_cell(table, r, col);
            char t[300];
            snprintf(t, sizeof(t), "%s", cell);
            for (char *q = t; *q; q++) if (*q == '\n' || *q == '\r' || *q == '\t') *q = ' ';     /* (a cell over several lines: on one) */
            if (x + width[col] > NUM_W && *t) {
                int font = r == 0 ? C_FONT_BOLD : C_FONT_NORMAL, tw = c_text_width(t, font);
                c_clip(c, x > NUM_W ? x : NUM_W, y, (x > NUM_W ? width[col] : width[col] - (NUM_W - x)) - 6, ROW);
                c_text(c, r && is_number(t) ? x + width[col] - 10 - tw : x + 10, y + (ROW - c_font_height(font)) / 2, t, font, c_theme.text);
                c_clip(c, 0, 0, 0, 0);
            }
            x += width[col];
            if (x > NUM_W) c_fill(c, x, y, 1, ROW, line);
        }
        c_fill(c, 0, y + ROW - 1, W, 1, line);
        c_fill(c, 0, y, NUM_W, ROW, head);
        snprintf(num, sizeof(num), "%d", r + 1);
        c_text_right(c, NUM_W - 10, y + (ROW - c_font_height(C_FONT_NORMAL)) / 2, num, C_FONT_NORMAL, c_theme.text_dim);
    }
    c_fill(c, NUM_W, 0, 1, H, line);
}

static void show(int r, int c) {             /* that cell into the view */
    int x = 0;
    for (int k = 0; k < c && k < cols; k++) x += width[k];
    if (r * ROW < top || (r + 1) * ROW > top + H) top = r * ROW - H / 3;
    if (x < left || x + (c < cols ? width[c] : 0) > left + W - NUM_W) left = x - (W - NUM_W) / 3;
    inside();
}

static int event(const CEvent *e, CUi *ui) {
    (void)ui;
    switch (e->type) {
    case EV_MOUSE_DOWN: {                       /* a click marks a cell (Copy gives it) */
        int r = (e->y + top) / ROW, x = e->x - NUM_W + left, c = 0;
        if (e->x < NUM_W) return 0;
        while (c < cols && x >= width[c]) x -= width[c++];
        if (r >= rows || c >= cols) { sel_r = sel_c = -1; return 1; }
        sel_r = r; sel_c = c;
        return 1;
    }
    case EV_WHEEL: if (e->mods & MOD_SHIFT) left -= e->wheel * 80; else top -= e->wheel * 3 * ROW; inside(); return 1;
    case EV_KEY:
        if (e->key == K_DOWN) top += ROW; else if (e->key == K_UP) top -= ROW;
        else if (e->key == K_RIGHT) left += 80; else if (e->key == K_LEFT) left -= 80;
        else if (e->key == K_PAGE_DOWN) top += H - ROW; else if (e->key == K_PAGE_UP) top -= H - ROW;
        else if (e->key == K_HOME) top = left = 0; else if (e->key == K_END) top = rows * ROW;
        else return 0;
        inside();
        return 1;
    }
    return 0;
}

static int command(int what, int number, const char *t) {
    switch (what) {
    case C_VIEW_FIND: {
        int cap = 0;
        hits = hit_at = 0;
        if (!t || !*t) return 1;
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++)
                if (c_text_find(c_table_cell(table, r, c), t)) {
                    if (2 * hits + 2 > cap) { int *q = realloc(hit, (size_t)(cap = cap * 2 + 64) * sizeof(int)); if (!q) return 1; hit = q; }
                    hit[2 * hits] = r; hit[2 * hits + 1] = c; hits++;
                }
        if (hits) { hit_at = 1; show(hit[0], hit[1]); }
        return 1;
    }
    case C_VIEW_FIND_NEXT:
        if (hits) { hit_at = (hit_at - 1 + (number < 0 ? hits - 1 : 1)) % hits + 1; show(hit[2 * hit_at - 2], hit[2 * hit_at - 1]); }
        return 1;
    case C_VIEW_COPY:
        if (sel_r >= 0) { const char *cell = c_table_cell(table, sel_r, sel_c); c_viewer_give_text(cell, strlen(cell)); }
        else c_viewer_give_text(raw, raw_n);
        return 0;
    }
    return 0;
}

static void info(CViewInfo *i) { i->found = hits; i->found_at = hit_at; }

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ARROWS | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
