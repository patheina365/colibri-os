/* Colibri SDK -- changing text: typing, undo, copy and paste, and reading and
   writing text files so that nothing in them changes but what was typed.

   The text lies in one piece of memory; a list says where its lines start.
   Every change is the same step: some bytes out, some bytes in (change_).
   Undo does the same step backwards. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "textview.h"

enum { TYPING = 1, RUBBING, OTHER };

static size_t offset(const CTextView *t, Place p) { return t->start[p.line] + (size_t)p.at; }
static Place place(const CTextView *t, size_t at) {
    int lo = 0, hi = t->lines - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (t->start[m] <= at) lo = m; else hi = m - 1; }
    return (Place){lo, (int)(at - t->start[lo])};
}

static void drop_changes(CTextView *t, int from) {
    while (t->changes > from) { t->changes--; free(t->change[t->changes].out); free(t->change[t->changes].in); }
}

void tv_forget_edits(CTextView *t) {
    drop_changes(t, 0);
    free(t->change);
    free(t->own);
    t->change = 0;
    t->own = 0;
    t->own_cap = 0;
    t->change_cap = t->done = t->saved = t->typing = t->crlf = t->tabs = t->code = 0;
}

/* The step: out_n bytes at `at` go, in_n bytes come. 0 = done, -1 = no memory (nothing has changed) */
static int put(CTextView *t, size_t at, size_t out_n, const char *in, size_t in_n) {
    int a = place(t, at).line, b = place(t, at + out_n).line, more = 0, k;
    size_t n = t->n - out_n + in_n, rest = t->n - at - out_n;
    for (size_t i = 0; i < in_n; i++) more += in[i] == '\n';
    if (!t->own || n + 1 > t->own_cap) {
        size_t cap = n + n / 4 + 4096;
        char *p = malloc(cap);
        if (!p) return -1;
        memcpy(p, t->text, t->n);
        free(t->own);
        t->own = p;
        t->own_cap = cap;
        t->text = p;
    }
    if (t->lines + more - (b - a) + 1 > t->line_cap) {
        int cap = t->line_cap * 2 + more + 64;
        size_t *p = realloc(t->start, (size_t)cap * sizeof(size_t));
        int *q;
        if (!p) return -1;
        t->start = p;
        if (t->state) {
            q = realloc(t->state, (size_t)cap * sizeof(int));
            if (!q) return -1;
            t->state = q;
        }
        t->line_cap = cap;
    }
    memmove(t->own + at + in_n, t->own + at + out_n, rest);
    if (in_n) memcpy(t->own + at, in, in_n);
    t->n = n;
    memmove(t->start + a + 1 + more, t->start + b + 1, (size_t)(t->lines - b) * sizeof(size_t));     /* (with the end mark) */
    t->lines += more - (b - a);
    k = a + 1;
    for (size_t i = 0; i < in_n; i++) if (in[i] == '\n') t->start[k++] = at + i + 1;
    for (int i = k; i <= t->lines; i++) t->start[i] = t->start[i] - out_n + in_n;
    tv_lines_changed(t, a, b - a + 1, more + 1);
    free(t->hit);                                                   /* what was found may be gone */
    t->hit = 0;
    t->hits = t->hit_at = 0;
    return 0;
}

static void cursor_to(CTextView *t, size_t at) { t->from = t->to = place(t, at); t->want_col = -1; }

/* A change that can be undone. kind TYPING and RUBBING go together with the one before */
static int change_(CTextView *t, size_t at, size_t out_n, const char *in, size_t in_n, int kind) {
    Change *c, *last = t->done ? &t->change[t->done - 1] : 0;
    Change n;
    int joins = 0;
    if (!out_n && !in_n) return 0;
    if (kind != OTHER && kind == t->typing && last && t->saved != t->done && c_millis() - t->typed < 2000)
        joins = kind == TYPING ? last->at + (size_t)last->in_n == at && !out_n
                               : at + out_n == last->at || at == last->at;
    memset(&n, 0, sizeof(n));
    n.at = at;
    n.out_n = (int)out_n;
    n.in_n = (int)in_n;
    n.from = t->from;
    n.to = t->to;
    n.joins = joins;
    n.out = malloc(out_n + 1);
    n.in = malloc(in_n + 1);
    if (t->done == t->change_cap) {
        Change *p = realloc(t->change, (size_t)(t->change_cap * 2 + 64) * sizeof(Change));
        if (!p) { free(n.out); free(n.in); return -1; }
        t->change = p;
        t->change_cap = t->change_cap * 2 + 64;
    }
    if (!n.out || !n.in) { free(n.out); free(n.in); return -1; }
    memcpy(n.out, t->text + at, out_n);
    if (in_n) memcpy(n.in, in, in_n);
    if (put(t, at, out_n, n.in, in_n) < 0) { free(n.out); free(n.in); c_notify("There is not enough memory for this"); return -1; }
    drop_changes(t, t->done);                                       /* what was undone is gone now */
    if (t->saved > t->done) t->saved = -1;
    c = &t->change[t->changes++];
    *c = n;
    t->done = t->changes;
    t->typing = kind;
    t->typed = c_millis();
    cursor_to(t, at + in_n);
    tv_show_cursor(t);
    return 0;
}

