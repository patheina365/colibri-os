/* Text editor for Colibri OS.
   Start with a file: texteditor /documents/note.txt (argv[1]).
   Ctrl+S save, Ctrl+O open, Ctrl+N new, Ctrl+A select all,
   Ctrl+C/X/V copy/cut/paste (inside the editor). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <colibri.h>

#define TOOLBAR C_TOOLBAR_H       /* shared layout size from the SDK */
#define STATUS 28
#define GUTTER 56               /* room for line numbers */

static CWindow win;
static CUi ui;

/* --- Text as a list of lines -------------------------------------------- */
typedef struct { char *t; int n, cap; } Line;
static Line *lines;
static int count, lines_cap;
static int cl, cb;              /* cursor: line, byte in the line */
static int al, ab, selecting;   /* anchor of the selection */
static int top, left;           /* first visible line, horizontal scroll (px) */
static int modified;
static char path[256];
static char *clipboard;
static int dragging;
static int cw, lh;              /* character width, line height */

/* Dialog: 0 none, 1 open, 2 save as, 3 question on close */
static int dialog;
static int want;                /* 1 = show the Open window, 2 = the Save window (after drawing) */
static char message[128];
static unsigned long long message_until;
static int after_save;

static void reserve(Line *l, int n) {
    if (n + 1 <= l->cap) return;
    l->cap = (n + 1) * 2 + 16;
    l->t = realloc(l->t, l->cap);
}

static void line_insert(int i, const char *t, int n) {
    if (count + 1 > lines_cap) { lines_cap = lines_cap * 2 + 64; lines = realloc(lines, lines_cap * sizeof(Line)); }
    memmove(lines + i + 1, lines + i, (count - i) * sizeof(Line));
    count++;
    lines[i].t = 0; lines[i].n = 0; lines[i].cap = 0;
    reserve(&lines[i], n);
    memcpy(lines[i].t, t, n);
    lines[i].n = n;
    lines[i].t[n] = 0;
}

static void line_remove(int i) {
    free(lines[i].t);
    memmove(lines + i, lines + i + 1, (count - i - 1) * sizeof(Line));
    count--;
}

static void undo_reset(void);
static void clear_text(void) {
    undo_reset();
    while (count) line_remove(count - 1);
    line_insert(0, "", 0);
    cl = cb = top = left = selecting = modified = 0;
}

/* UTF-8: step forward/back */
static int next(const Line *l, int p) { return c_utf8_next(l->t, l->n, p); }
static int prev(const Line *l, int p) { return c_utf8_prev(l->t, p); }
static int chars_to(const Line *l, int p) { return c_utf8_count(l->t, p < l->n ? p : l->n); }
static int byte_at_char(const Line *l, int k) { int p = 0; while (k-- > 0 && p < l->n) p = next(l, p); return p; }

static void update_title(void) {
    char t[64];
    const char *name = path[0] ? strrchr(path, '/') + 1 : "Untitled";
    snprintf(t, sizeof(t), "%s%s", name, modified ? " •" : "");
    c_window_title(&win, t);
}

static void show_message(const char *t) {
    snprintf(message, sizeof(message), "%s", t);
    message_until = c_millis() + 2500;
}

/* --- Load and save ------------------------------------------------------- */
static int load(const char *p) {
    FILE *d = fopen(p, "r");
    char *buf, *s, *e;
    long n;
    if (!d) { show_message("File not found"); return -1; }
    fseek(d, 0, SEEK_END);
    n = ftell(d);
    fseek(d, 0, SEEK_SET);
    buf = malloc(n + 1);
    if (!buf) { fclose(d); return -1; }
    n = (long)fread(buf, 1, n, d);
    buf[n] = 0;
    fclose(d);
    while (count) line_remove(count - 1);
    for (s = buf; ; s = e + 1) {
        char line[4096];
        int k = 0;
        e = s;
        while (*e && *e != '\n') e++;
        for (char *q = s; q < e && k < 4090; q++) {
            if (*q == '\r') continue;
            if (*q == '\t') { for (int i = 0; i < 4; i++) line[k++] = ' '; continue; }
            line[k++] = *q;
        }
        line_insert(count, line, k);
        if (!*e) break;
    }
    free(buf);
    snprintf(path, sizeof(path), "%s", p);
    undo_reset();
    cl = cb = top = left = selecting = modified = 0;
    update_title();
    return 0;
}

