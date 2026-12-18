/* PageBird -- the document: paragraphs with styled text, editing, undo,
   clipboard and the .page file format. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include "pagebird.h"

Style styles[MAX_STYLES];
int nstyles;
Para *paras;
int npara;
static int para_cap;
Pos cur, anc;
char doc_path[256];
int modified;
int typing_style = -1;

const char *const family_names[FAM_COUNT] = {"Inter", "Source Serif", "Nunito", "JetBrains Mono"};
const char *const kind_names[PK_COUNT] = {"Normal", "Title", "Heading 1", "Heading 2", "Heading 3"};
const int spacing_pct[4] = {115, 100, 150, 200};

#define INK C_RGB(24, 24, 28)

int style_id(Style s) {
    s.pad = 0;
    for (int i = 0; i < nstyles; i++)
        if (!memcmp(&styles[i], &s, sizeof(Style))) return i;
    if (nstyles == MAX_STYLES) return 0;            /* very unlikely: fall back to the default */
    styles[nstyles] = s;
    return nstyles++;
}

static int default_style(void) {
    Style s = {FAM_INTER, 12, 0, 0, INK, 0};
    return style_id(s);
}

void kind_style(int kind, Style *s) {
    s->flags &= ~ST_BOLD;
    switch (kind) {
    case PK_TITLE: s->size = 28; s->color = C_RGB(22, 30, 52); break;
    case PK_H1: s->size = 18; s->flags |= ST_BOLD; s->color = C_RGB(47, 84, 150); break;
    case PK_H2: s->size = 15; s->flags |= ST_BOLD; s->color = C_RGB(47, 84, 150); break;
    case PK_H3: s->size = 13; s->flags |= ST_BOLD; s->color = C_RGB(31, 56, 100); break;
    default: s->size = 12; s->color = INK; break;
    }
}

/* --- Paragraph storage --------------------------------------------------------- */
static void para_init(Para *p, int style) {
    memset(p, 0, sizeof(*p));
    p->cap = 32;
    p->t = malloc(p->cap);
    p->st = malloc(p->cap * sizeof(uint16_t));
    p->t[0] = 0;
    p->pstyle = (uint16_t)style;
}

static void para_free(Para *p) {
    pic_unref(p->pic);
    free(p->t); free(p->st); free(p->ln);
    memset(p, 0, sizeof(*p));
}

static void reserve(Para *p, int n) {
    if (n + 1 <= p->cap) return;
    p->cap = (n + 1) * 2;
    p->t = realloc(p->t, p->cap);
    p->st = realloc(p->st, p->cap * sizeof(uint16_t));
}

static void para_clone(Para *d, const Para *s) {
    *d = *s;
    d->cap = s->n + 1;
    d->t = malloc(d->cap);
    d->st = malloc(d->cap * sizeof(uint16_t));
    memcpy(d->t, s->t, s->n + 1);
    memcpy(d->st, s->st, s->n * sizeof(uint16_t));
    d->ln = 0; d->nln = d->lncap = d->valid = 0;
    if (d->pic) d->pic->refs++;
}

static void paras_insert(int at, const Para *p) {
    if (npara + 1 > para_cap) { para_cap = para_cap * 2 + 16; paras = realloc(paras, para_cap * sizeof(Para)); }
    memmove(paras + at + 1, paras + at, (npara - at) * sizeof(Para));
    paras[at] = *p;
    npara++;
}

static void paras_remove(int at) {
    para_free(&paras[at]);
    memmove(paras + at, paras + at + 1, (npara - at - 1) * sizeof(Para));
    npara--;
}

static void ins_bytes(Para *p, int at, const char *s, const uint16_t *st, int n, int style) {
    reserve(p, p->n + n);
    memmove(p->t + at + n, p->t + at, p->n - at + 1);
    memmove(p->st + at + n, p->st + at, (p->n - at) * sizeof(uint16_t));
    memcpy(p->t + at, s, n);
    for (int i = 0; i < n; i++) p->st[at + i] = st ? st[i] : (uint16_t)style;
    p->n += n;
    p->valid = 0;
}

static void del_bytes(Para *p, int a, int b) {
    if (b <= a) return;
    if (a == 0 && b >= p->n && p->n) p->pstyle = p->st[0];      /* emptied: keep the look for typing */
    memmove(p->t + a, p->t + b, p->n - b + 1);
    memmove(p->st + a, p->st + b, (p->n - b) * sizeof(uint16_t));
    p->n -= b - a;
    p->valid = 0;
}

static void clear_all(void) {
    while (npara) paras_remove(npara - 1);
}

void doc_new(void) {
    Para p;
    clear_all();
    para_init(&p, default_style());
    paras_insert(0, &p);
    cur.p = cur.b = 0;
    anc = cur;
    doc_path[0] = 0;
    modified = 0;
    typing_style = -1;
}

/* --- Positions -------------------------------------------------------------------- */
int next_char(const Para *p, int b) { return c_utf8_next(p->t, p->n, b); }
int prev_char(const Para *p, int b) { return c_utf8_prev(p->t, b); }
int is_space_at(const Para *p, int b) { return b < p->n && p->t[b] == ' '; }

int pos_cmp(Pos a, Pos b) { return a.p != b.p ? a.p - b.p : a.b - b.b; }
int has_sel(void) { return pos_cmp(cur, anc) != 0; }
void sel_range(Pos *a, Pos *b) {
    if (pos_cmp(cur, anc) < 0) { *a = cur; *b = anc; } else { *a = anc; *b = cur; }
}

int style_at(Pos q) {
    const Para *p = &paras[q.p];
    if (!p->n) return p->pstyle;
    if (q.b > 0) return p->st[q.b - 1];
    return p->st[0];
}

int cur_style(void) { return typing_style >= 0 ? typing_style : style_at(cur); }

/* --- Undo: a copy of the whole document before each change ---------------------- */
typedef struct { Para *p; int n; Pos cur, anc; } Snap;
#define UNDO_MAX 64
static Snap undos[UNDO_MAX], redos[UNDO_MAX];
static int nundo, nredo, last_kind, joins;