static int undo(CTextView *t) {
    int more = 1;
    if (!t->done) return 0;
    while (more && t->done) {
        Change *c = &t->change[t->done - 1];
        if (put(t, c->at, (size_t)c->in_n, c->out, (size_t)c->out_n) < 0) return 0;
        more = c->joins;
        t->done--;
        t->from = c->from;
        t->to = c->to;
    }
    t->typing = 0;
    tv_show_cursor(t);
    return 1;
}
static int redo(CTextView *t) {
    if (t->done == t->changes) return 0;
    do {
        Change *c = &t->change[t->done];
        if (put(t, c->at, (size_t)c->out_n, c->in, (size_t)c->in_n) < 0) return 0;
        t->done++;
        cursor_to(t, c->at + (size_t)c->in_n);
    } while (t->done < t->changes && t->change[t->done].joins);
    t->typing = 0;
    tv_show_cursor(t);
    return 1;
}

static void marked(const CTextView *t, size_t *a, size_t *b) {
    size_t x = offset(t, t->from), y = offset(t, t->to);
    *a = x < y ? x : y;
    *b = x < y ? y : x;
}

static void write_(CTextView *t, const char *in, size_t n, int kind) {
    size_t a, b;
    marked(t, &a, &b);
    change_(t, a, b - a, in, n, a == b ? kind : OTHER);
}

void c_textview_insert(CTextView *t, const char *text) {
    size_t n = strlen(text), k = 0;
    char *clean = malloc(n + 1);
    if (!(t->how & C_TEXT_EDIT) || !clean) { free(clean); return; }
    for (size_t i = 0; i < n; i++) if (text[i] != '\r') clean[k++] = text[i];       /* one kind of line end inside */
    write_(t, clean, k, OTHER);
    free(clean);
}

static void move(CTextView *t, int key, int mods) {
    int n, shift = mods & MOD_SHIFT, ctrl = mods & MOD_CTRL;
    const char *s = tv_get(t, t->to.line, &n);
    Place *c = &t->to;
    if (!shift && (key == K_LEFT || key == K_RIGHT) && (t->from.line != c->line || t->from.at != c->at)) {    /* to the end of what was marked */
        size_t a, b;
        marked(t, &a, &b);
        cursor_to(t, key == K_LEFT ? a : b);
        tv_show_cursor(t);
        return;
    }
    if (key != K_UP && key != K_DOWN && key != K_PAGE_UP && key != K_PAGE_DOWN) t->want_col = -1;
    switch (key) {
    case K_LEFT:
        if (c->at > 0) {
            c->at = c_utf8_prev(s, c->at);
            if (ctrl) { while (c->at > 0 && !TV_WORD(s[c->at])) c->at--; while (c->at > 0 && TV_WORD(s[c->at - 1])) c->at--; }
        } else if (c->line > 0) { c->line--; tv_get(t, c->line, &c->at); }
        break;
    case K_RIGHT:
        if (c->at < n) {
            if (ctrl) { while (c->at < n && TV_WORD(s[c->at])) c->at++; while (c->at < n && !TV_WORD(s[c->at])) c->at++; }
            else c->at = c_utf8_next(s, n, c->at);
        } else if (c->line < t->lines - 1) { c->line++; c->at = 0; }
        break;
    case K_UP: tv_cursor_rows(t, -1); break;
    case K_DOWN: tv_cursor_rows(t, 1); break;
    case K_PAGE_UP: case K_PAGE_DOWN: {
        int page = t->h / t->lh > 2 ? t->h / t->lh - 1 : 1;
        tv_cursor_rows(t, key == K_PAGE_UP ? -page : page);
        break;
    }
    case K_HOME:
        if (ctrl) *c = (Place){0, 0};
        else { int first = 0; while (first < n && (s[first] == ' ' || s[first] == '\t')) first++; c->at = c->at == first ? 0 : first; }   /* the text's start, then the line's */
        break;
    case K_END:
        if (ctrl) c->line = t->lines - 1;
        tv_get(t, c->line, &c->at);
        break;
    }
#undef WORD
    if (!shift) t->from = t->to;
    t->typing = 0;
    t->typed = c_millis();
    tv_show_cursor(t);
}