static int save(const char *p) {
    FILE *d = c_save_begin(p);
    if (!d) { show_message("Could not save here"); return -1; }
    for (int i = 0; i < count; i++) {
        fwrite(lines[i].t, 1, lines[i].n, d);
        if (i < count - 1) fwrite("\n", 1, 1, d);
    }
    if (c_save_end(d, p) < 0) { show_message("Could not save (the old file is unchanged)"); return -1; }
    snprintf(path, sizeof(path), "%s", p);
    modified = 0;
    update_title();
    show_message("Saved (until power off)");
    return 0;
}

/* --- Selection ----------------------------------------------------------- */
static void sel_bounds(int *l0, int *b0, int *l1, int *b1) {
    if (al < cl || (al == cl && ab < cb)) { *l0 = al; *b0 = ab; *l1 = cl; *b1 = cb; }
    else { *l0 = cl; *b0 = cb; *l1 = al; *b1 = ab; }
}

static int has_selection(void) { return selecting && (al != cl || ab != cb); }

static void delete_selection(void) {
    int l0, b0, l1, b1;
    if (!has_selection()) { selecting = 0; return; }
    sel_bounds(&l0, &b0, &l1, &b1);
    {
        Line *a = &lines[l0], *b = &lines[l1];
        int rest = b->n - b1;
        reserve(a, b0 + rest);
        memmove(a->t + b0, b->t + b1, rest);
        a->n = b0 + rest;
        a->t[a->n] = 0;
    }
    for (int i = l1; i > l0; i--) line_remove(i);
    cl = l0; cb = b0; selecting = 0;
    modified = 1;
}

static char *get_selection(void) {
    int l0, b0, l1, b1, n = 0;
    char *r;
    if (!has_selection()) return 0;
    sel_bounds(&l0, &b0, &l1, &b1);
    for (int i = l0; i <= l1; i++) n += lines[i].n + 1;
    r = malloc(n + 1);
    n = 0;
    for (int i = l0; i <= l1; i++) {
        int a = i == l0 ? b0 : 0, b = i == l1 ? b1 : lines[i].n;
        memcpy(r + n, lines[i].t + a, b - a);
        n += b - a;
        if (i < l1) r[n++] = '\n';
    }
    r[n] = 0;
    return r;
}

/* Insert text at the cursor (may contain line breaks) */
static void insert(const char *s) {
    delete_selection();
    for (; *s; s++) {
        Line *l = &lines[cl];
        if (*s == '\n') {
            line_insert(cl + 1, lines[cl].t + cb, lines[cl].n - cb);
            l = &lines[cl];
            l->n = cb;
            l->t[cb] = 0;
            cl++;
            cb = 0;
        } else if (*s != '\r') {
            reserve(l, l->n + 1);
            memmove(l->t + cb + 1, l->t + cb, l->n - cb + 1);
            l->t[cb++] = *s;
            l->n++;
        }
    }
    modified = 1;
}

/* --- Undo / redo: copies of the whole text before each change ------------
   Typing (or deleting) in a row counts as one step, so Ctrl+Z takes back
   a word or a sentence, not every single letter. */
#define UNDO_MAX 100
typedef struct { char *text; int cl, cb; } Snap;
static Snap undo_st[UNDO_MAX], redo_st[UNDO_MAX];
static int undo_n, redo_n, last_kind;
static unsigned long long last_ms;