static Snap snap_take(void) {
    Snap s;
    s.n = npara;
    s.p = malloc(npara * sizeof(Para));
    for (int i = 0; i < npara; i++) para_clone(&s.p[i], &paras[i]);
    s.cur = cur; s.anc = anc;
    return s;
}

static void snap_free(Snap *s) {
    for (int i = 0; i < s->n; i++) para_free(&s->p[i]);
    free(s->p);
    s->p = 0; s->n = 0;
}

static void snap_restore(Snap *s) {
    clear_all();
    free(paras);
    paras = s->p; npara = para_cap = s->n;
    cur = s->cur; anc = s->anc;
    s->p = 0; s->n = 0;
    typing_style = -1;
}

static void stack_push(Snap *stack, int *n, Snap s) {
    if (*n == UNDO_MAX) {
        snap_free(&stack[0]);
        memmove(stack, stack + 1, (UNDO_MAX - 1) * sizeof(Snap));
        (*n)--;
    }
    stack[(*n)++] = s;
}

void undo_push(int kind) {
    modified = 1;
    if (kind && kind == last_kind && joins < 40) { joins++; return; }
    while (nredo) snap_free(&redos[--nredo]);
    stack_push(undos, &nundo, snap_take());
    last_kind = kind;
    joins = 0;
}

void undo_break(void) { last_kind = 0; }
int can_undo(void) { return nundo > 0; }
int can_redo(void) { return nredo > 0; }

int undo(void) {
    if (!nundo) return 0;
    stack_push(redos, &nredo, snap_take());
    snap_restore(&undos[--nundo]);
    last_kind = 0;
    modified = 1;
    return 1;
}

int redo(void) {
    if (!nredo) return 0;
    stack_push(undos, &nundo, snap_take());
    snap_restore(&redos[--nredo]);
    last_kind = 0;
    modified = 1;
    return 1;
}

static void undo_reset(void) {
    while (nundo) snap_free(&undos[--nundo]);
    while (nredo) snap_free(&redos[--nredo]);
    last_kind = 0;
}

/* --- Editing ----------------------------------------------------------------------- */
static void delete_range(Pos a, Pos b) {
    Para *P = &paras[a.p];
    if (a.p == b.p) del_bytes(P, a.b, b.b);
    else if (paras[b.p].pic) {              /* the selection ends just before a picture: it stays */
        del_bytes(P, a.b, P->n);
        for (int i = b.p - 1; i > a.p; i--) paras_remove(i);
        if (paras[a.p].pic) paras_remove(a.p);      /* a picture where it starts was marked */
    } else {
        Para *Q = &paras[b.p];
        del_bytes(P, a.b, P->n);
        ins_bytes(P, P->n, Q->t + b.b, Q->st + b.b, Q->n - b.b, 0);
        if (P->pic) { pic_unref(P->pic); P->pic = 0; }   /* the marked picture goes, the words stay */
        for (int i = b.p; i > a.p; i--) paras_remove(i);
    }
    paras[a.p].valid = 0;
    cur = anc = a;
}

void delete_sel(void) {
    Pos a, b;
    if (!has_sel()) return;
    sel_range(&a, &b);
    delete_range(a, b);
}

/* split the paragraph at the caret: the rest becomes a new paragraph */
static void split_here(void) {
    Para *P = &paras[cur.p], N;
    int st = cur.b < P->n ? P->st[cur.b] : style_at(cur);
    para_init(&N, st);
    N.align = P->align; N.list = P->list; N.kind = P->kind;
    N.spacing = P->spacing; N.indent = P->indent;
    if (cur.b == 0) { N.checked = P->checked; P->checked = 0; }   /* the tick stays with its words */
    if (cur.b >= P->n && P->kind != PK_NORMAL) {      /* after a heading comes normal text */
        Style s = styles[st];
        kind_style(PK_NORMAL, &s);
        N.kind = PK_NORMAL;
        N.pstyle = (uint16_t)style_id(s);
        if (typing_style >= 0) typing_style = N.pstyle;
    }
    ins_bytes(&N, 0, P->t + cur.b, P->st + cur.b, P->n - cur.b, 0);
    if (P->n && cur.b == 0) P->pstyle = P->st[0];
    del_bytes(P, cur.b, P->n);
    paras_insert(cur.p + 1, &N);
    cur.p++; cur.b = 0;
    anc = cur;
}

/* the caret is on a picture: go to the text after it (or a new empty line) */
static void leave_picture(int new_line) {
    Para N;
    if (!paras[cur.p].pic) return;
    if (!new_line && cur.p + 1 < npara && !paras[cur.p + 1].pic) { cur.p++; cur.b = 0; anc = cur; return; }
    para_init(&N, default_style());
    N.align = paras[cur.p].align;
    paras_insert(cur.p + 1, &N);
    cur.p++; cur.b = 0;
    anc = cur;
}

static void ins_plain(const char *s, int style) {
    while (*s) {
        const char *e = s;
        while (*e && *e != '\n') e++;
        if (e > s) {
            ins_bytes(&paras[cur.p], cur.b, s, 0, (int)(e - s), style);
            cur.b += (int)(e - s);
        }
        if (*e == '\n') { split_here(); e++; }
        s = e;
    }
    anc = cur;
}

void insert_text(const char *s) {
    int style = cur_style();
    undo_push(1);
    delete_sel();
    if (paras[cur.p].pic) { leave_picture(0); style = cur_style(); }
    ins_plain(s, style);
}

void enter_key(void) {
    Para *P;
    undo_push(0);
    delete_sel();
    if (paras[cur.p].pic) { leave_picture(1); return; }
    P = &paras[cur.p];
    if (!P->n && P->list) {                 /* empty list item: one level out, then the list ends */
        if (P->indent) P->indent--; else P->list = LS_NONE;
        P->valid = 0;
        return;
    }
    split_here();
}