int c_textview_command(CTextView *t, int key) {                     /* 'z' undo, 'y' redo, 'x' cut, 'c' copy, 'v' paste, 'a' all */
    int edit = t->how & C_TEXT_EDIT;
    switch (key) {
    case 'a': c_textview_mark_all(t); return 1;
    case 'c': c_textview_do(t, C_VIEW_COPY, 0, 0); return 1;
    case 'x':
        if (!edit) return 0;
        c_textview_do(t, C_VIEW_COPY, 0, 0);
        write_(t, "", 0, OTHER);
        return 1;
    case 'v': {
        char *s = edit ? c_paste_text(0) : 0;
        if (s) c_textview_insert(t, s);
        free(s);
        return edit != 0;
    }
    case 'z': if (edit) undo(t); return edit != 0;
    case 'y': if (edit) redo(t); return edit != 0;
    }
    return 0;
}

int tv_edit_key(CTextView *t, const CEvent *e) {
    int key = e->key;
    size_t a, b;
    marked(t, &a, &b);
    if (e->mods & MOD_ALT) return 0;
    switch (key) {
    case K_LEFT: case K_RIGHT: case K_UP: case K_DOWN: case K_HOME: case K_END: case K_PAGE_UP: case K_PAGE_DOWN: move(t, key, e->mods); return 1;
    case K_ENTER: {                                                 /* the next line starts under the text of this one */
        char in[130] = "\n";
        int n, k = 1;
        const char *s = tv_get(t, place(t, a).line, &n);
        int at = place(t, a).at;
        for (int i = 0; i < at && i < n && k < 128 && (s[i] == ' ' || s[i] == '\t'); i++) in[k++] = s[i];
        write_(t, in, (size_t)k, OTHER);
        return 1;
    }
    case K_TAB:
        if (t->tabs) write_(t, "\t", 1, TYPING);
        else write_(t, "    ", (size_t)(4 - t->to.at % 4), TYPING);
        return 1;
    case K_BACKSPACE: case K_DELETE:
        if (a != b) { write_(t, "", 0, OTHER); return 1; }
        if (key == K_BACKSPACE && a > 0) { do a--; while (a > 0 && (t->text[a] & 0xC0) == 0x80); }
        if (key == K_DELETE && b < t->n) { do b++; while (b < t->n && (t->text[b] & 0xC0) == 0x80); }
        change_(t, a, b - a, "", 0, RUBBING);
        return 1;
    }
    if (e->mods & MOD_CTRL) {
        key = key < 128 ? tolower(key) : key;
        if (key == 'z' && (e->mods & MOD_SHIFT)) key = 'y';
        return c_textview_command(t, key);
    }
    if ((key >= 32 && key < 0x100 && key != 127) || key >= 0x2000) {
        char s[5];
        write_(t, s, (size_t)c_utf8_encode(s, key), TYPING);
        return 1;
    }
    return 0;
}

void c_textview_cursor(const CTextView *t, int *line, int *column) {
    int n;
    const char *s = tv_get((CTextView *)t, t->to.line, &n);
    *line = t->to.line + 1;
    *column = c_utf8_count(s, t->to.at < n ? t->to.at : n) + 1;
}

int c_textview_modified(const CTextView *t) { return t->done != t->saved; }
const char *c_textview_get(const CTextView *t, size_t *n) { *n = t->n; return t->text; }

/* --- Text files ------------------------------------------------------------------------ */
static void remove_cr(char *t, size_t *n) {
    size_t k = 0;
    for (size_t i = 0; i < *n; i++) if (!(t[i] == '\r' && i + 1 < *n && t[i + 1] == '\n')) t[k++] = t[i];
    *n = k;
    t[k] = 0;
}