static char *text_copy(void) {
    int n = 0, i;
    char *r;
    for (i = 0; i < count; i++) n += lines[i].n + 1;
    r = malloc(n + 1);
    n = 0;
    for (i = 0; i < count; i++) {
        memcpy(r + n, lines[i].t, lines[i].n);
        n += lines[i].n;
        if (i < count - 1) r[n++] = '\n';
    }
    r[n] = 0;
    return r;
}
static void snap_push(Snap *st, int *n, char *text, int l, int b) {
    if (*n == UNDO_MAX) { free(st[0].text); memmove(st, st + 1, (UNDO_MAX - 1) * sizeof(Snap)); (*n)--; }
    st[*n].text = text; st[*n].cl = l; st[*n].cb = b;
    (*n)++;
}
static void snaps_clear(Snap *st, int *n) { while (*n) free(st[--(*n)].text); }
static void undo_reset(void) { snaps_clear(undo_st, &undo_n); snaps_clear(redo_st, &redo_n); last_kind = 0; }
/* call BEFORE a change. kind: 1 typing, 2 deleting, 3 anything else (its own step) */
static void undo_mark(int kind) {
    unsigned long long now = c_millis();
    if (kind != 3 && kind == last_kind && now - last_ms < 2000) { last_ms = now; return; }
    snap_push(undo_st, &undo_n, text_copy(), cl, cb);
    snaps_clear(redo_st, &redo_n);
    last_kind = kind; last_ms = now;
}
static void text_set(const char *t, int l, int b) {
    while (count) line_remove(count - 1);
    for (const char *q = t;; ) {
        const char *e = strchr(q, '\n');
        int k = e ? (int)(e - q) : (int)strlen(q);
        line_insert(count, q, k);
        if (!e) break;
        q = e + 1;
    }
    cl = l < count ? l : count - 1;
    cb = b <= lines[cl].n ? b : lines[cl].n;
    selecting = 0;
    modified = 1;
}
static void undo_step(int redo) {
    Snap *from = redo ? redo_st : undo_st, *to = redo ? undo_st : redo_st;
    int *nf = redo ? &redo_n : &undo_n, *nt = redo ? &undo_n : &redo_n;
    Snap s;
    if (!*nf) return;
    s = from[--(*nf)];
    snap_push(to, nt, text_copy(), cl, cb);
    text_set(s.text, s.cl, s.cb);
    free(s.text);
    last_kind = 0;
}

/* --- Display ------------------------------------------------------------- */
static int text_height(void) { return win.h - TOOLBAR - STATUS; }
static int visible(void) { return text_height() / lh; }

static void scroll_to_cursor(void) {
    int px = chars_to(&lines[cl], cb) * cw, width = win.w - GUTTER - 20;
    if (cl < top) top = cl;
    if (cl >= top + visible()) top = cl - visible() + 1;
    if (px < left) left = px;
    if (px > left + width) left = px - width;
    if (top < 0) top = 0;
}

static void mouse_to_cursor(int mx, int my) {
    int ln = top + (my - TOOLBAR - 6) / lh, k;
    if (my < TOOLBAR + 6) ln = top - 1;
    if (ln < 0) ln = 0;
    if (ln >= count) ln = count - 1;
    k = (mx - GUTTER - 8 + left + cw / 2) / cw;
    if (k < 0) k = 0;
    cl = ln;
    cb = byte_at_char(&lines[ln], k);
}