static int word_left(const Para *p, int b) {
    while (b > 0 && p->t[b - 1] == ' ') b--;
    while (b > 0 && p->t[b - 1] != ' ') b = prev_char(p, b);
    return b;
}
static int word_right(const Para *p, int b) {
    while (b < p->n && p->t[b] != ' ') b = next_char(p, b);
    while (b < p->n && p->t[b] == ' ') b++;
    return b;
}

/* the picture at the caret is removed; the caret goes to what follows */
static void remove_picture(void) {
    int i = cur.p;
    undo_push(0);
    paras_remove(i);
    if (!npara) { Para N; para_init(&N, default_style()); paras_insert(0, &N); }
    if (i >= npara) { cur.p = npara - 1; cur.b = paras[cur.p].n; }
    else { cur.p = i; cur.b = 0; }
    anc = cur;
}

void delete_back(int word) {
    Para *P = &paras[cur.p];
    if (has_sel()) { undo_push(0); delete_sel(); return; }
    if (P->pic) { remove_picture(); return; }
    if (cur.b == 0 && cur.p > 0 && paras[cur.p - 1].pic && !P->pbreak && !P->list && !P->indent) {
        cur.p--; anc = cur;                 /* first only marks the picture before; once more removes it */
        return;
    }
    if (cur.b > 0) {
        Pos a = {cur.p, word ? word_left(P, cur.b) : prev_char(P, cur.b)};
        undo_push(2);
        delete_range(a, cur);
    } else if (P->pbreak) { undo_push(0); P->pbreak = 0; P->valid = 0; }
    else if (P->list) { undo_push(0); if (P->indent) P->indent--; else P->list = LS_NONE; P->valid = 0; }
    else if (P->indent) { undo_push(0); P->indent--; P->valid = 0; }
    else if (cur.p > 0) {
        Pos a = {cur.p - 1, paras[cur.p - 1].n};
        undo_push(0);
        if (!paras[a.p].n) {                    /* the one before is empty: just remove it */
            paras_remove(a.p);
            cur.p--; anc = cur;
        } else delete_range(a, cur);
    }
}

void delete_fwd(int word) {
    Para *P = &paras[cur.p];
    if (has_sel()) { undo_push(0); delete_sel(); return; }
    if (P->pic) { remove_picture(); return; }
    if (cur.b == P->n && cur.p + 1 < npara && paras[cur.p + 1].pic) { cur.p++; cur.b = 0; anc = cur; return; }
    if (cur.b < P->n) {
        Pos b = {cur.p, word ? word_right(P, cur.b) : next_char(P, cur.b)};
        undo_push(3);
        delete_range(cur, b);
    } else if (cur.p < npara - 1) {
        Pos b = {cur.p + 1, 0};
        undo_push(0);
        delete_range(cur, b);
    }
}

/* --- Formatting ------------------------------------------------------------------- */
void fn_flag(Style *s, int flag) { if (flag > 0) s->flags |= flag; else s->flags &= ~(-flag); }
void fn_family(Style *s, int f) { s->family = (uint8_t)f; }
void fn_size(Style *s, int size) { s->size = (uint8_t)size; }
void fn_color(Style *s, int color) { s->color = 0xFF000000u | (uint32_t)color; }
void fn_hilite(Style *s, int color) { s->hl = color ? 0xFF000000u | (uint32_t)color : 0; }
/* raised or lowered text: one of the two at a time */
void fn_script(Style *s, int flag) {
    s->flags &= ~(ST_SUPER | ST_SUB);
    if (flag > 0) s->flags |= flag;
}
static const int sizes[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 48, 60, 72};
void fn_grow(Style *s, int dir) {
    int i, n = (int)(sizeof(sizes) / sizeof(sizes[0]));
    if (dir > 0) { i = 0; while (i < n && sizes[i] <= s->size) i++; if (i < n) s->size = (uint8_t)sizes[i]; }
    else { i = n - 1; while (i >= 0 && sizes[i] >= s->size) i--; if (i >= 0) s->size = (uint8_t)sizes[i]; }
}

static int restyle(int id, StyleFn fn, int arg) {
    Style s = styles[id];
    fn(&s, arg);
    return style_id(s);
}

void apply_style(StyleFn fn, int arg) {
    Pos a, b;
    int last_old = -1, last_new = 0;
    if (!has_sel()) {
        typing_style = restyle(cur_style(), fn, arg);
        if (!paras[cur.p].n) { paras[cur.p].pstyle = (uint16_t)typing_style; paras[cur.p].valid = 0; }
        return;
    }
    undo_push(0);
    sel_range(&a, &b);
    for (int i = a.p; i <= b.p; i++) {
        Para *P = &paras[i];
        int from = i == a.p ? a.b : 0, to = i == b.p ? b.b : P->n;
        for (int k = from; k < to; k++) {
            if (P->st[k] != last_old) { last_old = P->st[k]; last_new = restyle(last_old, fn, arg); }
            P->st[k] = (uint16_t)last_new;
        }
        if (from == 0 && to >= P->n) P->pstyle = (uint16_t)restyle(P->pstyle, fn, arg);
        P->valid = 0;
    }
}

int sel_all_have(int flag) {
    Pos a, b;
    int any = 0;
    if (!has_sel()) return (styles[cur_style()].flags & flag) != 0;
    sel_range(&a, &b);
    for (int i = a.p; i <= b.p; i++) {
        Para *P = &paras[i];
        int from = i == a.p ? a.b : 0, to = i == b.p ? b.b : P->n;
        for (int k = from; k < to; k++) {
            if (!(styles[P->st[k]].flags & flag)) return 0;
            any = 1;
        }
    }
    return any || (styles[style_at(a)].flags & flag);
}

static void para_range(int *p0, int *p1) {
    Pos a, b;
    sel_range(&a, &b);
    *p0 = a.p;
    *p1 = b.p;
    if (b.p > a.p && b.b == 0) (*p1)--;      /* selection ending at a paragraph start leaves it out */
}