int c_textview_load(CTextView *t, const char *path, size_t most, const char **why) {
    size_t n, len, back_n = 0, crs = 0, lfs = 0, tabs = 0, spaces = 0;
    int cut = 0, code, clean, crlf, big = 0;
    unsigned char *d = c_file_load(path, most, &n, &cut);
    const CFileType *type = c_file_type(path);
    const CCodeLang *lang = type ? c_code_lang(type->id) : 0;
    char *text, *back;
    const char *none;
    if (!why) why = &none;
    *why = "";
    if (!d || !type) { free(d); *why = c_tr("This file cannot be read."); return -1; }
    if (!lang && type->group == C_TYPE_VECTOR) lang = c_code_lang("xml");
    if (!lang && !strcmp(type->id, "gltf")) lang = c_code_lang("json");
    text = c_text_decode(d, n, &len, &code);
    if (!text) { free(d); *why = c_tr("This file is too big for the memory."); return -1; }
    for (size_t i = 0; i < len; i++) if (text[i] == '\n') { lfs++; if (i && text[i - 1] == '\r') crs++; if (i + 1 < len) { tabs += text[i + 1] == '\t'; spaces += text[i + 1] == ' '; } }
    crlf = crs && crs == lfs;
    if (crlf) remove_cr(text, &len);
    /* only what comes back exactly as it was may be changed here */
    back = cut || !c_is_text(d, n < 65536 ? n : 65536) ? 0 : c_text_encode(text, len, code, crlf, &back_n);
    clean = back && back_n == n && !memcmp(back, d, n);
    free(back);
    free(d);
    for (size_t i = 0, l = 0; i < len; i++) { l = text[i] == '\n' ? 0 : l + 1; if (l > LINE_MAX_) big = 1; }
    if (cut) *why = c_tr("The file is too big: only its start is shown.");
    else if (!clean) *why = c_tr("Not clean text: only for reading.");
    else if (big) *why = c_tr("It has a line that is too long to be changed here.");
    if (!clean || big) t->how &= ~C_TEXT_EDIT;
    if (c_textview_text(t, text, len, lang) < 0) { free(text); *why = c_tr("This file is too big for the memory."); return -1; }
    t->own = text;
    t->own_cap = len + 1;
    t->code = code;
    t->crlf = crlf;
    t->tabs = tabs > spaces || !strcmp(type->id, "make");
    return clean && !big ? 0 : 1;
}

int c_textview_save(CTextView *t, const char *path) {
    size_t n;
    char *d = c_text_encode(t->text ? t->text : "", t->n, t->code, t->crlf, &n);
    if (!d && t->code == C_ENC_LATIN1) {                            /* letters that old encoding does not have */
        d = c_text_encode(t->text, t->n, C_ENC_UTF8, t->crlf, &n);
        if (d) { t->code = C_ENC_UTF8; c_notify("Saved. The file now uses UTF-8, so that all its letters fit."); }
    }
    if (!d) return -1;
    if (c_save_file(path, d, n) < 0) { free(d); return -1; }
    free(d);
    t->saved = t->done;
    t->typing = 0;
    return 0;
}

/* Shown by its name: the colours fit the ending (after "Save as") */
void c_textview_named(CTextView *t, const char *name) {
    const CFileType *type = c_file_type_name(name);
    t->lang = type->group == C_TYPE_CODE ? c_code_lang(type->id) : 0;
    t->kind_line = -1;
    t->state_n = 0;
    if (t->lang && !t->state) t->state = malloc((size_t)t->line_cap * sizeof(int));
    if (t->state) { t->state[0] = 0; t->state_n = 1; }
    if (t->lang && !t->state) t->lang = 0;
    if (!t->lang) { free(t->state); t->state = 0; }
}

void c_textview_facts(const CTextView *t, const char *type, CViewInfo *info) {
    int words = 0, in_word = 0, lines = t->n ? t->lines - ((t->how & C_TEXT_EDIT) && t->lines > 1 && t->text[t->n - 1] == '\n') : 0;
    for (size_t i = 0; i < t->n; i++) { int sp = isspace((unsigned char)t->text[i]) != 0; if (!sp && !in_word) words++; in_word = !sp; }
    snprintf(info->kind, sizeof(info->kind), c_tr(lines == 1 ? "%s, %d line" : "%s, %d lines"), c_tr(type), lines);
    snprintf(info->facts, sizeof(info->facts), "%s\t%d\n%s\t%d\n%s\t%d\n%s\t%s\n%s\t%s\n", c_tr("Lines"), lines, c_tr("Words"), words,
             c_tr("Characters"), c_utf8_count(t->text, (int)t->n), c_tr("Letters as"), c_text_code_name(t->code),
             c_tr("Line ends"), t->crlf ? "Windows (CR LF)" : "Unix (LF)");
}