static void draw(void) {
    int i, y, l0 = 0, b0 = 0, l1 = 0, b1 = 0, sel = has_selection();
    char t[96];
    CColor card = c_theme.dark ? C_RGBA(18, 20, 26, c_theme.glass ? 150 : 255) : C_RGBA(255, 255, 255, c_theme.glass ? 200 : 255);
    if (sel) sel_bounds(&l0, &b0, &l1, &b1);

    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);

    /* Toolbar at the top */
    c_toolbar(&win, 0, 0);
    if (c_button(&win, &ui, 12, (TOOLBAR - C_BUTTON_H) / 2, 64, C_BUTTON_H, "New", 0)) {
        if (modified) { dialog = 3; after_save = 2; } else { clear_text(); path[0] = 0; update_title(); }
    }
    if (c_button(&win, &ui, 84, (TOOLBAR - C_BUTTON_H) / 2, 76, C_BUTTON_H, "Open", 0)) want = 1;
    if (c_button(&win, &ui, 168, (TOOLBAR - C_BUTTON_H) / 2, 88, C_BUTTON_H, "Save", 1)) {
        if (path[0]) save(path); else want = 2;
    }
    {
        const char *name = path[0] ? path : "Untitled";
        int w = c_text_width(name, C_FONT_NORMAL);
        if (win.w - w - 16 > 290) c_text(&win, win.w - w - 16, 17, name, C_FONT_NORMAL, c_theme.text_dim);
    }

    /* Text area */
    c_fill(&win, 0, TOOLBAR, win.w, text_height(), card);
    c_fill(&win, GUTTER, TOOLBAR, 1, text_height(), c_theme.line);
    for (i = top, y = TOOLBAR + 6; i < count && y < TOOLBAR + text_height(); i++, y += lh) {
        int x0 = GUTTER + 8 - left;
        snprintf(t, sizeof(t), "%d", i + 1);
        c_clip(&win, 0, TOOLBAR, GUTTER - 4, text_height());
        c_text(&win, GUTTER - 10 - c_text_width(t, C_FONT_MONO), y + 2, t, C_FONT_MONO, i == cl ? c_theme.text : c_theme.text_dim);
        c_clip(&win, GUTTER + 1, TOOLBAR, win.w - GUTTER - 1, text_height());
        if (i == cl && !sel) c_fill(&win, GUTTER + 1, y, win.w, lh, c_theme.dark ? C_RGBA(255, 255, 255, 12) : C_RGBA(0, 0, 0, 10));
        if (sel && i >= l0 && i <= l1) {
            int a = i == l0 ? chars_to(&lines[i], b0) : 0;
            int b = i == l1 ? chars_to(&lines[i], b1) : chars_to(&lines[i], lines[i].n) + 1;
            c_fill(&win, x0 + a * cw, y, (b - a) * cw, lh, (c_theme.accent & 0xFFFFFF) | 0x60000000u);
        }
        c_text(&win, x0, y + 2, lines[i].t, C_FONT_MONO, c_theme.text);
        if (i == cl && !dialog && (c_millis() / 530) % 2 == 0)
            c_fill(&win, x0 + chars_to(&lines[i], cb) * cw, y + 1, 2, lh - 2, c_theme.accent);
    }
    c_clip(&win, 0, 0, 0, 0);

    /* Status bar */
    if (c_millis() < message_until) c_text(&win, 14, win.h - STATUS + 6, message, C_FONT_NORMAL, c_theme.accent);
    else {
        snprintf(t, sizeof(t), "%d lines", count);
        c_text(&win, 14, win.h - STATUS + 6, t, C_FONT_NORMAL, c_theme.text_dim);
    }
    snprintf(t, sizeof(t), "Line %d, Column %d", cl + 1, chars_to(&lines[cl], cb) + 1);
    c_text(&win, win.w - 14 - c_text_width(t, C_FONT_NORMAL), win.h - STATUS + 6, t, C_FONT_NORMAL, c_theme.text_dim);

    /* Dialog */
    if (dialog) {
        int dw = 420, dh = dialog == 3 ? 150 : 160, dx = (win.w - dw) / 2, dy = TOOLBAR + 30;
        c_fill(&win, 0, 0, win.w, win.h, C_RGBA(0, 0, 0, 60));
        c_round_rect(&win, dx, dy, dw, dh, 16, c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(250, 250, 252));
        c_round_outline(&win, dx, dy, dw, dh, 16, c_theme.line);
        if (dialog == 3) {
            c_text(&win, dx + 20, dy + 20, "Save changes?", C_FONT_BOLD, c_theme.text);
            c_text(&win, dx + 20, dy + 46, "Otherwise they will be lost.", C_FONT_NORMAL, c_theme.text_dim);
            if (c_button(&win, &ui, dx + dw - 120, dy + dh - 50, 100, 32, "Save", 1)) {
                if (path[0]) { if (save(path) == 0) { dialog = 0; if (after_save == 1) exit(0); clear_text(); path[0] = 0; update_title(); } }
                else { dialog = 0; want = 2; }
            }
            if (c_button(&win, &ui, dx + dw - 236, dy + dh - 50, 106, 32, "Discard", 0)) {
                dialog = 0;
                if (after_save == 1) exit(0);
                clear_text(); path[0] = 0; update_title();
            }
            if (c_button(&win, &ui, dx + 20, dy + dh - 50, 106, 32, "Cancel", 0)) { dialog = 0; after_save = 0; }
        }
    }
}