static void kind_fn(Style *s, int kind) { kind_style(kind, s); }

static void para_kind(Para *P, int kind) {
    int last_old = -1, last_new = 0;
    P->kind = (uint8_t)kind;
    if (kind != PK_NORMAL) P->list = LS_NONE;
    if (kind == PK_TITLE) P->align = AL_CENTER;
    else if (P->align == AL_CENTER && kind != PK_NORMAL) P->align = AL_LEFT;
    for (int k = 0; k < P->n; k++) {
        if (P->st[k] != last_old) { last_old = P->st[k]; last_new = restyle(last_old, kind_fn, kind); }
        P->st[k] = (uint16_t)last_new;
    }
    P->pstyle = (uint16_t)restyle(P->pstyle, kind_fn, kind);
    P->valid = 0;
}

void set_kind(int kind) {
    int p0, p1;
    undo_push(0);
    para_range(&p0, &p1);
    for (int i = p0; i <= p1; i++) para_kind(&paras[i], kind);
    typing_style = -1;
}

void set_align(int align) {
    int p0, p1;
    undo_push(0);
    para_range(&p0, &p1);
    for (int i = p0; i <= p1; i++) { paras[i].align = (uint8_t)align; paras[i].valid = 0; }
}

void toggle_list(int list) {
    int p0, p1, all = 1;
    undo_push(0);
    para_range(&p0, &p1);
    for (int i = p0; i <= p1; i++) if (paras[i].list != list) all = 0;
    for (int i = p0; i <= p1; i++) {
        paras[i].list = (uint8_t)(all ? LS_NONE : list);
        if (!all && paras[i].kind != PK_NORMAL) para_kind(&paras[i], PK_NORMAL);
        paras[i].valid = 0;
    }
}

void insert_page_break(void) {
    undo_push(0);
    delete_sel();
    if (cur.b > 0) split_here();
    paras[cur.p].pbreak = 1;
    paras[cur.p].valid = 0;
}


/* --- Paragraph settings ------------------------------------------------------------ */
void set_spacing(int sp) {
    int p0, p1;
    undo_push(0);
    para_range(&p0, &p1);
    for (int i = p0; i <= p1; i++) { paras[i].spacing = (uint8_t)sp; paras[i].valid = 0; }
}

void change_indent(int dir) {
    int p0, p1;
    undo_push(0);
    para_range(&p0, &p1);
    for (int i = p0; i <= p1; i++) {
        int v = paras[i].indent + dir;
        paras[i].indent = (uint8_t)(v < 0 ? 0 : v > MAX_INDENT ? MAX_INDENT : v);
        paras[i].valid = 0;
    }
}

void toggle_check(int p) {
    undo_push(0);
    paras[p].checked = !paras[p].checked;
    paras[p].valid = 0;
}

/* back to the plain look of the paragraph style (keeps the words) */
void clear_format(void) {
    Pos a, b;
    if (!has_sel()) {
        Style s = styles[cur_style()];
        kind_style(paras[cur.p].kind, &s);
        s.family = FAM_INTER; s.flags &= ST_BOLD; s.hl = 0;
        typing_style = style_id(s);
        return;
    }
    undo_push(0);
    sel_range(&a, &b);
    for (int i = a.p; i <= b.p; i++) {
        Para *P = &paras[i];
        Style s = {FAM_INTER, 12, 0, 0, INK, 0};
        int from = i == a.p ? a.b : 0, to = i == b.p ? b.b : P->n, id;
        kind_style(P->kind, &s);
        id = style_id(s);
        for (int k = from; k < to; k++) P->st[k] = (uint16_t)id;
        if (from == 0 && to >= P->n) P->pstyle = (uint16_t)id;
        P->valid = 0;
    }
}

/* letters to upper or lower case: ASCII and the Latin-1 letters (ä ö ü é ...), which keep their length */
static int case_of(int c, int upper) {
    if (c < 128) return upper ? toupper(c) : tolower(c);
    if (upper && c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (!upper && c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    return c;
}

void change_case(int mode) {
    Pos a, b;
    if (!has_sel()) {                       /* no selection: the word at the caret */
        Para *P = &paras[cur.p];
        int x = cur.b, y = cur.b;
        while (x > 0 && P->t[x - 1] != ' ') x = prev_char(P, x);
        while (y < P->n && P->t[y] != ' ') y = next_char(P, y);
        if (x == y) return;
        anc.p = cur.p; anc.b = x; cur.b = y;
    }
    undo_push(0);
    sel_range(&a, &b);
    for (int i = a.p; i <= b.p; i++) {
        Para *P = &paras[i];
        int from = i == a.p ? a.b : 0, to = i == b.p ? b.b : P->n, start = 1;
        for (int k = from; k < to; ) {
            const char *q = P->t + k;
            int c = c_utf8_decode(&q), len = (int)(q - (P->t + k)), up, nc;
            if (c == ' ') { start = 1; k += len; continue; }
            up = mode == 0 || (mode == 2 && start);
            nc = case_of(c, up);
            if (nc != c) {
                char enc[5];
                if (c_utf8_encode(enc, nc) == len) memcpy(P->t + k, enc, len);
            }
            start = 0;
            k += len;
        }
        P->valid = 0;
    }
}

/* --- Find and replace (not case-sensitive, inside one paragraph) --------------------- */
static int match_at(const Para *P, int k, const char *needle, int n) {
    if (k + n > P->n) return 0;
    for (int i = 0; i < n; i++) if (tolower((unsigned char)P->t[k + i]) != tolower((unsigned char)needle[i])) return 0;
    return 1;
}

int find_text(const char *needle, Pos from, Pos *a, Pos *b) {
    int n = (int)strlen(needle);
    if (!n) return 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = pass ? 0 : from.p; i < npara; i++) {
            Para *P = &paras[i];
            int k0 = (!pass && i == from.p) ? from.b : 0;
            if (pass && i > from.p) break;
            for (int k = k0; k + n <= P->n; k++)
                if (match_at(P, k, needle, n)) { a->p = b->p = i; a->b = k; b->b = k + n; return 1; }
        }
    }
    return 0;
}

static void replace_range(Para *P, int k, int n, const char *with) {
    int st = P->st[k], m = (int)strlen(with);
    del_bytes(P, k, k + n);
    ins_bytes(P, k, with, 0, m, st);
}

int replace_sel(const char *needle, const char *with) {
    Pos a, b;
    int n = (int)strlen(needle);
    if (!has_sel() || !n) return 0;
    sel_range(&a, &b);
    if (a.p != b.p || b.b - a.b != n || !match_at(&paras[a.p], a.b, needle, n)) return 0;
    undo_push(0);
    replace_range(&paras[a.p], a.b, n, with);
    cur.p = anc.p = a.p;
    anc.b = a.b;
    cur.b = a.b + (int)strlen(with);
    return 1;
}

int replace_all(const char *needle, const char *with) {
    int n = (int)strlen(needle), m = (int)strlen(with), count = 0;
    if (!n) return 0;
    for (int i = 0; i < npara; i++) {
        Para *P = &paras[i];
        for (int k = 0; k + n <= P->n; ) {
            if (!match_at(P, k, needle, n)) { k++; continue; }
            if (!count) undo_push(0);
            replace_range(P, k, n, with);
            count++;
            k += m;
        }
    }
    if (count) {
        if (cur.b > paras[cur.p].n) cur.b = paras[cur.p].n;
        while (cur.b > 0 && ((unsigned char)paras[cur.p].t[cur.b] & 0xC0) == 0x80) cur.b--;
        anc = cur;
    }
    return count;
}

/* --- Pictures ----------------------------------------------------------------------- */
static char *read_all(const char *file, long *len);
#define PIC_MAX 1800                        /* bigger photos are made smaller (memory, speed) */

static Pic *pic_make(const unsigned char *data, long len) {
    int w, h, alpha;
    uint32_t *px = c_image_decode(data, (size_t)len, &w, &h, &alpha);
    Pic *pc;
    if (!px || w <= 0 || h <= 0) { free(px); return 0; }
    if (w > PIC_MAX || h > PIC_MAX) {
        int nw = w >= h ? PIC_MAX : (int)((long)w * PIC_MAX / h), nh = w >= h ? (int)((long)h * PIC_MAX / w) : PIC_MAX;
        uint32_t *small = pic_scale(px, w, h, nw < 1 ? 1 : nw, nh < 1 ? 1 : nh);
        if (small) { free(px); px = small; w = nw < 1 ? 1 : nw; h = nh < 1 ? 1 : nh; }
    }
    pc = calloc(1, sizeof(Pic));
    pc->data = malloc(len);
    if (!pc->data) { free(px); free(pc); return 0; }
    memcpy(pc->data, data, len);
    pc->len = len;
    pc->refs = 1;
    pc->px = px; pc->w = w; pc->h = h;
    return pc;
}

void pic_unref(Pic *p) {
    if (!p || --p->refs > 0) return;
    free(p->data); free(p->px); free(p->cache);
    free(p);
}

int insert_picture(const char *file) {
    long len;
    char *d = read_all(file, &len);
    Pic *pc;
    Para N;
    if (!d) return -1;
    pc = pic_make((const unsigned char *)d, len);
    free(d);
    if (!pc) return -2;
    undo_push(0);
    delete_sel();
    if (paras[cur.p].pic) { cur.p++; cur.b = 0; }       /* after the marked picture */
    else if (cur.b > 0) split_here();                   /* in the middle of words: they are split */
    para_init(&N, default_style());
    N.pic = pc;
    N.align = AL_CENTER;
    N.pic_w = pc->w < Z0_TEXT_W ? pc->w : Z0_TEXT_W;
    if (N.pic_w < 16) N.pic_w = 16;
    paras_insert(cur.p, &N);
    cur.b = 0;                              /* the new picture is marked */
    anc = cur;
    if (cur.p == npara - 1) {               /* a line to go on writing below it */
        Para E;
        para_init(&E, default_style());
        paras_insert(npara, &E);
    }
    return 0;
}

void pic_grow(int dir) {
    Para *P = &paras[cur.p];
    if (!P->pic) return;
    undo_push(0);
    P->pic_w = dir > 0 ? P->pic_w * 5 / 4 + 1 : P->pic_w * 4 / 5;
    if (P->pic_w < 16) P->pic_w = 16;
    if (P->pic_w > Z0_TEXT_W) P->pic_w = Z0_TEXT_W;
    P->valid = 0;
}

/* --- Clipboard (inside PageBird, keeps the formatting) ------------------------------- */
static Para *clip;
static int nclip;

int clip_empty(void) { return nclip == 0; }

void copy_sel(void) {
    Pos a, b;
    if (!has_sel()) return;
    for (int i = 0; i < nclip; i++) para_free(&clip[i]);
    free(clip);
    sel_range(&a, &b);
    nclip = b.p - a.p + 1;
    clip = calloc(nclip, sizeof(Para));
    for (int i = a.p; i <= b.p; i++) {
        Para *c = &clip[i - a.p];
        int from = i == a.p ? a.b : 0, to = i == b.p ? b.b : paras[i].n;
        para_clone(c, &paras[i]);
        if (c->pic && i == b.p && i != a.p) { pic_unref(c->pic); c->pic = 0; }
        c->n = 0;
        ins_bytes(c, 0, paras[i].t + from, paras[i].st + from, to - from, 0);
        c->pbreak = 0;
    }
}

void cut_sel(void) {
    if (!has_sel()) return;
    copy_sel();
    undo_push(0);
    delete_sel();
}