/* --- Keys ---------------------------------------------------------------- */
static void move(int t, int shift) {
    last_kind = 0;                      /* typing after moving = a new undo step */
    if (shift && !selecting) { selecting = 1; al = cl; ab = cb; }
    if (!shift && has_selection() && (t == K_LEFT || t == K_RIGHT)) {
        int l0, b0, l1, b1;
        sel_bounds(&l0, &b0, &l1, &b1);
        if (t == K_LEFT) { cl = l0; cb = b0; } else { cl = l1; cb = b1; }
        selecting = 0;
        return;
    }
    if (!shift) selecting = 0;
    switch (t) {
    case K_LEFT: if (cb > 0) cb = prev(&lines[cl], cb); else if (cl > 0) { cl--; cb = lines[cl].n; } break;
    case K_RIGHT: if (cb < lines[cl].n) cb = next(&lines[cl], cb); else if (cl < count - 1) { cl++; cb = 0; } break;
    case K_UP: case K_DOWN: case K_PAGE_UP: case K_PAGE_DOWN: {
        int k = chars_to(&lines[cl], cb), step = t == K_UP ? -1 : t == K_DOWN ? 1 : t == K_PAGE_UP ? -visible() : visible();
        cl += step;
        if (cl < 0) cl = 0;
        if (cl >= count) cl = count - 1;
        cb = byte_at_char(&lines[cl], k);
        if (t == K_PAGE_UP || t == K_PAGE_DOWN) { top += step; if (top > count - 1) top = count - 1; if (top < 0) top = 0; }
        break;
    }
    case K_HOME: {
        int first = 0;
        while (first < lines[cl].n && lines[cl].t[first] == ' ') first++;
        cb = cb == first ? 0 : first;               /* first to the start of the text, then all the way left */
        break;
    }
    case K_END: cb = lines[cl].n; break;
    }
}

static void key(int t, int mods) {
    int ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT;
    if (ctrl) {
        switch (tolower(t)) {
        case 's':
            if (path[0] && !shift) save(path);
            else want = 2;
            break;
        case 'o': want = 1; break;
        case 'n': if (modified) { dialog = 3; after_save = 2; } else { clear_text(); path[0] = 0; update_title(); } break;
        case 'a': al = 0; ab = 0; cl = count - 1; cb = lines[cl].n; selecting = 1; break;
        case 'z': undo_step(shift); break;
        case 'y': undo_step(1); break;
        case 'c': case 'x': {
            char *s = get_selection();
            if (s) { free(clipboard); clipboard = s; if (tolower(t) == 'x') { undo_mark(3); delete_selection(); } }
            break;
        }
        case 'v': if (clipboard) { undo_mark(3); insert(clipboard); } break;
        }
        if (t == K_HOME) { cl = 0; cb = 0; selecting = 0; }
        if (t == K_END) { cl = count - 1; cb = lines[cl].n; selecting = 0; }
        scroll_to_cursor();
        update_title();
        return;
    }
    switch (t) {
    case K_LEFT: case K_RIGHT: case K_UP: case K_DOWN:
    case K_HOME: case K_END: case K_PAGE_UP: case K_PAGE_DOWN:
        move(t, shift);
        break;
    case K_ENTER: {
        char indent[128];
        int n = 0;
        while (n < lines[cl].n && n < 120 && lines[cl].t[n] == ' ') { indent[n] = ' '; n++; }   /* keep the indentation */
        indent[n] = 0;
        undo_mark(1);
        insert("\n");
        insert(indent);
        break;
    }
    case K_TAB: undo_mark(1); insert("    "); break;
    case K_BACKSPACE:
        if (has_selection() || cb > 0 || cl > 0) undo_mark(has_selection() ? 3 : 2);
        if (has_selection()) delete_selection();
        else if (cb > 0) {
            Line *l = &lines[cl];
            int a = prev(l, cb);
            memmove(l->t + a, l->t + cb, l->n - cb + 1);
            l->n -= cb - a;
            cb = a;
            modified = 1;
        } else if (cl > 0) {
            Line *a = &lines[cl - 1], *b = &lines[cl];
            int old = a->n;
            reserve(a, a->n + b->n);
            memcpy(a->t + a->n, b->t, b->n + 1);
            a->n += b->n;
            line_remove(cl);
            cl--;
            cb = old;
            modified = 1;
        }
        selecting = 0;
        break;
    case K_DELETE:
        if (has_selection() || cb < lines[cl].n || cl < count - 1) undo_mark(has_selection() ? 3 : 2);
        if (has_selection()) delete_selection();
        else if (cb < lines[cl].n) {
            Line *l = &lines[cl];
            int b = next(l, cb);
            memmove(l->t + cb, l->t + b, l->n - b + 1);
            l->n -= b - cb;
            modified = 1;
        } else if (cl < count - 1) {
            Line *a = &lines[cl], *b = &lines[cl + 1];
            reserve(a, a->n + b->n);
            memcpy(a->t + a->n, b->t, b->n + 1);
            a->n += b->n;
            line_remove(cl + 1);
            modified = 1;
        }
        selecting = 0;
        break;
    case K_ESC: selecting = 0; break;
    default:
        if ((t >= 32 && t < 0x100 && t != 127) || t >= 0x2000) {
            char s[5];
            s[c_utf8_encode(s, t)] = 0;
            undo_mark(has_selection() ? 3 : 1);
            insert(s);
        }
    }
    scroll_to_cursor();
    update_title();
}