void paste(void) {
    Para *P, tail;
    int at;
    if (!nclip) return;
    undo_push(0);
    delete_sel();
    typing_style = -1;
    for (int i = 0; i < nclip; i++) if (clip[i].pic) {     /* with pictures: whole paragraphs, before the caret's line */
        leave_picture(0);
        if (cur.b > 0) split_here();
        for (int k = 0, at = cur.p; k < nclip; k++) {
            Para c;
            if (k == nclip - 1 && !clip[k].pic && !clip[k].n) break;
            para_clone(&c, &clip[k]);
            paras_insert(at++, &c);
            cur.p++;
        }
        anc = cur;
        return;
    }
    P = &paras[cur.p];
    if (nclip == 1) {
        ins_bytes(P, cur.b, clip[0].t, clip[0].st, clip[0].n, 0);
        cur.b += clip[0].n;
        anc = cur;
        return;
    }
    para_clone(&tail, P);                  /* the rest of the line goes after the pasted part */
    del_bytes(&tail, 0, cur.b);
    del_bytes(P, cur.b, P->n);
    ins_bytes(P, P->n, clip[0].t, clip[0].st, clip[0].n, 0);
    at = cur.p;
    for (int i = 1; i < nclip; i++) {
        Para c;
        para_clone(&c, &clip[i]);
        paras_insert(at + i, &c);
    }
    P = &paras[at + nclip - 1];
    cur.p = at + nclip - 1;
    cur.b = P->n;
    ins_bytes(P, P->n, tail.t, tail.st, tail.n, 0);
    para_free(&tail);
    anc = cur;
}

/* --- Files ----------------------------------------------------------------------------
   .page is text you can read:
     PAGEBIRD 1
     STYLES <count>              then one line per style: family size flags RRGGBB
     PARAS <count>               then per paragraph:
     P kind align list pagebreak emptystyle bytes runs
     <the text bytes>            (exactly that many, then a line break)
     <style> <length> ...        one pair per run of equal style */
typedef struct { char *d; size_t n, cap; } Buf;
static void put(Buf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2 + 4096; b->d = realloc(b->d, b->cap); }
    memcpy(b->d + b->n, s, n);
    b->n += n;
    b->d[b->n] = 0;
}
static void putf(Buf *b, const char *fmt, long x1, long x2, long x3, long x4, long x5, long x6, long x7) {
    char t[160];
    int n = snprintf(t, sizeof(t), fmt, x1, x2, x3, x4, x5, x6, x7);
    put(b, t, n);
}

/* safely (c_save_file: a crash never loses the old file); frees the buffer */
static int save_buf(const char *file, Buf *b) {
    int r = c_save_file(file, b->d, b->n);
    free(b->d);
    return r;
}

int doc_save(const char *file) {
    Buf b = {0};
    int r;
    put(&b, "PAGEBIRD 1\n", 11);                 /* (sdk/lib/doctext.c reads this too: a new version or layout -> change it there) */
    putf(&b, "STYLES %ld\n", nstyles, 0, 0, 0, 0, 0, 0);
    for (int i = 0; i < nstyles; i++)
        putf(&b, "%ld %ld %ld %06lx %08lx\n", styles[i].family, styles[i].size, styles[i].flags, styles[i].color & 0xFFFFFF, styles[i].hl, 0, 0);
    putf(&b, "PARAS %ld\n", npara, 0, 0, 0, 0, 0, 0);
    for (int i = 0; i < npara; i++) {
        Para *P = &paras[i];
        int runs = 0;
        for (int k = 0; k < P->n; k++) if (!k || P->st[k] != P->st[k - 1]) runs++;
        putf(&b, "P %ld %ld %ld %ld %ld %ld %ld", P->kind, P->align, P->list, P->pbreak, P->pstyle, P->n, runs);
        putf(&b, " %ld %ld %ld %ld %ld\n", P->spacing, P->indent, P->checked, P->pic ? P->pic->len : 0, P->pic_w, 0, 0);
        put(&b, P->t, P->n);
        put(&b, "\n", 1);
        for (int k = 0; k < P->n; ) {
            int e = k;
            while (e < P->n && P->st[e] == P->st[k]) e++;
            putf(&b, "%ld %ld ", P->st[k], e - k, 0, 0, 0, 0, 0);
            k = e;
        }
        put(&b, "\n", 1);
        if (P->pic) {                       /* the picture file itself, then a line break */
            put(&b, (const char *)P->pic->data, P->pic->len);
            put(&b, "\n", 1);
        }
    }
    r = save_buf(file, &b);
    if (r == 0) { snprintf(doc_path, sizeof(doc_path), "%s", file); modified = 0; }
    return r;
}

int doc_export_txt(const char *file) {
    Buf b = {0};
    int num = 0;
    for (int i = 0; i < npara; i++) {
        Para *P = &paras[i];
        num = P->list == LS_NUMBER ? num + 1 : 0;
        for (int k = 0; k < P->indent; k++) put(&b, "    ", 4);
        if (P->list == LS_BULLET) put(&b, "\xE2\x80\xA2 ", 4);
        if (P->list == LS_CHECK) put(&b, P->checked ? "[x] " : "[ ] ", 4);
        if (P->list == LS_NUMBER) putf(&b, "%ld. ", num, 0, 0, 0, 0, 0, 0);
        if (P->pic) put(&b, "[Picture]", 9);
        put(&b, P->t, P->n);
        if (i < npara - 1) put(&b, "\n", 1);
    }
    if (!b.d) put(&b, "", 0);
    return save_buf(file, &b);
}

/* one line (up to the line break) for sscanf, so a missing number is not taken from the next line */
static const char *line_at(const char *s) {
    static char line[200];
    int n = 0;
    while (s[n] && s[n] != '\n' && n < (int)sizeof(line) - 1) { line[n] = s[n]; n++; }
    line[n] = 0;
    return line;
}

static char *read_all(const char *file, long *len) {
    FILE *f = fopen(file, "r");
    long n;
    char *d;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 64L * 1024 * 1024) { fclose(f); return 0; }
    d = malloc(n + 1);
    if (!d) { fclose(f); return 0; }
    n = (long)fread(d, 1, n, f);
    d[n] = 0;
    fclose(f);
    *len = n;
    return d;
}

static void loaded(const char *file) {
    undo_reset();
    cur.p = cur.b = 0;
    anc = cur;
    modified = 0;
    typing_style = -1;
    if (file) snprintf(doc_path, sizeof(doc_path), "%s", file);
    else doc_path[0] = 0;
}

int doc_load(const char *file) {
    long len;
    char *d = read_all(file, &len), *s, *end;
    int ns, np, *map = 0, ok = 0;
    Para *list = 0;
    if (!d) return -1;
    end = d + len;
    if (strncmp(d, "PAGEBIRD ", 9)) { free(d); return -2; }
    s = strchr(d, '\n');
    if (!s || sscanf(s + 1, "STYLES %d", &ns) != 1 || ns < 0 || ns > MAX_STYLES) goto bad;
    s = strchr(s + 1, '\n');
    map = malloc((ns + 1) * sizeof(int));
    for (int i = 0; i < ns; i++) {
        unsigned fam, size, flags, col, hl = 0;
        Style st;
        if (!s || sscanf(line_at(s + 1), "%u %u %u %x %x", &fam, &size, &flags, &col, &hl) < 4) goto bad;
        st.family = (uint8_t)(fam < FAM_COUNT ? fam : 0);
        st.size = (uint8_t)(size >= 4 && size <= 200 ? size : 12);
        st.flags = (uint8_t)(flags & 63);
        st.pad = 0;
        st.color = 0xFF000000u | col;
        st.hl = hl ? (0xFF000000u | hl) : 0;
        map[i] = style_id(st);
        s = strchr(s + 1, '\n');
    }
    if (!s || sscanf(s + 1, "PARAS %d", &np) != 1 || np < 1 || np > 10000000) goto bad;
    s = strchr(s + 1, '\n');
    list = calloc(np, sizeof(Para));
    for (int i = 0; i < np; i++) {
        int kind, align, lst, pb, ps, n, runs, k = 0, sp = 0, ind = 0, chk = 0, picn = 0, picw = 0;
        Para *P = &list[i];
        if (!s || sscanf(line_at(s + 1), "P %d %d %d %d %d %d %d %d %d %d %d %d", &kind, &align, &lst, &pb, &ps, &n, &runs,
                         &sp, &ind, &chk, &picn, &picw) < 7) goto bad;
        s = strchr(s + 1, '\n');
        if (!s || n < 0 || end - (s + 1) < n) goto bad;
        para_init(P, ps >= 0 && ps < ns ? map[ps] : 0);
        P->kind = (uint8_t)(kind >= 0 && kind < PK_COUNT ? kind : 0);
        P->align = (uint8_t)(align & 3);
        P->list = (uint8_t)(lst >= 0 && lst <= LS_CHECK ? lst : 0);
        P->spacing = (uint8_t)(sp >= 0 && sp < 4 ? sp : 0);
        P->indent = (uint8_t)(ind >= 0 && ind <= MAX_INDENT ? ind : 0);
        P->checked = (uint8_t)(chk != 0);
        P->pbreak = (uint8_t)(pb != 0);
        ins_bytes(P, 0, s + 1, 0, n, P->pstyle);
        for (int j = 0; j < n; j++) if (P->t[j] == '\n' || P->t[j] == '\r' || !P->t[j]) P->t[j] = ' ';
        s += 1 + n;                         /* now on the line break after the text */
        for (int r = 0; r < runs; r++) {
            char *e;
            long id = strtol(s + 1, &e, 10), cnt = strtol(e, &e, 10);
            if (e == s + 1) break;
            s = e - 1;
            for (long j = 0; j < cnt && k < n; j++) P->st[k++] = (uint16_t)(id >= 0 && id < ns ? map[id] : 0);
        }
        s = strchr(s + 1, '\n');
        if (picn > 0) {                     /* a picture: its file bytes follow */
            if (!s || end - (s + 1) < picn) goto bad;
            P->pic = pic_make((const unsigned char *)s + 1, picn);
            P->pic_w = picw > 0 ? picw : 300;
            s += 1 + picn;
            if (s >= end) s = 0;
        }
        if (!s && i < np - 1) goto bad;
        if (!s) s = end - 1;
    }
    clear_all();
    free(paras);
    paras = list; npara = para_cap = np;
    list = 0;
    ok = 1;
    loaded(file);
bad:
    if (list) { for (int i = 0; i < np; i++) if (list[i].t) para_free(&list[i]); free(list); }
    free(map);
    free(d);
    return ok ? 0 : -2;
}

int doc_import_txt(const char *file) {
    long len;
    char *d = read_all(file, &len), *s;
    int st = default_style();
    if (!d) return -1;
    clear_all();
    s = d;
    for (;;) {
        Para P;
        char *e = s;
        while (*e && *e != '\n') e++;
        para_init(&P, st);
        for (char *q = s; q < e; q++) {
            if (*q == '\r') continue;
            if (*q == '\t') ins_bytes(&P, P.n, "    ", 0, 4, st);
            else if ((unsigned char)*q >= 32 || (unsigned char)*q >= 0x80) ins_bytes(&P, P.n, q, 0, 1, st);
        }
        paras_insert(npara, &P);
        if (!*e) break;
        s = e + 1;
    }
    free(d);
    loaded(0);
    return 0;
}

/* --- An example document (File > Open Example) --------------------------------------- */
static void add_para(int kind, int align, int list, const char *text, int extra_flags, CColor color) {
    Para P;
    Style s = {FAM_INTER, 12, 0, 0, INK, 0};
    kind_style(kind, &s);
    s.flags |= (uint8_t)extra_flags;
    if (color) s.color = color;
    para_init(&P, style_id(s));
    P.kind = (uint8_t)kind; P.align = (uint8_t)align; P.list = (uint8_t)list;
    ins_bytes(&P, 0, text, 0, (int)strlen(text), P.pstyle);
    paras_insert(npara, &P);
}