/* the menu bar at the top: the numbers are the Ctrl keys they stand for */
static const CMenuItem menu_items[] = {
    {"File", "New", "Ctrl+N", 'n'}, {"File", "Open...", "Ctrl+O", 'o'}, {"File", "-", "", 0},
    {"File", "Save", "Ctrl+S", 's'}, {"File", "Save As...", "Ctrl+Shift+S", 'S'},
    {"Edit", "Undo", "Ctrl+Z", 'z'}, {"Edit", "Redo", "Ctrl+Y", 'y'}, {"Edit", "-", "", 0},
    {"Edit", "Cut", "Ctrl+X", 'x'}, {"Edit", "Copy", "Ctrl+C", 'c'}, {"Edit", "Paste", "Ctrl+V", 'v'},
    {"Edit", "-", "", 0}, {"Edit", "Select All", "Ctrl+A", 'a'},
};

int main(int argc, char **argv) {
    CEvent e;
    if (c_window_open(&win, 720, 520, "Text Editor", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 460, 260);
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    cw = c_text_width("M", C_FONT_MONO);
    lh = c_font_height(C_FONT_MONO) + 5;
    clear_text();
    if (argc > 1 && argv[1][0]) {
        if (load(argv[1]) < 0) { snprintf(path, sizeof(path), "%s", argv[1]); }   /* new file with this name */
    }
    update_title();
    draw();
    c_present(&win);
    for (;;) {
        if (c_event(&e, 530)) {
            switch (e.type) {
            case EV_CLOSE:
                if (!modified) return 0;
                dialog = 3;
                after_save = 1;
                break;
            case EV_RESIZE:
                c_window_resize(&win, e.x, e.y);
                break;
            case EV_KEY:
                if (!dialog) { key(e.key, e.mods); e.key = 0; }
                else if (e.key == K_ESC) { dialog = 0; after_save = 0; e.key = 0; }
                break;
            case EV_MOUSE_DOWN:
                if (!dialog && e.y >= TOOLBAR && e.y < win.h - STATUS) {
                    mouse_to_cursor(e.x, e.y);
                    if (!(e.mods & MOD_SHIFT)) { al = cl; ab = cb; }
                    selecting = 1;
                    dragging = 1;
                }
                break;
            case EV_MOUSE_MOVE:
                if (dragging) { mouse_to_cursor(e.x, e.y); scroll_to_cursor(); }
                break;
            case EV_MOUSE_UP:
                dragging = 0;
                if (!has_selection()) selecting = 0;
                break;
            case EV_MENU:                       /* from the menu bar: like its Ctrl key */
                if (!dialog) key(e.x, MOD_CTRL | (e.x == 'S' ? MOD_SHIFT : 0));
                break;
            case EV_WHEEL:
                if (!dialog) {
                    top -= e.wheel * 3;
                    if (top > count - 1) top = count - 1;
                    if (top < 0) top = 0;
                }
                break;
            }
            c_ui_event(&ui, &e);
        }
        draw();
        c_ui_end(&ui);
        c_present(&win);
        if (want) {                     /* the system's Open / Save window */
            char p[256];
            int w = want;
            want = 0;
            if (w == 1) {
                if (c_open_dialog(&win, "Open", 0, p, sizeof(p))) load(p);
            } else if (c_save_dialog(&win, "Save", path[0] ? path : "Untitled.txt", p, sizeof(p)) && save(p) == 0) {
                if (after_save == 1) exit(0);
                if (after_save == 2) { clear_text(); path[0] = 0; update_title(); }
            }
            after_save = 0;
            draw();
            c_present(&win);
        }
    }
}