static void style_word(int p, const char *word, StyleFn fn, int arg) {
    char *at = strstr(paras[p].t, word);
    if (!at) return;
    anc.p = cur.p = p;
    anc.b = (int)(at - paras[p].t);
    cur.b = anc.b + (int)strlen(word);
    apply_style(fn, arg);
}

void doc_sample(void) {
    clear_all();
    add_para(PK_TITLE, AL_CENTER, 0, "Welcome to PageBird", 0, 0);
    add_para(PK_NORMAL, AL_CENTER, 0, "A word processor for Colibri OS", ST_ITALIC, C_RGB(110, 114, 124));
    add_para(PK_H1, AL_LEFT, 0, "Writing made simple", 0, 0);
    add_para(PK_NORMAL, AL_JUSTIFY, 0, "PageBird lets you write letters, homework, stories and reports. "
             "Text flows onto white A4 pages by itself, just like on paper. Mark words and make them bold, "
             "italic or underlined, give them a colour or a different font, and change their size.", 0, 0);
    add_para(PK_H2, AL_LEFT, 0, "What you can do", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, LS_BULLET, "Headings, titles and normal text", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, LS_BULLET, "Lists with bullets or numbers", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, LS_BULLET, "Left, centred, right or justified text", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, LS_BULLET, "Undo and redo, copy and paste", 0, 0);
    add_para(PK_H2, AL_LEFT, 0, "Three steps to your first document", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, LS_NUMBER, "Choose File > New.", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, LS_NUMBER, "Type your text and format it with the toolbar.", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, LS_NUMBER, "Save it with Ctrl+S.", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, 0, "", 0, 0);
    add_para(PK_NORMAL, AL_LEFT, 0, "Fonts: Inter, Source Serif, Nunito and JetBrains Mono.", 0, 0);
    loaded(0);
    style_word(3, "bold", fn_flag, ST_BOLD);
    style_word(3, "italic", fn_flag, ST_ITALIC);
    style_word(3, "underlined", fn_flag, ST_UNDER);
    style_word(3, "colour", fn_color, 0xE0533A);
    style_word(3, "different font", fn_family, FAM_SERIF);
    style_word(3, "size", fn_size, 16);
    style_word(14, "Source Serif", fn_family, FAM_SERIF);
    style_word(14, "Nunito", fn_family, FAM_NUNITO);
    style_word(14, "JetBrains Mono", fn_family, FAM_MONO);
    loaded(0);
}

/* --- Templates (File > New from Template) ---------------------------------------------- */
/* today's date ("11 December 2026"), or with what = 1 the time ("14:05") */
void date_text(char *out, int max, int what) {
    static const char *const months[12] = {"January", "February", "March", "April", "May", "June", "July",
                                           "August", "September", "October", "November", "December"};
    time_t t = time(0);
    struct tm *tm = localtime(&t);
    if (!tm || tm->tm_mon < 0 || tm->tm_mon > 11) snprintf(out, max, what ? "00:00" : "Date");
    else if (what) snprintf(out, max, "%02d:%02d", tm->tm_hour, tm->tm_min);
    else snprintf(out, max, "%d %s %d", tm->tm_mday, months[tm->tm_mon], tm->tm_year + 1900);
}

void doc_template(int t) {
    char date[40];
    date_text(date, sizeof(date), 0);
    clear_all();
    if (t == 0) {                               /* a letter */
        add_para(PK_NORMAL, AL_RIGHT, 0, "Your Name", ST_BOLD, 0);
        add_para(PK_NORMAL, AL_RIGHT, 0, "Street 1", 0, 0);
        add_para(PK_NORMAL, AL_RIGHT, 0, "12345 Town", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "Recipient Name", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "Their Street 2", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "67890 Their Town", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "", 0, 0);
        add_para(PK_NORMAL, AL_RIGHT, 0, date, 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "Subject of the letter", ST_BOLD, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "Dear ...,", 0, 0);
        add_para(PK_NORMAL, AL_JUSTIFY, 0, "Write your letter here. Click into this text, mark it and simply type over it.", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "Kind regards,", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, "Your Name", 0, 0);
    } else if (t == 1) {                        /* a report */
        add_para(PK_TITLE, AL_CENTER, 0, "Report Title", 0, 0);
        add_para(PK_NORMAL, AL_CENTER, 0, date, ST_ITALIC, C_RGB(110, 114, 124));
        add_para(PK_H1, AL_LEFT, 0, "Introduction", 0, 0);
        add_para(PK_NORMAL, AL_JUSTIFY, 0, "What is this report about? Write a few sentences that make the reader curious.", 0, 0);
        add_para(PK_H1, AL_LEFT, 0, "Main Part", 0, 0);
        add_para(PK_H2, AL_LEFT, 0, "First Point", 0, 0);
        add_para(PK_NORMAL, AL_JUSTIFY, 0, "Explain the first point here.", 0, 0);
        add_para(PK_H2, AL_LEFT, 0, "Second Point", 0, 0);
        add_para(PK_NORMAL, AL_JUSTIFY, 0, "Explain the second point here.", 0, 0);
        add_para(PK_H1, AL_LEFT, 0, "Summary", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, LS_BULLET, "The most important result", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, LS_BULLET, "Another thing to remember", 0, 0);
    } else {                                    /* a to-do list */
        add_para(PK_H1, AL_LEFT, 0, "To Do", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, 0, date, ST_ITALIC, C_RGB(110, 114, 124));
        add_para(PK_NORMAL, AL_LEFT, LS_CHECK, "Click the box to tick something off", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, LS_CHECK, "Press Enter for a new line with a box", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, LS_CHECK, "Press Tab to make a smaller step under it", 0, 0);
        add_para(PK_NORMAL, AL_LEFT, LS_CHECK, "This one is done already", 0, 0);
        paras[npara - 1].checked = 1;
        paras[npara - 2].indent = 1;
    }
    loaded(0);
}
