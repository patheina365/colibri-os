/* CountBird -- spreadsheets for Colibri OS.
   Start with a file: CountBird /documents/budget.count (argv[1]); opens .csv too.

   A sheet has the columns A-Z and the rows 1-999. A cell holds what was typed:
   text, a number ("12.5", "-3", "15%") or a formula ("=SUM(A1:A4)*2").
   Formulas know + - * / ^ %, brackets, comparisons (= <> < > <= >=) and
   SUM AVERAGE MIN MAX COUNT PRODUCT AND OR NOT IF ABS ROUND INT SQRT MOD POWER PI.
   Everything is worked out again after every change. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <dirent.h>
#include <time.h>
#include <colibri.h>

#define COLS 26
#define ROWS 999
#define NCELLS (COLS * ROWS)
#define MAXTEXT 256
#define MAXDEPTH 300

/* layout (points) */
#define TOP C_OFFICE_TOP        /* tabs and ribbon (sdk/lib/office.c, the same as PowerBird) */
#define FBAR_H 36               /* formula bar (flat: the sheet gets the room) */
#define FIELD_H 28              /* name box and formula field */
#define GY (TOP + FBAR_H)       /* grid starts here (column letters) */
#define HEAD_W 50               /* row numbers */
#define HEAD_H 26               /* column letters */
#define ROW_H 26
#define DEF_COL_W 110
#define MIN_COL_W 30
#define STATUS_H C_OFFICE_STATUS_H
#define CELLS_Y (GY + HEAD_H)

enum { V_EMPTY, V_NUM, V_TEXT, V_ERR };
enum { E_NONE, E_VALUE, E_DIV, E_REF, E_NAME, E_CIRC, E_SYNTAX, E_NUM, E_NA };
static const char *const err_name[] = {"", "#VALUE!", "#DIV/0!", "#REF!", "#NAME?", "#CIRC!", "#ERROR!", "#NUM!", "#N/A"};

/* style: bits 0-2 number format, bit 3 bold, bits 4-5 alignment, bit 6 underline, bit 7 strike,
   bits 8-15 fill colour, bits 16-23 text colour (numbers in the colour list, 0 = none) */
enum { F_GENERAL, F_FIXED, F_PERCENT, F_THOUSANDS, F_CURRENCY, F_DOLLAR, F_DATE };
enum { A_AUTO, A_LEFT, A_CENTER, A_RIGHT };
#define S_FMT(s) ((s) & 7)
#define S_BOLD(s) (((s) >> 3) & 1)
#define S_ALIGN(s) (((s) >> 4) & 3)
#define S_UNDER(s) (((s) >> 6) & 1)
#define S_STRIKE(s) (((s) >> 7) & 1)
#define S_FILL(s) (((s) >> 8) & 255)
#define S_INK(s) (((s) >> 16) & 255)
#define S_WRAP(s) (((s) >> 24) & 1)   /* bit 24: long text goes on in more lines */
#define WRAP_BIT (1u << 24)
#define S_LOOK (0xFF | WRAP_BIT)      /* the bits saved as a number; the colours are saved as colours */

static CColor colors[256];              /* the colours in use (all sheets); 0 = none */
static int ncolors = 1;
static int need_recalc = 1;
static unsigned layout_ver = 1;         /* goes up when cells, widths or the sheet change (row heights) */
static int show_formulas;               /* View: formulas instead of their results */
static double usd_eur = 0.86;           /* 1 US dollar in euros (set by the user: no internet) */
/* colour rules: a cell's look depends on what is in it ("> 1000: green", "contains paid: whole row").
   The numbers are in the files: new kinds go at the end. */
enum { RULE_GT, RULE_LT, RULE_BETWEEN, RULE_EQ, RULE_NE, RULE_GE, RULE_LE, RULE_OUTSIDE,
       RULE_HAS, RULE_HAS_NOT, RULE_STARTS, RULE_ENDS, RULE_IS, RULE_EMPTY, RULE_FILLED, RULE_TEXT,
       RULE_TODAY, RULE_BEFORE, RULE_AFTER, RULE_PAST, RULE_NEXT, RULE_LAST, RULE_MONTH, RULE_WEEKEND,
       RULE_TWICE, RULE_ONCE, RULE_TOP, RULE_BOTTOM, RULE_ABOVE, RULE_BELOW,
       RULE_SCALE, RULE_SCALE_UP, RULE_SCALE_DOWN, RULE_BARS,
       RULE_FORMULA, RULE_NUMBER, RULE_ERROR, RULE_KINDS };
enum { LOOK_LETTERS = 1, LOOK_BOLD = 2, LOOK_STRIKE = 4, LOOK_ROW = 8 };     /* what the rule changes */
#define RULE_TEXT_MAX 96
typedef struct { int c0, r0, c1, r1, op; double a, b; CColor fill; unsigned look; char t[RULE_TEXT_MAX]; } Rule;
#define MAXRULES 64

/* cells joined into one (Merge) and pictures of the numbers (Chart) */
typedef struct { int c0, r0, c1, r1; } Merge;
#define MAXMERGES 128
enum { CH_BAR, CH_LINE, CH_PIE };
typedef struct { int type, c0, r0, c1, r1, col, row, dx, dy, w, h; } Chart;
#define MAXCHARTS 16

/* A file holds sheets ("Sheet1", "January", ...), each with its own cells */
typedef struct {
    char name[32];
    char *cell[NCELLS];                 /* what was typed (0 = empty) */
    unsigned style[NCELLS];
    unsigned char kind[NCELLS], err[NCELLS], state[NCELLS];
    double val[NCELLS];
    char *tres[NCELLS];                 /* the text a formula gave ("=IF(A1>5,"big","small")") */
    int colw[COLS];
    short rowh[ROWS];                   /* row heights (taller for wrapped text) */
    Rule rules[MAXRULES];
    int n_rules;
    Merge merges[MAXMERGES];
    int n_merges;
    Chart charts[MAXCHARTS];
    int n_charts;
    int fz_rows, fz_cols;               /* rows on top and columns on the left that stay when scrolling */
    int cc, cr, ec, er, top_row, left_col;      /* kept while another sheet is shown */
} Sheet;
#define MAXSHEETS 32
static Sheet *sheets[MAXSHEETS];
static int nsheets, cur;                /* the sheet on screen */
static Sheet *S;                        /* = sheets[cur] */
static Sheet *D;                        /* the sheet whose cells are being looked at (formulas on other sheets) */
static char **cell, **tres;
static unsigned *style;
static unsigned char *kind, *err, *state;
static double *val;
static int *colw;
static short *rowh;
static Rule *rules;
static Merge *merges;
static Chart *charts;
#define nrules (S->n_rules)
#define nmerges (S->n_merges)
#define ncharts (S->n_charts)
#define freeze_rows (S->fz_rows)
#define freeze_cols (S->fz_cols)

/* look at the cells of sheet s (for formulas that point to another sheet) */
static void bind_data(Sheet *s) {
    D = s;
    cell = s->cell; tres = s->tres; style = s->style;
    kind = s->kind; err = s->err; state = s->state; val = s->val;
}

static CWindow win;
static CUi ui;
static CMenu cmenu;
static COffice of;                      /* tabs, ribbon, popups, status bar: the same as PowerBird */
static CUi dead;                        /* no clicks: for the ribbon while a popup or dialog is open */
static int tab;                         /* Home, Insert, Formulas, Data */
static int start_screen;                /* choose a template first */

/* selection: the active cell (cc, cr) and the other corner (ec, er) */
static int cc, cr, ec, er;
static int top_row, left_col;
static int modified;
static char path[256];

/* editing a cell */
static int editing, emode;              /* emode 0: typed fresh (arrows finish), 1: arrows move the cursor */
static char ebuf[MAXTEXT];
static int ecur;
static int pt_start = -1, pt_len;       /* a reference put in by clicking (pointing) */
static int pt_c, pt_r;

/* mouse */
static int drag;                        /* 1 selecting, 2 pointing, 3 column width, 4 fill handle, 5 chart, 6 chart size */
static int chart_sel = -1;              /* the chosen chart (-1 = none) */
static int drag_col, drag_x0, drag_w0;
static unsigned long long last_click;
static int last_click_c = -1, last_click_r = -1;

/* messages, dialogs */
static char message[160];
static unsigned long long message_until;
enum { D_NONE, D_OPEN, D_SAVE, D_EXPORT, D_CONFIRM, D_FIND, D_HELP, D_RATE, D_RULES, D_SHEET_NAME, D_DEL_SHEET };
static int dialog, after_confirm;       /* after_confirm: 1 quit, 2 new, 3 open */
static int pending_file;                /* D_OPEN / D_SAVE / D_EXPORT: the system window comes after drawing */
static char find_text[128];
static char rate_text[32];
static char sheet_text[32];             /* the new name of a sheet */

static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }

static void say(const char *t) {
    snprintf(message, sizeof(message), "%s", t);
    message_until = c_millis() + 3000;
}

/* the number of a colour in the list (added when new); 0 = none */
static unsigned color_index(CColor c) {
    if (c == C_OFFICE_COLOR_NONE || c == C_OFFICE_COLOR_AUTO) return 0;
    c |= 0xFF000000u;
    for (int k = 1; k < ncolors; k++) if (colors[k] == c) return (unsigned)k;
    if (ncolors >= 256) return 0;
    colors[ncolors] = c;
    return (unsigned)ncolors++;
}

static void cell_name(int c, int r, char *out) { sprintf(out, "%c%d", 'A' + c, r + 1); }

/* ======================================================================== */
/* History: every change of a cell, grouped by action (for Undo and Redo)   */
/* ======================================================================== */
typedef struct { int i; char *before, *after; unsigned sb, sa; int group; Sheet *sh; } Change;
static Change *hist;
static int hist_n, hist_pos, hist_cap, group_id;

static char *dup_or_0(const char *s) { return s && s[0] ? strdup(s) : 0; }

static void raw_set(int i, const char *t, unsigned s) {
    free(cell[i]);
    free(tres[i]);
    tres[i] = 0;
    cell[i] = dup_or_0(t);
    layout_ver++;
    style[i] = s;
    need_recalc = 1;
}

static void begin_group(void) { group_id++; }

static void drop_redo(void) {
    while (hist_n > hist_pos) { hist_n--; free(hist[hist_n].before); free(hist[hist_n].after); }
}

/* the one way to change a cell: remembered for Undo */
static void set_cell(int i, const char *t, unsigned s) {
    const char *old = cell[i] ? cell[i] : "";
    if (!t) t = "";
    if (!strcmp(old, t) && style[i] == s) return;
    drop_redo();
    if (hist_n >= 30000) {                      /* too long: forget the oldest action */
        int g = hist[0].group, k = 0;
        while (k < hist_n && hist[k].group == g) { free(hist[k].before); free(hist[k].after); k++; }
        memmove(hist, hist + k, (hist_n - k) * sizeof(Change));
        hist_n -= k;
        hist_pos = hist_n;
    }
    if (hist_n >= hist_cap) { hist_cap = hist_cap * 2 + 256; hist = realloc(hist, hist_cap * sizeof(Change)); }
    hist[hist_n].i = i;
    hist[hist_n].before = dup_or_0(old);
    hist[hist_n].after = dup_or_0(t);
    hist[hist_n].sb = style[i];
    hist[hist_n].sa = s;
    hist[hist_n].group = group_id;
    hist[hist_n].sh = D;
    hist_n++;
    hist_pos = hist_n;
    raw_set(i, t, s);
    modified = 1;
}

static void select_cell(int c, int r);
static void show_sheet(int k);

/* behind the n-th separator (0 = there are not so many) */
static const char *after_field(const char *s, char sep, int n) {
    while (n-- > 0) { s = strchr(s, sep); if (!s) return 0; s++; }
    return s;
}

/* joined cells (i = -1) and colour rules (i = -2) are remembered as text: their whole list */
#define EXTRA_MERGES (-1)
#define EXTRA_RULES (-2)
static char *extra_text(Sheet *s, int which) {
    int n = which == EXTRA_MERGES ? s->n_merges : which == -3 ? s->n_charts : s->n_rules, k;
    char *out = malloc((size_t)n * (160 + 2 * RULE_TEXT_MAX) + 2), *o = out;
    *o = 0;
    for (k = 0; k < n; k++) {
        if (which == EXTRA_MERGES) o += sprintf(o, "%d %d %d %d;", s->merges[k].c0, s->merges[k].r0, s->merges[k].c1, s->merges[k].r1);
        else if (which == -3) {
            Chart *h = &s->charts[k];
            o += sprintf(o, "%d %d %d %d %d %d %d %d %d %d %d;", h->type, h->c0, h->r0, h->c1, h->r1, h->col, h->row, h->dx, h->dy, h->w, h->h);
        } else {
            Rule *u = &s->rules[k];
            o += sprintf(o, "%d %d %d %d %d %.17g %.17g %u %u ", u->c0, u->r0, u->c1, u->r1, u->op, u->a, u->b, (unsigned)u->fill, u->look);
            for (const char *q = u->t; *q; q++) o += sprintf(o, "%02x", (unsigned char)*q);    /* it may hold a ';' */
            *o++ = ';';
            *o = 0;
        }
    }
    return out;
}

static void extra_set(Sheet *s, int which, const char *t) {
    int n = 0;
    while (t && *t) {
        if (which == EXTRA_MERGES && n < MAXMERGES) {
            Merge *m = &s->merges[n];
            if (sscanf(t, "%d %d %d %d", &m->c0, &m->r0, &m->c1, &m->r1) == 4) n++;
        } else if (which == -3 && n < MAXCHARTS) {
            Chart *h = &s->charts[n];
            if (sscanf(t, "%d %d %d %d %d %d %d %d %d %d %d", &h->type, &h->c0, &h->r0, &h->c1, &h->r1, &h->col, &h->row,
                       &h->dx, &h->dy, &h->w, &h->h) == 11) n++;
        } else if (which == EXTRA_RULES && n < MAXRULES) {
            Rule *u = &s->rules[n];
            unsigned f;
            const char *hex = after_field(t, ' ', 9);
            int len = 0;
            if (hex && sscanf(t, "%d %d %d %d %d %lf %lf %u %u", &u->c0, &u->r0, &u->c1, &u->r1, &u->op, &u->a, &u->b, &f, &u->look) == 9) {
                u->fill = f;
                for (; len < RULE_TEXT_MAX - 1 && isxdigit((unsigned char)hex[0]); hex += 2) {
                    char two[3] = {hex[0], hex[1], 0};
                    u->t[len++] = (char)strtoul(two, 0, 16);
                }
                u->t[len] = 0;
                n++;
            }
        }
        t = strchr(t, ';');
        if (t) t++;
    }
    if (which == EXTRA_MERGES) s->n_merges = n; else if (which == -3) s->n_charts = n; else s->n_rules = n;
    layout_ver++;
}

/* call after changing the list; before = extra_text() from before the change */
static void remember_extra(int which, char *before) {
    char *after = extra_text(S, which);
    if (!strcmp(before, after)) { free(before); free(after); return; }
    drop_redo();
    if (hist_n >= hist_cap) { hist_cap = hist_cap * 2 + 256; hist = realloc(hist, hist_cap * sizeof(Change)); }
    hist[hist_n].i = which;
    hist[hist_n].before = before;
    hist[hist_n].after = after;
    hist[hist_n].sb = hist[hist_n].sa = 0;
    hist[hist_n].group = group_id;
    hist[hist_n].sh = S;
    hist_n++;
    hist_pos = hist_n;
    modified = 1;
    layout_ver++;
}

static int sheet_number(const Sheet *s) {
    for (int k = 0; k < nsheets; k++) if (sheets[k] == s) return k;
    return 0;
}

/* after Undo or Redo: show the sheet and the cell that changed */
static void show_change(Sheet *sh, int last) {
    bind_data(S);
    if (!sh) return;
    if (sh != S) show_sheet(sheet_number(sh));
    if (last >= 0) select_cell(last % COLS, last / COLS);
}

static void undo(void) {
    int g, last = -1;
    Sheet *sh = 0;
    if (hist_pos == 0) { say("Nothing to undo"); return; }
    g = hist[hist_pos - 1].group;
    while (hist_pos > 0 && hist[hist_pos - 1].group == g) {
        Change *h = &hist[--hist_pos];
        bind_data(h->sh);
        if (h->i < 0) extra_set(h->sh, h->i, h->before);
        else { raw_set(h->i, h->before, h->sb); last = h->i; }
        sh = h->sh;
    }
    show_change(sh, last);
    modified = 1;
}

static void redo(void) {
    int g, last = -1;
    Sheet *sh = 0;
    if (hist_pos >= hist_n) { say("Nothing to redo"); return; }
    g = hist[hist_pos].group;
    while (hist_pos < hist_n && hist[hist_pos].group == g) {
        Change *h = &hist[hist_pos++];
        bind_data(h->sh);
        if (h->i < 0) extra_set(h->sh, h->i, h->after);
        else { raw_set(h->i, h->after, h->sa); last = h->i; }
        sh = h->sh;
    }
    show_change(sh, last);
    modified = 1;
}

static void clear_history(void) {
    hist_pos = 0;
    drop_redo();
}

/* ======================================================================== */
/* Formulas                                                                 */
/* ======================================================================== */

/* "A1", "$B$12": returns the length (0 = no reference). A row outside the
   sheet gives *r = -1 (shown as #REF!). */
static int parse_ref(const char *s, int *c, int *r, int *absc, int *absr) {
    int i = 0, n = 0;
    int ac = 0, ar = 0;
    if (s[i] == '$') { ac = 1; i++; }
    if (!isalpha((unsigned char)s[i])) return 0;
    *c = toupper((unsigned char)s[i]) - 'A';
    i++;
    if (isalpha((unsigned char)s[i])) return 0;          /* only one letter: A-Z */
    if (s[i] == '$') { ar = 1; i++; }
    if (!isdigit((unsigned char)s[i])) return 0;
    while (isdigit((unsigned char)s[i])) { if (n < 1000000) n = n * 10 + s[i] - '0'; i++; }
    if (isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '(') return 0;
    *r = (n >= 1 && n <= ROWS) ? n - 1 : -1;
    if (absc) *absc = ac;
    if (absr) *absr = ar;
    return i;
}

/* may a reference start here? (not inside a name like LOG10) */
static int ref_may_start(const char *text, const char *at) {
    if (at == text) return 1;
    return !(isalnum((unsigned char)at[-1]) || at[-1] == '_' || at[-1] == '$');
}

static const char *pp;          /* where the parser is */
static int perr;                /* first error found */
static int depth;

static void fail(int e) { if (!perr) perr = e; }
static void skip(void) { while (*pp == ' ') pp++; }

static void eval_cell(int i);
static double compare(void);
static int parse_number(const char *t, double *v, int *percent);
static void format_number(double v, int f, char *out);

/* --- Text as a value: ="Hello", =A1 (a text cell), =IF(A1>5,"big","small") --------
   The value just worked out is text when tx is set (0 = a number). */
static const char *tx;
static const char *fn_tx;                   /* a function's text result */
static char tring[64][MAXTEXT];
static int tring_k;

static const char *keep_text(const char *s) {
    char *b = tring[tring_k++ & 63];
    snprintf(b, MAXTEXT, "%s", s);
    return b;
}

/* the value just worked out as a number: text like "5" counts, other text is #VALUE! */
static double num(double v) {
    const char *t = tx;
    double d;
    int p;
    if (!t) return v;
    tx = 0;
    if (parse_number(t, &d, &p)) return d;
    fail(E_VALUE);
    return 0;
}

/* the value just worked out as text */
static void text_of(double v, char *out) {
    if (tx) snprintf(out, MAXTEXT, "%s", tx);
    else format_number(v, F_GENERAL, out);
    tx = 0;
}

/* what a text cell holds (or the text its formula gave) */
static const char *cell_text(int i) {
    if (!cell[i]) return "";
    if (cell[i][0] == '=') return tres[i] ? tres[i] : "";
    return cell[i];
}

/* --- Other sheets: "January!B10", "'My money'!A1:A5" ----------------------------- */
static Sheet *find_sheet(const char *name) {
    for (int k = 0; k < nsheets; k++) if (!strcasecmp(sheets[k]->name, name)) return sheets[k];
    return 0;
}

/* the sheet name in front of a reference, with its "!": returns the length (0 = none);
   *sh = the sheet (0 = there is no sheet with that name) */
static int sheet_prefix(const char *s, Sheet **sh) {
    char name[64];
    int n = 0, i = 0;
    if (s[0] == '\'') {
        i = 1;
        while (s[i]) {
            if (s[i] == '\'' && s[i + 1] == '\'') { if (n < 63) name[n++] = '\''; i += 2; continue; }
            if (s[i] == '\'') break;
            if (n < 63) name[n++] = s[i];
            i++;
        }
        if (s[i] != '\'' || s[i + 1] != '!') return 0;
        i += 2;
    } else {
        while (isalnum((unsigned char)s[i]) || s[i] == '_' || (unsigned char)s[i] >= 0x80) { if (n < 63) name[n++] = s[i]; i++; }
        if (!i || s[i] != '!') return 0;
        i++;
    }
    name[n] = 0;
    *sh = find_sheet(name);
    return i;
}

/* a reference with or without a sheet name: the whole length (0 = none) */
static int xref(const char *s, Sheet **sh, int *c, int *r, int *absc, int *absr) {
    int plen = sheet_prefix(s, sh), len;
    if (!plen) *sh = D;
    else if (!*sh) *sh = 0;
    len = parse_ref(s + plen, c, r, absc, absr);
    return len > 0 ? plen + len : 0;
}

/* a cell's value (any sheet); text sets tx */
static double ref_value(Sheet *sh, int c, int r) {
    Sheet *home = D;
    double v = 0;
    int i;
    tx = 0;
    if (!sh || r < 0 || c < 0 || c >= COLS || r >= ROWS) { fail(E_REF); return 0; }
    i = r * COLS + c;
    if (sh != home) bind_data(sh);
    eval_cell(i);
    if (state[i] == 1) fail(E_CIRC);
    else if (kind[i] == V_NUM) v = val[i];
    else if (kind[i] == V_ERR) fail(err[i]);
    else if (kind[i] == V_TEXT) tx = cell_text(i);
    if (sh != home) bind_data(home);
    return v;
}

/* a range argument ("A1:B5", "Jan!A1:B5", "C3") followed by , ; or ) */
typedef struct { Sheet *sh; int c0, r0, c1, r1; } Range;

static int range_arg(Range *g) {
    const char *save;
    int len, len2, t;
    skip();
    save = pp;
    if ((len = xref(pp, &g->sh, &g->c0, &g->r0, 0, 0)) <= 0) return 0;
    pp += len;
    g->c1 = g->c0; g->r1 = g->r0;
    if (*pp == ':') {
        if ((len2 = parse_ref(pp + 1, &g->c1, &g->r1, 0, 0)) > 0) pp += 1 + len2;
        else { pp = save; return 0; }
    }
    skip();
    if (*pp != ',' && *pp != ';' && *pp != ')') { pp = save; return 0; }
    if (!g->sh || g->r0 < 0 || g->r1 < 0) { fail(E_REF); g->sh = 0; return 1; }
    if (g->c0 > g->c1) { t = g->c0; g->c0 = g->c1; g->c1 = t; }
    if (g->r0 > g->r1) { t = g->r0; g->r0 = g->r1; g->r1 = t; }
    return 1;
}

/* collected numbers for SUM, AVERAGE, ... */
typedef struct { double sum, prod, lo, hi; int n, all_true, any_true; } Agg;

static void agg_add(Agg *a, double v) {
    a->sum += v;
    a->prod *= v;
    if (!a->n || v < a->lo) a->lo = v;
    if (!a->n || v > a->hi) a->hi = v;
    if (v != 0) a->any_true = 1; else a->all_true = 0;
    a->n++;
}

/* one argument of SUM & co: a range, a single cell (text in it is skipped) or a value */
static void agg_arg(Agg *a) {
    Range g;
    if (range_arg(&g)) {
        Sheet *home = D;
        if (!g.sh) return;
        bind_data(g.sh);
        for (int r = g.r0; r <= g.r1; r++)
            for (int c = g.c0; c <= g.c1; c++) {
                int i = r * COLS + c;
                eval_cell(i);
                if (state[i] == 1) { fail(E_CIRC); r = g.r1; break; }
                if (kind[i] == V_NUM) agg_add(a, val[i]);
                else if (kind[i] == V_ERR) { fail(err[i]); r = g.r1; break; }
            }
        bind_data(home);
        return;
    }
    {
        double v = compare();
        agg_add(a, num(v));
    }
}

/* the arguments of a function: returns how many */
static int args_scalar(double *v, int most) {
    int n = 0;
    skip();
    if (*pp == ')') { pp++; return 0; }
    for (;;) {
        double x = compare();
        x = num(x);
        if (n < most) v[n] = x;
        n++;
        skip();
        if (*pp == ',' || *pp == ';') { pp++; continue; }
        if (*pp == ')') { pp++; return n; }
        fail(E_SYNTAX);
        return n;
    }
}

static int arg_sep(void) {
    skip();
    if (*pp == ',' || *pp == ';') { pp++; return 1; }
    return 0;
}

static int arg_end(void) {
    skip();
    if (*pp == ')') { pp++; return 1; }
    fail(E_SYNTAX);
    return 0;
}

/* --- Dates are day numbers, like in Excel: 1 = 1 Jan 1900, 46368 = 12 Dec 2026 ----- */
/* (the calendar maths is libc's mktime / gmtime: days since 1 Jan 1970 times 86400) */
#define SERIAL_1970 25569                   /* the day number of 1 Jan 1970 */
static double date_serial(int y, int m, int d) {
    struct tm t = {0};
    /* months past 12 or below 1 roll into the next or last year, like Excel's DATE */
    y += (m - 1) / 12; m = (m - 1) % 12 + 1;
    if (m < 1) { m += 12; y--; }
    t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = 1;
    return (double)(mktime(&t) / 86400 + d - 1 + SERIAL_1970);
}

static void serial_date(double s, int *y, int *m, int *d) {
    time_t t = ((time_t)floor(s) - SERIAL_1970) * 86400;
    struct tm *g = gmtime(&t);
    *y = g->tm_year + 1900; *m = g->tm_mon + 1; *d = g->tm_mday;
}

static double today(void) {
    time_t now = time(0);
    struct tm *t = localtime(&now);
    return date_serial(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday);
}

/* --- COUNTIF and SUMIF: which cells count ("Food", ">100", "<>0", "Fo*") ---------- */
enum { CR_EQ, CR_NE, CR_LT, CR_LE, CR_GT, CR_GE };
typedef struct { int op, is_num; double n; char t[MAXTEXT]; } Crit;

static void crit_arg(Crit *k) {
    double v = compare();
    const char *s;
    int p;
    k->op = CR_EQ;
    k->is_num = 0;
    k->t[0] = 0;
    if (!tx) { k->is_num = 1; k->n = v; return; }
    s = tx;
    tx = 0;
    if (!strncmp(s, "<>", 2)) { k->op = CR_NE; s += 2; }
    else if (!strncmp(s, "<=", 2)) { k->op = CR_LE; s += 2; }
    else if (!strncmp(s, ">=", 2)) { k->op = CR_GE; s += 2; }
    else if (*s == '<') { k->op = CR_LT; s++; }
    else if (*s == '>') { k->op = CR_GT; s++; }
    else if (*s == '=') { k->op = CR_EQ; s++; }
    if (parse_number(s, &k->n, &p)) k->is_num = 1;
    else snprintf(k->t, sizeof(k->t), "%s", s);
}

/* "Fo*" and "F??d": * = any letters, ? = one letter (no difference between a and A) */
static int wild_match(const char *pat, const char *s) {
    if (!*pat) return !*s;
    if (*pat == '*') { for (;;) { if (wild_match(pat + 1, s)) return 1; if (!*s) return 0; s++; } }
    if (!*s) return 0;
    if (*pat != '?' && tolower((unsigned char)*pat) != tolower((unsigned char)*s)) return 0;
    return wild_match(pat + 1, s + 1);
}

/* does cell i (of the sheet in use) count? */
static int crit_match(const Crit *k, int i) {
    if (kind[i] == V_ERR) return 0;
    if (k->is_num) {
        double v = val[i];
        int d;
        if (kind[i] != V_NUM) return k->op == CR_NE;
        d = v < k->n ? -1 : v > k->n;
        switch (k->op) {
        case CR_EQ: return d == 0;
        case CR_NE: return d != 0;
        case CR_LT: return d < 0;
        case CR_LE: return d <= 0;
        case CR_GT: return d > 0;
        default: return d >= 0;
        }
    }
    if (kind[i] == V_EMPTY) return k->op == CR_EQ ? !k->t[0] : k->op == CR_NE ? k->t[0] != 0 : 0;
    if (kind[i] != V_TEXT) return k->op == CR_NE;
    {
        const char *s = cell_text(i);
        int d = strcasecmp(s, k->t);
        switch (k->op) {
        case CR_EQ: return wild_match(k->t, s);
        case CR_NE: return !wild_match(k->t, s);
        case CR_LT: return d < 0;
        case CR_LE: return d <= 0;
        case CR_GT: return d > 0;
        default: return d >= 0;
        }
    }
}

/* COUNTIF(range, what), SUMIF(range, what, [sum range]), AVERAGEIF(...) */
static double count_if(int what) {
    Range g, sr;
    Crit k;
    int have_sum = 0, n = 0;
    double total = 0;
    Sheet *home = D;
    if (!range_arg(&g)) { fail(E_VALUE); return 0; }
    if (!arg_sep()) { fail(E_SYNTAX); return 0; }
    crit_arg(&k);
    if (what && arg_sep()) {
        if (!range_arg(&sr)) { fail(E_VALUE); return 0; }
        have_sum = 1;
    }
    if (!arg_end() || !g.sh || (have_sum && !sr.sh) || perr) return 0;
    for (int r = g.r0; r <= g.r1; r++)
        for (int c = g.c0; c <= g.c1; c++) {
            int i = r * COLS + c, ok;
            bind_data(g.sh);
            eval_cell(i);
            ok = state[i] != 1 && crit_match(&k, i);
            bind_data(home);
            if (!ok) continue;
            if (!what) { n++; continue; }
            {
                Sheet *ss = have_sum ? sr.sh : g.sh;
                int sc = have_sum ? sr.c0 + c - g.c0 : c, srr = have_sum ? sr.r0 + r - g.r0 : r, j;
                if (sc >= COLS || srr >= ROWS) continue;
                j = srr * COLS + sc;
                bind_data(ss);
                eval_cell(j);
                if (state[j] != 1 && kind[j] == V_NUM) { total += val[j]; n++; }
                else if (kind[j] == V_ERR) fail(err[j]);
                bind_data(home);
            }
        }
    if (!what) return n;
    if (what == 2) { if (!n) { fail(E_DIV); return 0; } return total / n; }
    return total;
}

/* VLOOKUP(what, table, column, [FALSE = only exactly]): look down the first column,
   give the value in the chosen column of that row */
static double vlookup(void) {
    Range g;
    double look, col, approx = 1, best = -1;
    char lt[MAXTEXT];
    int is_text, row = -1;
    Sheet *home = D;
    look = compare();
    is_text = tx != 0;
    if (is_text) snprintf(lt, sizeof(lt), "%s", tx);
    tx = 0;
    if (!arg_sep() || !range_arg(&g) || !arg_sep()) { fail(E_SYNTAX); return 0; }
    col = num(compare());
    if (arg_sep()) approx = num(compare());
    if (!arg_end() || !g.sh || perr) return 0;
    col = floor(col);
    if (col < 1 || g.c0 + col - 1 > g.c1) { fail(E_REF); return 0; }
    bind_data(g.sh);
    for (int r = g.r0; r <= g.r1 && row < 0; r++) {
        int i = r * COLS + g.c0;
        eval_cell(i);
        if (state[i] == 1) continue;
        if (is_text) {
            if (kind[i] != V_TEXT) continue;
            if (approx == 0 ? wild_match(lt, cell_text(i)) : !strcasecmp(lt, cell_text(i))) row = r;
            else if (approx != 0 && strcasecmp(cell_text(i), lt) < 0) best = r;
        } else {
            if (kind[i] != V_NUM) continue;
            if (val[i] == look) row = r;
            else if (approx != 0 && val[i] < look) best = r;
            else if (approx != 0 && val[i] > look) break;          /* sorted: no need to look further */
        }
    }
    bind_data(home);
    if (row < 0 && approx != 0 && best >= 0) row = (int)best;
    if (row < 0) { fail(E_NA); return 0; }
    {
        double v = ref_value(g.sh, g.c0 + (int)col - 1, row);
        fn_tx = tx;
        tx = 0;
        return v;
    }
}

static const char *const known_fns =
    " SUM AVERAGE AVG MIN MAX COUNT PRODUCT AND OR NOT IF ABS INT SQRT ROUND MOD POWER PI TOEUR TOUSD"
    " COUNTIF SUMIF AVERAGEIF VLOOKUP TODAY DATE YEAR MONTH DAY WEEKDAY DAYS COUNTA ";

static int known_function(const char *name) {
    char w[24];
    snprintf(w, sizeof(w), " %s ", name);
    return strstr(known_fns, w) != 0;
}

static double function(const char *name) {
    double v[4] = {0, 0, 0, 0};
    int n;
    static const char *const aggs[] = {"SUM", "AVERAGE", "AVG", "MIN", "MAX", "COUNT", "PRODUCT", "AND", "OR"};
    for (unsigned k = 0; k < sizeof(aggs) / sizeof(aggs[0]); k++) {
        if (strcmp(name, aggs[k])) continue;
        Agg a = {0, 1, 0, 0, 0, 1, 0};
        skip();
        if (*pp != ')') {
            for (;;) {
                agg_arg(&a);
                skip();
                if (*pp == ',' || *pp == ';') { pp++; continue; }
                if (*pp == ')') break;
                fail(E_SYNTAX);
                return 0;
            }
        }
        pp++;
        switch (k) {
        case 0: return a.sum;
        case 1: case 2: if (!a.n) { fail(E_DIV); return 0; } return a.sum / a.n;
        case 3: return a.n ? a.lo : 0;
        case 4: return a.n ? a.hi : 0;
        case 5: return a.n;
        case 6: return a.n ? a.prod : 0;
        case 7: return a.n && a.all_true;
        default: return a.any_true;
        }
    }
    if (!strcmp(name, "IF")) {
        /* only the chosen branch may bring its error along; text comes along too */
        double cond, yes, no = 0;
        int e0 = perr, ey, en = 0, yt = 0, nt = 0;
        char ys[MAXTEXT], ns[MAXTEXT];
        cond = num(compare());
        skip();
        if (*pp != ',' && *pp != ';') { fail(E_SYNTAX); return 0; }
        pp++;
        perr = 0;
        yes = compare();
        if (tx) { yt = 1; snprintf(ys, sizeof(ys), "%s", tx); tx = 0; }
        ey = perr;
        skip();
        if (*pp == ',' || *pp == ';') {
            pp++; perr = 0;
            no = compare();
            if (tx) { nt = 1; snprintf(ns, sizeof(ns), "%s", tx); tx = 0; }
            en = perr;
            skip();
        }
        if (*pp != ')') { perr = e0; fail(E_SYNTAX); return 0; }
        pp++;
        perr = e0;
        if (ey == E_SYNTAX || en == E_SYNTAX) { fail(E_SYNTAX); return 0; }
        if (cond != 0) { if (ey) fail(ey); if (yt) fn_tx = keep_text(ys); return yes; }
        if (en) fail(en);
        if (nt) fn_tx = keep_text(ns);
        return no;
    }
    if (!strcmp(name, "COUNTIF")) return count_if(0);
    if (!strcmp(name, "SUMIF")) return count_if(1);
    if (!strcmp(name, "AVERAGEIF")) return count_if(2);
    if (!strcmp(name, "VLOOKUP")) return vlookup();
    if (!strcmp(name, "COUNTA")) {                         /* how many cells are not empty */
        int cnt = 0;
        skip();
        if (*pp == ')') { pp++; return 0; }
        for (;;) {
            Range g;
            if (range_arg(&g)) {
                Sheet *home = D;
                if (g.sh) {
                    bind_data(g.sh);
                    for (int r = g.r0; r <= g.r1; r++)
                        for (int c = g.c0; c <= g.c1; c++) cnt += cell[r * COLS + c] != 0;
                    bind_data(home);
                }
            } else { compare(); tx = 0; cnt++; }
            if (arg_sep()) continue;
            arg_end();
            return cnt;
        }
    }
    n = args_scalar(v, 4);
    if (!strcmp(name, "ABS") && n == 1) return fabs(v[0]);
    if (!strcmp(name, "INT") && n == 1) return floor(v[0]);
    if (!strcmp(name, "NOT") && n == 1) return v[0] == 0;
    if (!strcmp(name, "PI") && n == 0) return M_PI;
    if (!strcmp(name, "SQRT") && n == 1) { if (v[0] < 0) { fail(E_NUM); return 0; } return sqrt(v[0]); }
    if (!strcmp(name, "ROUND") && (n == 1 || n == 2)) {
        double f = pow(10, n == 2 ? floor(v[1]) : 0);
        return round(v[0] * f) / f;
    }
    if (!strcmp(name, "MOD") && n == 2) {
        if (v[1] == 0) { fail(E_DIV); return 0; }
        return v[0] - v[1] * floor(v[0] / v[1]);
    }
    if (!strcmp(name, "POWER") && n == 2) return pow(v[0], v[1]);
    if (!strcmp(name, "TOEUR") && n == 1) return v[0] * usd_eur;           /* dollars -> euros */
    if (!strcmp(name, "TOUSD") && n == 1) {                                 /* euros -> dollars */
        if (usd_eur <= 0) { fail(E_DIV); return 0; }
        return v[0] / usd_eur;
    }
    if (!strcmp(name, "TODAY") && n == 0) return today();
    if (!strcmp(name, "DATE") && n == 3) {
        if (v[0] < 1 || v[0] > 9999) { fail(E_NUM); return 0; }
        return date_serial((int)v[0], (int)v[1], (int)v[2]);
    }
    if ((!strcmp(name, "YEAR") || !strcmp(name, "MONTH") || !strcmp(name, "DAY")) && n == 1) {
        int y, m, d;
        serial_date(v[0], &y, &m, &d);
        return name[0] == 'Y' ? y : name[0] == 'M' ? m : d;
    }
    if (!strcmp(name, "WEEKDAY") && (n == 1 || n == 2)) {
        /* type 1 (usual): Sunday = 1 ... Saturday = 7; type 2: Monday = 1 ... Sunday = 7 */
        long z = (long)floor(v[0]) - SERIAL_1970, w = ((z % 7) + 7 + 4) % 7;    /* 0 = Sunday */
        if (n == 2 && v[1] == 2) return w == 0 ? 7 : w;
        return w + 1;
    }
    if (!strcmp(name, "DAYS") && n == 2) return floor(v[0]) - floor(v[1]);   /* DAYS(end, start) */
    fail(known_function(name) ? E_SYNTAX : E_NAME);
    return 0;
}

static double unary(void);

static double primary(void) {
    int c, r, len;
    Sheet *sh;
    skip();
    tx = 0;
    if (isdigit((unsigned char)*pp) || (*pp == '.' && isdigit((unsigned char)pp[1]))) {
        /* our own reading: the system's strtod also takes "," as a decimal point,
           which would eat the comma between arguments */
        double v = 0, f = 1;
        while (isdigit((unsigned char)*pp)) v = v * 10 + (*pp++ - '0');
        if (*pp == '.') { pp++; while (isdigit((unsigned char)*pp)) { f /= 10; v += (*pp++ - '0') * f; } }
        if ((*pp == 'e' || *pp == 'E') && (isdigit((unsigned char)pp[1]) || ((pp[1] == '-' || pp[1] == '+') && isdigit((unsigned char)pp[2])))) {
            int e = 0, neg;
            pp++;
            neg = *pp == '-';
            if (*pp == '-' || *pp == '+') pp++;
            while (isdigit((unsigned char)*pp)) { if (e < 400) e = e * 10 + (*pp - '0'); pp++; }
            v *= pow(10, neg ? -e : e);
        }
        return v;
    }
    if (*pp == '(') {
        double v;
        pp++;
        v = compare();
        skip();
        if (*pp != ')') { fail(E_SYNTAX); return 0; }
        pp++;
        return v;
    }
    if (*pp == '#') {                                   /* #REF! left by a deleted row */
        fail(strncmp(pp, "#REF!", 5) ? E_SYNTAX : E_REF);
        while (*pp && *pp != ' ' && *pp != ')' && *pp != ',') pp++;
        return 0;
    }
    if (*pp == '"') {                                   /* text: "Hello" ("" inside = one ") */
        char b[MAXTEXT];
        int n = 0;
        pp++;
        while (*pp) {
            if (*pp == '"' && pp[1] == '"') { if (n < MAXTEXT - 1) b[n++] = '"'; pp += 2; continue; }
            if (*pp == '"') break;
            if (n < MAXTEXT - 1) b[n++] = *pp;
            pp++;
        }
        if (*pp) pp++;
        b[n] = 0;
        tx = keep_text(b);
        return 0;
    }
    if ((len = xref(pp, &sh, &c, &r, 0, 0)) > 0) {
        pp += len;
        if (*pp == ':') { fail(E_VALUE); return 0; }     /* a range alone is no number */
        return ref_value(sh, c, r);
    }
    if (isalpha((unsigned char)*pp)) {
        char name[16];
        int k = 0;
        while (isalnum((unsigned char)*pp) || *pp == '.') { if (k < 15) name[k++] = (char)toupper((unsigned char)*pp); pp++; }
        name[k] = 0;
        skip();
        if (*pp == '(') {
            double v;
            pp++;
            fn_tx = 0;
            v = function(name);
            tx = fn_tx;
            fn_tx = 0;
            return v;
        }
        if (!strcmp(name, "TRUE")) return 1;
        if (!strcmp(name, "FALSE")) return 0;
        fail(E_NAME);
        return 0;
    }
    fail(E_SYNTAX);
    if (*pp) pp++;
    return 0;
}

static double postfix(void) {
    double v = primary();
    skip();
    while (*pp == '%') { v = num(v) / 100; pp++; skip(); }
    return v;
}

static double unary(void) {
    skip();
    if (*pp == '-') { double v; pp++; v = unary(); return -num(v); }
    if (*pp == '+') { double v; pp++; v = unary(); return num(v); }
    return postfix();
}

static double power(void) {
    double v = unary(), e;
    skip();
    if (*pp == '^') {
        v = num(v);
        pp++;
        e = power();
        e = num(e);
        if (v == 0 && e < 0) { fail(E_DIV); return 0; }
        if (v < 0 && e != floor(e)) { fail(E_NUM); return 0; }
        return pow(v, e);
    }
    return v;
}

static double term(void) {
    double v = power();
    for (;;) {
        skip();
        if (*pp == '*') { double d; v = num(v); pp++; d = power(); v *= num(d); }
        else if (*pp == '/') {
            double d;
            v = num(v);
            pp++;
            d = power();
            d = num(d);
            if (d == 0) { fail(E_DIV); v = 0; } else v /= d;
        } else return v;
    }
}

static double sum(void) {
    double v = term();
    for (;;) {
        skip();
        if (*pp == '+') { double d; v = num(v); pp++; d = term(); v += num(d); }
        else if (*pp == '-') { double d; v = num(v); pp++; d = term(); v -= num(d); }
        else return v;
    }
}

/* "a" & "b": text joined together */
static double concat(void) {
    double v = sum();
    char a[MAXTEXT];
    skip();
    if (*pp != '&') return v;
    text_of(v, a);
    while (*pp == '&') {
        char b[MAXTEXT];
        double w;
        pp++;
        w = sum();
        text_of(w, b);
        if (strlen(a) + strlen(b) < MAXTEXT) strcat(a, b);
        skip();
    }
    tx = keep_text(a);
    return 0;
}

static double compare(void) {
    double a = concat(), b;
    char as[MAXTEXT], bs[MAXTEXT];
    int op, at, bt, d;
    skip();
    if (pp[0] == '<' && pp[1] == '=') op = 1;
    else if (pp[0] == '>' && pp[1] == '=') op = 2;
    else if (pp[0] == '<' && pp[1] == '>') op = 3;
    else if (pp[0] == '<') op = 4;
    else if (pp[0] == '>') op = 5;
    else if (pp[0] == '=') op = 6;
    else return a;
    pp += op <= 3 ? 2 : 1;
    at = tx != 0;
    if (at) snprintf(as, sizeof(as), "%s", tx);
    tx = 0;
    b = concat();
    bt = tx != 0;
    if (bt) snprintf(bs, sizeof(bs), "%s", tx);
    tx = 0;
    if (at && bt) { d = strcasecmp(as, bs); d = d < 0 ? -1 : d > 0; }
    else if (at) d = 1;                                     /* text comes after numbers */
    else if (bt) d = -1;
    else d = a < b ? -1 : a > b;
    switch (op) {
    case 1: return d <= 0;
    case 2: return d >= 0;
    case 3: return d != 0;
    case 4: return d < 0;
    case 5: return d > 0;
    default: return d == 0;
    }
}

/* "12.5", "-3", " 15 % " -> 1 and the value */
static int parse_number(const char *t, double *v, int *percent) {
    const char *s = t, *q;
    char *end;
    double x;
    int digit = 0;
    char dot[64];
    while (*s == ' ') s++;
    if (!*s || isalpha((unsigned char)*s)) return 0;
    if (strchr(s, ',') && !strchr(s, '.') && strlen(s) < sizeof(dot)) {     /* German 1,5 (strtod takes only the point) */
        snprintf(dot, sizeof(dot), "%s", s);
        *strchr(dot, ',') = '.';
        x = strtod(dot, &end);
        end = (char *)s + (end - dot);
    } else x = strtod(s, &end);
    if (end == s) return 0;
    for (q = s; q < end; q++) if (isdigit((unsigned char)*q)) digit = 1;
    if (!digit) return 0;
    *percent = 0;
    while (*end == ' ') end++;
    if (*end == '%') { x /= 100; *percent = 1; end++; }
    while (*end == ' ') end++;
    if (*end) return 0;
    *v = x;
    return 1;
}

static void eval_cell(int i) {
    const char *t = cell[i];
    if (state[i]) return;                       /* done, or being worked out (circle) */
    if (!t) { kind[i] = V_EMPTY; state[i] = 2; return; }
    if (t[0] == '=') {
        const char *save_pp = pp, *save_tx = tx;
        int save_err = perr;
        double v = 0;
        state[i] = 1;
        free(tres[i]);
        tres[i] = 0;
        tx = 0;
        if (++depth > MAXDEPTH) {
            perr = E_CIRC;
        } else {
            pp = t + 1;
            perr = 0;
            v = compare();
            skip();
            if (*pp && !perr) perr = E_SYNTAX;
            if (!perr && !tx && (v != v || v > 1e300 || v < -1e300)) perr = E_NUM;
        }
        depth--;
        if (perr) { kind[i] = V_ERR; err[i] = (unsigned char)perr; }
        else if (tx) { kind[i] = V_TEXT; tres[i] = strdup(tx); }
        else { kind[i] = V_NUM; val[i] = v == 0 ? 0 : v; }      /* no "-0" */
        pp = save_pp;
        perr = save_err;
        tx = save_tx;
        state[i] = 2;
        return;
    }
    {
        double v;
        int pct;
        if (parse_number(t, &v, &pct)) { kind[i] = V_NUM; val[i] = v; }
        else kind[i] = V_TEXT;
    }
    state[i] = 2;
}

/* everything worked out again, on all sheets (formulas may point from one to another) */
static void recalc(void) {
    for (int k = 0; k < nsheets; k++) {
        bind_data(sheets[k]);
        memset(state, 0, NCELLS);
    }
    for (int k = 0; k < nsheets; k++) {
        bind_data(sheets[k]);
        for (int i = 0; i < NCELLS; i++) eval_cell(i);
    }
    bind_data(S);
    need_recalc = 0;
    layout_ver++;
}

/* ======================================================================== */
/* Moving references (copy, cut, insert and delete rows/columns)            */
/* ======================================================================== */
enum { RW_SHIFT, RW_MOVE, RW_INS_ROW, RW_DEL_ROW, RW_INS_COL, RW_DEL_COL, RW_NONE, RW_DEL_SHEET };
static int rw_dc, rw_dr, rw_c0, rw_r0, rw_c1, rw_r1, rw_at;
static Sheet *rw_home, *rw_target;      /* the formula's own sheet, the sheet whose cells move (0 = the one in use) */
static Sheet *rename_sh;                /* this sheet is getting the name rename_to */
static const char *rename_to;

/* "Jan!" or "'My money'!" (quotes when the name has spaces or other signs) */
static void put_sheet_name(char **o, const char *name) {
    int plain = name[0] && !isdigit((unsigned char)name[0]);
    int c, r;
    for (const char *q = name; *q; q++)
        if (!(isalnum((unsigned char)*q) || *q == '_' || (unsigned char)*q >= 0x80)) plain = 0;
    if (plain && parse_ref(name, &c, &r, 0, 0) == (int)strlen(name)) plain = 0;      /* "A1" as a name */
    if (plain) { *o += sprintf(*o, "%s!", name); return; }
    *(*o)++ = '\'';
    for (const char *q = name; *q; q++) { if (*q == '\'') *(*o)++ = '\''; *(*o)++ = *q; }
    *(*o)++ = '\'';
    *(*o)++ = '!';
}

static void put_ref(char **o, int c, int r, int ac, int ar) {
    if (c < 0 || c >= COLS || r < 0 || r >= ROWS) { *o += sprintf(*o, "#REF!"); return; }
    *o += sprintf(*o, "%s%c%s%d", ac ? "$" : "", 'A' + c, ar ? "$" : "", r + 1);
}

/* one end of a reference; part: 0 = single cell, 1 = start of a range, 2 = end */
static void move_ref(int *c, int *r, int ac, int ar, int mode, int part, int *gone) {
    switch (mode) {
    case RW_SHIFT: if (!ac) *c += rw_dc; if (!ar) *r += rw_dr; break;
    case RW_MOVE:
        if (*c >= rw_c0 && *c <= rw_c1 && *r >= rw_r0 && *r <= rw_r1) { *c += rw_dc; *r += rw_dr; }
        break;
    case RW_INS_ROW: if (*r >= rw_at) *r += 1; if (*r >= ROWS) *gone = 1; break;
    case RW_INS_COL: if (*c >= rw_at) *c += 1; if (*c >= COLS) *gone = 1; break;
    case RW_DEL_ROW:
        if (*r == rw_at && part == 0) *gone = 1;
        else if (*r > rw_at || (*r == rw_at && part == 2)) *r -= 1;
        break;
    case RW_DEL_COL:
        if (*c == rw_at && part == 0) *gone = 1;
        else if (*c > rw_at || (*c == rw_at && part == 2)) *c -= 1;
        break;
    }
}

/* the formula t with its references moved; a new string */
static char *rewrite(const char *t, int mode) {
    char *out, *o;
    const char *s = t;
    Sheet *home = rw_home ? rw_home : D, *target = rw_target ? rw_target : S;
    if (!t || t[0] != '=') return dup_or_0(t);
    out = malloc(strlen(t) * 20 + 256);
    o = out;
    while (*s) {
        int c, r, ac, ar, len, plen;
        Sheet *psh = 0;
        if (*s == '"') {                         /* text in quotes stays as it is */
            *o++ = *s++;
            while (*s && *s != '"') *o++ = *s++;
            if (*s) *o++ = *s++;
            continue;
        }
        plen = ref_may_start(t, s) ? sheet_prefix(s, &psh) : 0;
        if (ref_may_start(t, s) && (len = parse_ref(s + plen, &c, &r, &ac, &ar)) > 0 && r >= 0) {
            int c2, r2, ac2, ar2, len2 = 0, gone = 0, total;
            Sheet *where = plen ? psh : home;
            int moves = where && (mode == RW_SHIFT || where == target);
            int range = s[plen + len] == ':' && (len2 = parse_ref(s + plen + len + 1, &c2, &r2, &ac2, &ar2)) > 0 && r2 >= 0;
            total = plen + len + (range ? 1 + len2 : 0);
            if (plen && !psh) {                  /* no such sheet: leave it as it is */
                memcpy(o, s, total); o += total; s += total;
                continue;
            }
            if (mode == RW_DEL_SHEET && where == target) { o += sprintf(o, "#REF!"); s += total; continue; }
            if (plen) put_sheet_name(&o, psh == rename_sh && rename_to ? rename_to : psh->name);
            if (range) {
                /* a range follows a move only when all of it was moved */
                int inside = min(c, c2) >= rw_c0 && max(c, c2) <= rw_c1 && min(r, r2) >= rw_r0 && max(r, r2) <= rw_r1;
                if (moves && (mode != RW_MOVE || inside)) {
                    move_ref(&c, &r, ac, ar, mode, 1, &gone);
                    move_ref(&c2, &r2, ac2, ar2, mode, 2, &gone);
                    if ((mode == RW_DEL_ROW && r2 < r) || (mode == RW_DEL_COL && c2 < c)) gone = 1;   /* the whole range was deleted */
                }
                if (gone) o += sprintf(o, "#REF!");
                else { put_ref(&o, c, r, ac, ar); *o++ = ':'; put_ref(&o, c2, r2, ac2, ar2); }
            } else {
                if (moves) move_ref(&c, &r, ac, ar, mode, 0, &gone);
                if (gone) o += sprintf(o, "#REF!");
                else put_ref(&o, c, r, ac, ar);
            }
            s += total;
            continue;
        }
        if (isalpha((unsigned char)*s) || *s == '$') {   /* a whole name: no reference in its middle */
            while (isalnum((unsigned char)*s) || *s == '$' || *s == '_' || *s == '.') *o++ = *s++;
            continue;
        }
        *o++ = *s++;
    }
    *o = 0;
    if (strlen(out) >= MAXTEXT) out[MAXTEXT - 1] = 0;
    return out;
}

/* ======================================================================== */
/* Showing values                                                           */
/* ======================================================================== */
static void trim_zeros(char *s) {
    char *dot = strchr(s, '.');
    int n;
    if (!dot) return;
    n = (int)strlen(s);
    while (n > 0 && s[n - 1] == '0') s[--n] = 0;
    if (n > 0 && s[n - 1] == '.') s[--n] = 0;
}

static void with_commas(const char *in, char *out) {
    const char *dot = strchr(in, '.');
    int neg = in[0] == '-', digits;
    const char *d = in + neg;
    digits = (int)(dot ? dot - d : (long)strlen(d));
    if (neg) *out++ = '-';
    for (int k = 0; k < digits; k++) {
        *out++ = d[k];
        if ((digits - k - 1) % 3 == 0 && k < digits - 1) *out++ = ',';
    }
    strcpy(out, dot ? dot : "");
}

static void format_number(double v, int f, char *out) {
    char t[64];
    if (v == 0) v = 0;
    if (f == F_GENERAL) {
        double a = fabs(v);
        if (a != 0 && (a >= 1e15 || a < 1e-9)) {             /* very big or tiny: 1.5E+20 */
            int e = (int)floor(log10(a));
            double m = v / pow(10, e);
            if (fabs(m) >= 9.9999995) { m /= 10; e++; }
            snprintf(t, sizeof(t), "%.6f", m);
            trim_zeros(t);
            sprintf(out, "%sE%s%d", t, e < 0 ? "-" : "+", e < 0 ? -e : e);
            return;
        }
        snprintf(out, 48, "%.9f", v);
        trim_zeros(out);
        if (!strcmp(out, "-0")) strcpy(out, "0");
        return;
    }
    if (f == F_DATE) {                                      /* 24.12.2026 */
        int y, m, d;
        if (v < 1 || v > 2958465) { format_number(v, F_GENERAL, out); return; }
        serial_date(v, &y, &m, &d);
        sprintf(out, "%02d.%02d.%04d", d, m, y);
        return;
    }
    if (fabs(v) >= 1e15) { strcpy(out, "#BIG"); return; }
    if (f == F_PERCENT) {
        snprintf(out, 48, "%.2f", v * 100);
        trim_zeros(out);
        strcat(out, "%");
        return;
    }
    snprintf(t, sizeof(t), "%.2f", v);
    if (!strcmp(t, "-0.00")) strcpy(t, "0.00");
    if (f == F_FIXED) { strcpy(out, t); return; }
    with_commas(t, out);
    if (f == F_CURRENCY) strcat(out, " \xE2\x82\xAC");       /* € */
    if (f == F_DOLLAR) {                                    /* $1,234.50  -$3.00 */
        char d[64];
        if (out[0] == '-') snprintf(d, sizeof(d), "-$%s", out + 1);
        else snprintf(d, sizeof(d), "$%s", out);
        strcpy(out, d);
    }
}

/* what a cell shows; *right = numbers to the right, *red = an error */
static void shown_text(int i, char *out, int *how, int *red) {
    *red = 0;
    *how = A_LEFT;
    out[0] = 0;
    if (kind[i] == V_EMPTY) return;
    if (kind[i] == V_ERR) { strcpy(out, err_name[err[i]]); *red = 1; *how = A_CENTER; return; }
    if (kind[i] == V_TEXT) { snprintf(out, MAXTEXT, "%s", cell_text(i)); return; }
    format_number(val[i], S_FMT(style[i]), out);
    *how = A_RIGHT;
}

/* ======================================================================== */
/* Files                                                                    */
/* ======================================================================== */
static void update_title(void) { c_office_title(&of, path, modified); }

/* the last opened or saved sheets (for the start screen and the File menu), not the open one */
static char recent[C_OFFICE_RECENT][256];
static int nrecent;
static void load_recent(void) { nrecent = c_office_recent_load(recent, C_OFFICE_RECENT, path); }

/* --- Sheets ---------------------------------------------------------------- */
static Sheet *sheet_alloc(const char *name) {
    Sheet *s = calloc(1, sizeof(Sheet));
    if (!s) return 0;
    snprintf(s->name, sizeof(s->name), "%s", name);
    for (int c = 0; c < COLS; c++) s->colw[c] = DEF_COL_W;
    for (int r = 0; r < ROWS; r++) s->rowh[r] = ROW_H;
    return s;
}

static void free_sheet(Sheet *s) {
    if (!s) return;
    for (int i = 0; i < NCELLS; i++) { free(s->cell[i]); free(s->tres[i]); }
    free(s);
}

/* put sheet k on screen (each sheet keeps its own place and selection) */
static void show_sheet(int k) {
    if (S) { S->cc = cc; S->cr = cr; S->ec = ec; S->er = er; S->top_row = top_row; S->left_col = left_col; }
    cur = k;
    S = sheets[k];
    bind_data(S);
    colw = S->colw; rowh = S->rowh; rules = S->rules; merges = S->merges; charts = S->charts;
    cc = S->cc; cr = S->cr; ec = S->ec; er = S->er; top_row = S->top_row; left_col = S->left_col;
    layout_ver++;
    chart_sel = -1;
}

/* all formulas on all sheets with their references changed (other sheets: only those that
   point to target); skip = a sheet already done */
static void rule_rewrite(Rule *u, int mode) {
    char *n = rewrite(u->t, mode);
    if (n && strlen(n) < sizeof(u->t)) strcpy(u->t, n);
    free(n);
}

static void rewrite_all(int mode, Sheet *target, Sheet *skip_sh, int remember) {
    for (int k = 0; k < nsheets; k++) {
        Sheet *h = sheets[k];
        if (h == skip_sh) continue;
        bind_data(h);
        rw_home = h;
        rw_target = target;
        for (int i = 0; i < NCELLS; i++) {
            char *n;
            if (!cell[i] || cell[i][0] != '=' || !strchr(cell[i], '!')) continue;
            n = rewrite(cell[i], mode);
            if (n && strcmp(n, cell[i])) { if (remember) set_cell(i, n, style[i]); else raw_set(i, n, style[i]); }
            free(n);
        }
        for (int j = 0; j < h->n_rules; j++)
            if (h->rules[j].op == RULE_FORMULA && strchr(h->rules[j].t, '!')) rule_rewrite(&h->rules[j], mode);
    }
    rw_home = rw_target = 0;
    bind_data(S);
}

static void clear_sheet(void) {
    for (int k = 0; k < nsheets; k++) { free_sheet(sheets[k]); sheets[k] = 0; }
    S = 0;
    nsheets = 1;
    sheets[0] = sheet_alloc("Sheet1");
    show_sheet(0);
    ncolors = 1;
    clear_history();
    editing = 0;
    modified = 0;
    need_recalc = 1;
}

static int bad_sheet_name(const char *name) {
    if (!name[0] || strlen(name) > 30) return 1;
    for (const char *q = name; *q; q++) if (strchr("!'[]*?/\\:", *q)) return 1;
    return 0;
}

static void add_sheet(void) {
    char name[32];
    int n = nsheets + 1;
    if (nsheets >= MAXSHEETS) { say("No more sheets"); return; }
    do snprintf(name, sizeof(name), "Sheet%d", n++); while (find_sheet(name));
    memmove(sheets + cur + 2, sheets + cur + 1, (nsheets - cur - 1) * sizeof(Sheet *));
    sheets[cur + 1] = sheet_alloc(name);
    if (!sheets[cur + 1]) { memmove(sheets + cur + 1, sheets + cur + 2, (nsheets - cur - 1) * sizeof(Sheet *)); say("Out of memory"); return; }
    nsheets++;
    show_sheet(cur + 1);
    modified = 1;
    need_recalc = 1;
}

static void delete_sheet(int k) {
    Sheet *gone = sheets[k];
    if (nsheets <= 1) { say("A file needs one sheet"); return; }
    rewrite_all(RW_DEL_SHEET, gone, gone, 0);        /* formulas that pointed there: #REF! */
    clear_history();                                  /* Undo cannot bring a sheet back */
    if (gone == S) S = 0;
    memmove(sheets + k, sheets + k + 1, (nsheets - k - 1) * sizeof(Sheet *));
    nsheets--;
    free_sheet(gone);
    if (S) show_sheet(sheet_number(S));
    else show_sheet(min(k, nsheets - 1));
    modified = 1;
    need_recalc = 1;
    say("Sheet deleted");
}

static int rename_sheet(int k, const char *name) {
    Sheet *other = find_sheet(name);
    if (bad_sheet_name(name)) { say("Not as a sheet name"); return 0; }
    if (other && other != sheets[k]) { say("There is a sheet with that name"); return 0; }
    rename_sh = sheets[k];
    rename_to = name;
    rewrite_all(RW_NONE, 0, 0, 0);                    /* formulas use the new name */
    rename_sh = 0;
    rename_to = 0;
    snprintf(sheets[k]->name, sizeof(sheets[k]->name), "%s", name);
    modified = 1;
    need_recalc = 1;
    return 1;
}

static void move_sheet(int k, int dir) {
    Sheet *t;
    if (k + dir < 0 || k + dir >= nsheets) return;
    t = sheets[k]; sheets[k] = sheets[k + dir]; sheets[k + dir] = t;
    if (cur == k) cur = k + dir;
    else if (cur == k + dir) cur = k;
    modified = 1;
}

static void typed_value(char *buf, unsigned *s);

/* one CSV line into fields; sep = ',' or ';' */
static void load_csv_line(char *line, int r, char sep) {
    int c = 0;
    char *s = line;
    while (*s && c < COLS) {
        char field[MAXTEXT];
        int n = 0;
        if (*s == '"') {
            s++;
            while (*s) {
                if (*s == '"' && s[1] == '"') { if (n < MAXTEXT - 1) field[n++] = '"'; s += 2; }
                else if (*s == '"') { s++; break; }
                else { if (n < MAXTEXT - 1) field[n++] = *s; s++; }
            }
            while (*s && *s != sep) s++;
        } else {
            while (*s && *s != sep) { if (n < MAXTEXT - 1) field[n++] = *s; s++; }
        }
        field[n] = 0;
        if (n) { unsigned st = 0; typed_value(field, &st); raw_set(r * COLS + c, field, st); }
        c++;
        if (*s == sep) s++;
        else break;
    }
}

/* ======================================================================== */
/* Excel files (.xlsx): a zip with XML inside; read cells, formulas,         */
/* looks, joined cells, widths and frozen rows                               */
/* ======================================================================== */
typedef struct { const unsigned char *data; size_t size; const unsigned char *dir; int entries; } Zip;

static unsigned rd16(const unsigned char *p) { return p[0] | p[1] << 8; }
static unsigned rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

static int zip_open(Zip *z, const unsigned char *data, size_t size) {
    size_t k;
    z->data = data; z->size = size;
    if (size < 22) return 0;
    for (k = size - 22;; k--) {                     /* the end record is at the very end (after a comment) */
        if (rd32(data + k) == 0x06054b50) {
            size_t off = rd32(data + k + 16);
            if (off >= size) return 0;
            z->dir = data + off;
            z->entries = (int)rd16(data + k + 10);
            return 1;
        }
        if (k == 0 || size - k > 70000) return 0;
    }
}

/* a file from the zip, unpacked (malloc'd, 0 = not there); a 0 is put after it */
static char *zip_get(const Zip *z, const char *name, size_t *len) {
    const unsigned char *e = z->dir, *end = z->data + z->size;
    size_t nl = strlen(name);
    for (int k = 0; k < z->entries && e + 46 <= end && rd32(e) == 0x02014b50; k++) {
        unsigned method = rd16(e + 10), csize = rd32(e + 20), usize = rd32(e + 24), n = rd16(e + 28);
        unsigned extra = rd16(e + 30), comment = rd16(e + 32), off = rd32(e + 42);
        if (n == nl && e + 46 + n <= end && !strncasecmp((const char *)e + 46, name, n) && off + 30 <= z->size) {
            const unsigned char *l = z->data + off, *src = l + 30 + rd16(l + 26) + rd16(l + 28);
            char *out;
            if (rd32(l) != 0x04034b50 || src + csize > end || usize > 200u * 1024 * 1024) return 0;
            if (method == 0) {
                out = malloc(csize + 1);
                if (!out) return 0;
                memcpy(out, src, csize);
                *len = csize;
            } else if (method == 8) {
                size_t got = 0;
                unsigned char *raw = c_inflate_raw(src, csize, &got);
                if (!raw) return 0;
                out = realloc(raw, got + 1);
                if (!out) { free(raw); return 0; }
                *len = got;
            } else return 0;
            out[*len] = 0;
            return out;
        }
        e += 46 + n + extra + comment;
    }
    return 0;
}

/* name="value" inside the tag that starts at tag (up to its '>') */
static int xml_attr(const char *tag, const char *name, char *out, int most) {
    const char *end = strchr(tag, '>'), *p = tag;
    size_t nl = strlen(name);
    if (!end) return 0;
    while ((p = strstr(p, name)) && p < end) {
        if ((p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n' || p[-1] == '\r' || p[-1] == ':') && p[nl] == '=' && (p[nl + 1] == '"' || p[nl + 1] == '\'')) {
            char q = p[nl + 1];
            int n = 0;
            p += nl + 2;
            while (*p && *p != q && n < most - 1) out[n++] = *p++;
            out[n] = 0;
            return 1;
        }
        p += nl;
    }
    return 0;
}

/* &amp; and friends back to signs; cut at a whole letter so it fits */
static void xml_text(const char *s, const char *end, char *out, int most) {
    int n = 0;
    while (s < end && *s) {
        char buf[8];
        int bl = 0;
        if (*s == '&') {
            const char *semi = memchr(s, ';', (size_t)(end - s) < 12 ? (size_t)(end - s) : 12);
            if (semi) {
                unsigned cp = 0;
                if (!strncmp(s, "&amp;", 5)) cp = '&';
                else if (!strncmp(s, "&lt;", 4)) cp = '<';
                else if (!strncmp(s, "&gt;", 4)) cp = '>';
                else if (!strncmp(s, "&quot;", 6)) cp = '"';
                else if (!strncmp(s, "&apos;", 6)) cp = '\'';
                else if (s[1] == '#') cp = (unsigned)(s[2] == 'x' ? strtoul(s + 3, 0, 16) : strtoul(s + 2, 0, 10));
                if (cp) {
                    if (cp < 0x80) buf[bl++] = (char)cp;
                    else if (cp < 0x800) { buf[bl++] = (char)(0xC0 | cp >> 6); buf[bl++] = (char)(0x80 | (cp & 63)); }
                    else if (cp < 0x10000) { buf[bl++] = (char)(0xE0 | cp >> 12); buf[bl++] = (char)(0x80 | ((cp >> 6) & 63)); buf[bl++] = (char)(0x80 | (cp & 63)); }
                    else { buf[bl++] = (char)(0xF0 | cp >> 18); buf[bl++] = (char)(0x80 | ((cp >> 12) & 63)); buf[bl++] = (char)(0x80 | ((cp >> 6) & 63)); buf[bl++] = (char)(0x80 | (cp & 63)); }
                    s = semi + 1;
                }
            }
        }
        if (!bl) {
            int l = ((unsigned char)*s & 0xE0) == 0xC0 ? 2 : ((unsigned char)*s & 0xF0) == 0xE0 ? 3 : ((unsigned char)*s & 0xF8) == 0xF0 ? 4 : 1;
            for (int k = 0; k < l && s < end && *s; k++) buf[bl++] = *s++;
        }
        if (n + bl >= most) break;
        if (bl == 1 && (buf[0] == '\n' || buf[0] == '\r' || buf[0] == '\t')) buf[0] = ' ';
        memcpy(out + n, buf, bl);
        n += bl;
    }
    out[n] = 0;
}

/* all <t> texts between s and end (not the reading hints in <rPh>) */
static void xml_runs(const char *s, const char *end, char *out, int most) {
    int n = 0;
    out[0] = 0;
    while (s < end && (s = strstr(s, "<t")) && s < end) {
        const char *gt, *close;
        if (s[2] != '>' && s[2] != ' ') { s += 2; continue; }
        gt = strchr(s, '>');
        if (!gt || gt > end) break;
        if (gt[-1] == '/') { s = gt; continue; }
        close = strstr(gt, "</t>");
        if (!close || close > end) break;
        xml_text(gt + 1, close, out + n, most - n);
        n += (int)strlen(out + n);
        s = close + 4;
    }
}

typedef struct { unsigned style; } XStyle;

/* number format code to one of ours */
static int xlsx_format(int id, const char *code) {
    if (id == 9 || id == 10) return F_PERCENT;
    if ((id >= 14 && id <= 17) || id == 22) return F_DATE;
    if (id == 2) return F_FIXED;
    if (id == 3 || id == 4) return F_THOUSANDS;
    if (code && code[0]) {
        char c[128];
        int n = 0, inq = 0, inb = 0, date = 0;
        for (const char *q = code; *q && n < 127; q++) {      /* without "text" and [colour] parts */
            if (*q == '"') { inq = !inq; continue; }
            if (*q == '[') { inb = 1; continue; }
            if (*q == ']') { inb = 0; continue; }
            if (inq || inb || *q == '\\') continue;
            c[n++] = (char)tolower((unsigned char)*q);
        }
        c[n] = 0;
        if (strstr(code, "\xE2\x82\xAC") || strstr(code, "EUR")) return F_CURRENCY;
        if (strchr(code, '$') && !strstr(code, "[$-")) return F_DOLLAR;
        if (strchr(c, '%')) return F_PERCENT;
        if ((strchr(c, 'd') || strchr(c, 'y')) && strchr(c, 'm')) date = 1;
        if (date) return F_DATE;
        if (strstr(c, "#,##0")) return F_THOUSANDS;
        if (strstr(c, "0.00")) return F_FIXED;
    }
    return F_GENERAL;
}

static CColor xlsx_rgb(const char *tag) {
    char v[16];
    if (xml_attr(tag, "rgb", v, sizeof(v)) && strlen(v) >= 6) {
        unsigned x = (unsigned)strtoul(v, 0, 16);
        if (strlen(v) == 8 && (x >> 24) == 0) return 0;               /* see-through */
        return 0xFF000000u | (x & 0xFFFFFF);
    }
    return 0;
}

/* styles.xml: for each cell look its bits in our style */
static unsigned *xlsx_styles(const char *x, int *count) {
    int fmt_ids[400], nfmt = 0, nfonts = 0, nfills = 0, nxf = 0;
    char *fmt_codes[400];
    unsigned font_bits[256], fill_bits[256], *out;
    const char *p, *end;
    *count = 0;
    if (!x) return 0;
    if ((p = strstr(x, "<numFmts")) && (end = strstr(p, "</numFmts>")))
        for (const char *q = p; (q = strstr(q, "<numFmt ")) && q < end && nfmt < 400; q++) {
            char id[16], code[256];
            if (xml_attr(q, "numFmtId", id, sizeof(id)) && xml_attr(q, "formatCode", code, sizeof(code))) {
                char dec[256];
                xml_text(code, code + strlen(code), dec, sizeof(dec));
                fmt_ids[nfmt] = atoi(id);
                fmt_codes[nfmt++] = strdup(dec);
            }
        }
    if ((p = strstr(x, "<fonts")) && (end = strstr(p, "</fonts>")))
        for (const char *q = p + 6; (q = strstr(q, "<font")) && q < end && nfonts < 256; q++) {
            const char *fe = strstr(q, "</font>"), *col;
            unsigned b = 0;
            if (q[5] != '>' && q[5] != ' ') continue;
            if (!fe || fe > end) fe = strchr(q, '>');
            if (strstr(q, "<b/>") && strstr(q, "<b/>") < fe) b |= 8;
            if (strstr(q, "<b val=\"1\"") && strstr(q, "<b val=\"1\"") < fe) b |= 8;
            if (strstr(q, "<u") && strstr(q, "<u") < fe) b |= 64;
            if (strstr(q, "<strike") && strstr(q, "<strike") < fe) b |= 128;
            if ((col = strstr(q, "<color ")) && col < fe) {
                CColor cl = xlsx_rgb(col);
                if (cl && (cl & 0xFFFFFF) != 0) b |= (unsigned)color_index(cl) << 16;
            }
            font_bits[nfonts++] = b;
        }
    if ((p = strstr(x, "<fills")) && (end = strstr(p, "</fills>")))
        for (const char *q = p + 6; (q = strstr(q, "<fill>")) && q < end && nfills < 256; q++) {
            const char *fe = strstr(q, "</fill>"), *fg = strstr(q, "<fgColor"), *solid = strstr(q, "\"solid\"");
            unsigned b = 0;
            if (fe && fg && fg < fe && solid && solid < fe) {
                CColor cl = xlsx_rgb(fg);
                if (cl && (cl & 0xFFFFFF) != 0xFFFFFF) b = (unsigned)color_index(cl) << 8;
            }
            fill_bits[nfills++] = b;
        }
    if (!(p = strstr(x, "<cellXfs")) || !(end = strstr(p, "</cellXfs>"))) {
        for (int k = 0; k < nfmt; k++) free(fmt_codes[k]);
        return 0;
    }
    out = calloc(4096, sizeof(unsigned));
    for (const char *q = p + 8; (q = strstr(q, "<xf")) && q < end && nxf < 4096; q++) {
        char v[64];
        unsigned b = 0;
        int id = xml_attr(q, "numFmtId", v, sizeof(v)) ? atoi(v) : 0, f;
        const char *code = 0, *xe = strstr(q, "</xf>"), *nx = strstr(q + 3, "<xf"), *al;
        if (q[3] != ' ' && q[3] != '>' && q[3] != '/') continue;
        for (int k = 0; k < nfmt; k++) if (fmt_ids[k] == id) code = fmt_codes[k];
        f = xlsx_format(id, code);
        b |= (unsigned)f;
        if (xml_attr(q, "fontId", v, sizeof(v)) && atoi(v) >= 0 && atoi(v) < nfonts) b |= font_bits[atoi(v)];
        if (xml_attr(q, "fillId", v, sizeof(v)) && atoi(v) >= 0 && atoi(v) < nfills) b |= fill_bits[atoi(v)];
        if (xe && (!nx || xe < nx) && (al = strstr(q, "<alignment")) && al < xe) {
            if (xml_attr(al, "horizontal", v, sizeof(v))) {
                if (!strcmp(v, "left")) b |= A_LEFT << 4;
                else if (!strcmp(v, "center") || !strcmp(v, "centerContinuous")) b |= A_CENTER << 4;
                else if (!strcmp(v, "right")) b |= A_RIGHT << 4;
            }
            if (xml_attr(al, "wrapText", v, sizeof(v)) && (v[0] == '1' || v[0] == 't')) b |= WRAP_BIT;
        }
        out[nxf++] = b;
    }
    for (int k = 0; k < nfmt; k++) free(fmt_codes[k]);
    *count = nxf;
    return out;
}

/* "B12" -> column 1, row 11 (columns past Z and rows past the end: -1) */
static int xlsx_ref(const char *s, int *c, int *r) {
    int col = 0, row = 0, letters = 0;
    while (isalpha((unsigned char)*s)) { col = col * 26 + (toupper((unsigned char)*s) - 'A' + 1); s++; letters++; }
    while (isdigit((unsigned char)*s)) { if (row < 10000000) row = row * 10 + *s - '0'; s++; }
    if (!letters || !row) return 0;
    *c = col - 1; *r = row - 1;
    return 1;
}

typedef struct { int sheet, i; char *cached; } XFormula;

static int load_xlsx(const char *p) {
    FILE *f = fopen(p, "rb");
    unsigned char *data;
    long size;
    Zip z;
    char *wb, *rels, *ss, *st, **strs = 0;
    size_t len;
    int nstrs = 0, nst = 0, nsheet = 0, cut = 0, unknown = 0;
    unsigned *styles;
    XFormula *fl = 0;
    int nfl = 0, capfl = 0;
    if (!f) { c_notify("The file could not be opened"); return -1; }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 48L * 1024 * 1024) { fclose(f); c_notify("This Excel file is too big"); return -1; }
    data = malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, f) != (size_t)size) { fclose(f); free(data); c_notify("The file could not be read"); return -1; }
    fclose(f);
    if (!zip_open(&z, data, (size_t)size) || !(wb = zip_get(&z, "xl/workbook.xml", &len))) {
        free(data);
        c_notify("This is not an Excel file (.xlsx)");
        return -1;
    }
    rels = zip_get(&z, "xl/_rels/workbook.xml.rels", &len);
    clear_sheet();
    /* the texts that cells share */
    if ((ss = zip_get(&z, "xl/sharedStrings.xml", &len))) {
        int cap = 0;
        for (const char *q = ss; (q = strstr(q, "<si")); ) {
            const char *e = strstr(q, "</si>"), *gt = strchr(q, '>');
            char t[MAXTEXT];
            if (!gt) break;
            if (gt[-1] == '/') { e = gt; t[0] = 0; }
            else if (!e) break;
            else {
                /* without the reading hints */
                char *copy = strndup(gt + 1, (size_t)(e - gt - 1)), *h;
                while ((h = strstr(copy, "<rPh"))) { char *he = strstr(h, "</rPh>"); if (!he) { *h = 0; break; } memmove(h, he + 6, strlen(he + 6) + 1); }
                xml_runs(copy, copy + strlen(copy), t, sizeof(t));
                free(copy);
            }
            if (nstrs >= cap) { cap = cap * 2 + 256; strs = realloc(strs, cap * sizeof(char *)); }
            strs[nstrs++] = strdup(t);
            q = e + 1;
        }
        free(ss);
    }
    st = zip_get(&z, "xl/styles.xml", &len);
    styles = xlsx_styles(st, &nst);
    free(st);
    /* every sheet, in the order of the workbook */
    for (const char *q = wb; (q = strstr(q, "<sheet ")) && nsheet < MAXSHEETS; q++) {
        char name[64], rid[64], target[256], tname[300], *x, *t;
        const char *r;
        Sheet *sh;
        if (!xml_attr(q, "name", name, sizeof(name))) continue;
        { char dec[64]; xml_text(name, name + strlen(name), dec, 31); snprintf(name, sizeof(name), "%s", dec); }
        target[0] = 0;
        if ((xml_attr(q, "r:id", rid, sizeof(rid)) || xml_attr(q, "id", rid, sizeof(rid))) && rels) {
            char key[80];
            snprintf(key, sizeof(key), "Id=\"%s\"", rid);
            for (r = rels; (r = strstr(r, "<Relationship")); r++) {
                const char *gt = strchr(r, '>'), *k = strstr(r, key);
                if (k && gt && k < gt) { xml_attr(r, "Target", target, sizeof(target)); break; }
            }
        }
        if (!target[0]) snprintf(target, sizeof(target), "worksheets/sheet%d.xml", nsheet + 1);
        if (target[0] == '/') snprintf(tname, sizeof(tname), "%s", target + 1);
        else snprintf(tname, sizeof(tname), "xl/%s", target);
        if (!(x = zip_get(&z, tname, &len))) continue;
        if (bad_sheet_name(name) || find_sheet(name)) snprintf(name, sizeof(name), "Sheet%d", nsheet + 1);
        if (nsheet == 0) snprintf(S->name, sizeof(S->name), "%s", name);
        else if (!(sheets[nsheets] = sheet_alloc(name))) { free(x); break; }
        else show_sheet(nsheets++);
        sh = S;
        nsheet++;
        /* frozen rows and columns */
        if ((t = strstr(x, "<pane ")) && strstr(t, "frozen")) {
            char v[16];
            int fr = 0, fc = 0;
            if (xml_attr(t, "ySplit", v, sizeof(v))) fr = (int)atof(v);
            if (xml_attr(t, "xSplit", v, sizeof(v))) fc = (int)atof(v);
            freeze_rows = max(0, min(50, fr));
            freeze_cols = max(0, min(10, fc));
            top_row = freeze_rows; left_col = freeze_cols;
        }
        /* column widths (Excel counts in letters) */
        for (t = x; (t = strstr(t, "<col ")); t++) {
            char a[16], b[16], w[32];
            if (xml_attr(t, "min", a, sizeof(a)) && xml_attr(t, "max", b, sizeof(b)) && xml_attr(t, "width", w, sizeof(w)))
                for (int c = atoi(a) - 1; c < atoi(b) && c < COLS; c++)
                    if (c >= 0) colw[c] = max(MIN_COL_W, min(600, (int)(atof(w) * 12.5 + 0.5)));
        }
        /* the cells */
        {
            char *shared_f[256] = {0};
            int shared_c[256], shared_r[256], last_c = -1, last_r = 0;
            for (t = strstr(x, "<sheetData"); t && (t = strstr(t, "<c")); ) {
                char v[64], ty[16], text[MAXTEXT], *gt, *end;
                int c, rr, idx = -1;
                unsigned stb = 0;
                if (t[2] == 'o') { t += 2; continue; }          /* <col>, <cols> */
                if (t[2] != ' ' && t[2] != '>' && t[2] != '/') { t += 2; continue; }
                gt = strchr(t, '>');
                if (!gt) break;
                if (xml_attr(t, "r", v, sizeof(v)) && xlsx_ref(v, &c, &rr)) { last_c = c; last_r = rr; }
                else { c = ++last_c; rr = last_r; }
                if (xml_attr(t, "s", v, sizeof(v)) && atoi(v) >= 0 && atoi(v) < nst) stb = styles[atoi(v)];
                ty[0] = 0;
                xml_attr(t, "t", ty, sizeof(ty));
                if (gt[-1] == '/') end = gt;                    /* empty: only a look */
                else if (!(end = strstr(gt, "</c>"))) break;
                if (c >= COLS || rr >= ROWS) { cut = 1; t = end + 1; continue; }
                text[0] = 0;
                {
                    char *fv = strstr(gt, "<f"), *vv = strstr(gt, "<v>"), *is = strstr(gt, "<is>");
                    char formula[MAXTEXT] = "", cached[MAXTEXT] = "";
                    if (fv && fv < end && (fv[2] == '>' || fv[2] == ' ' || fv[2] == '/')) {
                        char *fgt = strchr(fv, '>'), *fend, si[16];
                        int is_shared = xml_attr(fv, "t", v, sizeof(v)) && !strcmp(v, "shared");
                        int k = xml_attr(fv, "si", si, sizeof(si)) ? atoi(si) : -1;
                        if (fgt && fgt[-1] != '/' && (fend = strstr(fgt, "</f>")) && fend < end) {
                            formula[0] = '=';
                            xml_text(fgt + 1, fend, formula + 1, sizeof(formula) - 1);
                            if (is_shared && k >= 0 && k < 256) {
                                free(shared_f[k]);
                                shared_f[k] = strdup(formula);
                                shared_c[k] = c; shared_r[k] = rr;
                            }
                        } else if (is_shared && k >= 0 && k < 256 && shared_f[k]) {
                            char *moved;
                            rw_dc = c - shared_c[k]; rw_dr = rr - shared_r[k];
                            moved = rewrite(shared_f[k], RW_SHIFT);
                            snprintf(formula, sizeof(formula), "%s", moved ? moved : "");
                            free(moved);
                        }
                    }
                    if (vv && vv < end) {
                        char *ve = strstr(vv, "</v>");
                        if (ve && ve < end) xml_text(vv + 3, ve, cached, sizeof(cached));
                    }
                    if (!strcmp(ty, "s")) { idx = atoi(cached); snprintf(cached, sizeof(cached), "%s", idx >= 0 && idx < nstrs ? strs[idx] : ""); }
                    else if (!strcmp(ty, "inlineStr") && is && is < end) xml_runs(is, end, cached, sizeof(cached));
                    else if (!strcmp(ty, "b")) snprintf(cached, sizeof(cached), "%s", cached[0] == '1' ? "TRUE" : "FALSE");
                    else if ((!ty[0] || !strcmp(ty, "n")) && cached[0]) {
                        double d = strtod(cached, 0);
                        snprintf(cached, sizeof(cached), "%.15g", d);
                        if (strchr(cached, 'e')) snprintf(cached, sizeof(cached), "%.10f", d);
                    }
                    if (formula[0]) {
                        snprintf(text, sizeof(text), "%s", formula);
                        if (nfl >= capfl) { capfl = capfl * 2 + 64; fl = realloc(fl, capfl * sizeof(XFormula)); }
                        fl[nfl].sheet = nsheet - 1;
                        fl[nfl].i = rr * COLS + c;
                        fl[nfl].cached = strdup(cached);
                        nfl++;
                    } else snprintf(text, sizeof(text), "%s", cached);
                    /* a text starting with = is no formula here */
                    if ((!strcmp(ty, "s") || !strcmp(ty, "inlineStr")) && text[0] == '=') text[0] = ' ';
                }
                if (text[0] || stb) raw_set(rr * COLS + c, text, stb);
                t = end + 1;
            }
            for (int k = 0; k < 256; k++) free(shared_f[k]);
        }
        /* joined cells */
        for (t = x; (t = strstr(t, "<mergeCell ")); t++) {
            char v[32], *colon;
            Merge m;
            if (!xml_attr(t, "ref", v, sizeof(v)) || !(colon = strchr(v, ':'))) continue;
            *colon = 0;
            if (xlsx_ref(v, &m.c0, &m.r0) && xlsx_ref(colon + 1, &m.c1, &m.r1) && m.c1 < COLS && m.r1 < ROWS && nmerges < MAXMERGES &&
                m.c0 <= m.c1 && m.r0 <= m.r1 && (m.c0 < m.c1 || m.r0 < m.r1))
                merges[nmerges++] = m;
        }
        free(x);
        (void)sh;
    }
    /* formulas CountBird does not know (or that do not fit): keep Excel's last result */
    need_recalc = 1;
    recalc();
    for (int k = 0; k < nfl; k++) {
        Sheet *sh = sheets[fl[k].sheet];
        if (sh && sh->err[fl[k].i] && fl[k].cached[0] != '#') {
            char t[MAXTEXT];
            bind_data(sh);
            snprintf(t, sizeof(t), "%s", fl[k].cached);
            raw_set(fl[k].i, t, style[fl[k].i]);
            unknown++;
        }
        free(fl[k].cached);
    }
    free(fl);
    for (int k = 0; k < nstrs; k++) free(strs[k]);
    free(strs);
    free(styles);
    free(wb);
    free(rels);
    free(data);
    if (!nsheet) { clear_sheet(); c_notify("No sheets found in this Excel file"); return -1; }
    show_sheet(0);
    need_recalc = 1;
    clear_history();
    /* saved as a CountBird sheet next to it, so the Excel file stays as it is */
    snprintf(path, sizeof(path), "%s", p);
    if (c_ends_with(path, ".xlsx")) strcpy(path + strlen(path) - 5, ".count");
    modified = 1;
    start_screen = 0;
    c_office_recent_remember(p);
    update_title();
    if (cut) c_notify("Only columns A to Z and rows 1 to 999 were opened");
    else if (unknown) {
        char m[120];
        snprintf(m, sizeof(m), "%d formula%s CountBird does not know - shown as numbers", unknown, unknown == 1 ? "" : "s");
        c_notify(m);
    }
    return 0;
}

static int load(const char *p) {
    if (c_ends_with(p, ".xlsx")) return load_xlsx(p);
    FILE *f = fopen(p, "r");
    char line[MAXTEXT + 64];
    int csv = c_ends_with(p, ".csv"), r = 0;
    if (!f) { c_notify("The file could not be opened"); return -1; }
    clear_sheet();
    if (csv) {
        char sep = ',';
        long start = ftell(f);
        if (fgets(line, sizeof(line), f)) {                /* German CSV uses ';' */
            int commas = 0, semis = 0;
            for (char *q = line; *q; q++) { commas += *q == ','; semis += *q == ';'; }
            if (semis > commas) sep = ';';
        }
        fseek(f, start, SEEK_SET);
        while (r < ROWS && fgets(line, sizeof(line), f)) {
            int n = (int)strlen(line);
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            load_csv_line(line, r++, sep);
        }
    } else {
        int seen_sheet = 0;
        if (!fgets(line, sizeof(line), f) || strncmp(line, "COUNTBIRD", 9)) {
            fclose(f);
            c_notify("This is not a CountBird sheet");
            return -1;
        }
        while (fgets(line, sizeof(line), f)) {
            int n = (int)strlen(line), c, rr, st;
            char *tab1, *tab2;
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            if (line[0] == 'S' && line[1] == '\t') {                         /* a new sheet starts */
                if (bad_sheet_name(line + 2) || find_sheet(line + 2)) snprintf(line + 2, 16, "Sheet%d", nsheets + 1);
                if (!seen_sheet) snprintf(S->name, sizeof(S->name), "%s", line + 2);
                else if (nsheets < MAXSHEETS && (sheets[nsheets] = sheet_alloc(line + 2))) show_sheet(nsheets++);
                seen_sheet = 1;
                continue;
            }
            if (line[0] == 'F' && line[1] == '\t') {                         /* rows and columns that stay */
                int fr, fc;
                if (sscanf(line + 2, "%d\t%d", &fr, &fc) == 2) { freeze_rows = max(0, min(50, fr)); freeze_cols = max(0, min(10, fc)); }
                continue;
            }
            if (line[0] == 'M' && line[1] == '\t' && nmerges < MAXMERGES) {   /* joined cells */
                Merge m;
                if (sscanf(line + 2, "%d\t%d\t%d\t%d", &m.c0, &m.r0, &m.c1, &m.r1) == 4 && m.c0 >= 0 && m.r0 >= 0 &&
                    m.c1 < COLS && m.r1 < ROWS && m.c0 <= m.c1 && m.r0 <= m.r1 && (m.c0 < m.c1 || m.r0 < m.r1)) merges[nmerges++] = m;
                continue;
            }
            if (line[0] == 'C' && line[1] == '\t' && ncharts < MAXCHARTS) {   /* a chart */
                Chart h;
                if (sscanf(line + 2, "%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d", &h.type, &h.c0, &h.r0, &h.c1, &h.r1,
                           &h.col, &h.row, &h.dx, &h.dy, &h.w, &h.h) == 11 && h.type >= CH_BAR && h.type <= CH_PIE &&
                    h.c0 >= 0 && h.r0 >= 0 && h.c1 < COLS && h.r1 < ROWS && h.col >= 0 && h.col < COLS && h.row >= 0 && h.row < ROWS) {
                    h.w = max(160, min(1600, h.w)); h.h = max(120, min(1200, h.h));
                    charts[ncharts++] = h;
                }
                continue;
            }
            if (line[0] == 'R' && line[1] == '\t' && nrules < MAXRULES) {    /* colour rule */
                Rule u;
                unsigned col;
                const char *text = after_field(line + 2, '\t', 9);
                memset(&u, 0, sizeof(u));
                /* (files from before version 2.1 end after the colour) */
                if (sscanf(line + 2, "%d\t%d\t%d\t%d\t%d\t%lf\t%lf\t%x\t%u", &u.c0, &u.r0, &u.c1, &u.r1, &u.op, &u.a, &u.b, &col, &u.look) >= 8 &&
                    u.c0 >= 0 && u.c1 < COLS && u.r0 >= 0 && u.r1 < ROWS && u.op >= 0 && u.op < RULE_KINDS) {
                    u.fill = 0xFF000000u | col;
                    if (text) snprintf(u.t, sizeof(u.t), "%s", text);
                    rules[nrules++] = u;
                }
                continue;
            }
            if (line[0] == 'W' && line[1] == '\t') {           /* column width */
                int w;
                if (sscanf(line + 2, "%d\t%d", &c, &w) == 2 && c >= 0 && c < COLS) colw[c] = max(MIN_COL_W, min(600, w));
                continue;
            }
            tab1 = strchr(line, '\t');
            if (!tab1) continue;
            tab2 = strchr(tab1 + 1, '\t');
            if (!tab2) continue;
            *tab1 = 0;
            if (parse_ref(line, &c, &rr, 0, 0) <= 0 || rr < 0) continue;
            st = atoi(tab1 + 1) & S_LOOK;
            {   /* colours: "style:RRGGBB:RRGGBB" (fill, text; "-" = none) */
                char *q = strchr(tab1 + 1, ':');
                if (q && q < tab2) {
                    if (q[1] != '-') st |= color_index(0xFF000000u | (CColor)strtoul(q + 1, 0, 16)) << 8;
                    q = strchr(q + 1, ':');
                    if (q && q < tab2 && q[1] != '-') st |= color_index(0xFF000000u | (CColor)strtoul(q + 1, 0, 16)) << 16;
                }
            }
            raw_set(rr * COLS + c, tab2 + 1, (unsigned)st);
        }
    }
    fclose(f);
    show_sheet(0);
    clear_history();
    snprintf(path, sizeof(path), "%s", p);
    modified = 0;
    start_screen = 0;
    c_office_recent_remember(p);
    update_title();
    return 0;
}

static void csv_field(FILE *f, const char *t, char sep) {
    if (strchr(t, sep) || strchr(t, '"')) {
        fputc('"', f);
        for (; *t; t++) { if (*t == '"') fputc('"', f); fputc(*t, f); }
        fputc('"', f);
    } else fputs(t, f);
}

/* how far the sheet goes */
static void used_size(int *cols, int *rows) {
    *cols = *rows = 0;
    for (int i = 0; i < NCELLS; i++)
        if (cell[i]) { if (i % COLS + 1 > *cols) *cols = i % COLS + 1; if (i / COLS + 1 > *rows) *rows = i / COLS + 1; }
}

/* values: 0 = what was typed (formulas stay), 1 = what is shown */
static int write_csv(const char *p, int values) {
    FILE *f = c_save_begin(p);
    int nc, nr;
    if (!f) return -1;
    used_size(&nc, &nr);
    for (int r = 0; r < nr; r++) {
        for (int c = 0; c < nc; c++) {
            int i = r * COLS + c, how, red;
            char t[MAXTEXT];
            if (c) fputc(',', f);
            if (!cell[i]) continue;
            if (values) { shown_text(i, t, &how, &red); csv_field(f, t, ','); }
            else csv_field(f, cell[i], ',');
        }
        fputc('\n', f);
    }
    return c_save_end(f, p);
}

static int save(const char *p) {
    FILE *f;
    char full[256];
    snprintf(full, sizeof(full), "%s", p);
    if (!c_ends_with(full, ".count") && !c_ends_with(full, ".csv") && strlen(full) < sizeof(full) - 7) strcat(full, ".count");
    if (c_ends_with(full, ".csv")) {
        if (write_csv(full, 0) < 0) { c_notify("Could not save here"); return -1; }
    } else {
        if (!(f = c_save_begin(full))) { c_notify("Could not save here"); return -1; }
        fputs("COUNTBIRD 2\n", f);              /* (sdk/lib/doctext.c reads this too: a new version or layout -> change it there) */
        for (int k = 0; k < nsheets; k++) {
            Sheet *h = sheets[k];
            fprintf(f, "S\t%s\n", h->name);
            if (h->fz_rows || h->fz_cols) fprintf(f, "F\t%d\t%d\n", h->fz_rows, h->fz_cols);
            for (int c = 0; c < COLS; c++) if (h->colw[c] != DEF_COL_W) fprintf(f, "W\t%d\t%d\n", c, h->colw[c]);
            for (int j = 0; j < h->n_rules; j++) {
                Rule *u = &h->rules[j];
                fprintf(f, "R\t%d\t%d\t%d\t%d\t%d\t%.17g\t%.17g\t%06X\t%u\t%s\n", u->c0, u->r0, u->c1, u->r1, u->op, u->a, u->b,
                        u->fill & 0xFFFFFF, u->look, u->t);
            }
            for (int j = 0; j < h->n_merges; j++)
                fprintf(f, "M\t%d\t%d\t%d\t%d\n", h->merges[j].c0, h->merges[j].r0, h->merges[j].c1, h->merges[j].r1);
            for (int j = 0; j < h->n_charts; j++) {
                Chart *g = &h->charts[j];
                fprintf(f, "C\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n", g->type, g->c0, g->r0, g->c1, g->r1,
                        g->col, g->row, g->dx, g->dy, g->w, g->h);
            }
            for (int i = 0; i < NCELLS; i++) {
                char name[8];
                unsigned st = h->style[i];
                if (!h->cell[i] && !st) continue;
                cell_name(i % COLS, i / COLS, name);
                fprintf(f, "%s\t%u", name, st & S_LOOK);
                if (S_FILL(st) || S_INK(st)) {
                    char a[8] = "-", b[8] = "-";
                    if (S_FILL(st)) sprintf(a, "%06X", colors[S_FILL(st)] & 0xFFFFFF);
                    if (S_INK(st)) sprintf(b, "%06X", colors[S_INK(st)] & 0xFFFFFF);
                    fprintf(f, ":%s:%s", a, b);
                }
                fprintf(f, "\t%s\n", h->cell[i] ? h->cell[i] : "");
            }
        }
        if (c_save_end(f, full) < 0) { c_notify("Could not save (the old file is unchanged)"); return -1; }
    }
    snprintf(path, sizeof(path), "%s", full);
    modified = 0;
    c_office_recent_remember(full);
    update_title();
    say("Saved");
    return 0;
}

/* ======================================================================== */
/* Selection and grid geometry                                              */
/* ======================================================================== */
static void sel_rect(int *c0, int *r0, int *c1, int *r1) {
    *c0 = min(cc, ec); *c1 = max(cc, ec);
    *r0 = min(cr, er); *r1 = max(cr, er);
}

static int grid_bottom(void) { return win.h - STATUS_H; }

/* --- Row heights: taller where wrapped text needs more lines ------------------ */
static unsigned rowh_ver[ROWS];
static int line_h(void) { return c_font_height(C_FONT_NORMAL) + 3; }
static void shown_text(int i, char *out, int *how, int *red);

/* break text into lines that fit into w: returns how many (starts and lengths may be 0) */
static int wrap_lines(const char *t, int font, int w, int *starts, int *lens, int most) {
    int n = 0, p = 0, len = (int)strlen(t);
    if (w < 12) w = 12;
    while (p < len && n < most) {
        int q = p, end, last_space = -1, width = 0;
        while (q < len && t[q] != '\n') {
            char ch[8];
            int nq = c_utf8_next(t, len, q), cw;
            memcpy(ch, t + q, nq - q); ch[nq - q] = 0;
            cw = c_text_width(ch, font);
            if (width + cw > w && q > p) break;
            if (t[q] == ' ') last_space = q;
            width += cw;
            q = nq;
        }
        end = q;
        if (q < len && t[q] != '\n' && last_space > p) end = last_space;    /* full: break at a space */
        if (starts) starts[n] = p;
        if (lens) lens[n] = end - p;
        n++;
        p = end;
        while (p < len && t[p] == ' ') p++;
        if (p < len && t[p] == '\n') p++;
    }
    return n ? n : 1;
}

/* --- Joined cells ------------------------------------------------------------- */
static int merge_at(int c, int r) {
    for (int k = 0; k < nmerges; k++)
        if (c >= merges[k].c0 && c <= merges[k].c1 && r >= merges[k].r0 && r <= merges[k].r1) return k;
    return -1;
}

static int row_height(int r) {
    if (rowh_ver[r] != layout_ver) {
        int h = ROW_H;
        for (int c = 0; c < COLS; c++) {
            int i = r * COLS + c, how, red, n;
            char t[MAXTEXT];
            if (!cell[i] || !S_WRAP(style[i]) || merge_at(c, r) >= 0) continue;
            if (need_recalc) recalc();
            if (kind[i] != V_TEXT) continue;
            shown_text(i, t, &how, &red);
            n = wrap_lines(t, S_BOLD(style[i]) ? C_FONT_BOLD : C_FONT_NORMAL, colw[c] - 12, 0, 0, 40);
            h = max(h, n * line_h() + 8);
        }
        rowh[r] = (short)min(h, 400);
        rowh_ver[r] = layout_ver;
    }
    return rowh[r];
}
#define RH(r) row_height(r)

/* --- Which rows and columns are on screen: the frozen ones first, then from top_row / left_col */
static int first_row(void) { return freeze_rows > 0 ? 0 : top_row; }
static int next_row(int r) { r++; if (r == freeze_rows && top_row > r) r = top_row; return r; }
static int first_col(void) { return freeze_cols > 0 ? 0 : left_col; }
static int next_col(int c) { c++; if (c == freeze_cols && left_col > c) c = left_col; return c; }

static void fix_scroll(void) {
    top_row = max(freeze_rows, min(ROWS - 1, top_row));
    left_col = max(freeze_cols, min(COLS - 1, left_col));
}

/* where the rows and columns that scroll begin */
static int scroll_top_y(void) { int y = CELLS_Y; for (int k = 0; k < freeze_rows; k++) y += RH(k); return y; }
static int scroll_left_x(void) { int x = HEAD_W; for (int k = 0; k < freeze_cols; k++) x += colw[k]; return x; }

static int visible_rows(void) {
    int y = scroll_top_y(), n = 0, b = grid_bottom();
    for (int r = top_row; r < ROWS && y + RH(r) <= b; r++) { y += RH(r); n++; }
    return max(1, n);
}

/* y of row r on screen (-100000 = scrolled away) */
static int row_y(int r) {
    int y = CELLS_Y, k;
    for (k = 0; k < freeze_rows && k < r; k++) y += RH(k);
    if (r < freeze_rows) return y;
    if (r < top_row) return -100000;
    for (k = top_row; k < r; k++) { y += RH(k); if (y > 20000) return 20000; }
    return y;
}

/* x of column c on screen (-100000 = scrolled away; may be off to the right) */
static int col_x(int c) {
    int x = HEAD_W, k;
    for (k = 0; k < freeze_cols && k < c; k++) x += colw[k];
    if (c < freeze_cols) return x;
    if (c < left_col) return -100000;
    for (k = left_col; k < c; k++) x += colw[k];
    return x;
}

/* the part of a range that is on screen: 0 = none of it */
static int range_rect(int c0, int r0, int c1, int r1, int *x0, int *y0, int *x1, int *y1) {
    int bottom = grid_bottom(), found = 0, r, c, y, x;
    *x0 = *y0 = 1 << 30;
    *x1 = *y1 = -(1 << 30);
    for (r = first_row(), y = CELLS_Y; r < ROWS && y < bottom; y += RH(r), r = next_row(r))
        if (r >= r0 && r <= r1) { if (y < *y0) *y0 = y; if (y + RH(r) > *y1) *y1 = y + RH(r); found |= 1; }
    for (c = first_col(), x = HEAD_W; c < COLS && x < win.w; x += colw[c], c = next_col(c))
        if (c >= c0 && c <= c1) { if (x < *x0) *x0 = x; if (x + colw[c] > *x1) *x1 = x + colw[c]; found |= 2; }
    return found == 3;
}

static void scroll_to(int c, int r) {
    if (r >= freeze_rows) {
        if (r < top_row) top_row = r;
        else if (row_y(r) + RH(r) > grid_bottom()) {
            int avail = grid_bottom() - scroll_top_y(), used = RH(r);
            top_row = r;
            while (top_row - 1 >= freeze_rows && used + RH(top_row - 1) <= avail) { top_row--; used += RH(top_row); }
        }
    }
    if (c >= freeze_cols) {
        if (c < left_col) left_col = c;
        else if (col_x(c) + colw[c] > win.w) {
            int avail = win.w - scroll_left_x(), used = colw[c];
            left_col = c;
            while (left_col - 1 >= freeze_cols && used + colw[left_col - 1] <= avail) { left_col--; used += colw[left_col]; }
        }
    }
    fix_scroll();
}

static void select_cell(int c, int r) {
    int k;
    cc = ec = max(0, min(COLS - 1, c));
    cr = er = max(0, min(ROWS - 1, r));
    if ((k = merge_at(cc, cr)) >= 0) {             /* joined cells: all of them */
        cc = merges[k].c0; cr = merges[k].r0; ec = merges[k].c1; er = merges[k].r1;
    }
    scroll_to(cc, cr);
}

/* a point in the cells: 1 = yes (column and row) */
static int hit_cell(int x, int y, int *c, int *r) {
    int b = grid_bottom(), yy = CELLS_Y, xx = HEAD_W, k;
    if (y < CELLS_Y || y >= b || x < HEAD_W) return 0;
    for (k = first_row(); k < ROWS - 1; k = next_row(k)) { if (y < yy + RH(k)) break; yy += RH(k); }
    *r = min(k, ROWS - 1);
    for (k = first_col(); k < COLS - 1; k = next_col(k)) { if (x < xx + colw[k]) break; xx += colw[k]; }
    *c = min(k, COLS - 1);
    return 1;
}

/* the same, but clamped to the edges (for dragging past them) */
static void hit_cell_clamped(int x, int y, int *c, int *r) {
    int cx, ry;
    if (y < CELLS_Y) *r = max(0, top_row - 1);
    else if (y >= grid_bottom()) *r = min(ROWS - 1, top_row + visible_rows());
    else hit_cell(max(x, HEAD_W), y, &cx, r);
    if (x < HEAD_W) *c = max(0, left_col - 1);
    else hit_cell(x, CELLS_Y, c, &ry);
}

/* ======================================================================== */
/* Editing                                                                  */
/* ======================================================================== */
/* the fill handle: the small square at the bottom right of the selection */
static int handle_pos(int *hx, int *hy) {
    int c0, r0, c1, r1, x0, y0, x1, y1;
    sel_rect(&c0, &r0, &c1, &r1);
    if (editing || r1 - r0 > 900 || c1 - c0 > 24) return 0;
    if (col_x(c1) < 0 || row_y(r1) < 0 || !range_rect(c0, r0, c1, r1, &x0, &y0, &x1, &y1)) return 0;
    *hx = x1 - 1;
    *hy = y1 - 1;
    return *hx < win.w && *hy < grid_bottom() - 2 && x1 == col_x(c1) + colw[c1];
}

static void start_edit(const char *text, int mode) {
    snprintf(ebuf, sizeof(ebuf), "%s", text);
    ecur = (int)strlen(ebuf);
    emode = mode;
    editing = 1;
    pt_start = -1;
    ec = cc; er = cr;
}

/* money typed in: "12,50 €", "€12", "1.234,50 EUR", "$3.99", "20 USD".
   num gets the plain number ("12.50"), cur 1 = euro, 2 = dollar */
static int money_parse(const char *t, char *num, int *cur) {
    char b[64], o[64] = "";
    int n = 0, m = 0, lc = -1, ld = -1, digits = 0;
    *cur = 0;
    for (const char *s = t; *s; ) {
        if (n >= 60) return 0;
        if (!strncmp(s, "\xE2\x82\xAC", 3)) { *cur = 1; s += 3; continue; }
        if (*s == '$') { *cur = 2; s++; continue; }
        if (!strncasecmp(s, "EUR", 3)) { *cur = 1; s += 3; continue; }
        if (!strncasecmp(s, "USD", 3)) { *cur = 2; s += 3; continue; }
        if (*s == ' ') { s++; continue; }
        b[n++] = *s++;
    }
    b[n] = 0;
    if (!*cur || !n) return 0;
    for (int k = 0; k < n; k++) { if (b[k] == ',') lc = k; if (b[k] == '.') ld = k; }
    for (int k = 0; k < n; k++) {
        char c = b[k];
        if (lc > ld) { if (c == '.') continue; if (c == ',') c = '.'; }     /* German: 1.234,50 */
        else if (c == ',') continue;                                       /* English: 1,234.50 */
        if (c == '-' && m == 0) { o[m++] = c; continue; }
        if (c == '.' && !strchr(o, '.')) { o[m++] = c; o[m] = 0; continue; }
        if (!isdigit((unsigned char)c)) return 0;
        o[m++] = c; o[m] = 0;
        digits = 1;
    }
    o[m] = 0;
    if (!digits) return 0;
    strcpy(num, o);
    return 1;
}

/* a date typed in: "24.12.2026", "24.12.26", "24.12." (this year), "2026-12-24" */
static const char *read_int(const char *s, int *v, int *digits) {
    int n = 0, k = 0;
    while (isdigit((unsigned char)*s) && k < 6) { n = n * 10 + (*s - '0'); s++; k++; }
    *v = n;
    *digits = k;
    return s;
}

static int parse_date(const char *t, double *serial) {
    int a, b, c = 0, da, db, dc = 0, y, m, d;
    const char *s = t;
    static const int mdays[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    while (*s == ' ') s++;
    s = read_int(s, &a, &da);
    if (!da) return 0;
    if (*s == '.' && da <= 2) {
        s = read_int(s + 1, &b, &db);
        if (!db || db > 2 || *s != '.') return 0;          /* "12.5" is a number */
        s = read_int(s + 1, &c, &dc);
        d = a; m = b;
        if (dc == 0) { int ty, tm, tday; serial_date(today(), &ty, &tm, &tday); y = ty; }
        else if (dc <= 2) y = c < 30 ? 2000 + c : 1900 + c;
        else if (dc == 4) y = c;
        else return 0;
    } else if (*s == '-' && da == 4) {
        y = a;
        s = read_int(s + 1, &m, &db);
        if (!db || db > 2 || *s != '-') return 0;
        s = read_int(s + 1, &d, &dc);
        if (!dc || dc > 2) return 0;
    } else return 0;
    while (*s == ' ') s++;
    if (*s) return 0;
    if (y < 1900 || y > 9999 || m < 1 || m > 12 || d < 1 || d > mdays[m - 1]) return 0;
    if (m == 2 && d == 29 && !((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 0;
    *serial = date_serial(y, m, d);
    return 1;
}

/* a formula over euro (or dollar) cells shows euros (or dollars) too; over one date a date
   (=A1+7), but two dates give days (=A2-A1) */
static unsigned auto_format_for(const char *t, unsigned s) {
    char up[MAXTEXT];
    int k, dates = 0, no_date = 0;
    if (!t || t[0] != '=' || S_FMT(s) != F_GENERAL) return s;
    for (k = 0; t[k] && k < MAXTEXT - 1; k++) up[k] = (char)toupper((unsigned char)t[k]);
    up[k] = 0;
    if (strstr(up, "TOEUR(")) return (s & ~7u) | F_CURRENCY;
    if (strstr(up, "TOUSD(")) return (s & ~7u) | F_DOLLAR;
    for (const char *q = up; (q = strstr(q, "TODAY(")); q++) dates++;
    for (const char *q = up; (q = strstr(q, "DATE(")); q++) dates++;
    if (strstr(up, "YEAR(") || strstr(up, "MONTH(") || strstr(up, "WEEKDAY(") || strstr(up, "DAYS(") || strstr(up, "COUNT")) no_date = 1;
    for (const char *q = up; (q = strstr(q, "DAY(")); q++) if (q == up || !isalpha((unsigned char)q[-1])) no_date = 1;
    for (const char *p = t + 1; *p; p++) {
        int c, r, len;
        Sheet *sh;
        if (*p == '"') { p++; while (*p && *p != '"') p++; if (!*p) break; continue; }
        if (!ref_may_start(t, p) || (len = xref(p, &sh, &c, &r, 0, 0)) <= 0) continue;
        if (sh && r >= 0 && c >= 0 && c < COLS) {
            int f = S_FMT(sh->style[r * COLS + c]);
            if (f == F_CURRENCY || f == F_DOLLAR) return (s & ~7u) | (unsigned)f;
            if (f == F_DATE) dates++;
        }
        p += len - 1;
        if (p[1] == ':') {                                  /* a range counts once */
            int c2, r2, l2 = parse_ref(p + 2, &c2, &r2, 0, 0);
            if (l2 > 0) p += 1 + l2;
        }
    }
    if (dates == 1 && !no_date) return (s & ~7u) | F_DATE;
    return s;
}

/* what was typed, as it is kept: "15%" shows as percent, "12,50 €" is 12.50 shown as euros,
   "24.12.2026" is a date (buf has MAXTEXT room) */
static void typed_value(char *buf, unsigned *s) {
    double v;
    int pct, cur;
    char num[64];
    if (buf[0] == '=') { *s = auto_format_for(buf, *s); return; }
    if (parse_number(buf, &v, &pct)) {
        if (pct && S_FMT(*s) == F_GENERAL) *s = (*s & ~7u) | F_PERCENT;
        return;
    }
    if (money_parse(buf, num, &cur)) {
        snprintf(buf, MAXTEXT, "%s", num);
        *s = (*s & ~7u) | (cur == 1 ? F_CURRENCY : F_DOLLAR);
        return;
    }
    if (parse_date(buf, &v)) {
        snprintf(buf, MAXTEXT, "%.0f", v);
        *s = (*s & ~7u) | F_DATE;
    }
}

/* what a cell shows while it is being changed (a date as a date, not as its day number) */
static void edit_source(int i, char *out) {
    const char *t = cell[i] ? cell[i] : "";
    double v;
    int p;
    if (t[0] != '=' && S_FMT(style[i]) == F_DATE && parse_number(t, &v, &p) && v >= 1) format_number(v, F_DATE, out);
    else snprintf(out, MAXTEXT, "%s", t);
}

static void edit_cell(int i) {
    char t[MAXTEXT];
    edit_source(i, t);
    start_edit(t, 1);
}

static void commit_edit(void) {
    int i = cr * COLS + cc;
    unsigned s = style[i];
    if (!editing) return;
    editing = 0;
    pt_start = -1;
    typed_value(ebuf, &s);
    begin_group();
    set_cell(i, ebuf, s);
}

static void cancel_edit(void) { editing = 0; pt_start = -1; }

static void edit_insert(const char *t) {
    int n = (int)strlen(ebuf), k = (int)strlen(t);
    if (n + k >= MAXTEXT) return;
    memmove(ebuf + ecur + k, ebuf + ecur, n - ecur + 1);
    memcpy(ebuf + ecur, t, k);
    ecur += k;
    pt_start = -1;
}

static const char *const fn_names[] = {"SUM", "AVERAGE", "MIN", "MAX", "COUNT", "COUNTA", "PRODUCT", "IF", "AND", "OR", "NOT",
                                       "COUNTIF", "SUMIF", "AVERAGEIF", "VLOOKUP",
                                       "ROUND", "ABS", "INT", "SQRT", "MOD", "POWER", "PI",
                                       "TODAY", "DATE", "YEAR", "MONTH", "DAY", "WEEKDAY", "DAYS", "TOEUR", "TOUSD"};
static const char *const fn_hints[] = {"add up", "the middle value", "the smallest", "the biggest", "how many numbers",
                                       "how many filled", "multiply all", "IF(test, yes, no)", "all true?", "one true?", "the opposite",
                                       "COUNTIF(cells, \">100\")", "SUMIF(cells, \"Food\", sums)", "AVERAGEIF(cells, what)",
                                       "VLOOKUP(what, table, column)",
                                       "ROUND(x, digits)", "without minus", "whole number", "square root",
                                       "MOD(x, y) remainder", "POWER(x, y)", "3.14159...",
                                       "the date today", "DATE(year, month, day)", "the year of a date", "the month (1-12)",
                                       "the day (1-31)", "1 = Sunday ... 7 = Saturday", "DAYS(end, start)",
                                       "dollars to euros", "euros to dollars"};

/* --- Suggestions while typing a formula: "=cou" offers COUNT ------------------ */
#define NFN ((int)(sizeof(fn_names) / sizeof(fn_names[0])))
static int sug_idx[NFN], sug_n, sug_sel, sug_start, sug_hidden;
static char sug_word[16];

/* the function names that start like the word before the cursor */
static void update_suggestions(void) {
    int s = ecur, n;
    char w[16];
    sug_n = 0;
    if (!editing || ebuf[0] != '=' || sug_hidden) return;
    while (s > 1 && isalpha((unsigned char)ebuf[s - 1])) s--;
    n = ecur - s;
    if (n < 1 || n >= (int)sizeof(w)) return;
    if (isalnum((unsigned char)ebuf[s - 1]) || ebuf[s - 1] == '$' || ebuf[s - 1] == '.') return;
    if (isalpha((unsigned char)ebuf[ecur])) return;        /* the cursor must be at the end of the word */
    memcpy(w, ebuf + s, n); w[n] = 0;
    for (int k = 0; k < NFN; k++)
        if (!strncasecmp(fn_names[k], w, n) && !(n == (int)strlen(fn_names[k]) && ebuf[ecur] == '(')) sug_idx[sug_n++] = k;
    if (strcasecmp(w, sug_word)) { sug_sel = 0; snprintf(sug_word, sizeof(sug_word), "%s", w); }
    if (sug_sel >= sug_n) sug_sel = 0;
    sug_start = s;
}

/* put the chosen function in place of the word: "=cou" -> "=COUNT(" */
static void accept_suggestion(int k) {
    char t[24];
    int n = (int)strlen(ebuf), f = sug_idx[k];
    snprintf(t, sizeof(t), "%s%s", fn_names[f], strcmp(fn_names[f], "PI") && strcmp(fn_names[f], "TODAY") ? "(" : "()");
    memmove(ebuf + sug_start, ebuf + ecur, n - ecur + 1);
    ecur = sug_start;
    edit_insert(t);
    sug_n = 0;
    sug_word[0] = 0;
}


/* clicking a cell while typing a formula puts its name in (Excel's "pointing") */
static int can_point(void) {
    char before;
    int k = ecur;
    if (!editing || ebuf[0] != '=') return 0;
    if (pt_start >= 0 && ecur == pt_start + pt_len) return 1;
    while (k > 0 && ebuf[k - 1] == ' ') k--;
    before = k > 0 ? ebuf[k - 1] : 0;
    return before && strchr("=(+-*/^,;:<>&", before) != 0;
}

static void point_at(int c0, int r0, int c1, int r1) {
    char t[24], a[8], b[8];
    int n;
    if (pt_start < 0 || ecur != pt_start + pt_len) { pt_start = ecur; pt_len = 0; }
    cell_name(min(c0, c1), min(r0, r1), a);
    cell_name(max(c0, c1), max(r0, r1), b);
    if (c0 == c1 && r0 == r1) strcpy(t, a); else sprintf(t, "%s:%s", a, b);
    n = (int)strlen(ebuf);
    if (n - pt_len + (int)strlen(t) >= MAXTEXT) return;
    memmove(ebuf + pt_start + strlen(t), ebuf + pt_start + pt_len, n - pt_start - pt_len + 1);
    memcpy(ebuf + pt_start, t, strlen(t));
    pt_len = (int)strlen(t);
    ecur = pt_start + pt_len;
}

/* ======================================================================== */
/* Clipboard and other actions                                              */
/* ======================================================================== */
static char **clip;
static unsigned *clip_style;
static int clip_w, clip_h, clip_c, clip_r, clip_cut;

static void free_clip(void) {
    if (!clip) return;
    for (int k = 0; k < clip_w * clip_h; k++) free(clip[k]);
    free(clip); free(clip_style);
    clip = 0;
}

static void copy(int cut) {
    int c0, r0, c1, r1;
    sel_rect(&c0, &r0, &c1, &r1);
    free_clip();
    clip_w = c1 - c0 + 1; clip_h = r1 - r0 + 1;
    clip_c = c0; clip_r = r0; clip_cut = cut;
    clip = calloc(clip_w * clip_h, sizeof(char *));
    clip_style = calloc(clip_w * clip_h, sizeof(unsigned));
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++) {
            int i = r * COLS + c, k = (r - r0) * clip_w + c - c0;
            clip[k] = dup_or_0(cell[i]);
            clip_style[k] = style[i];
        }
    say(cut ? "Cut - choose where it goes and paste" : "Copied");
}

static void paste(void) {
    int c0, r0, c1, r1, w, h;
    if (!clip) { say("Nothing to paste"); return; }
    sel_rect(&c0, &r0, &c1, &r1);
    /* one copied cell fills the whole selection; otherwise the copy's own size */
    w = (clip_w == 1 && clip_h == 1) ? c1 - c0 + 1 : clip_w;
    h = (clip_w == 1 && clip_h == 1) ? r1 - r0 + 1 : clip_h;
    if (c0 + w > COLS || r0 + h > ROWS) { say("Does not fit here"); return; }
    begin_group();
    if (clip_cut) {
        int dc = c0 - clip_c, dr = r0 - clip_r;
        char **moved = calloc(NCELLS, sizeof(char *));
        /* 1. formulas that point into the moved block follow it */
        rw_dc = dc; rw_dr = dr;
        rw_c0 = clip_c; rw_r0 = clip_r; rw_c1 = clip_c + clip_w - 1; rw_r1 = clip_r + clip_h - 1;
        for (int i = 0; i < NCELLS; i++) moved[i] = cell[i] && cell[i][0] == '=' ? rewrite(cell[i], RW_MOVE) : 0;
        /* 2. empty the old place, 3. fill the new one */
        for (int r = rw_r0; r <= rw_r1; r++)
            for (int c = rw_c0; c <= rw_c1; c++) set_cell(r * COLS + c, "", 0);
        for (int i = 0; i < NCELLS; i++) {
            int c = i % COLS, r = i / COLS;
            if (c >= rw_c0 && c <= rw_c1 && r >= rw_r0 && r <= rw_r1) continue;
            if (moved[i] && cell[i] && strcmp(moved[i], cell[i])) set_cell(i, moved[i], style[i]);
        }
        for (int r = 0; r < clip_h; r++)
            for (int c = 0; c < clip_w; c++) {
                int k = r * clip_w + c;
                char *t = clip[k] && clip[k][0] == '=' ? rewrite(clip[k], RW_MOVE) : dup_or_0(clip[k]);
                set_cell((r0 + r) * COLS + c0 + c, t, clip_style[k]);
                free(t);
            }
        for (int i = 0; i < NCELLS; i++) free(moved[i]);
        free(moved);
        rewrite_all(RW_MOVE, S, S, 1);                /* other sheets that point into the block */
        free_clip();
        say("Moved");
    } else {
        for (int r = 0; r < h; r++)
            for (int c = 0; c < w; c++) {
                int k = (r % clip_h) * clip_w + c % clip_w;
                char *t;
                rw_dc = c0 + c - (clip_c + c % clip_w);
                rw_dr = r0 + r - (clip_r + r % clip_h);
                t = rewrite(clip[k], RW_SHIFT);
                set_cell((r0 + r) * COLS + c0 + c, t, clip_style[k]);
                free(t);
            }
    }
    cc = c0; cr = r0; ec = c0 + w - 1; er = r0 + h - 1;
}

static void clear_range(void) {
    int c0, r0, c1, r1;
    sel_rect(&c0, &r0, &c1, &r1);
    begin_group();
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++) set_cell(r * COLS + c, "", style[r * COLS + c]);
}

/* Ctrl+D: the top row of the selection down, Ctrl+R: the left column to the right */
static void fill(int right) {
    int c0, r0, c1, r1;
    sel_rect(&c0, &r0, &c1, &r1);
    if (!right && r0 == r1 && r0 > 0) r0--;           /* one cell: copy the one above */
    if (right && c0 == c1 && c0 > 0) c0--;
    begin_group();
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++) {
            int from = right ? r * COLS + c0 : r0 * COLS + c;
            char *t;
            if ((right && c == c0) || (!right && r == r0)) continue;
            rw_dc = right ? c - c0 : 0;
            rw_dr = right ? 0 : r - r0;
            t = rewrite(cell[from], RW_SHIFT);
            set_cell(r * COLS + c, t, style[from]);
            free(t);
        }
}

/* --- The fill handle: drag the small square to continue a series --------------
   1 -> 2 3 4,  5 10 -> 15 20,  "Week 1" -> "Week 2",  Mon -> Tue,  January -> February;
   anything else (text, formulas) is copied, formulas with their cell names moved along */
static int fh_c0, fh_r0, fh_c1, fh_r1;      /* what was chosen when the drag began */
static int fh_down = 1, fh_to;              /* down (1) or to the right (0), up to this row / column */

static const char *const fh_lists[][12] = {
    {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"},
    {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"},
    {"Mo", "Di", "Mi", "Do", "Fr", "Sa", "So"},
    {"Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"},
    {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"},
    {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"},
    {"Januar", "Februar", "M\xC3\xA4rz", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember"},
};
static const int fh_list_n[] = {7, 7, 7, 7, 12, 12, 12};

/* the trailing whole number of a text ("Week 12" -> prefix "Week ", 12) */
static int split_number(const char *s, int *prefix_len, long long *num) {
    int n = (int)strlen(s), k = n;
    while (k > 0 && isdigit((unsigned char)s[k - 1])) k--;
    if (k == n || k == 0 || n - k > 15) return 0;
    *prefix_len = k;
    *num = atoll(s + k);
    return 1;
}

/* what goes at place k of a series that starts with the n cells src (k >= n).
   0 = no series: copy instead */
static int series_value(char *const *src, int n, int k, char *out) {
    double v[64];
    int pct = 0, p, i, l;
    if (n > 64) return 0;
    for (i = 0; i < n; i++) {                                       /* 1. numbers */
        if (!src[i] || src[i][0] == '=' || !parse_number(src[i], &v[i], &p)) break;
        pct |= p;
    }
    if (i == n) {
        double step = n == 1 ? (pct ? 0.01 : 1) : (v[n - 1] - v[0]) / (n - 1), x = v[n - 1] + step * (k - n + 1);
        if (pct) snprintf(out, MAXTEXT, "%.12g%%", x * 100);
        else snprintf(out, MAXTEXT, "%.12g", x);
        return 1;
    }
    for (l = 0; l < (int)(sizeof(fh_list_n) / sizeof(fh_list_n[0])); l++) {     /* 2. days and months */
        int idx[64], N = fh_list_n[l], step, pos;
        for (i = 0; i < n; i++) {
            int j;
            if (!src[i]) break;
            for (j = 0; j < N && strcasecmp(src[i], fh_lists[l][j]); j++) {}
            if (j == N) break;
            idx[i] = j;
        }
        if (i < n) continue;
        step = n == 1 ? 1 : (idx[n - 1] - idx[0]) / (n - 1);
        if (n > 1 && step == 0) step = 1;
        pos = ((idx[n - 1] + step * (k - n + 1)) % N + N) % N;
        snprintf(out, MAXTEXT, "%s", fh_lists[l][pos]);
        return 1;
    }
    {                                                               /* 3. text with a number at the end */
        int pl0, pl;
        long long num[64], x, step;
        if (!src[0] || src[0][0] == '=' || !split_number(src[0], &pl0, &num[0])) return 0;
        for (i = 1; i < n; i++)
            if (!src[i] || !split_number(src[i], &pl, &num[i]) || pl != pl0 || strncmp(src[i], src[0], pl0)) return 0;
        step = n == 1 ? 1 : (num[n - 1] - num[0]) / (n - 1);
        x = num[n - 1] + step * (k - n + 1);
        if (x < 0) return 0;
        snprintf(out, MAXTEXT, "%.*s%lld", pl0, src[0], x);
        return 1;
    }
}

/* the cell at place k of line L (a column when filling down, a row when filling right) */
static int fh_cell(int L, int k) { return fh_down ? (fh_r0 + k) * COLS + L : L * COLS + fh_c0 + k; }

/* the text place k of line L gets (for the little label while dragging, too) */
static void fill_text(int L, int k, char *out) {
    int n = fh_down ? fh_r1 - fh_r0 + 1 : fh_c1 - fh_c0 + 1, from = fh_cell(L, k % n);
    char *src[64];
    out[0] = 0;
    for (int i = 0; i < n && i < 64; i++) src[i] = cell[fh_cell(L, i)];
    if (n <= 64 && series_value(src, n, k, out)) return;
    if (cell[from]) {
        char *s;
        rw_dc = fh_down ? 0 : k - k % n;
        rw_dr = fh_down ? k - k % n : 0;
        s = rewrite(cell[from], RW_SHIFT);
        snprintf(out, MAXTEXT, "%s", s ? s : "");
        free(s);
    }
}

static void fill_series(void) {
    int n = fh_down ? fh_r1 - fh_r0 + 1 : fh_c1 - fh_c0 + 1, last = fh_to - (fh_down ? fh_r0 : fh_c0);
    int L0 = fh_down ? fh_c0 : fh_r0, L1 = fh_down ? fh_c1 : fh_r1;
    if (last < n) return;
    begin_group();
    for (int L = L0; L <= L1; L++)
        for (int k = n; k <= last; k++) {
            char out[MAXTEXT];
            fill_text(L, k, out);
            set_cell(fh_cell(L, k), out, style[fh_cell(L, k % n)]);
        }
    cc = fh_c0; cr = fh_r0;
    ec = fh_down ? fh_c1 : fh_to;
    er = fh_down ? fh_to : fh_r1;
    say("Filled");
}

static void set_style(unsigned mask, unsigned value) {
    int c0, r0, c1, r1;
    sel_rect(&c0, &r0, &c1, &r1);
    begin_group();
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++) {
            int i = r * COLS + c;
            set_cell(i, cell[i], (style[i] & ~mask) | value);
        }
}

static void toggle_bold(void) {
    set_style(8, S_BOLD(style[cr * COLS + cc]) ? 0 : 8);
}

/* the sum of the numbers right above (or to the left) */
static void autosum(void) {
    int r = cr - 1, c = cc - 1;
    char t[48], a[8], b[8];
    if (need_recalc) recalc();
    while (r >= 0 && kind[r * COLS + cc] == V_NUM) r--;
    if (r < cr - 1) {
        cell_name(cc, r + 1, a); cell_name(cc, cr - 1, b);
        sprintf(t, "=SUM(%s:%s)", a, b);
    } else {
        while (c >= 0 && kind[cr * COLS + c] == V_NUM) c--;
        if (c < cc - 1) {
            cell_name(c + 1, cr, a); cell_name(cc - 1, cr, b);
            sprintf(t, "=SUM(%s:%s)", a, b);
        } else {
            start_edit("=SUM()", 1);
            ecur = 5;
            return;
        }
    }
    ec = cc; er = cr;
    begin_group();
    set_cell(cr * COLS + cc, t, auto_format_for(t, style[cr * COLS + cc]));
}

/* insert or delete a whole row or column at the active cell */
static void rules_restructure(int mode, int at);
static void merges_restructure(int mode, int at) {
    for (int k = 0; k < nmerges; k++) {
        Merge *m = &merges[k];
        int *p0 = (mode == RW_INS_ROW || mode == RW_DEL_ROW) ? &m->r0 : &m->c0;
        int *p1 = (mode == RW_INS_ROW || mode == RW_DEL_ROW) ? &m->r1 : &m->c1;
        int most = (mode == RW_INS_ROW || mode == RW_DEL_ROW) ? ROWS - 1 : COLS - 1;
        if (mode == RW_INS_ROW || mode == RW_INS_COL) { if (*p0 >= at) (*p0)++; if (*p1 >= at) (*p1)++; }
        else { if (*p0 > at) (*p0)--; if (*p1 >= at) (*p1)--; }
        if (*p1 > most) *p1 = most;
        if (*p1 < *p0 || *p0 > most || (m->c0 == m->c1 && m->r0 == m->r1)) { memmove(m, m + 1, (nmerges - k - 1) * sizeof(Merge)); nmerges--; k--; }
    }
}

static void charts_restructure(int mode, int at);
static void restructure(int mode) {
    char *mb = extra_text(S, EXTRA_MERGES), *rb = extra_text(S, EXTRA_RULES), *cb = extra_text(S, -3);
    char **nt = calloc(NCELLS, sizeof(char *));
    unsigned *ns = calloc(NCELLS, sizeof(unsigned));
    int at = (mode == RW_INS_ROW || mode == RW_DEL_ROW) ? cr : cc;
    rw_at = at;
    for (int r = 0; r < ROWS; r++)
        for (int c = 0; c < COLS; c++) {
            int sc = c, sr = r, d = r * COLS + c;
            if (mode == RW_INS_ROW) sr = r < at ? r : r == at ? -1 : r - 1;
            if (mode == RW_DEL_ROW) sr = r < at ? r : r + 1 < ROWS ? r + 1 : -1;
            if (mode == RW_INS_COL) sc = c < at ? c : c == at ? -1 : c - 1;
            if (mode == RW_DEL_COL) sc = c < at ? c : c + 1 < COLS ? c + 1 : -1;
            if (sc < 0 || sr < 0) continue;
            nt[d] = rewrite(cell[sr * COLS + sc], mode);
            ns[d] = style[sr * COLS + sc];
        }
    begin_group();
    for (int i = 0; i < NCELLS; i++) {
        set_cell(i, nt[i], ns[i]);
        free(nt[i]);
    }
    free(nt); free(ns);
    rewrite_all(mode, S, S, 1);                       /* other sheets that point here */
    rules_restructure(mode, at);
    merges_restructure(mode, at);
    charts_restructure(mode, at);
    remember_extra(EXTRA_RULES, rb);
    remember_extra(EXTRA_MERGES, mb);
    remember_extra(-3, cb);
    if (mode == RW_INS_COL) { memmove(colw + at + 1, colw + at, (COLS - at - 1) * sizeof(int)); colw[at] = DEF_COL_W; }
    if (mode == RW_DEL_COL) { memmove(colw + at, colw + at + 1, (COLS - at - 1) * sizeof(int)); colw[COLS - 1] = DEF_COL_W; }
    ec = cc; er = cr;
}

/* sort the rows of the selection by the active column */
static int sort_col, sort_down;
static int sort_cmp(const void *pa, const void *pb) {
    int a = *(const int *)pa * COLS + sort_col, b = *(const int *)pb * COLS + sort_col, d;
    int ka = kind[a] == V_EMPTY ? 3 : kind[a] == V_NUM ? 0 : kind[a] == V_TEXT ? 1 : 2;
    int kb = kind[b] == V_EMPTY ? 3 : kind[b] == V_NUM ? 0 : kind[b] == V_TEXT ? 1 : 2;
    if (ka != kb) return ka - kb;                    /* empty cells always at the end */
    if (ka == 0) d = val[a] < val[b] ? -1 : val[a] > val[b];
    else if (ka == 1) d = strcasecmp(cell_text(a), cell_text(b));
    else d = 0;
    if (!d) d = *(const int *)pa - *(const int *)pb;  /* keep the old order */
    return sort_down && ka < 3 ? -d : d;
}

static void sort_rows(int down) {
    int c0, r0, c1, r1, n, *order;
    char **old;
    unsigned *olds;
    sel_rect(&c0, &r0, &c1, &r1);
    if (r0 == r1) {                                  /* one row chosen: the whole block of data around it */
        r0 = 0;
        used_size(&c1, &r1);
        r1--; c0 = 0; c1--;
        if (r1 < 1 || c1 < 0) return;
    }
    if (need_recalc) recalc();
    /* a heading on top (text over numbers) stays where it is */
    if (r0 < r1 && kind[r0 * COLS + cc] == V_TEXT && kind[(r0 + 1) * COLS + cc] == V_NUM) r0++;
    n = r1 - r0 + 1;
    order = malloc(n * sizeof(int));
    for (int k = 0; k < n; k++) order[k] = r0 + k;
    sort_col = cc; sort_down = down;
    qsort(order, n, sizeof(int), sort_cmp);
    old = calloc(n * (c1 - c0 + 1), sizeof(char *));
    olds = calloc(n * (c1 - c0 + 1), sizeof(unsigned));
    for (int k = 0; k < n; k++)
        for (int c = c0; c <= c1; c++) {
            old[k * (c1 - c0 + 1) + c - c0] = dup_or_0(cell[order[k] * COLS + c]);
            olds[k * (c1 - c0 + 1) + c - c0] = style[order[k] * COLS + c];
        }
    begin_group();
    for (int k = 0; k < n; k++)
        for (int c = c0; c <= c1; c++) {
            int j = k * (c1 - c0 + 1) + c - c0;
            set_cell((r0 + k) * COLS + c, old[j], olds[j]);
            free(old[j]);
        }
    free(old); free(olds); free(order);
    say(down ? "Sorted Z to A" : "Sorted A to Z");
}

static int contains(const char *hay, const char *needle) {
    int n = (int)strlen(needle);
    for (; *hay; hay++) if (!strncasecmp(hay, needle, n)) return 1;
    return 0;
}

static void find_next(void) {
    int start = cr * COLS + cc;
    if (!find_text[0]) return;
    if (need_recalc) recalc();
    for (int k = 1; k <= NCELLS; k++) {
        int i = (start + k) % NCELLS, how, red;
        char t[MAXTEXT];
        if (!cell[i]) continue;
        shown_text(i, t, &how, &red);
        if (contains(cell[i], find_text) || contains(t, find_text)) {
            select_cell(i % COLS, i / COLS);
            return;
        }
    }
    say("Not found");
}

/* jump like Ctrl+arrow: to the edge of the block of filled cells */
static void jump(int dc, int dr, int *c, int *r) {
    int x = *c, y = *r;
#define FILLED(a, b) (cell[(b) * COLS + (a)] != 0)
#define INSIDE(a, b) ((a) >= 0 && (a) < COLS && (b) >= 0 && (b) < ROWS)
    if (!INSIDE(x + dc, y + dr)) return;
    if (FILLED(x, y) && FILLED(x + dc, y + dr)) {
        while (INSIDE(x + dc, y + dr) && FILLED(x + dc, y + dr)) { x += dc; y += dr; }
    } else {
        x += dc; y += dr;
        while (INSIDE(x + dc, y + dr) && !FILLED(x, y)) { x += dc; y += dr; }
    }
    *c = x; *r = y;
}

/* ======================================================================== */
/* Colour rules: a cell's colour depends on its value ("> 1000: green")      */
/* ======================================================================== */

/* the kinds of rules: the button's text, its page in the window, what has to be typed, what it does */
enum { ASK_NOTHING, ASK_NUMBER, ASK_TWO, ASK_TEXT, ASK_DATE, ASK_COUNT, ASK_FORMULA };
enum { CAT_NUMBER, CAT_TEXT, CAT_DATE, CAT_COMPARE, CAT_SCALE, CAT_SPECIAL, CATS };
static const char *const rule_cats[CATS] = {"Numbers", "Text", "Dates", "Compare", "Scales", "Special"};
static const struct { const char *name; int cat, ask; const char *hint; } rule_kinds[RULE_KINDS] = {
    [RULE_GT] = {"greater than", CAT_NUMBER, ASK_NUMBER, "e.g. 1000"},
    [RULE_LT] = {"less than", CAT_NUMBER, ASK_NUMBER, "e.g. 1000"},
    [RULE_BETWEEN] = {"between", CAT_NUMBER, ASK_TWO, "e.g. 1000"},
    [RULE_EQ] = {"equal to", CAT_NUMBER, ASK_NUMBER, "e.g. 1000"},
    [RULE_NE] = {"not equal to", CAT_NUMBER, ASK_NUMBER, "e.g. 1000"},
    [RULE_GE] = {"at least", CAT_NUMBER, ASK_NUMBER, "e.g. 1000"},
    [RULE_LE] = {"at most", CAT_NUMBER, ASK_NUMBER, "e.g. 1000"},
    [RULE_OUTSIDE] = {"not between", CAT_NUMBER, ASK_TWO, "e.g. 1000"},
    [RULE_HAS] = {"contains", CAT_TEXT, ASK_TEXT, "e.g. paid"},
    [RULE_HAS_NOT] = {"does not contain", CAT_TEXT, ASK_TEXT, "e.g. paid"},
    [RULE_STARTS] = {"starts with", CAT_TEXT, ASK_TEXT, "e.g. Inv"},
    [RULE_ENDS] = {"ends with", CAT_TEXT, ASK_TEXT, "e.g. .pdf"},
    [RULE_IS] = {"is exactly", CAT_TEXT, ASK_TEXT, "e.g. Yes"},
    [RULE_EMPTY] = {"is empty", CAT_TEXT, ASK_NOTHING, "Cells with nothing in them."},
    [RULE_FILLED] = {"is not empty", CAT_TEXT, ASK_NOTHING, "Cells with anything in them."},
    [RULE_TEXT] = {"is a text", CAT_TEXT, ASK_NOTHING, "Every text, but no numbers and dates."},
    [RULE_TODAY] = {"is today", CAT_DATE, ASK_NOTHING, "The colour moves on by itself every day."},
    [RULE_BEFORE] = {"is before", CAT_DATE, ASK_DATE, "e.g. 24.12.2026"},
    [RULE_AFTER] = {"is after", CAT_DATE, ASK_DATE, "e.g. 24.12.2026"},
    [RULE_PAST] = {"is in the past", CAT_DATE, ASK_NOTHING, "Every date before today, for example a missed deadline."},
    [RULE_NEXT] = {"in the next days", CAT_DATE, ASK_COUNT, "7"},
    [RULE_LAST] = {"in the last days", CAT_DATE, ASK_COUNT, "7"},
    [RULE_MONTH] = {"is this month", CAT_DATE, ASK_NOTHING, "Every date in the current month."},
    [RULE_WEEKEND] = {"is a weekend", CAT_DATE, ASK_NOTHING, "Saturdays and Sundays."},
    [RULE_TWICE] = {"is there twice", CAT_COMPARE, ASK_NOTHING, "Everything that is in these cells more than once."},
    [RULE_ONCE] = {"is there once", CAT_COMPARE, ASK_NOTHING, "Everything that is in these cells only once."},
    [RULE_TOP] = {"the highest", CAT_COMPARE, ASK_COUNT, "3"},
    [RULE_BOTTOM] = {"the lowest", CAT_COMPARE, ASK_COUNT, "3"},
    [RULE_ABOVE] = {"above average", CAT_COMPARE, ASK_NOTHING, "Numbers over the average of these cells."},
    [RULE_BELOW] = {"below average", CAT_COMPARE, ASK_NOTHING, "Numbers under the average of these cells."},
    [RULE_SCALE] = {"light to colour", CAT_SCALE, ASK_NOTHING, "The higher the number, the stronger the colour."},
    [RULE_SCALE_UP] = {"red to green", CAT_SCALE, ASK_NOTHING, "Low = red, middle = yellow, high = green."},
    [RULE_SCALE_DOWN] = {"green to red", CAT_SCALE, ASK_NOTHING, "Low = green, middle = yellow, high = red."},
    [RULE_BARS] = {"bars", CAT_SCALE, ASK_NOTHING, "A bar in the cell: the higher the number, the longer."},
    [RULE_FORMULA] = {"formula is true", CAT_SPECIAL, ASK_FORMULA, "e.g. =B1>C1  (for the first cell)"},
    [RULE_NUMBER] = {"is a number", CAT_SPECIAL, ASK_NOTHING, "Every number and date, but no text."},
    [RULE_ERROR] = {"is an error", CAT_SPECIAL, ASK_NOTHING, "#DIV/0!, #NAME? and the like."},
};

/* how the rules make a cell look; worked out once for the whole sheet, not for every picture */
typedef struct { CColor fill, ink, bar_color; unsigned char bold, strike, bar; } Look;    /* bar: 0 to 100 */
static Look *looks;                         /* NCELLS of them; 0 = no rules on this sheet */

static const Look *look_of(int i) {
    static const Look none;
    return looks ? &looks[i] : &none;
}

/* black or white letters, whichever can be read on this colour */
static CColor ink_on(CColor f) {
    int light = (int)(((f >> 16) & 255) * 30 + ((f >> 8) & 255) * 59 + (f & 255) * 11) / 100;
    return light > 140 ? C_RGB(30, 30, 30) : C_RGB(255, 255, 255);
}

static CColor scale_color(int op, CColor c, double t) {
    const CColor red = C_RGB(248, 130, 120), yellow = C_RGB(255, 225, 120), green = C_RGB(110, 205, 130);
    if (op == RULE_SCALE) return c_color_mix(C_RGB(255, 255, 255), c, (uint32_t)(20 + 235 * t));
    if (op == RULE_SCALE_DOWN) t = 1 - t;
    return t < 0.5 ? c_color_mix(red, yellow, (uint32_t)(t * 510)) : c_color_mix(yellow, green, (uint32_t)(t * 510 - 255));
}

/* is "part" in "s"? where: 0 = anywhere, 1 = at the start, 2 = at the end, 3 = all of it (a = A) */
static int text_has(const char *s, const char *part, int where) {
    size_t n = strlen(s), m = strlen(part);
    if (m > n || (where == 3 && m != n)) return 0;
    if (where == 2) return !strncasecmp(s + n - m, part, m);
    if (where) return !strncasecmp(s, part, m);
    for (size_t k = 0; k + m <= n; k++) if (!strncasecmp(s + k, part, m)) return 1;
    return 0;
}

/* a rule's formula, written for the first cell of its range, for another cell: is it true?
   *error (may be 0) = why it could not be worked out */
static int rule_formula(const Rule *u, int c, int r, int *error) {
    const char *save_pp = pp, *save_tx = tx;
    int save_err = perr, yes;
    double v;
    char *f;
    rw_dc = c - u->c0;
    rw_dr = r - u->r0;
    f = rewrite(u->t, RW_SHIFT);
    if (!f) return 0;
    pp = f + 1;
    perr = 0;
    tx = 0;
    v = compare();
    skip();
    if (*pp && !perr) perr = E_SYNTAX;
    yes = !perr && !tx && v != 0;
    if (error) *error = perr;
    pp = save_pp; perr = save_err; tx = save_tx;
    free(f);
    return yes;
}

/* what a rule has to know about all its numbers first */
typedef struct {
    int n, *seen;                           /* seen: how often the value of each cell is there */
    double lo, hi, avg, limit, day;
    int month, year;
} RuleFacts;

static int same_value(int i, int j) {
    if (kind[i] != kind[j]) return 0;
    return kind[i] == V_NUM ? val[i] == val[j] : !strcasecmp(cell_text(i), cell_text(j));
}

static unsigned value_hash(int i) {
    unsigned h = 2166136261u;
    if (kind[i] == V_NUM) {
        unsigned char b[sizeof(double)];
        memcpy(b, &val[i], sizeof(b));
        for (unsigned k = 0; k < sizeof(b); k++) h = (h ^ b[k]) * 16777619u;
    } else for (const char *s = cell_text(i); *s; s++) h = (h ^ (unsigned)tolower((unsigned char)*s)) * 16777619u;
    return h;
}

static int by_value(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void rule_facts(const Rule *u, RuleFacts *f) {
    double sum = 0, *all = 0;
    int d;
    memset(f, 0, sizeof(*f));
    f->day = today();
    serial_date(f->day, &f->year, &f->month, &d);
    if (u->op == RULE_TWICE || u->op == RULE_ONCE) {
        enum { SLOTS = 1 << 16 };                               /* more than twice as many as cells */
        int *slot = malloc(SLOTS * sizeof(int)), *first = malloc(NCELLS * sizeof(int));
        f->seen = calloc(NCELLS, sizeof(int));
        if (slot && first && f->seen) {
            for (int k = 0; k < SLOTS; k++) slot[k] = -1;
            for (int r = u->r0; r <= u->r1; r++)
                for (int c = u->c0; c <= u->c1; c++) {
                    int i = r * COLS + c;
                    unsigned h;
                    if (kind[i] != V_NUM && kind[i] != V_TEXT) continue;
                    for (h = value_hash(i) % SLOTS; slot[h] >= 0 && !same_value(slot[h], i); h = (h + 1) % SLOTS) {}
                    if (slot[h] < 0) slot[h] = i;
                    first[i] = slot[h];
                    f->seen[slot[h]]++;
                }
            for (int r = u->r0; r <= u->r1; r++)
                for (int c = u->c0; c <= u->c1; c++) {
                    int i = r * COLS + c;
                    if (kind[i] == V_NUM || kind[i] == V_TEXT) f->seen[i] = f->seen[first[i]];
                }
        }
        free(slot); free(first);
        return;
    }
    if (rule_kinds[u->op].cat != CAT_COMPARE && rule_kinds[u->op].cat != CAT_SCALE) return;
    all = malloc((size_t)(u->r1 - u->r0 + 1) * (u->c1 - u->c0 + 1) * sizeof(double));
    if (!all) return;
    for (int r = u->r0; r <= u->r1; r++)
        for (int c = u->c0; c <= u->c1; c++)
            if (kind[r * COLS + c] == V_NUM) { all[f->n++] = val[r * COLS + c]; sum += val[r * COLS + c]; }
    if (f->n) {
        int n = max(1, min(f->n, (int)u->a));
        qsort(all, f->n, sizeof(double), by_value);
        f->lo = all[0];
        f->hi = all[f->n - 1];
        f->avg = sum / f->n;
        f->limit = u->op == RULE_TOP ? all[f->n - n] : all[n - 1];
    }
    free(all);
}

/* does the rule fit this cell? (scales and bars: every number) */
static int rule_fits(const Rule *u, const RuleFacts *f, int c, int r) {
    int i = r * COLS + c, num = kind[i] == V_NUM, how, red, y, m, d;
    double v = num ? val[i] : 0, lo = min(u->a, u->b), hi = max(u->a, u->b), day = floor(v);
    char t[MAXTEXT];
    if (rule_kinds[u->op].cat == CAT_DATE && (!num || S_FMT(style[i]) != F_DATE)) return 0;
    switch (u->op) {
    case RULE_GT: return num && v > u->a;
    case RULE_LT: return num && v < u->a;
    case RULE_GE: return num && v >= u->a;
    case RULE_LE: return num && v <= u->a;
    case RULE_EQ: return num && fabs(v - u->a) < 1e-9;
    case RULE_NE: return num && fabs(v - u->a) >= 1e-9;
    case RULE_BETWEEN: return num && v >= lo && v <= hi;
    case RULE_OUTSIDE: return num && (v < lo || v > hi);
    case RULE_EMPTY: return kind[i] == V_EMPTY;
    case RULE_FILLED: return kind[i] != V_EMPTY;
    case RULE_TEXT: return kind[i] == V_TEXT;
    case RULE_NUMBER: return num;
    case RULE_ERROR: return kind[i] == V_ERR;
    case RULE_HAS: case RULE_HAS_NOT: case RULE_STARTS: case RULE_ENDS: case RULE_IS:
        if (kind[i] == V_EMPTY) return 0;
        shown_text(i, t, &how, &red);                           /* as it looks: "2026" also finds dates */
        if (u->op == RULE_HAS_NOT) return !text_has(t, u->t, 0);
        return text_has(t, u->t, u->op == RULE_HAS ? 0 : u->op == RULE_STARTS ? 1 : u->op == RULE_ENDS ? 2 : 3);
    case RULE_TODAY: return day == f->day;
    case RULE_BEFORE: return day < u->a;
    case RULE_AFTER: return day > u->a;
    case RULE_PAST: return day < f->day;
    case RULE_NEXT: return day >= f->day && day <= f->day + u->a;
    case RULE_LAST: return day <= f->day && day >= f->day - u->a;
    case RULE_MONTH: serial_date(v, &y, &m, &d); return y == f->year && m == f->month;
    case RULE_WEEKEND: return (int)fmod(day, 7) <= 1;           /* day 0 was a Saturday */
    case RULE_TWICE: return f->seen && f->seen[i] > 1;
    case RULE_ONCE: return f->seen && f->seen[i] == 1;
    case RULE_TOP: return num && v >= f->limit;
    case RULE_BOTTOM: return num && v <= f->limit;
    case RULE_ABOVE: return num && v > f->avg;
    case RULE_BELOW: return num && v < f->avg;
    case RULE_FORMULA: return rule_formula(u, c, r, 0);
    default: return num;
    }
}

/* the rules from top to bottom; what an earlier one has set stays */
static void update_looks(void) {
    static unsigned done_ver;
    static Sheet *done_sheet;
    static double done_day;
    int used_c, used_r;
    if (need_recalc) recalc();
    if (done_ver == layout_ver && done_sheet == S && done_day == today()) return;
    done_ver = layout_ver; done_sheet = S; done_day = today();
    free(looks);
    looks = nrules ? calloc(NCELLS, sizeof(Look)) : 0;
    if (!looks) return;
    used_size(&used_c, &used_r);
    for (int k = 0; k < nrules; k++) {
        const Rule *u = &rules[k];
        int last = u->op == RULE_EMPTY ? u->r1 : min(u->r1, used_r - 1);       /* below that all is empty */
        int scale = rule_kinds[u->op].cat == CAT_SCALE;
        RuleFacts f;
        rule_facts(u, &f);
        for (int r = u->r0; r <= last; r++)
            for (int c = u->c0; c <= u->c1; c++) {
                int i = r * COLS + c, row = (u->look & LOOK_ROW) && !scale;
                CColor col = u->fill;
                if (!rule_fits(u, &f, c, r)) continue;
                if (u->op == RULE_BARS) {
                    double lo = min(0.0, f.lo), hi = max(0.0, f.hi);
                    if (!looks[i].bar_color && hi > lo) {
                        looks[i].bar = (unsigned char)((val[i] - lo) / (hi - lo) * 100 + 0.5);
                        looks[i].bar_color = col;
                    }
                    continue;
                }
                if (scale) col = scale_color(u->op, col, f.hi > f.lo ? (val[i] - f.lo) / (f.hi - f.lo) : 1);
                for (int x = row ? 0 : c; x <= (row ? used_c - 1 : c); x++) {
                    Look *l = &looks[r * COLS + x];
                    if (u->look & LOOK_LETTERS) { if (!l->ink) l->ink = col; }
                    else if (!l->fill) l->fill = col;
                    if (u->look & LOOK_BOLD) l->bold = 1;
                    if (u->look & LOOK_STRIKE) l->strike = 1;
                }
            }
        free(f.seen);
    }
}

/* "A2:A9   contains "paid", whole row" */
static void rule_text(const Rule *u, char *out, int size) {
    char a[8], b[8], x[48], y[48];
    const char *name = rule_kinds[u->op].name;
    int n;
    cell_name(u->c0, u->r0, a);
    cell_name(u->c1, u->r1, b);
    format_number(u->a, rule_kinds[u->op].ask == ASK_DATE ? F_DATE : F_GENERAL, x);
    format_number(u->b, F_GENERAL, y);
    n = snprintf(out, size, "%s:%s   ", a, b);
    switch (rule_kinds[u->op].ask) {
    case ASK_NUMBER: case ASK_DATE: n += snprintf(out + n, size - n, "%s %s", name, x); break;
    case ASK_TWO: n += snprintf(out + n, size - n, "%s %s and %s", name, x, y); break;
    case ASK_TEXT: n += snprintf(out + n, size - n, "%s \"%s\"", name, u->t); break;
    case ASK_FORMULA: n += snprintf(out + n, size - n, "%s", u->t); break;
    case ASK_COUNT:
        if (rule_kinds[u->op].cat == CAT_DATE) n += snprintf(out + n, size - n, "in the %s %s days", u->op == RULE_NEXT ? "next" : "last", x);
        else n += snprintf(out + n, size - n, "%s %s", name, x);
        break;
    default: n += snprintf(out + n, size - n, "%s", name);
    }
    if ((u->look & LOOK_ROW) && n < size) snprintf(out + n, size - n, ", whole row");
}

/* rows and columns put in or taken out: the rules move along */
static void rules_restructure(int mode, int at) {
    for (int k = 0; k < nrules; k++) {
        Rule *u = &rules[k];
        int *p0 = (mode == RW_INS_ROW || mode == RW_DEL_ROW) ? &u->r0 : &u->c0;
        int *p1 = (mode == RW_INS_ROW || mode == RW_DEL_ROW) ? &u->r1 : &u->c1;
        if (mode == RW_INS_ROW || mode == RW_INS_COL) { if (*p0 >= at) (*p0)++; if (*p1 >= at) (*p1)++; }
        else { if (*p0 > at) (*p0)--; if (*p1 >= at) (*p1)--; }
        if (u->op == RULE_FORMULA) rule_rewrite(u, mode);
        if (*p1 < *p0) { memmove(u, u + 1, (nrules - k - 1) * sizeof(Rule)); nrules--; k--; }
    }
}

/* the colour rules window: what is being typed in there */
static int rule_cat = CAT_NUMBER, rule_op = RULE_GT, rule_edit = -1, rule_top;     /* rule_edit: the rule being changed (-1 = a new one) */
static unsigned rule_look;
static char rule_a[RULE_TEXT_MAX], rule_b[32], rule_cells[16];
static CColor rule_color = 0xFF7BD389;

static void current_region(int *c0, int *r0, int *c1, int *r1);
static void open_rules(void) {
    int c0, r0, c1, r1;
    sel_rect(&c0, &r0, &c1, &r1);
    if (r0 == 0 && r1 == ROWS - 1) { int nc, nr; used_size(&nc, &nr); r1 = max(0, nr - 1); }      /* whole columns: the filled part */
    else if (c0 == c1 && r0 == r1) {                /* one cell: its column, as far as the list goes */
        int b0, b1;
        current_region(&b0, &r0, &b1, &r1);
    }
    sprintf(rule_cells, "%c%d:%c%d", 'A' + c0, r0 + 1, 'A' + c1, r1 + 1);
    rule_a[0] = rule_b[0] = 0;
    rule_edit = -1;
    rule_look = 0;
    rule_top = 0;
    dialog = D_RULES;
    ui.focus = 3;
}

/* put a rule that is there into the fields, to change it */
static void edit_rule(int k) {
    const Rule *u = &rules[k];
    int ask = rule_kinds[u->op].ask;
    rule_edit = k;
    rule_op = u->op;
    rule_cat = rule_kinds[u->op].cat;
    rule_look = u->look;
    rule_color = u->fill;
    sprintf(rule_cells, "%c%d:%c%d", 'A' + u->c0, u->r0 + 1, 'A' + u->c1, u->r1 + 1);
    rule_a[0] = rule_b[0] = 0;
    if (ask == ASK_TEXT || ask == ASK_FORMULA) snprintf(rule_a, sizeof(rule_a), "%s", u->t);
    else if (ask == ASK_DATE) format_number(u->a, F_DATE, rule_a);
    else if (ask != ASK_NOTHING) snprintf(rule_a, sizeof(rule_a), "%.15g", u->a);
    if (ask == ASK_TWO) snprintf(rule_b, sizeof(rule_b), "%.15g", u->b);
    ui.focus = 3;
}

/* "B2:B9" or "B2" */
static int parse_range(const char *s, int *c0, int *r0, int *c1, int *r1) {
    int a, b, c, d, n = parse_ref(s, &a, &b, 0, 0), m;
    if (n <= 0 || b < 0) return 0;
    c = a; d = b;
    if (s[n] == ':') {
        if ((m = parse_ref(s + n + 1, &c, &d, 0, 0)) <= 0 || d < 0) return 0;
        n += 1 + m;
    }
    if (s[n]) return 0;
    *c0 = min(a, c); *c1 = max(a, c); *r0 = min(b, d); *r1 = max(b, d);
    return 1;
}

/* "1.000 EUR" is fine too */
static int rule_number(const char *t, double *v) {
    char num[64];
    int cur, pct;
    return parse_number(money_parse(t, num, &cur) ? num : t, v, &pct);
}

/* the fields as a rule; what is wrong with them, or 0 */
static const char *read_rule(Rule *u) {
    int ask = rule_kinds[rule_op].ask, error = 0;
    memset(u, 0, sizeof(*u));
    if (!parse_range(rule_cells, &u->c0, &u->r0, &u->c1, &u->r1)) return "Please type the cells like B2:B20";
    u->op = rule_op;
    u->fill = rule_color;
    u->look = rule_look;
    /* a date typed as a number: greater than 24.12.2026 = after that day */
    if ((rule_op == RULE_GT || rule_op == RULE_LT) && parse_date(rule_a, &u->a)) { u->op = rule_op == RULE_GT ? RULE_AFTER : RULE_BEFORE; return 0; }
    switch (ask) {
    case ASK_TWO:
        if (!rule_number(rule_b, &u->b)) return "Please type two numbers for the rule";
        /* and the first number */
    case ASK_NUMBER:
        return rule_number(rule_a, &u->a) ? 0 : "Please type a number for the rule";
    case ASK_COUNT:
        if (!rule_a[0]) u->a = atoi(rule_kinds[rule_op].hint);
        else if (!rule_number(rule_a, &u->a) || u->a < 0 || u->a > 99999) return "Please type how many";
        u->a = floor(u->a);
        return 0;
    case ASK_DATE:
        return parse_date(rule_a, &u->a) ? 0 : "Please type a date like 24.12.2026";
    case ASK_TEXT:
        if (!rule_a[0]) return "Please type the text to look for";
        snprintf(u->t, sizeof(u->t), "%s", rule_a);
        break;
    case ASK_FORMULA:
        snprintf(u->t, sizeof(u->t), "%s%.90s", rule_a[0] == '=' ? "" : "=", rule_a);
        rule_formula(u, u->c0, u->r0, &error);
        if (!rule_a[0] || error == E_SYNTAX || error == E_NAME) return "Please type a formula like =B1>C1";
        break;
    }
    for (char *q = u->t; *q; q++) if (*q == '\t' || *q == '\n') *q = ' ';        /* those end a field in the file */
    return 0;
}

static void save_rule(void) {
    Rule u;
    const char *wrong = read_rule(&u);
    char *before;
    if (!wrong && rule_edit < 0 && nrules >= MAXRULES) wrong = "There are too many rules already";
    if (wrong) { c_notify(wrong); return; }
    before = extra_text(S, EXTRA_RULES);
    say(rule_edit < 0 ? "Rule added" : "Rule changed");
    rules[rule_edit < 0 ? nrules++ : rule_edit] = u;
    begin_group();
    remember_extra(EXTRA_RULES, before);
    rule_top = max(0, (rule_edit < 0 ? nrules : rule_edit + 1) - 5);
    rule_edit = -1;
    rule_look = 0;
    rule_a[0] = rule_b[0] = 0;
    ui.focus = 3;
}

/* ======================================================================== */
/* Charts: bars, lines or a pie from the chosen numbers                      */
/* ======================================================================== */
static int drag_dx, drag_dy, drag_w0c, drag_h0c, drag_y0;
static char *chart_before;                  /* the charts before moving one (for Undo) */
static const CColor chart_colors[] = {C_RGB(24, 160, 90), C_RGB(52, 120, 246), C_RGB(245, 150, 40), C_RGB(230, 70, 80),
                                      C_RGB(140, 90, 220), C_RGB(30, 170, 190), C_RGB(225, 185, 30), C_RGB(120, 124, 134)};
#define MAXSERIES 8
#define MAXCATS 60

/* the y of a row even when it is scrolled away (for charts that hang over the edge) */
static int virt_row_y(int r) {
    int y = row_y(r);
    if (y > -100000) return y;
    y = scroll_top_y();
    for (int k = r; k < top_row; k++) y -= RH(k);
    return y;
}

static int virt_col_x(int c) {
    int x = col_x(c);
    if (x > -100000) return x;
    x = scroll_left_x();
    for (int k = c; k < left_col; k++) x -= colw[k];
    return x;
}

static void chart_box(const Chart *h, int *x, int *y) {
    *x = virt_col_x(h->col) + h->dx;
    *y = virt_row_y(h->row) + h->dy;
}

/* what the chart shows: series (columns, or rows when there is only one row of numbers) */
typedef struct {
    int ns, nc;
    char sname[MAXSERIES][40], cname[MAXCATS][24];
    double v[MAXSERIES][MAXCATS];
    double lo, hi;
} ChartData;

static int is_number_cell(int c, int r) { return kind[r * COLS + c] == V_NUM; }

static void chart_data(const Chart *h, ChartData *d) {
    int c0 = h->c0, r0 = h->r0, c1 = h->c1, r1 = h->r1, head_row = 0, label_col = 0, by_rows, how, red;
    char t[MAXTEXT];
    if (need_recalc) recalc();
    memset(d, 0, sizeof(*d));
    /* names on top: text in the first row (apart from the corner above the names on the left) */
    for (int c = c1 > c0 ? c0 + 1 : c0; c <= c1; c++) if (kind[r0 * COLS + c] == V_TEXT) head_row = 1;
    for (int r = r0 + head_row; r <= r1; r++) if (kind[r * COLS + c0] == V_TEXT) label_col = 1;
    if (r0 + head_row > r1) head_row = 0;
    if (c0 + label_col > c1) label_col = 0;
    by_rows = (r1 - r0 - head_row == 0) && (c1 - c0 - label_col > 0);       /* one row of numbers */
    if (!by_rows) {
        for (int c = c0 + label_col; c <= c1 && d->ns < MAXSERIES; c++) {
            if (head_row) { shown_text(r0 * COLS + c, t, &how, &red); snprintf(d->sname[d->ns], 40, "%s", t); }
            else snprintf(d->sname[d->ns], 40, "%c", 'A' + c);
            d->nc = 0;
            for (int r = r0 + head_row; r <= r1 && d->nc < MAXCATS; r++) {
                d->v[d->ns][d->nc] = is_number_cell(c, r) ? val[r * COLS + c] : 0;
                if (label_col) { shown_text(r * COLS + c0, t, &how, &red); snprintf(d->cname[d->nc], 24, "%s", t); }
                else snprintf(d->cname[d->nc], 24, "%d", r + 1);
                d->nc++;
            }
            d->ns++;
        }
    } else {
        int r = r0 + head_row;
        d->ns = 1;
        if (label_col) { shown_text(r * COLS + c0, t, &how, &red); snprintf(d->sname[0], 40, "%s", t); }
        else snprintf(d->sname[0], 40, "Row %d", r + 1);
        for (int c = c0 + label_col; c <= c1 && d->nc < MAXCATS; c++) {
            d->v[0][d->nc] = is_number_cell(c, r) ? val[r * COLS + c] : 0;
            if (head_row) { shown_text(r0 * COLS + c, t, &how, &red); snprintf(d->cname[d->nc], 24, "%s", t); }
            else snprintf(d->cname[d->nc], 24, "%c", 'A' + c);
            d->nc++;
        }
    }
    d->lo = 0; d->hi = 0;
    for (int s = 0; s < d->ns; s++)
        for (int k = 0; k < d->nc; k++) { if (d->v[s][k] < d->lo) d->lo = d->v[s][k]; if (d->v[s][k] > d->hi) d->hi = d->v[s][k]; }
    if (d->hi == d->lo) d->hi = d->lo + 1;
}

/* a round step for the scale: 1, 2, 5, 10, 20, 50, ... */
static double nice_step(double range) {
    double raw = range / 5, p = pow(10, floor(log10(raw))), f = raw / p;
    return (f <= 1 ? 1 : f <= 2 ? 2 : f <= 5 ? 5 : 10) * p;
}

static void short_number(double v, char *out) {
    double a = fabs(v);
    if (a >= 1e9) snprintf(out, 24, "%gB", v / 1e9);
    else if (a >= 1e6) snprintf(out, 24, "%gM", v / 1e6);
    else if (a >= 1e4) snprintf(out, 24, "%gk", v / 1e3);
    else snprintf(out, 24, "%g", v);
}

/* a slice of the pie: the rows of the circle, coloured by angle */
static void draw_pie(int cx, int cy, int rad, const double *v, int n) {
    double total = 0, ends[MAXCATS];
    for (int k = 0; k < n; k++) total += v[k] > 0 ? v[k] : 0;
    if (total <= 0) return;
    for (int k = 0, acc = 0; k < n; k++) { (void)acc; ends[k] = (k ? ends[k - 1] : 0) + (v[k] > 0 ? v[k] : 0) / total; }
    for (int dy = -rad; dy <= rad; dy++) {
        int hw = (int)sqrt((double)rad * rad - (double)dy * dy), run_x = -hw, run_k = -1;
        for (int dx = -hw; dx <= hw + 1; dx++) {
            int k = -1;
            if (dx <= hw) {
                double a = atan2((double)dx, (double)-dy) / (2 * M_PI);     /* 0 at the top, clockwise */
                if (a < 0) a += 1;
                for (k = 0; k < n - 1 && a > ends[k]; k++) {}
            }
            if (k != run_k) {
                if (run_k >= 0) c_fill(&win, cx + run_x, cy + dy, dx - run_x, 1, chart_colors[run_k % 8]);
                run_k = k;
                run_x = dx;
            }
        }
    }
}

static void draw_chart(int idx) {
    Chart *h = &charts[idx];
    ChartData d;
    int x, y, fs = of.font_small, sfh = c_font_height(fs), px, py, pw, ph, legend = 0;
    char t[64];
    CColor card = c_theme.dark ? C_RGB(36, 39, 48) : C_RGB(255, 255, 255), dim = c_theme.text_dim;
    chart_box(h, &x, &y);
    if (x > win.w || y > grid_bottom() || x + h->w < HEAD_W || y + h->h < CELLS_Y) return;
    chart_data(h, &d);
    c_round_rect(&win, x + 1, y + 3, h->w, h->h, 12, C_RGBA(0, 0, 0, 30));
    c_round_rect(&win, x, y, h->w, h->h, 12, card);
    c_round_outline(&win, x, y, h->w, h->h, 12, idx == chart_sel ? c_theme.accent : c_theme.line);
    /* title: the name of the numbers (or of the first column) */
    snprintf(t, sizeof(t), "%s", d.ns == 1 || h->type == CH_PIE ? d.sname[0] : "");
    if (t[0]) c_text(&win, x + (h->w - c_text_width(t, of.font_small_bold)) / 2, y + 12, t, of.font_small_bold, c_theme.text);
    if (!d.ns || !d.nc) {
        c_text(&win, x + 20, y + h->h / 2, "No numbers in the chosen cells", fs, dim);
        return;
    }
    if (h->type == CH_PIE) {
        int rad = max(20, min(h->w - 190, h->h - 60) / 2), cx = x + 24 + rad, cy = y + 34 + (h->h - 40) / 2 - 4;
        double total = 0;
        for (int k = 0; k < d.nc; k++) total += d.v[0][k] > 0 ? d.v[0][k] : 0;
        draw_pie(cx, cy, rad, d.v[0], d.nc);
        for (int k = 0, ly = y + 40; k < d.nc && ly < y + h->h - 16; k++, ly += sfh + 8) {
            c_round_rect(&win, cx + rad + 24, ly + 2, 12, 12, 3, chart_colors[k % 8]);
            snprintf(t, sizeof(t), "%s  %.0f%%", d.cname[k], total > 0 && d.v[0][k] > 0 ? d.v[0][k] * 100 / total : 0.0);
            c_text(&win, cx + rad + 42, ly, t, fs, c_theme.text);
        }
        return;
    }
    legend = d.ns > 1;
    px = x + 52; py = y + (t[0] ? 38 : 18);
    pw = h->w - 52 - 18;
    ph = h->h - (py - y) - 30 - (legend ? 24 : 0);
    if (pw < 40 || ph < 30) return;
    {   /* the scale on the left with light lines */
        double step = nice_step(d.hi - d.lo), lo = floor(d.lo / step) * step, hi = ceil(d.hi / step) * step;
        if (hi <= lo) hi = lo + step;
        for (double v = lo; v <= hi + step / 2; v += step) {
            int ly = py + ph - (int)((v - lo) / (hi - lo) * ph);
            short_number(v, t);
            c_fill(&win, px, ly, pw, 1, v == 0 ? (c_theme.text_dim & 0x80FFFFFF) : c_theme.line);
            c_text(&win, px - 8 - c_text_width(t, fs), ly - sfh / 2, t, fs, dim);
        }
        {
            int zero = py + ph - (int)((0 - lo) / (hi - lo) * ph), gw = pw / d.nc;
            for (int k = 0; k < d.nc; k++) {            /* names under the bars / points */
                int lw = c_text_width(d.cname[k], fs), every = 1 + (d.nc * 40) / max(1, pw);
                if (k % every == 0 && lw < gw * every + 10)
                    c_text(&win, px + k * gw + (gw - lw) / 2, py + ph + 6, d.cname[k], fs, dim);
            }
            if (h->type == CH_BAR) {
                int bw = max(2, gw * 8 / 10 / d.ns);
                for (int s = 0; s < d.ns; s++)
                    for (int k = 0; k < d.nc; k++) {
                        int bx = px + k * gw + (gw - bw * d.ns) / 2 + s * bw, vy = py + ph - (int)((d.v[s][k] - lo) / (hi - lo) * ph);
                        int top = min(vy, zero), hh = abs(vy - zero);
                        if (hh) c_fill(&win, bx + 1, top, max(1, bw - 2), hh, chart_colors[s % 8]);
                    }
            } else {
                for (int s = 0; s < d.ns; s++) {
                    int lx = 0, ly = 0;
                    for (int k = 0; k < d.nc; k++) {
                        int nx = px + k * gw + gw / 2, ny = py + ph - (int)((d.v[s][k] - lo) / (hi - lo) * ph);
                        if (k) { c_line(&win, lx, ly, nx, ny, chart_colors[s % 8]); c_line(&win, lx, ly + 1, nx, ny + 1, chart_colors[s % 8]); }
                        lx = nx; ly = ny;
                    }
                    for (int k = 0; k < d.nc; k++) {
                        int nx = px + k * gw + gw / 2, ny = py + ph - (int)((d.v[s][k] - lo) / (hi - lo) * ph);
                        c_circle(&win, nx, ny, 3, chart_colors[s % 8]);
                    }
                }
            }
        }
    }
    if (legend) {                                   /* which colour is which */
        int lx = x + 20, ly = y + h->h - 26;
        for (int s = 0; s < d.ns; s++) {
            int lw = c_text_width(d.sname[s], fs);
            if (lx + 18 + lw > x + h->w - 10) break;
            c_round_rect(&win, lx, ly + 3, 12, 12, 3, chart_colors[s % 8]);
            c_text(&win, lx + 18, ly + 1, d.sname[s], fs, c_theme.text);
            lx += 18 + lw + 18;
        }
    }
    if (idx == chart_sel) {                         /* the corner for making it bigger */
        c_round_rect(&win, x + h->w - 12, y + h->h - 12, 10, 10, 3, c_theme.accent);
    }
}

static void draw_charts(void) {
    c_clip(&win, HEAD_W, CELLS_Y, win.w - HEAD_W, grid_bottom() - CELLS_Y);
    for (int k = 0; k < ncharts; k++) draw_chart(k);
}

/* which chart is at this point (-1 = none); *corner = on the corner for the size */
static int chart_at(int x, int y, int *corner) {
    for (int k = ncharts - 1; k >= 0; k--) {
        int cx, cy;
        chart_box(&charts[k], &cx, &cy);
        if (x >= cx && x < cx + charts[k].w && y >= cy && y < cy + charts[k].h && y >= CELLS_Y && x >= HEAD_W) {
            *corner = x >= cx + charts[k].w - 18 && y >= cy + charts[k].h - 18;
            return k;
        }
    }
    return -1;
}

/* the block of filled cells around the active cell */
static void current_region(int *c0, int *r0, int *c1, int *r1) {
    int grew = 1;
    *c0 = *c1 = cc; *r0 = *r1 = cr;
    while (grew) {
        grew = 0;
        if (*r0 > 0) for (int c = max(0, *c0 - 1); c <= min(COLS - 1, *c1 + 1); c++) if (cell[(*r0 - 1) * COLS + c]) { (*r0)--; grew = 1; break; }
        if (*r1 < ROWS - 1) for (int c = max(0, *c0 - 1); c <= min(COLS - 1, *c1 + 1); c++) if (cell[(*r1 + 1) * COLS + c]) { (*r1)++; grew = 1; break; }
        if (*c0 > 0) for (int r = *r0; r <= *r1; r++) if (cell[r * COLS + *c0 - 1]) { (*c0)--; grew = 1; break; }
        if (*c1 < COLS - 1) for (int r = *r0; r <= *r1; r++) if (cell[r * COLS + *c1 + 1]) { (*c1)++; grew = 1; break; }
    }
}

static void add_chart(int type) {
    int c0, r0, c1, r1, numbers = 0;
    char *before;
    Chart h;
    sel_rect(&c0, &r0, &c1, &r1);
    if (c0 == c1 && r0 == r1) current_region(&c0, &r0, &c1, &r1);
    if (r1 - r0 > 200) { int nc, nr; used_size(&nc, &nr); r1 = max(r0, min(r1, nr - 1)); }
    if (need_recalc) recalc();
    for (int r = r0; r <= r1; r++) for (int c = c0; c <= c1; c++) numbers += kind[r * COLS + c] == V_NUM;
    if (!numbers) { say("Choose cells with numbers first (names on the left or on top are fine)"); return; }
    if (ncharts >= MAXCHARTS) { say("Too many charts on this sheet"); return; }
    memset(&h, 0, sizeof(h));
    h.type = type;
    h.c0 = c0; h.r0 = r0; h.c1 = c1; h.r1 = r1;
    h.w = 440; h.h = 270;
    {   /* to the right of the whole block of filled cells, so no numbers are covered */
        int b0, b1, b2, b3, sc = cc, sr = cr;
        cc = c0; cr = r0;
        current_region(&b0, &b1, &b2, &b3);
        cc = sc; cr = sr;
        h.col = min(COLS - 1, max(c1, b2) + 1);
    }
    h.row = r0; h.dx = 14; h.dy = 0;
    if (col_x(h.col) < 0 || col_x(h.col) + 120 > win.w) { h.col = max(left_col, cc); h.row = max(top_row, cr); }
    before = extra_text(S, -3);
    charts[ncharts++] = h;
    chart_sel = ncharts - 1;
    begin_group();
    remember_extra(-3, before);
    say("Chart added - drag it to move, the corner to resize, Delete removes it");
}

static void delete_chart(void) {
    char *before;
    if (chart_sel < 0 || chart_sel >= ncharts) return;
    before = extra_text(S, -3);
    memmove(&charts[chart_sel], &charts[chart_sel + 1], (ncharts - chart_sel - 1) * sizeof(Chart));
    ncharts--;
    chart_sel = -1;
    begin_group();
    remember_extra(-3, before);
    say("Chart deleted");
}

/* dropped somewhere: hang it on the cell under its top left corner */
static void anchor_chart(Chart *h, int x, int y) {
    int c, r;
    x = max(HEAD_W, x);
    y = max(CELLS_Y, y);
    hit_cell(min(x, win.w - 1), min(y, grid_bottom() - 1), &c, &r);
    h->col = c; h->row = r;
    h->dx = x - col_x(c); h->dy = y - row_y(r);
}

static void charts_restructure(int mode, int at) {
    for (int k = 0; k < ncharts; k++) {
        Chart *h = &charts[k];
        int rows = mode == RW_INS_ROW || mode == RW_DEL_ROW, ins = mode == RW_INS_ROW || mode == RW_INS_COL;
        int *a0 = rows ? &h->r0 : &h->c0, *a1 = rows ? &h->r1 : &h->c1, *an = rows ? &h->row : &h->col;
        int most = rows ? ROWS - 1 : COLS - 1;
        if (ins) { if (*a0 >= at) (*a0)++; if (*a1 >= at) (*a1)++; if (*an >= at) (*an)++; }
        else { if (*a0 > at) (*a0)--; if (*a1 >= at && *a1 > *a0) (*a1)--; if (*an > at) (*an)--; }
        *a0 = min(*a0, most); *a1 = min(*a1, most); *an = min(*an, most);
    }
}

/* ======================================================================== */
/* Joined cells, frozen rows                                                 */
/* ======================================================================== */

/* Merge: the chosen cells become one (only the top left text stays); again = apart */
static void merge_cells(void) {
    int c0, r0, c1, r1, found = 0, lost = 0;
    char *before = extra_text(S, EXTRA_MERGES);
    sel_rect(&c0, &r0, &c1, &r1);
    begin_group();
    for (int k = 0; k < nmerges; k++) {             /* joined cells in the selection: apart again */
        Merge *m = &merges[k];
        if (m->c0 <= c1 && m->c1 >= c0 && m->r0 <= r1 && m->r1 >= r0) {
            memmove(m, m + 1, (nmerges - k - 1) * sizeof(Merge));
            nmerges--; k--;
            found = 1;
        }
    }
    if (found) { remember_extra(EXTRA_MERGES, before); layout_ver++; say("Cells apart again"); return; }
    if ((c0 == c1 && r0 == r1) || r1 - r0 > 200) { free(before); say("Choose two or more cells first"); return; }
    if (nmerges >= MAXMERGES) { free(before); say("Too many joined cells"); return; }
    for (int r = r0; r <= r1; r++)
        for (int c = c0; c <= c1; c++)
            if ((r != r0 || c != c0) && cell[r * COLS + c]) { set_cell(r * COLS + c, "", style[r * COLS + c]); lost = 1; }
    merges[nmerges].c0 = c0; merges[nmerges].r0 = r0; merges[nmerges].c1 = c1; merges[nmerges].r1 = r1;
    nmerges++;
    /* a heading over several columns: centred */
    if (c1 > c0 && !S_ALIGN(style[r0 * COLS + c0])) set_cell(r0 * COLS + c0, cell[r0 * COLS + c0], style[r0 * COLS + c0] | (A_CENTER << 4));
    remember_extra(EXTRA_MERGES, before);
    layout_ver++;
    cc = c0; cr = r0; ec = c1; er = r1;
    say(lost ? "Joined - only the top left text was kept (Ctrl+Z brings the rest back)" : "Cells joined");
}

/* rows on top and columns on the left that stay when scrolling */
static void freeze(int rows, int cols) {
    int h = 0, w = 0;
    for (int r = 0; r < rows && r < ROWS; r++) h += RH(r);
    for (int c = 0; c < cols && c < COLS; c++) w += colw[c];
    if (h > (grid_bottom() - CELLS_Y) * 2 / 3 || w > (win.w - HEAD_W) * 2 / 3) { say("Too much to freeze - scroll up first"); return; }
    freeze_rows = max(0, min(50, rows));
    freeze_cols = max(0, min(10, cols));
    if (top_row < freeze_rows) top_row = freeze_rows;
    if (left_col < freeze_cols) left_col = freeze_cols;
    fix_scroll();
    modified = 1;
    say(rows || cols ? "Frozen: stays when scrolling" : "Unfrozen");
}

/* ======================================================================== */
/* Commands (menu bar, toolbar, keys)                                       */
/* ======================================================================== */
enum {
    CMD_NEW = 1, CMD_OPEN, CMD_SAVE, CMD_SAVE_AS, CMD_EXPORT,
    CMD_UNDO, CMD_REDO, CMD_CUT, CMD_COPY, CMD_PASTE, CMD_CLEAR, CMD_SELECT_ALL, CMD_FIND,
    CMD_FILL_DOWN, CMD_FILL_RIGHT,
    CMD_FMT_GENERAL, CMD_FMT_FIXED, CMD_FMT_PERCENT, CMD_FMT_THOUSANDS, CMD_FMT_CURRENCY, CMD_FMT_DOLLAR, CMD_FMT_DATE,
    CMD_BOLD, CMD_ALIGN_LEFT, CMD_ALIGN_CENTER, CMD_ALIGN_RIGHT,
    CMD_INS_ROW, CMD_DEL_ROW, CMD_INS_COL, CMD_DEL_COL, CMD_SORT_UP, CMD_SORT_DOWN, CMD_AUTOSUM,
    CMD_HELP, CMD_UNDERLINE, CMD_STRIKE, CMD_CLEAR_FORMATS, CMD_SHOW_FORMULAS, CMD_QUIT, CMD_RATE, CMD_RULES,
    CMD_SHEET_ADD, CMD_SHEET_RENAME, CMD_SHEET_DELETE, CMD_SHEET_NEXT, CMD_SHEET_PREV, CMD_SHEET_LEFT, CMD_SHEET_RIGHT,
    CMD_MERGE, CMD_WRAP, CMD_FREEZE_TOP, CMD_FREEZE_FIRST_COL, CMD_FREEZE_HERE, CMD_UNFREEZE,
    CMD_CHART_BAR, CMD_CHART_LINE, CMD_CHART_PIE,
};

static const CMenuItem menu_items[] = {
    {"File", "New", "Ctrl+N", CMD_NEW}, {"File", "Open...", "Ctrl+O", CMD_OPEN}, {"File", "-", "", 0},
    {"File", "Save", "Ctrl+S", CMD_SAVE}, {"File", "Save As...", "Ctrl+Shift+S", CMD_SAVE_AS},
    {"File", "Export as CSV...", "", CMD_EXPORT}, {"File", "-", "", 0}, {"File", "Quit", "", CMD_QUIT},
    {"Edit", "Undo", "Ctrl+Z", CMD_UNDO}, {"Edit", "Redo", "Ctrl+Y", CMD_REDO}, {"Edit", "-", "", 0},
    {"Edit", "Cut", "Ctrl+X", CMD_CUT}, {"Edit", "Copy", "Ctrl+C", CMD_COPY}, {"Edit", "Paste", "Ctrl+V", CMD_PASTE},
    {"Edit", "Clear", "Del", CMD_CLEAR}, {"Edit", "-", "", 0},
    {"Edit", "Fill Down", "Ctrl+D", CMD_FILL_DOWN}, {"Edit", "Fill Right", "Ctrl+R", CMD_FILL_RIGHT},
    {"Edit", "-", "", 0}, {"Edit", "Select All", "Ctrl+A", CMD_SELECT_ALL}, {"Edit", "Find...", "Ctrl+F", CMD_FIND},
    {"Format", "General", "", CMD_FMT_GENERAL}, {"Format", "Number 0.00", "", CMD_FMT_FIXED},
    {"Format", "Percent %", "", CMD_FMT_PERCENT}, {"Format", "Thousands 1,000.00", "", CMD_FMT_THOUSANDS},
    {"Format", "Currency \xE2\x82\xAC", "", CMD_FMT_CURRENCY}, {"Format", "Dollar $", "", CMD_FMT_DOLLAR},
    {"Format", "Date 24.12.2026", "", CMD_FMT_DATE},
    {"Format", "Colour Rules...", "", CMD_RULES}, {"Format", "-", "", 0},
    {"Format", "Bold", "Ctrl+B", CMD_BOLD}, {"Format", "Underline", "Ctrl+U", CMD_UNDERLINE},
    {"Format", "Strikethrough", "", CMD_STRIKE}, {"Format", "Clear Formats", "", CMD_CLEAR_FORMATS}, {"Format", "-", "", 0},
    {"Format", "Align Left", "", CMD_ALIGN_LEFT}, {"Format", "Align Center", "", CMD_ALIGN_CENTER},
    {"Format", "Align Right", "", CMD_ALIGN_RIGHT}, {"Format", "-", "", 0},
    {"Format", "Merge Cells", "", CMD_MERGE}, {"Format", "Wrap Text", "", CMD_WRAP},
    {"Table", "Insert Row", "", CMD_INS_ROW}, {"Table", "Delete Row", "", CMD_DEL_ROW}, {"Table", "-", "", 0},
    {"Table", "Insert Column", "", CMD_INS_COL}, {"Table", "Delete Column", "", CMD_DEL_COL}, {"Table", "-", "", 0},
    {"Table", "Sort A to Z", "", CMD_SORT_UP}, {"Table", "Sort Z to A", "", CMD_SORT_DOWN}, {"Table", "-", "", 0},
    {"Table", "AutoSum", "Ctrl+Shift+T", CMD_AUTOSUM}, {"Table", "-", "", 0},
    {"Table", "Bar Chart", "", CMD_CHART_BAR}, {"Table", "Line Chart", "", CMD_CHART_LINE}, {"Table", "Pie Chart", "", CMD_CHART_PIE},
    {"View", "Show Formulas", "", CMD_SHOW_FORMULAS}, {"View", "-", "", 0},
    {"View", "Freeze Top Row", "", CMD_FREEZE_TOP}, {"View", "Freeze First Column", "", CMD_FREEZE_FIRST_COL},
    {"View", "Freeze at the Selection", "", CMD_FREEZE_HERE}, {"View", "Unfreeze", "", CMD_UNFREEZE}, {"View", "-", "", 0},
    {"View", "Next Sheet", "Ctrl+PgDn", CMD_SHEET_NEXT}, {"View", "Previous Sheet", "Ctrl+PgUp", CMD_SHEET_PREV},
    {"Table", "-", "", 0}, {"Table", "New Sheet", "Shift+F11", CMD_SHEET_ADD}, {"Table", "Rename Sheet...", "", CMD_SHEET_RENAME},
    {"Table", "Delete Sheet...", "", CMD_SHEET_DELETE},
    {"Table", "Exchange Rate...", "", CMD_RATE},
    {"Help", "Functions and Keys", "F1", CMD_HELP},
};

/* Open, Save As and Export use the system's own windows (sdk/lib/dialog.c).
   They wait for the user, so they run after drawing, not in the middle of it. */
static void open_file_dialog(int which) {
    pending_file = which;
    if (dialog != D_CONFIRM) dialog = 0;
}

/* New: back to the start screen, where a template is chosen */
static void new_sheet(void) {
    clear_sheet();
    path[0] = 0;
    start_screen = 1;
    load_recent();
    update_title();
}

static void quit(void) { exit(0); }

static void ask_first(int then) {
    dialog = D_CONFIRM;
    after_confirm = then;
}

static void command(int id) {
    int c0, r0, c1, r1;
    if (dialog) return;
    of.popup = 0;
    if (editing && id != CMD_UNDO) commit_edit();
    else if (editing) { cancel_edit(); return; }
    if (start_screen && id != CMD_NEW && id != CMD_OPEN && id != CMD_HELP && id != CMD_QUIT) start_screen = 0;
    switch (id) {
    case CMD_NEW: if (modified) ask_first(2); else new_sheet(); break;
    case CMD_OPEN: if (modified) ask_first(3); else open_file_dialog(D_OPEN); break;
    case CMD_SAVE: if (path[0]) save(path); else open_file_dialog(D_SAVE); break;
    case CMD_SAVE_AS: open_file_dialog(D_SAVE); break;
    case CMD_EXPORT: open_file_dialog(D_EXPORT); break;
    case CMD_UNDO: undo(); break;
    case CMD_REDO: redo(); break;
    case CMD_CUT: copy(1); break;
    case CMD_COPY: copy(0); break;
    case CMD_PASTE: paste(); break;
    case CMD_CLEAR: clear_range(); break;
    case CMD_SELECT_ALL: cc = 0; cr = 0; ec = COLS - 1; er = ROWS - 1; break;
    case CMD_FIND: dialog = D_FIND; ui.focus = 2; break;
    case CMD_FILL_DOWN: fill(0); break;
    case CMD_FILL_RIGHT: fill(1); break;
    case CMD_FMT_GENERAL: case CMD_FMT_FIXED: case CMD_FMT_PERCENT: case CMD_FMT_THOUSANDS: case CMD_FMT_CURRENCY: case CMD_FMT_DOLLAR: case CMD_FMT_DATE:
        set_style(7, id - CMD_FMT_GENERAL);
        break;
    case CMD_BOLD: toggle_bold(); break;
    case CMD_ALIGN_LEFT: case CMD_ALIGN_CENTER: case CMD_ALIGN_RIGHT: {
        int a = A_LEFT + id - CMD_ALIGN_LEFT;
        set_style(0x30, S_ALIGN(style[cr * COLS + cc]) == a ? 0 : a << 4);     /* again = automatic */
        break;
    }
    case CMD_INS_ROW: restructure(RW_INS_ROW); say("Row inserted"); break;
    case CMD_DEL_ROW: restructure(RW_DEL_ROW); say("Row deleted"); break;
    case CMD_INS_COL: restructure(RW_INS_COL); say("Column inserted"); break;
    case CMD_DEL_COL: restructure(RW_DEL_COL); say("Column deleted"); break;
    case CMD_SORT_UP: sort_rows(0); break;
    case CMD_SORT_DOWN: sort_rows(1); break;
    case CMD_AUTOSUM: autosum(); break;
    case CMD_HELP: dialog = D_HELP; break;
    case CMD_UNDERLINE: set_style(0x40, S_UNDER(style[cr * COLS + cc]) ? 0 : 0x40); break;
    case CMD_STRIKE: set_style(0x80, S_STRIKE(style[cr * COLS + cc]) ? 0 : 0x80); break;
    case CMD_CLEAR_FORMATS: set_style(~0u, 0); say("Formats cleared"); break;
    case CMD_SHOW_FORMULAS: show_formulas = !show_formulas; break;
    case CMD_QUIT: if (modified) ask_first(1); else quit(); break;
    case CMD_RATE: snprintf(rate_text, sizeof(rate_text), "%g", usd_eur); dialog = D_RATE; ui.focus = 5; break;
    case CMD_RULES: open_rules(); break;
    case CMD_SHEET_ADD: add_sheet(); break;
    case CMD_MERGE: merge_cells(); break;
    case CMD_WRAP: set_style(WRAP_BIT, S_WRAP(style[cr * COLS + cc]) ? 0 : WRAP_BIT); break;
    case CMD_FREEZE_TOP: freeze(freeze_rows == 1 && !freeze_cols ? 0 : 1, 0); break;
    case CMD_FREEZE_FIRST_COL: freeze(0, freeze_cols == 1 && !freeze_rows ? 0 : 1); break;
    case CMD_FREEZE_HERE: freeze(cr, cc); break;
    case CMD_UNFREEZE: freeze(0, 0); break;
    case CMD_CHART_BAR: case CMD_CHART_LINE: case CMD_CHART_PIE: add_chart(CH_BAR + id - CMD_CHART_BAR); break;
    case CMD_SHEET_RENAME: snprintf(sheet_text, sizeof(sheet_text), "%s", S->name); dialog = D_SHEET_NAME; ui.focus = 6; break;
    case CMD_SHEET_DELETE: if (nsheets > 1) dialog = D_DEL_SHEET; else say("A file needs one sheet"); break;
    case CMD_SHEET_NEXT: if (cur + 1 < nsheets) show_sheet(cur + 1); break;
    case CMD_SHEET_PREV: if (cur > 0) show_sheet(cur - 1); break;
    case CMD_SHEET_LEFT: move_sheet(cur, -1); break;
    case CMD_SHEET_RIGHT: move_sheet(cur, 1); break;
    }
    /* a window with a text field: the click that opened it must not take the typing away again */
    if (dialog == D_FIND || dialog == D_RATE || dialog == D_RULES || dialog == D_SHEET_NAME) ui.clicked = 0;
    (void)c0; (void)r0; (void)c1; (void)r1;
    update_title();
}

/* ======================================================================== */
/* Keys                                                                     */
/* ======================================================================== */
static void move_by(int dc, int dr, int shift, int ctrl) {
    int c = shift ? ec : cc, r = shift ? er : cr, k = merge_at(cc, cr);
    if (!shift && k >= 0) { if (dc > 0) c = merges[k].c1; if (dr > 0) r = merges[k].r1; }
    if (ctrl) jump(dc, dr, &c, &r);
    else { c += dc; r += dr; }
    c = max(0, min(COLS - 1, c));
    r = max(0, min(ROWS - 1, r));
    if (shift) { ec = c; er = r; scroll_to(ec, er); }
    else select_cell(c, r);
}

static void edit_key(int k, int mods) {
    int shift = mods & MOD_SHIFT, n = (int)strlen(ebuf);
    if (mods & MOD_CTRL) {
        int t = tolower(k);
        if (t == 'a') { ecur = n; return; }
        if (t == 'z') { cancel_edit(); return; }
        if (t == 's' || t == 'b' || t == 'u' || t == 'd' || t == 'r' || t == 'c' || t == 'x' || t == 'v' || t == 'y' || t == 'n' || t == 'o' || t == 'f') {
            commit_edit();
            return;                 /* the caller runs the command itself */
        }
        return;
    }
    update_suggestions();
    if (sug_n) {
        if (k == K_TAB || k == K_ENTER) { accept_suggestion(sug_sel); return; }
        if (k == K_DOWN) { sug_sel = (sug_sel + 1) % sug_n; return; }
        if (k == K_UP) { sug_sel = (sug_sel + sug_n - 1) % sug_n; return; }
        if (k == K_ESC) { sug_hidden = 1; return; }
    }
    if (k != K_UP && k != K_DOWN && k != K_LEFT && k != K_RIGHT) sug_hidden = 0;    /* typing again: suggest again */
    switch (k) {
    case K_ENTER: commit_edit(); move_by(0, shift ? -1 : 1, 0, 0); return;
    case K_TAB: commit_edit(); move_by(shift ? -1 : 1, 0, 0, 0); return;
    case K_ESC: cancel_edit(); return;
    case K_UP: case K_DOWN:
        if (can_point() && emode == 0) {               /* arrows choose a cell for the formula */
            if (pt_start < 0 || ecur != pt_start + pt_len) { pt_c = cc; pt_r = cr; }
            pt_r = max(0, min(ROWS - 1, pt_r + (k == K_DOWN ? 1 : -1)));
            point_at(pt_c, pt_r, pt_c, pt_r);
            return;
        }
        commit_edit(); move_by(0, k == K_DOWN ? 1 : -1, 0, 0); return;
    case K_LEFT: case K_RIGHT:
        if (emode == 0 && can_point()) {
            if (pt_start < 0 || ecur != pt_start + pt_len) { pt_c = cc; pt_r = cr; }
            pt_c = max(0, min(COLS - 1, pt_c + (k == K_RIGHT ? 1 : -1)));
            point_at(pt_c, pt_r, pt_c, pt_r);
            return;
        }
        if (emode == 0) { commit_edit(); move_by(k == K_RIGHT ? 1 : -1, 0, 0, 0); return; }
        ecur = k == K_LEFT ? c_utf8_prev(ebuf, ecur) : c_utf8_next(ebuf, -1, ecur);
        pt_start = -1;
        return;
    case K_HOME: ecur = 0; emode = 1; return;
    case K_END: ecur = n; emode = 1; return;
    case K_BACKSPACE:
        if (ecur > 0) { int a = c_utf8_prev(ebuf, ecur); memmove(ebuf + a, ebuf + ecur, n - ecur + 1); ecur = a; }
        pt_start = -1;
        return;
    case K_DELETE:
        if (ecur < n) { int b = c_utf8_next(ebuf, -1, ecur); memmove(ebuf + ecur, ebuf + b, n - b + 1); }
        pt_start = -1;
        return;
    case K_F2: emode = !emode; return;
    }
    if ((k >= 32 && k < 0x100 && k != 127) || (k >= 0x2000 && k < 0xFFFF)) {
        char s[5];
        s[c_utf8_encode(s, k)] = 0;
        edit_insert(s);
    }
}

static int ctrl_command(int k, int shift) {
    switch (tolower(k)) {
    case 'n': return CMD_NEW;
    case 'o': return CMD_OPEN;
    case 's': return shift ? CMD_SAVE_AS : CMD_SAVE;
    case 'z': return shift ? CMD_REDO : CMD_UNDO;
    case 'y': return CMD_REDO;
    case 'x': return CMD_CUT;
    case 'c': return CMD_COPY;
    case 'v': return CMD_PASTE;
    case 'a': return CMD_SELECT_ALL;
    case 'f': return CMD_FIND;
    case 'd': return CMD_FILL_DOWN;
    case 'r': return CMD_FILL_RIGHT;
    case 'b': return CMD_BOLD;
    case 'u': return CMD_UNDERLINE;
    case 't': return shift ? CMD_AUTOSUM : 0;
    }
    return 0;
}

static void key(int k, int mods) {
    int shift = mods & MOD_SHIFT, ctrl = mods & MOD_CTRL;
    if (k == K_F1) { if (editing) commit_edit(); dialog = D_HELP; return; }
    if (editing) {
        edit_key(k, mods);
        if (!editing && ctrl) { int id = ctrl_command(k, shift); if (id && id != CMD_UNDO) command(id); }
        return;
    }
    if (ctrl) {
        int id = ctrl_command(k, shift);
        if (id) { command(id); return; }
        if (k == K_HOME) { select_cell(0, 0); return; }
        if (k == K_PAGE_UP) { command(CMD_SHEET_PREV); return; }
        if (k == K_PAGE_DOWN) { command(CMD_SHEET_NEXT); return; }
        if (k == K_END) { int nc, nr; used_size(&nc, &nr); select_cell(max(0, nc - 1), max(0, nr - 1)); return; }
    }
    if (k == K_F11 && shift) { command(CMD_SHEET_ADD); return; }
    if (chart_sel >= 0 && !ctrl) {
        if (k == K_DELETE || k == K_BACKSPACE) { delete_chart(); return; }
        chart_sel = -1;
        if (k == K_ESC) return;
    }
    switch (k) {
    case K_UP: move_by(0, -1, shift, ctrl); return;
    case K_DOWN: move_by(0, 1, shift, ctrl); return;
    case K_LEFT: move_by(-1, 0, shift, ctrl); return;
    case K_RIGHT: move_by(1, 0, shift, ctrl); return;
    case K_PAGE_UP: top_row = max(freeze_rows, top_row - visible_rows()); move_by(0, -visible_rows(), shift, 0); return;
    case K_PAGE_DOWN:
        top_row = min(ROWS - 1, top_row + visible_rows());
        move_by(0, visible_rows(), shift, 0);
        return;
    case K_HOME: if (shift) { ec = 0; scroll_to(ec, er); } else select_cell(0, cr); return;
    case K_ENTER: move_by(0, shift ? -1 : 1, 0, 0); return;
    case K_TAB: move_by(shift ? -1 : 1, 0, 0, 0); return;
    case K_ESC: ec = cc; er = cr; return;
    case K_F2: edit_cell(cr * COLS + cc); return;
    case K_DELETE: case K_BACKSPACE: clear_range(); update_title(); return;
    }
    if (!ctrl && ((k >= 32 && k < 0x100 && k != 127) || (k >= 0x2000 && k < 0xFFFF))) {
        char s[5];
        s[c_utf8_encode(s, k)] = 0;
        start_edit(s, 0);
    }
}

/* ======================================================================== */
/* Drawing                                                                  */
/* ======================================================================== */
static CColor sheet_color(void) {
    return c_theme.dark ? C_RGBA(24, 26, 32, c_theme.glass ? 170 : 255) : C_RGBA(255, 255, 255, c_theme.glass ? 215 : 255);
}
static CColor header_color(void) {
    return c_theme.dark ? C_RGBA(40, 43, 52, c_theme.glass ? 190 : 255) : C_RGBA(244, 245, 248, c_theme.glass ? 225 : 255);
}
static CColor accent_alpha(int a) { return (c_theme.accent & 0xFFFFFF) | ((CColor)a << 24); }
static const CColor ref_colors[] = {0xFF2F7CF6, 0xFFE0463C, 0xFF8E44D0, 0xFF1F9D55, 0xFFE08A1E};

/* text with a cursor and coloured references (formula bar and the cell being edited) */
static void draw_edit_text(int x, int y, int font, int show_cursor, int *cursor_x) {
    const char *s = ebuf;
    int pos = 0, n = (int)strlen(ebuf), refno = 0;
    char part[MAXTEXT];
    *cursor_x = x;
    while (pos <= n) {
        int c, r, c2, r2, len = 0, len2 = 0, k = 0;
        CColor col = c_theme.text;
        if (ebuf[0] == '=' && pos < n && ref_may_start(ebuf, s + pos) && (len = parse_ref(s + pos, &c, &r, 0, 0)) > 0) {
            if (s[pos + len] == ':' && (len2 = parse_ref(s + pos + len + 1, &c2, &r2, 0, 0)) > 0) len += 1 + len2;
            col = ref_colors[refno++ % 5];
            memcpy(part, s + pos, len);
            part[len] = 0;
            if (pos <= ecur && ecur < pos + len) {
                char pre[MAXTEXT];
                memcpy(pre, s + pos, ecur - pos); pre[ecur - pos] = 0;
                *cursor_x = x + c_text_width(pre, font);
            }
            x += c_text(&win, x, y, part, font, col);
            pos += len;
            continue;
        }
        /* plain text up to the next reference */
        while (pos + k < n) {
            const char *q = s + pos + k;
            if (ebuf[0] == '=' && k > 0 && ref_may_start(ebuf, q) && parse_ref(q, &c, &r, 0, 0) > 0) break;
            k++;
        }
        memcpy(part, s + pos, k);
        part[k] = 0;
        if (pos <= ecur && ecur <= pos + k) {
            char pre[MAXTEXT];
            memcpy(pre, s + pos, ecur - pos); pre[ecur - pos] = 0;
            *cursor_x = x + c_text_width(pre, font);
        }
        x += c_text(&win, x, y, part, font, col);
        pos += k;
        if (k == 0) break;
    }
    (void)show_cursor;
}

/* outlines around the cells a formula uses */
static void draw_formula_refs(void) {
    const char *s = ebuf;
    int pos = 0, refno = 0, n = (int)strlen(ebuf);
    if (ebuf[0] != '=') return;
    while (pos < n) {
        int c, r, c2, r2, len, len2, x0, y0, x1, y1;
        Sheet *sh;
        if (s[pos] == '"') { pos++; while (pos < n && s[pos] != '"') pos++; pos++; continue; }
        if (ref_may_start(ebuf, s + pos) && (len = xref(s + pos, &sh, &c, &r, 0, 0)) > 0) {
            c2 = c; r2 = r;
            if (s[pos + len] == ':' && (len2 = parse_ref(s + pos + len + 1, &c2, &r2, 0, 0)) > 0) len += 1 + len2;
            if (sh == S && r >= 0 && r2 >= 0 &&
                range_rect(min(c, c2), min(r, r2), max(c, c2), max(r, r2), &x0, &y0, &x1, &y1)) {
                CColor col = ref_colors[refno % 5];
                c_fill(&win, x0, y0, x1 - x0, y1 - y0, (col & 0xFFFFFF) | 0x18000000u);
                c_round_outline(&win, x0, y0, x1 - x0 + 1, y1 - y0 + 1, 2, col);
                c_round_outline(&win, x0 + 1, y0 + 1, x1 - x0 - 1, y1 - y0 - 1, 1, col);
            }
            refno++;
            pos += len;
        } else pos++;
    }
}

/* one cell's text in the box x, y, w, h (merged = a joined area: no running on) */
static void draw_cell_content(int i, int c, int r, int x, int y, int w, int h, int merged) {
    int how, red, tw, font, a, room = w - 12, tx, bottom = grid_bottom(), fh = c_font_height(C_FONT_NORMAL);
    int formula_shown = show_formulas && cell[i][0] == '=';
    char t[MAXTEXT];
    CColor ink;
    const Look *look = look_of(i);
    int strike = S_STRIKE(style[i]) || look->strike;
    if (formula_shown) { snprintf(t, sizeof(t), "%s", cell[i]); how = A_LEFT; red = 0; }
    else shown_text(i, t, &how, &red);
    if (!t[0]) return;
    font = S_BOLD(style[i]) || look->bold ? C_FONT_BOLD : C_FONT_NORMAL;
    a = S_ALIGN(style[i]) ? S_ALIGN(style[i]) : how;
    if (formula_shown) a = A_LEFT;
    ink = look->ink ? look->ink : red ? C_RGB(222, 58, 48) : S_INK(style[i]) ? colors[S_INK(style[i])] :
          look->fill ? ink_on(look->fill) : c_theme.text;
    tw = c_text_width(t, font);
    if (kind[i] == V_NUM && tw > room && S_FMT(style[i]) == F_GENERAL && !formula_shown) {
        /* too long: fewer digits after the point, as many as fit */
        for (int d = 8; d >= 0 && tw > room; d--) {
            snprintf(t, sizeof(t), "%.*f", d, val[i]);
            trim_zeros(t);
            if (!strcmp(t, "-0")) strcpy(t, "0");
            tw = c_text_width(t, font);
        }
    }
    if (kind[i] == V_NUM && tw > room && !formula_shown) { strcpy(t, "###"); tw = c_text_width(t, font); }
    {   /* the text stays in its box (and in the cells area) */
        int cx0 = max(HEAD_W, x + 2), cy0 = max(CELLS_Y, y), cy1 = min(bottom, y + h);
        if (S_WRAP(style[i]) && kind[i] == V_TEXT && !formula_shown) {
            int st[40], ln[40], n = wrap_lines(t, font, room, st, ln, 40), lh = line_h();
            int ly = y + max(4, (h - n * lh) / 2 + 1);
            c_clip(&win, cx0, cy0, max(0, min(x + w - 2, win.w) - cx0), max(0, cy1 - cy0));
            for (int k = 0; k < n; k++, ly += lh) {
                char line[MAXTEXT];
                int lw;
                memcpy(line, t + st[k], ln[k]); line[ln[k]] = 0;
                lw = c_text_width(line, font);
                tx = a == A_RIGHT ? x + w - 6 - lw : a == A_CENTER ? x + (w - lw) / 2 : x + 6;
                c_text(&win, tx, ly, line, font, ink);
                if (S_UNDER(style[i])) c_fill(&win, tx, ly + fh - 2, lw, 1, ink);
                if (strike) c_fill(&win, tx, ly + fh / 2 + 1, lw, 1, ink);
            }
            return;
        }
        /* text runs on into empty cells to the right */
        if (!merged && (kind[i] == V_TEXT || formula_shown) && a == A_LEFT) {
            int k = next_col(c);
            while (tw > room && k < COLS && !cell[r * COLS + k] && merge_at(k, r) < 0 && !(editing && k == cc && r == cr)) {
                room += colw[k];
                k = next_col(k);
            }
        }
        tx = a == A_RIGHT ? x + w - 6 - tw : a == A_CENTER ? x + (w - tw) / 2 : x + 6;
        c_clip(&win, cx0, cy0, max(0, min(room + 8, win.w - x - 2) - (cx0 - x - 2)), max(0, cy1 - cy0));
        {
            int ty = y + (h - fh) / 2;
            c_text(&win, tx, ty, t, font, ink);
            if (S_UNDER(style[i])) c_fill(&win, tx, ty + fh - 2, tw, 1, ink);
            if (strike) c_fill(&win, tx, ty + fh / 2 + 1, tw, 1, ink);
        }
    }
}

/* the colour behind a cell (a colour rule first) */
static CColor cell_fill(int i) {
    CColor rf = look_of(i)->fill;
    if (rf) return rf;
    return S_FILL(style[i]) ? colors[S_FILL(style[i])] : 0;
}

/* a bar as long as the number is big (colour rule "Bars") */
static void draw_bar(int i, int x, int y, int w, int h) {
    const Look *l = look_of(i);
    int bw = (w - 7) * l->bar / 100;
    if (bw > 2) c_round_rect(&win, x + 3, y + 3, bw, h - 7, 3, (l->bar_color & 0xFFFFFF) | 0x90000000u);
}

static void draw_charts(void);

static void draw_grid(void) {
    int c0, r0, c1, r1, bottom = grid_bottom(), fh = c_font_height(C_FONT_NORMAL);
    int vr[260], vy[261], nvr = 0, vc[COLS + 1], vx[COLS + 2], nvc = 0, r, c, y, x;
    int x0, y0, x1, y1, one_merge;
    fix_scroll();
    update_looks();
    sel_rect(&c0, &r0, &c1, &r1);
    {
        int k = merge_at(c0, r0);
        one_merge = k >= 0 && merges[k].c0 == c0 && merges[k].r0 == r0 && merges[k].c1 == c1 && merges[k].r1 == r1;
    }
    for (r = first_row(), y = CELLS_Y; r < ROWS && y < bottom && nvr < 259; y += RH(r), r = next_row(r)) { vr[nvr] = r; vy[nvr++] = y; }
    vy[nvr] = y;
    for (c = first_col(), x = HEAD_W; c < COLS && x < win.w; x += colw[c], c = next_col(c)) { vc[nvc] = c; vx[nvc++] = x; }
    vx[nvc] = x;

    c_fill(&win, 0, GY, win.w, bottom - GY, sheet_color());
    c_clip(&win, HEAD_W, CELLS_Y, win.w - HEAD_W, bottom - CELLS_Y);

    /* fill colours */
    for (int a = 0; a < nvr; a++)
        for (int b = 0; b < nvc; b++) {
            int i = vr[a] * COLS + vc[b];
            CColor f;
            if (merge_at(vc[b], vr[a]) >= 0) continue;
            if ((f = cell_fill(i))) c_fill(&win, vx[b], vy[a], colw[vc[b]], RH(vr[a]), f);
            draw_bar(i, vx[b], vy[a], colw[vc[b]], RH(vr[a]));
        }
    /* the selected range */
    if ((c0 != c1 || r0 != r1) && !one_merge && range_rect(c0, r0, c1, r1, &x0, &y0, &x1, &y1))
        c_fill(&win, x0, y0, x1 - x0, y1 - y0, accent_alpha(36));
    /* lines */
    for (int a = 0; a < nvr; a++) c_fill(&win, HEAD_W, vy[a] + RH(vr[a]) - 1, win.w, 1, c_theme.line);
    for (int b = 0; b < nvc; b++) c_fill(&win, vx[b] + colw[vc[b]] - 1, CELLS_Y, 1, bottom - CELLS_Y, c_theme.line);
    /* joined cells: one area each, without the lines inside */
    for (int k = 0; k < nmerges; k++) {
        Merge *m = &merges[k];
        int i = m->r0 * COLS + m->c0;
        CColor f;
        if (!range_rect(m->c0, m->r0, m->c1, m->r1, &x0, &y0, &x1, &y1)) continue;
        f = cell_fill(i);
        c_fill(&win, x0, y0, x1 - x0 - 1, y1 - y0 - 1, f ? f : sheet_color());
        draw_bar(i, x0, y0, x1 - x0, y1 - y0);
        if ((c0 != c1 || r0 != r1) && !one_merge && m->c0 <= c1 && m->c1 >= c0 && m->r0 <= r1 && m->r1 >= r0)
            c_fill(&win, x0, y0, x1 - x0 - 1, y1 - y0 - 1, accent_alpha(36));
    }
    /* frozen rows and columns: a stronger line where the scrolling part begins */
    if (freeze_rows) c_fill(&win, HEAD_W, scroll_top_y() - 1, win.w, 2, c_theme.text_dim & 0x90FFFFFF);
    if (freeze_cols) c_fill(&win, scroll_left_x() - 1, CELLS_Y, 2, bottom - CELLS_Y, c_theme.text_dim & 0x90FFFFFF);

    /* contents */
    for (int a = 0; a < nvr; a++)
        for (int b = 0; b < nvc; b++) {
            int i = vr[a] * COLS + vc[b];
            if (!cell[i] || (editing && vc[b] == cc && vr[a] == cr) || merge_at(vc[b], vr[a]) >= 0) continue;
            draw_cell_content(i, vc[b], vr[a], vx[b], vy[a], colw[vc[b]], RH(vr[a]), 0);
            c_clip(&win, HEAD_W, CELLS_Y, win.w - HEAD_W, bottom - CELLS_Y);
        }
    for (int k = 0; k < nmerges; k++) {
        Merge *m = &merges[k];
        int i = m->r0 * COLS + m->c0;
        if (!cell[i] || (editing && m->c0 == cc && m->r0 == cr)) continue;
        if (!range_rect(m->c0, m->r0, m->c1, m->r1, &x0, &y0, &x1, &y1)) continue;
        draw_cell_content(i, m->c0, m->r0, x0, y0, x1 - x0, y1 - y0, 1);
        c_clip(&win, HEAD_W, CELLS_Y, win.w - HEAD_W, bottom - CELLS_Y);
    }

    if (editing) draw_formula_refs();

    /* frame around the selection and the active cell */
    if ((c0 != c1 || r0 != r1) && !one_merge && range_rect(c0, r0, c1, r1, &x0, &y0, &x1, &y1))
        c_round_outline(&win, x0 - 1, y0 - 1, x1 - x0 + 1, y1 - y0 + 1, 2, c_theme.accent);
    {
        int k = merge_at(cc, cr), ac1 = k >= 0 ? merges[k].c1 : cc, ar1 = k >= 0 ? merges[k].r1 : cr;
        if (range_rect(cc, cr, ac1, ar1, &x0, &y0, &x1, &y1)) {
            int w = x1 - x0, h = y1 - y0;
            if (editing) {
                /* the cell being typed in grows with its text */
                int cx;
                w = max(w, c_text_width(ebuf, C_FONT_NORMAL) + 16);
                c_fill(&win, x0 - 1, y0 - 1, w + 1, h + 1, c_theme.dark ? C_RGB(30, 33, 41) : C_RGB(255, 255, 255));
                c_clip(&win, x0, max(y0, CELLS_Y), w - 1, h);
                draw_edit_text(x0 + 6, y0 + (h - fh) / 2, C_FONT_NORMAL, 1, &cx);
                if ((c_millis() / 530) % 2 == 0) c_fill(&win, cx, y0 + (h - fh) / 2 - 1, 2, fh + 2, c_theme.accent);
                c_clip(&win, HEAD_W, CELLS_Y, win.w - HEAD_W, bottom - CELLS_Y);
            }
            c_round_outline(&win, x0 - 2, y0 - 2, w + 3, h + 3, 3, c_theme.accent);
            c_round_outline(&win, x0 - 1, y0 - 1, w + 1, h + 1, 2, c_theme.accent);
        }
    }
    if (drag == 4) {                            /* the area being filled */
        int last = fh_down ? fh_r1 : fh_c1;
        if (fh_to > last) {
            int ex0 = fh_down ? fh_c0 : fh_c1 + 1, ey0 = fh_down ? fh_r1 + 1 : fh_r0;
            int ex1 = fh_down ? fh_c1 : fh_to, ey1 = fh_down ? fh_to : fh_r1;
            if (range_rect(ex0, ey0, ex1, ey1, &x0, &y0, &x1, &y1)) {
                c_fill(&win, x0, y0, x1 - x0, y1 - y0, accent_alpha(22));
                c_round_outline(&win, x0 - 1, y0 - 1, x1 - x0 + 1, y1 - y0 + 1, 2, accent_alpha(160));
            }
        }
    }
    {
        int hx, hy;
        if (handle_pos(&hx, &hy)) {
            c_fill(&win, hx - 4, hy - 4, 9, 9, c_theme.dark ? C_RGB(30, 33, 41) : C_RGB(255, 255, 255));
            c_fill(&win, hx - 3, hy - 3, 7, 7, c_theme.accent);
        }
    }
    draw_charts();
    c_clip(&win, 0, 0, 0, 0);
    if (drag == 4 && fh_to > (fh_down ? fh_r1 : fh_c1)) {      /* what the last cell will get */
        char out[MAXTEXT];
        int L = fh_down ? fh_c0 : fh_r0, k = fh_to - (fh_down ? fh_r0 : fh_c0), lx, ly, w;
        fill_text(L, k, out);
        if (!out[0]) strcpy(out, "(empty)");
        else {
            /* a date shows as a date */
            int from = fh_down ? (fh_r0 + (k % (fh_r1 - fh_r0 + 1))) * COLS + L : L * COLS + fh_c0 + k % (fh_c1 - fh_c0 + 1);
            double v;
            int p;
            if (S_FMT(style[from]) == F_DATE && out[0] != '=' && parse_number(out, &v, &p)) format_number(v, F_DATE, out);
        }
        w = c_text_width(out, of.font_small) + 16;
        lx = min(ui.mx + 14, win.w - w - 6);
        ly = min(ui.my + 14, grid_bottom() - 30);
        c_round_rect(&win, lx, ly, w, 24, 6, c_theme.dark ? C_RGB(60, 64, 76) : C_RGB(40, 44, 52));
        c_text(&win, lx + 8, ly + (24 - c_font_height(of.font_small)) / 2, out, of.font_small, C_RGB(255, 255, 255));
    }

    /* column letters */
    c_fill(&win, 0, GY, win.w, HEAD_H, header_color());
    for (int b = 0; b < nvc; b++) {
        char t[2] = {(char)('A' + vc[b]), 0};
        int on = vc[b] >= c0 && vc[b] <= c1, w = colw[vc[b]];
        if (on) c_fill(&win, vx[b], GY, w, HEAD_H, accent_alpha(40));
        c_fill(&win, vx[b] + w - 1, GY + 5, 1, HEAD_H - 10, c_theme.line);
        c_text(&win, vx[b] + (w - c_text_width(t, C_FONT_BOLD)) / 2, GY + (HEAD_H - fh) / 2, t,
               on ? C_FONT_BOLD : C_FONT_NORMAL, on ? c_theme.accent : c_theme.text_dim);
    }
    c_fill(&win, 0, CELLS_Y - 1, win.w, 1, c_theme.line);

    /* row numbers */
    c_clip(&win, 0, CELLS_Y, HEAD_W, bottom - CELLS_Y);
    c_fill(&win, 0, CELLS_Y, HEAD_W, bottom - CELLS_Y, header_color());
    for (int a = 0; a < nvr; a++) {
        char t[8];
        int on = vr[a] >= r0 && vr[a] <= r1, h = RH(vr[a]);
        sprintf(t, "%d", vr[a] + 1);
        if (on) c_fill(&win, 0, vy[a], HEAD_W, h, accent_alpha(40));
        c_fill(&win, 6, vy[a] + h - 1, HEAD_W - 12, 1, c_theme.line);
        c_text(&win, (HEAD_W - c_text_width(t, C_FONT_NORMAL)) / 2, vy[a] + (h - fh) / 2, t,
               on ? C_FONT_BOLD : C_FONT_NORMAL, on ? c_theme.accent : c_theme.text_dim);
    }
    if (freeze_rows) c_fill(&win, 0, scroll_top_y() - 1, HEAD_W, 2, c_theme.text_dim & 0x90FFFFFF);
    c_clip(&win, 0, 0, 0, 0);
    c_fill(&win, HEAD_W - 1, GY, 1, bottom - GY, c_theme.line);
    /* the corner: click = select all */
    c_fill(&win, 0, GY, HEAD_W - 1, HEAD_H - 1, header_color());
    {
        int s = 8, xx = HEAD_W - 8 - s, yy = GY + HEAD_H - 6 - s;
        for (int k = 0; k < s; k++) c_fill(&win, xx + s - 1 - k, yy + k, k + 1, 1, c_theme.text_dim & 0x80FFFFFF);
    }
}

static void draw_formula_bar(void) {
    int y = TOP + (FBAR_H - FIELD_H) / 2, fx = 128, fw = win.w - fx - 12, fh = c_font_height(C_FONT_NORMAL);
    int c0, r0, c1, r1;
    char name[24], a[8], b[8];
    CColor field = !c_theme.dark && !c_theme.glass ? C_RGB(255, 255, 255) : c_theme.surface;
    sel_rect(&c0, &r0, &c1, &r1);
    cell_name(c0, r0, a);
    cell_name(c1, r1, b);
    if (c0 == c1 && r0 == r1) cell_name(cc, cr, name);
    else sprintf(name, "%s:%s", a, b);

    /* name box */
    c_round_rect(&win, 12, y, 84, FIELD_H, 7, field);
    c_round_outline(&win, 12, y, 84, FIELD_H, 7, c_theme.line);
    c_text(&win, 12 + (84 - c_text_width(name, C_FONT_BOLD)) / 2, y + (FIELD_H - fh) / 2, name, C_FONT_BOLD, c_theme.text);
    c_text(&win, 106, y + (FIELD_H - fh) / 2, "fx", C_FONT_BOLD, c_theme.text_dim);

    /* the field */
    c_round_rect(&win, fx, y, fw, FIELD_H, 7, field);
    c_round_outline(&win, fx, y, fw, FIELD_H, 7, editing ? c_theme.accent : c_theme.line);
    c_clip(&win, fx + 4, y, fw - 8, FIELD_H);
    if (editing) {
        int cx;
        draw_edit_text(fx + 10, y + (FIELD_H - fh) / 2, C_FONT_NORMAL, 1, &cx);
        if ((c_millis() / 530) % 2 == 0) c_fill(&win, cx, y + 5, 2, FIELD_H - 10, c_theme.accent);
    } else {
        char t[MAXTEXT];
        edit_source(cr * COLS + cc, t);
        if (t[0]) c_text(&win, fx + 10, y + (FIELD_H - fh) / 2, t, C_FONT_NORMAL, c_theme.text);
    }
    c_clip(&win, 0, 0, 0, 0);
    c_fill(&win, 0, GY - 1, win.w, 1, c_theme.line);
}

/* ------------------------------------------------------------------------ */
/* Office layout (sdk/lib/office.c): tabs, ribbon, popups, status bar        */
/* ------------------------------------------------------------------------ */
#define APP_GREEN C_RGB(24, 160, 90)            /* the File button: CountBird's own colour */

/* own symbols for the ribbon (drawn by app_icon) */
enum { I_SUM = C_OFFICE_ICON_APP, I_SORT_UP, I_SORT_DOWN, I_FIND, I_INSERT, I_INS_ROW, I_INS_COL,
       I_DEL_ROW, I_DEL_COL, I_FUNC, I_SHOW_FORMULAS, I_FILL_DOWN, I_FILL_RIGHT, I_PERCENT, I_CURRENCY,
       I_THOUSANDS, I_FIXED, I_EXPORT, I_HELP, I_DOLLAR, I_RULES, I_TO_EUR, I_TO_USD, I_RATE,
       I_CHART_BAR, I_CHART_LINE, I_CHART_PIE, I_WRAP, I_MERGE, I_FREEZE, I_SHEET };

/* popups */
enum { P_FILE = 1, P_FORMAT, P_FILL, P_INK, P_INSERT, P_DELETE, P_SORT, P_FUNC, P_SHEET, P_FREEZE };

static int icon_font_big, icon_font_small, icon_font_sort;
static char open_after[256];            /* a recent file to open once the question is answered */

static void icon_text(CWindow *w, const char *t, int x, int y, int size, CColor c) {
    int f = size >= 22 ? icon_font_big : icon_font_small;
    c_text(w, x + (size - c_text_width(t, f)) / 2, y + (size - c_font_height(f)) / 2, t, f, c);
}

static void arrow_down(CWindow *w, int x, int y, int len, CColor c) {     /* a small arrow pointing down */
    c_fill(w, x, y, 2, len - 3, c);
    for (int k = 0; k < 4; k++) c_fill(w, x - 3 + k, y + len - 6 + k, 8 - 2 * k, 1, c);
}

static void mini_table(CWindow *w, int x, int y, int s, CColor c, int mark_row, int mark_col) {
    int cw = s / 3, rh = s / 3;
    if (mark_row >= 0) c_fill(w, x, y + mark_row * rh, s, rh, (c & 0xFFFFFF) | 0x60000000u);
    if (mark_col >= 0) c_fill(w, x + mark_col * cw, y, cw, s, (c & 0xFFFFFF) | 0x60000000u);
    c_round_outline(w, x, y, s, s, 2, c);
    for (int k = 1; k < 3; k++) { c_fill(w, x + k * cw, y, 1, s, c); c_fill(w, x, y + k * rh, s, 1, c); }
}

static void app_icon(CWindow *w, int icon, int x, int y, int s, CColor c) {
    int m = s / 6;
    switch (icon) {
    case I_SUM: icon_text(w, "\xCE\xA3", x, y, s, c); break;                  /* sigma */
    case I_FUNC: icon_text(w, "fx", x, y, s, c); break;
    case I_SHOW_FORMULAS: icon_text(w, "=", x, y, s, c); c_round_outline(w, x + m, y + m, s - 2 * m, s - 2 * m, 3, c); break;
    case I_PERCENT: icon_text(w, "%", x, y, s, c); break;
    case I_CURRENCY: icon_text(w, "\xE2\x82\xAC", x, y, s, c); break;
    case I_DOLLAR: icon_text(w, "$", x, y, s, c); break;
    case I_TO_EUR: icon_text(w, "\xE2\x82\xAC", x, y, s, c); break;          /* to euros */
    case I_TO_USD: icon_text(w, "$", x, y, s, c); break;
    case I_RATE: icon_text(w, "%", x, y, s, c); c_round_outline(w, x + m, y + m, s - 2 * m, s - 2 * m, 3, c); break;
    case I_RULES: {                                     /* three bars in three colours */
        int bh = (s - 6) / 3;
        c_round_rect(w, x + 3, y + 3, s - 6, bh - 1, 2, C_RGB(52, 199, 89));
        c_round_rect(w, x + 3, y + 3 + bh, (s - 6) * 2 / 3, bh - 1, 2, C_RGB(255, 204, 0));
        c_round_rect(w, x + 3, y + 3 + 2 * bh, (s - 6) / 3, bh - 1, 2, C_RGB(255, 59, 48));
        break;
    }
    case I_THOUSANDS: icon_text(w, "000", x, y, s, c); break;
    case I_FIXED: icon_text(w, ".00", x, y, s, c); break;
    case I_HELP: icon_text(w, "?", x, y, s, c); c_round_outline(w, x + m, y + m, s - 2 * m, s - 2 * m, (s - 2 * m) / 2, c); break;
    case I_SORT_UP: case I_SORT_DOWN: {
        int f = s >= 22 ? icon_font_sort : of.font_tiny, half = s / 2;
        c_text(w, x + 1, y, icon == I_SORT_UP ? "A" : "Z", f, c);
        c_text(w, x + 1, y + half, icon == I_SORT_UP ? "Z" : "A", f, c);
        arrow_down(w, x + s * 2 / 3, y + 2, s - 3, c);
        break;
    }
    case I_FIND: {
        int r = s * 2 / 5;
        c_round_outline(w, x + 2, y + 2, r * 2, r * 2, r, c);
        c_round_outline(w, x + 3, y + 3, r * 2 - 2, r * 2 - 2, r - 1, c);
        for (int k = 0; k < s / 3; k++) c_fill(w, x + 2 * r + k - 1, y + 2 * r + k - 1, 3, 2, c);
        break;
    }
    case I_INSERT: mini_table(w, x + 2, y + 2, s - 4, c, 1, -1); break;
    case I_INS_ROW: case I_DEL_ROW: mini_table(w, x + 2, y + 2, s - 4, c, 1, -1); break;
    case I_INS_COL: case I_DEL_COL: mini_table(w, x + 2, y + 2, s - 4, c, -1, 1); break;
    case I_FILL_DOWN: c_round_outline(w, x + 3, y + 2, s - 6, s - 4, 2, c); arrow_down(w, x + s / 2 - 1, y + 4, s - 8, c); break;
    case I_FILL_RIGHT: {
        int ay = y + s / 2 - 1;
        c_round_outline(w, x + 2, y + 3, s - 4, s - 6, 2, c);
        c_fill(w, x + 4, ay, s - 11, 2, c);
        for (int k = 0; k < 4; k++) c_fill(w, x + s - 10 + k, ay - 3 + k, 1, 8 - 2 * k, c);
        break;
    }
    case I_CHART_BAR: {
        int bw = (s - 6) / 3;
        c_fill(w, x + 3, y + s - 3, s - 6, 1, c);
        c_round_rect(w, x + 4, y + s * 5 / 9, bw - 2, s * 4 / 9 - 3, 1, chart_colors[0]);
        c_round_rect(w, x + 4 + bw, y + s / 4, bw - 2, s * 3 / 4 - 3, 1, chart_colors[1]);
        c_round_rect(w, x + 4 + 2 * bw, y + s * 2 / 5, bw - 2, s * 3 / 5 - 3, 1, chart_colors[2]);
        break;
    }
    case I_CHART_LINE: {
        int x0 = x + 3, y0 = y + s - 5, x1 = x + s / 3, y1 = y + s / 2, x2 = x + s * 2 / 3, y2 = y + s * 2 / 3, x3 = x + s - 3, y3 = y + 4;
        c_fill(w, x + 3, y + s - 3, s - 6, 1, c);
        c_line(w, x0, y0, x1, y1, chart_colors[1]); c_line(w, x0, y0 - 1, x1, y1 - 1, chart_colors[1]);
        c_line(w, x1, y1, x2, y2, chart_colors[1]); c_line(w, x1, y1 - 1, x2, y2 - 1, chart_colors[1]);
        c_line(w, x2, y2, x3, y3, chart_colors[1]); c_line(w, x2, y2 - 1, x3, y3 - 1, chart_colors[1]);
        break;
    }
    case I_CHART_PIE: {
        int r = s / 2 - 2;
        c_circle(w, x + s / 2, y + s / 2, r, chart_colors[1]);
        for (int dy = -r; dy <= 0; dy++) {           /* a quarter in another colour */
            int hw = (int)sqrt((double)r * r - (double)dy * dy);
            c_fill(w, x + s / 2, y + s / 2 + dy, hw, 1, chart_colors[2]);
        }
        break;
    }
    case I_WRAP: {
        c_fill(w, x + 3, y + 5, s - 6, 2, c);
        c_fill(w, x + 3, y + s / 2, s - 10, 2, c);
        c_fill(w, x + s - 7, y + s / 2, 2, s / 4, c);
        c_fill(w, x + s / 2, y + s / 2 + s / 4 - 1, s / 2 - 5, 2, c);
        for (int k = 0; k < 4; k++) c_fill(w, x + s / 2 - 4 + k, y + s / 2 + s / 4 - k, 1, 2 * k + 1, c);
        c_fill(w, x + 3, y + s - 5, s / 3, 2, c);
        break;
    }
    case I_MERGE: {
        c_round_outline(w, x + 2, y + 4, s - 4, s - 8, 2, c);
        c_fill(w, x + 5, y + s / 2, s - 10, 1, c);
        for (int k = 0; k < 3; k++) { c_fill(w, x + 5 + k, y + s / 2 - k, 1, 2 * k + 1, c); c_fill(w, x + s - 6 - k, y + s / 2 - k, 1, 2 * k + 1, c); }
        break;
    }
    case I_FREEZE: mini_table(w, x + 2, y + 2, s - 4, c, 0, 0); break;
    case I_SHEET: {
        c_round_outline(w, x + 3, y + 2, s - 6, s - 4, 2, c);
        c_fill(w, x + 3, y + s - 8, s - 6, 1, c);
        c_round_rect(w, x + 5, y + s - 7, (s - 10) / 2, 4, 1, APP_GREEN);
        break;
    }
    case I_EXPORT: {
        c_round_outline(w, x + 4, y + 2, s - 8, s - 4, 2, c);
        icon_text(w, "csv", x, y + 1, s, c);
        break;
    }
    }
    /* insert and delete: a plus or a minus in the corner */
    if (icon == I_INS_ROW || icon == I_INS_COL || icon == I_DEL_ROW || icon == I_DEL_COL || icon == I_INSERT) {
        int px = x + s - 9, py = y + s - 9;
        c_round_rect(w, px - 2, py - 2, 11, 11, 5, icon == I_DEL_ROW || icon == I_DEL_COL ? C_RGB(222, 58, 48) : APP_GREEN);
        c_fill(w, px, py + 3, 7, 1, C_RGB(255, 255, 255));
        if (icon != I_DEL_ROW && icon != I_DEL_COL) c_fill(w, px + 3, py, 1, 7, C_RGB(255, 255, 255));
    }
}

#define BTN(x, y, w, h, label, ic, st) c_office_button(&of, x, y, w, h, label, ic, st)
#define R1 C_OFFICE_ROW1
#define R2 C_OFFICE_ROW2
#define BIG C_OFFICE_BIG_H
#define SMALL C_OFFICE_SMALL_H

static unsigned cur_style(void) { return style[cr * COLS + cc]; }

static void set_color(int fill_not_ink, CColor c) {
    unsigned k = color_index(c);
    if (fill_not_ink) set_style(0xFF00, k << 8);
    else set_style(0xFF0000, k << 16);
}

static CColor shown_color(unsigned k) { return k ? colors[k] : C_OFFICE_COLOR_NONE; }

/* a function from the ribbon: into the formula being typed, or a new formula */
static void insert_function(const char *name) {
    char t[24];
    of.popup = 0;
    if (start_screen) start_screen = 0;
    int empty = !strcmp(name, "TODAY") || !strcmp(name, "PI");       /* nothing goes in the brackets */
    snprintf(t, sizeof(t), "%s(%s", name, empty ? ")" : "");
    if (editing && ebuf[0] == '=') edit_insert(t);
    else { char f[32]; snprintf(f, sizeof(f), "=%s", t); start_edit(f, 0); }
    say(empty ? "Press Enter" : "Click or drag over cells, then type ) and press Enter");
}

static void draw_tabs(void) {
    static const char *const names[] = {"Home", "Insert", "Formulas", "Data"};
    if (c_office_tabs(&of, names, 4, &tab)) { load_recent(); c_office_popup_open(&of, P_FILE, 12, 36); }
    if (c_office_quick(&of, C_OFFICE_ICON_SAVE, 0)) command(CMD_SAVE);
    if (c_office_quick(&of, C_OFFICE_ICON_REDO, hist_pos < hist_n ? 0 : -1)) command(CMD_REDO);
    if (c_office_quick(&of, C_OFFICE_ICON_UNDO, hist_pos > 0 ? 0 : -1)) command(CMD_UNDO);
}

static void ribbon_home(void) {
    static const char *const fmt_names[] = {"General", "Number", "Percent", "Thousands", "Euro", "Dollar", "Date", "General"};
    unsigned s = cur_style();
    int x = C_OFFICE_LEFT, x0, f = S_FMT(s), a = S_ALIGN(s);
    /* Clipboard */
    x0 = x;
    if (BTN(x, R1, 54, BIG, "Paste", C_OFFICE_ICON_PASTE, clip ? 0 : -1)) command(CMD_PASTE);
    if (BTN(x + 58, R1, 74, SMALL, "Cut", C_OFFICE_ICON_CUT, 0)) command(CMD_CUT);
    if (BTN(x + 58, R2, 74, SMALL, "Copy", C_OFFICE_ICON_COPY, 0)) command(CMD_COPY);
    x = c_office_group(&of, x0, x + 132, "Clipboard");
    /* Font */
    x0 = x;
    if (BTN(x, R1, 30, SMALL, 0, C_OFFICE_ICON_BOLD, S_BOLD(s))) command(CMD_BOLD);
    if (BTN(x + 32, R1, 30, SMALL, 0, C_OFFICE_ICON_UNDERLINE, S_UNDER(s))) command(CMD_UNDERLINE);
    if (BTN(x + 64, R1, 30, SMALL, 0, C_OFFICE_ICON_STRIKE, S_STRIKE(s))) command(CMD_STRIKE);
    if (c_office_color_button(&of, x, R2, 46, 0, C_OFFICE_ICON_FILL, shown_color(S_FILL(s)))) c_office_popup_open(&of, P_FILL, x, R2 + SMALL + 2);
    if (c_office_color_button(&of, x + 48, R2, 46, 0, C_OFFICE_ICON_TEXTCOLOR, S_INK(s) ? colors[S_INK(s)] : C_OFFICE_COLOR_AUTO))
        c_office_popup_open(&of, P_INK, x + 48, R2 + SMALL + 2);
    x = c_office_group(&of, x0, x + 94, "Font");
    /* Alignment */
    x0 = x;
    if (BTN(x, R1, 28, SMALL, 0, C_OFFICE_ICON_LEFT, a == A_LEFT)) command(CMD_ALIGN_LEFT);
    if (BTN(x + 30, R1, 28, SMALL, 0, C_OFFICE_ICON_CENTER, a == A_CENTER)) command(CMD_ALIGN_CENTER);
    if (BTN(x + 60, R1, 28, SMALL, 0, C_OFFICE_ICON_RIGHT, a == A_RIGHT)) command(CMD_ALIGN_RIGHT);
    if (BTN(x, R2, 43, SMALL, 0, I_WRAP, S_WRAP(s))) command(CMD_WRAP);
    if (BTN(x + 45, R2, 43, SMALL, 0, I_MERGE, merge_at(cc, cr) >= 0)) command(CMD_MERGE);
    x = c_office_group(&of, x0, x + 88, "Alignment");
    /* Number */
    x0 = x;
    if (c_office_dropdown(&of, x, R1, 156, SMALL, fmt_names[f])) c_office_popup_open(&of, P_FORMAT, x, R1 + SMALL + 2);
    if (BTN(x, R2, 28, SMALL, 0, I_CURRENCY, f == F_CURRENCY)) command(f == F_CURRENCY ? CMD_FMT_GENERAL : CMD_FMT_CURRENCY);
    if (BTN(x + 30, R2, 28, SMALL, 0, I_DOLLAR, f == F_DOLLAR)) command(f == F_DOLLAR ? CMD_FMT_GENERAL : CMD_FMT_DOLLAR);
    if (BTN(x + 60, R2, 28, SMALL, 0, I_PERCENT, f == F_PERCENT)) command(f == F_PERCENT ? CMD_FMT_GENERAL : CMD_FMT_PERCENT);
    if (BTN(x + 90, R2, 32, SMALL, 0, I_THOUSANDS, f == F_THOUSANDS)) command(f == F_THOUSANDS ? CMD_FMT_GENERAL : CMD_FMT_THOUSANDS);
    if (BTN(x + 124, R2, 32, SMALL, 0, I_FIXED, f == F_FIXED)) command(f == F_FIXED ? CMD_FMT_GENERAL : CMD_FMT_FIXED);
    x = c_office_group(&of, x0, x + 156, "Number");
    x0 = x;
    if (BTN(x, R1, 70, BIG, "Rules", I_RULES, 0)) command(CMD_RULES);
    x = c_office_group(&of, x0, x + 70, "Rules");
    /* Cells */
    x0 = x;
    if (BTN(x, R1, 90, SMALL, "Insert", I_INSERT, 0)) c_office_popup_open(&of, P_INSERT, x, R1 + SMALL + 2);
    if (BTN(x, R2, 90, SMALL, "Delete", C_OFFICE_ICON_DELETE, 0)) c_office_popup_open(&of, P_DELETE, x, R2 + SMALL + 2);
    x = c_office_group(&of, x0, x + 90, "Cells");
    /* Editing */
    x0 = x;
    if (BTN(x, R1, 66, BIG, "AutoSum", I_SUM, 0)) command(CMD_AUTOSUM);
    if (BTN(x + 70, R1, 86, SMALL, "Sort", I_SORT_UP, 0)) c_office_popup_open(&of, P_SORT, x + 70, R1 + SMALL + 2);
    if (BTN(x + 70, R2, 86, SMALL, "Find", I_FIND, 0)) command(CMD_FIND);
    c_office_group(&of, x0, x + 156, "Editing");
}

static void ribbon_insert(void) {
    int x = C_OFFICE_LEFT, x0;
    x0 = x;
    if (BTN(x, R1, 74, BIG, "Row", I_INS_ROW, 0)) command(CMD_INS_ROW);
    if (BTN(x + 76, R1, 74, BIG, "Column", I_INS_COL, 0)) command(CMD_INS_COL);
    x = c_office_group(&of, x0, x + 150, "Insert");
    x0 = x;
    if (BTN(x, R1, 74, BIG, "Row", I_DEL_ROW, 0)) command(CMD_DEL_ROW);
    if (BTN(x + 76, R1, 74, BIG, "Column", I_DEL_COL, 0)) command(CMD_DEL_COL);
    x = c_office_group(&of, x0, x + 150, "Delete");
    x0 = x;
    if (BTN(x, R1, 74, BIG, "Function", I_FUNC, 0)) c_office_popup_open(&of, P_FUNC, x, R1 + BIG + 2);
    if (BTN(x + 76, R1, 74, BIG, "AutoSum", I_SUM, 0)) command(CMD_AUTOSUM);
    x = c_office_group(&of, x0, x + 150, "Formula");
    x0 = x;
    if (BTN(x, R1, 54, BIG, "Bars", I_CHART_BAR, 0)) command(CMD_CHART_BAR);
    if (BTN(x + 56, R1, 54, BIG, "Lines", I_CHART_LINE, 0)) command(CMD_CHART_LINE);
    if (BTN(x + 112, R1, 54, BIG, "Pie", I_CHART_PIE, 0)) command(CMD_CHART_PIE);
    x = c_office_group(&of, x0, x + 166, "Chart");
    x0 = x;
    if (BTN(x, R1, 70, BIG, "Sheet", I_SHEET, 0)) command(CMD_SHEET_ADD);
    if (BTN(x + 72, R1, 70, BIG, "Merge", I_MERGE, merge_at(cc, cr) >= 0)) command(CMD_MERGE);
    c_office_group(&of, x0, x + 142, "Add");
}

static void ribbon_formulas(void) {
    int x = C_OFFICE_LEFT, x0;
    x0 = x;
    if (BTN(x, R1, 66, BIG, "AutoSum", I_SUM, 0)) command(CMD_AUTOSUM);
    if (BTN(x + 68, R1, 74, BIG, "Function", I_FUNC, 0)) c_office_popup_open(&of, P_FUNC, x + 68, R1 + BIG + 2);
    if (BTN(x + 146, R1, 84, SMALL, "Average", 0, 0)) insert_function("AVERAGE");
    if (BTN(x + 146, R2, 84, SMALL, "Count", 0, 0)) insert_function("COUNT");
    if (BTN(x + 232, R1, 60, SMALL, "Min", 0, 0)) insert_function("MIN");
    if (BTN(x + 232, R2, 60, SMALL, "Max", 0, 0)) insert_function("MAX");
    if (BTN(x + 294, R1, 60, SMALL, "If", 0, 0)) insert_function("IF");
    if (BTN(x + 294, R2, 60, SMALL, "Round", 0, 0)) insert_function("ROUND");
    x = c_office_group(&of, x0, x + 354, "Functions");
    x0 = x;
    if (BTN(x, R1, 84, SMALL, "Look Up", 0, 0)) insert_function("VLOOKUP");
    if (BTN(x, R2, 84, SMALL, "Count If", 0, 0)) insert_function("COUNTIF");
    if (BTN(x + 86, R1, 76, SMALL, "Sum If", 0, 0)) insert_function("SUMIF");
    if (BTN(x + 86, R2, 76, SMALL, "Today", 0, 0)) insert_function("TODAY");
    x = c_office_group(&of, x0, x + 162, "Lists and Dates");
    x0 = x;
    if (BTN(x, R1, 104, SMALL, "To Euro", I_TO_EUR, 0)) insert_function("TOEUR");
    if (BTN(x, R2, 104, SMALL, "To Dollar", I_TO_USD, 0)) insert_function("TOUSD");
    {
        char rt[40];
        snprintf(rt, sizeof(rt), "1 $ = %.4g \xE2\x82\xAC", usd_eur);
        if (BTN(x + 106, R1, 112, BIG, rt, I_RATE, 0)) command(CMD_RATE);
    }
    x = c_office_group(&of, x0, x + 218, "Currency");
    x0 = x;
    if (BTN(x, R1, 86, BIG, "Show Formulas", I_SHOW_FORMULAS, show_formulas)) command(CMD_SHOW_FORMULAS);
    x = c_office_group(&of, x0, x + 86, "View");
    x0 = x;
    if (BTN(x, R1, 66, BIG, "Help", I_HELP, 0)) command(CMD_HELP);
    c_office_group(&of, x0, x + 66, "Help");
}

static void ribbon_data(void) {
    int x = C_OFFICE_LEFT, x0;
    x0 = x;
    if (BTN(x, R1, 62, BIG, "A to Z", I_SORT_UP, 0)) command(CMD_SORT_UP);
    if (BTN(x + 64, R1, 62, BIG, "Z to A", I_SORT_DOWN, 0)) command(CMD_SORT_DOWN);
    x = c_office_group(&of, x0, x + 126, "Sort");
    x0 = x;
    if (BTN(x, R1, 62, BIG, "Find", I_FIND, 0)) command(CMD_FIND);
    x = c_office_group(&of, x0, x + 62, "Find");
    x0 = x;
    if (BTN(x, R1, 104, SMALL, "Fill Down", I_FILL_DOWN, 0)) command(CMD_FILL_DOWN);
    if (BTN(x, R2, 104, SMALL, "Fill Right", I_FILL_RIGHT, 0)) command(CMD_FILL_RIGHT);
    if (BTN(x + 106, R1, 92, SMALL, "Clear", C_OFFICE_ICON_DELETE, 0)) command(CMD_CLEAR);
    if (BTN(x + 106, R2, 92, SMALL, "Formats", C_OFFICE_ICON_DELETE, 0)) command(CMD_CLEAR_FORMATS);
    x = c_office_group(&of, x0, x + 198, "Clear and Fill");
    x0 = x;
    if (BTN(x, R1, 74, BIG, "Freeze", I_FREEZE, freeze_rows || freeze_cols)) c_office_popup_open(&of, P_FREEZE, x, R1 + BIG + 2);
    x = c_office_group(&of, x0, x + 74, "View");
    x0 = x;
    if (BTN(x, R1, 74, BIG, "Export CSV", I_EXPORT, 0)) command(CMD_EXPORT);
    c_office_group(&of, x0, x + 74, "Share");
}

static void draw_popup(void) {
    switch (c_office_popup(&of, &ui)) {
    case P_FILE: {
        int h = 34, i = 0, rows = 8 + nrecent + (nrecent ? 1 : 0);
        c_office_popup_frame(&of, nrecent ? 320 : 240, rows * h + 12);
        if (c_office_menu_item(&of, i++, h, "New", "Ctrl+N", 0)) command(CMD_NEW);
        if (c_office_menu_item(&of, i++, h, "Open...", "Ctrl+O", 0)) command(CMD_OPEN);
        for (int r = 0; r < nrecent; r++) {
            char folder[160];
            const char *b = c_path_name(recent[r]);
            snprintf(folder, sizeof(folder), "%.*s", (int)(b - recent[r] > 1 ? b - recent[r] - 1 : 1), recent[r]);
            if (c_office_menu_item(&of, i++, h, b, folder, 0)) {
                of.popup = 0;
                snprintf(open_after, sizeof(open_after), "%s", recent[r]);
                if (modified) ask_first(4);
                else load(open_after);
            }
        }
        if (nrecent) { c_office_menu_line(&of, i, h); }
        if (c_office_menu_item(&of, i++, h, "Save", "Ctrl+S", 0)) command(CMD_SAVE);
        if (c_office_menu_item(&of, i++, h, "Save As...", "Ctrl+Shift+S", 0)) command(CMD_SAVE_AS);
        if (c_office_menu_item(&of, i++, h, "Export as CSV...", "", 0)) command(CMD_EXPORT);
        c_office_menu_line(&of, i, h);
        if (c_office_menu_item(&of, i++, h, "Show Formulas", "", show_formulas)) command(CMD_SHOW_FORMULAS);
        if (c_office_menu_item(&of, i++, h, "Functions and Keys", "F1", 0)) command(CMD_HELP);
        c_office_menu_line(&of, i, h);
        if (c_office_menu_item(&of, i++, h, "Quit", "", 0)) command(CMD_QUIT);
        break;
    }
    case P_FORMAT: {
        static const char *const names[] = {"General", "Number  1234.50", "Percent  12.5%", "Thousands  1,234.50",
                                            "Euro  1,234.50 \xE2\x82\xAC", "Dollar  $1,234.50", "Date  24.12.2026"};
        int h = 32, f = S_FMT(cur_style());
        c_office_popup_frame(&of, 240, 7 * h + 12);
        for (int k = 0; k < 7; k++) if (c_office_menu_item(&of, k, h, names[k], 0, f == k)) command(CMD_FMT_GENERAL + k);
        break;
    }
    case P_FILL: case P_INK: {
        int chosen = 0, kind = of.popup, x, y;
        CColor c = 0;
        c_office_popup_frame(&of, 258, 190);
        x = of.popup_x + 14; y = of.popup_y + 10;
        if (BTN(x - 6, y, 236, 26, kind == P_FILL ? "No Fill" : "Automatic", 0, 0)) { c = C_OFFICE_COLOR_NONE; chosen = 1; }
        c_office_palette(&of, x, y + 34, 0, 0, 0, 0, &chosen, &c);
        if (chosen) { c_office_popup_close(&of); set_color(kind == P_FILL, c); }
        break;
    }
    case P_INSERT: {
        int h = 32;
        c_office_popup_frame(&of, 220, 2 * h + 12);
        if (c_office_menu_item(&of, 0, h, "Row Above", 0, 0)) command(CMD_INS_ROW);
        if (c_office_menu_item(&of, 1, h, "Column Left", 0, 0)) command(CMD_INS_COL);
        break;
    }
    case P_DELETE: {
        int h = 32;
        c_office_popup_frame(&of, 220, 2 * h + 12);
        if (c_office_menu_item(&of, 0, h, "This Row", 0, 0)) command(CMD_DEL_ROW);
        if (c_office_menu_item(&of, 1, h, "This Column", 0, 0)) command(CMD_DEL_COL);
        break;
    }
    case P_SORT: {
        int h = 32;
        c_office_popup_frame(&of, 220, 2 * h + 12);
        if (c_office_menu_item(&of, 0, h, "Sort A to Z", 0, 0)) command(CMD_SORT_UP);
        if (c_office_menu_item(&of, 1, h, "Sort Z to A", 0, 0)) command(CMD_SORT_DOWN);
        break;
    }
    case P_FREEZE: {
        int h = 32;
        c_office_popup_frame(&of, 260, 4 * h + 12);
        if (c_office_menu_item(&of, 0, h, "Top Row", 0, freeze_rows == 1 && !freeze_cols)) command(CMD_FREEZE_TOP);
        if (c_office_menu_item(&of, 1, h, "First Column", 0, freeze_cols == 1 && !freeze_rows)) command(CMD_FREEZE_FIRST_COL);
        if (c_office_menu_item(&of, 2, h, "Above and Left of the Cell", 0, 0)) command(CMD_FREEZE_HERE);
        if (c_office_menu_item(&of, 3, h, "Unfreeze", 0, 0)) command(CMD_UNFREEZE);
        break;
    }
    case P_SHEET: {
        int h = 32;
        c_office_popup_frame(&of, 220, 5 * h + 12);
        if (c_office_menu_item(&of, 0, h, "Rename...", 0, 0)) command(CMD_SHEET_RENAME);
        if (c_office_menu_item(&of, 1, h, "Delete...", 0, 0)) command(CMD_SHEET_DELETE);
        if (c_office_menu_item(&of, 2, h, "New Sheet", 0, 0)) command(CMD_SHEET_ADD);
        if (c_office_menu_item(&of, 3, h, "Move Left", 0, 0)) command(CMD_SHEET_LEFT);
        if (c_office_menu_item(&of, 4, h, "Move Right", 0, 0)) command(CMD_SHEET_RIGHT);
        break;
    }
    case P_FUNC: {
        int h = 28, n = (int)(sizeof(fn_names) / sizeof(fn_names[0])), rows = (n + 1) / 2, cw = 300;
        c_office_popup_frame(&of, 2 * cw + 12, rows * h + 12);
        for (int k = 0; k < n; k++) {
            int ix = of.popup_x + 6 + (k / rows) * cw, iy = of.popup_y + 6 + (k % rows) * h;
            int hov = c_ui_hover(&ui, ix, iy, cw, h);
            if (hov) c_round_rect(&win, ix + 2, iy + 1, cw - 4, h - 2, 6, accent_alpha(40));
            c_text(&win, ix + 12, iy + (h - c_font_height(of.font_small_bold)) / 2, fn_names[k], of.font_small_bold, c_theme.text);
            c_text(&win, ix + 104, iy + (h - c_font_height(of.font_small)) / 2, fn_hints[k], of.font_small, c_theme.text_dim);
            if (hov && ui.clicked) { c_office_popup_close(&of); insert_function(fn_names[k]); ui.clicked = 0; }
        }
        break;
    }
    }
    c_office_popup_end(&of, &ui);
}

/* the list under the cell; its rows (for clicks) */
static int sug_x, sug_y, sug_w;
#define SUG_ROW 26
static void draw_suggestions(void) {
    int x, y, w = 300, h, fh = c_font_height(C_FONT_NORMAL);
    update_suggestions();
    if (!sug_n || col_x(cc) < 0 || row_y(cr) < 0) { sug_n = 0; return; }
    h = sug_n * SUG_ROW + 30;
    x = min(col_x(cc), win.w - w - 8);
    y = row_y(cr) + RH(cr) + 3;
    if (y + h > grid_bottom() - 4) y = max(GY, row_y(cr) - h - 3);
    sug_x = x; sug_y = y + 4; sug_w = w;
    c_round_rect(&win, x - 1, y + 3, w + 2, h + 2, 10, C_RGBA(0, 0, 0, 40));
    c_round_rect(&win, x, y, w, h, 9, c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(252, 252, 254));
    c_round_outline(&win, x, y, w, h, 9, c_theme.line);
    for (int k = 0; k < sug_n; k++) {
        int ry = y + 4 + k * SUG_ROW, on = k == sug_sel;
        CColor tc = on ? C_RGB(255, 255, 255) : c_theme.text;
        if (on) c_round_rect(&win, x + 4, ry, w - 8, SUG_ROW, 6, c_theme.accent);
        c_text(&win, x + 14, ry + (SUG_ROW - fh) / 2, fn_names[sug_idx[k]], C_FONT_BOLD, tc);
        c_text(&win, x + 110, ry + (SUG_ROW - c_font_height(of.font_small)) / 2, fn_hints[sug_idx[k]], of.font_small,
               on ? C_RGB(255, 255, 255) : c_theme.text_dim);
    }
    c_text(&win, x + 14, y + h - 22, "Tab or Enter: use it     Esc: no thanks", of.font_tiny, c_theme.text_dim);
}

/* the status bar: the sheets on the left (click = show, double click = rename,
   right click = menu, + = new sheet), sums of the selection on the right */
static unsigned long long tab_click_at;
static int tab_click_k = -1;

static void draw_status(void) {
    int c0, r0, c1, r1, y = win.h - STATUS_H, x = 8, fs = of.font_small, fb = of.font_small_bold;
    int ty = y + (STATUS_H - c_font_height(fs)) / 2;
    char middle[200] = "";
    CUi *in = (of.popup || dialog || cmenu.open) ? &dead : &ui;
    sel_rect(&c0, &r0, &c1, &r1);
    c_fill(&win, 0, y, win.w, STATUS_H, c_theme.background);
    c_fill(&win, 0, y, win.w, 1, c_theme.line);
    for (int k = 0; k < nsheets; k++) {
        int on = k == cur, w = c_text_width(sheets[k]->name, on ? fb : fs) + 26;
        int hover = c_ui_hover(in, x, y + 1, w, STATUS_H - 1);
        if (on) {
            c_fill(&win, x, y, w, STATUS_H - 3, c_theme.dark ? C_RGB(30, 33, 41) : C_RGB(255, 255, 255));
            c_fill(&win, x + 6, y + STATUS_H - 5, w - 12, 2, APP_GREEN);
        } else if (hover) c_round_rect(&win, x + 2, y + 3, w - 4, STATUS_H - 7, 5, accent_alpha(24));
        c_text(&win, x + 13, ty, sheets[k]->name, on ? fb : fs, on ? c_theme.text : c_theme.text_dim);
        if (in->clicked && hover && c_ui_hover(in, in->press_x, in->press_y, 1, 1) && in->press_x >= x && in->press_x < x + w &&
            in->press_y >= y) {
            unsigned long long now = c_millis();
            if (editing) commit_edit();
            if (tab_click_k == k && now - tab_click_at < 500) { show_sheet(k); command(CMD_SHEET_RENAME); tab_click_k = -1; }
            else { show_sheet(k); tab_click_k = k; tab_click_at = now; }
            in->clicked = 0;
        }
        if (in->right_clicked && in->right_x >= x && in->right_x < x + w && in->right_y >= y) {
            if (editing) commit_edit();
            show_sheet(k);
            c_office_popup_open(&of, P_SHEET, x, y - 5 * 32 - 16);
            in->right_clicked = 0;
        }
        x += w + 2;
    }
    {   /* + : a new sheet */
        int hover = c_ui_hover(in, x + 2, y + 3, 26, STATUS_H - 6);
        if (hover) c_round_rect(&win, x + 2, y + 3, 26, STATUS_H - 6, 5, accent_alpha(30));
        c_fill(&win, x + 10, y + STATUS_H / 2, 11, 2, c_theme.text_dim);
        c_fill(&win, x + 14, y + STATUS_H / 2 - 4, 2, 10, c_theme.text_dim);
        if (in->clicked && hover && in->press_x >= x + 2 && in->press_x < x + 28 && in->press_y >= y) {
            if (editing) commit_edit();
            add_sheet();
            in->clicked = 0;
        }
        x += 40;
    }
    if (editing) snprintf(middle, sizeof(middle), "Enter: done     Esc: cancel     click a cell to use it");
    else if (c0 != c1 || r0 != r1) {
        double s = 0;
        int n = 0;
        char a[48], b[48];
        for (int r = r0; r <= r1; r++)
            for (int c = c0; c <= c1; c++)
                if (kind[r * COLS + c] == V_NUM) { s += val[r * COLS + c]; n++; }
        if (n) {
            format_number(s, F_GENERAL, a);
            format_number(s / n, F_GENERAL, b);
            snprintf(middle, sizeof(middle), "Sum: %s     Average: %s     Count: %d", a, b, n);
        } else snprintf(middle, sizeof(middle), "%d x %d cells", c1 - c0 + 1, r1 - r0 + 1);
    }
    {
        int rx = win.w - 16;
        if (show_formulas) { rx -= c_text_width("Formulas shown", fs); c_text(&win, rx, ty, "Formulas shown", fs, c_theme.text_dim); rx -= 24; }
        if (middle[0]) { rx -= c_text_width(middle, fs); if (rx > x) c_text(&win, rx, ty, middle, fs, c_theme.text_dim); rx -= 24; }
        if (c_millis() < message_until && message[0]) {
            int mw = c_text_width(message, fb);
            if (x + mw < rx) c_text(&win, x + 8, ty, message, fb, c_theme.accent);
        }
    }
}

/* --- Start screen: templates ------------------------------------------------ */
typedef struct { const char *ref, *text; unsigned st; } TCell;
#define END {0, 0, 0}
#define B 8                                     /* bold */
#define CUR F_CURRENCY
static const TCell t_budget[] = {
    {"A1", "Monthly Budget", B}, {"A3", "Income", B | (1u << 8)}, {"B3", "Amount", B | (1u << 8)},
    {"A4", "Salary", 0}, {"B4", "2400", CUR}, {"A5", "Other", 0}, {"B5", "150", CUR},
    {"A6", "Total income", B}, {"B6", "=SUM(B4:B5)", B | CUR},
    {"A8", "Expenses", B | (1u << 8)}, {"B8", "Amount", B | (1u << 8)},
    {"A9", "Rent", 0}, {"B9", "850", CUR}, {"A10", "Food", 0}, {"B10", "320", CUR}, {"A11", "Transport", 0}, {"B11", "90", CUR},
    {"A12", "Phone", 0}, {"B12", "25", CUR}, {"A13", "Fun", 0}, {"B13", "120", CUR},
    {"A14", "Total expenses", B}, {"B14", "=SUM(B9:B13)", B | CUR},
    {"A16", "Left over", B}, {"B16", "=B6-B14", B | CUR}, END};
static const TCell t_shopping[] = {
    {"A1", "Item", B | (1u << 8)}, {"B1", "Qty", B | (1u << 8) | (A_RIGHT << 4)}, {"C1", "Price", B | (1u << 8) | (A_RIGHT << 4)},
    {"D1", "Total", B | (1u << 8) | (A_RIGHT << 4)},
    {"A2", "Apples", 0}, {"B2", "6", 0}, {"C2", "0.4", CUR}, {"D2", "=B2*C2", CUR},
    {"A3", "Bread", 0}, {"B3", "1", 0}, {"C3", "2.5", CUR}, {"D3", "=B3*C3", CUR},
    {"A4", "Milk", 0}, {"B4", "2", 0}, {"C4", "1.1", CUR}, {"D4", "=B4*C4", CUR},
    {"A5", "Coffee", 0}, {"B5", "1", 0}, {"C5", "6.9", CUR}, {"D5", "=B5*C5", CUR},
    {"A6", "Pasta", 0}, {"B6", "3", 0}, {"C6", "1.3", CUR}, {"D6", "=B6*C6", CUR},
    {"A8", "Sum", B}, {"D8", "=SUM(D2:D6)", B | CUR}, END};
static const TCell t_grades[] = {
    {"A1", "Subject", B | (1u << 8)}, {"B1", "Test 1", B | (1u << 8) | (A_RIGHT << 4)}, {"C1", "Test 2", B | (1u << 8) | (A_RIGHT << 4)},
    {"D1", "Test 3", B | (1u << 8) | (A_RIGHT << 4)}, {"E1", "Average", B | (1u << 8) | (A_RIGHT << 4)},
    {"A2", "Maths", 0}, {"B2", "78", 0}, {"C2", "85", 0}, {"D2", "91", 0}, {"E2", "=AVERAGE(B2:D2)", F_FIXED},
    {"A3", "English", 0}, {"B3", "88", 0}, {"C3", "72", 0}, {"D3", "80", 0}, {"E3", "=AVERAGE(B3:D3)", F_FIXED},
    {"A4", "Biology", 0}, {"B4", "95", 0}, {"C4", "89", 0}, {"D4", "93", 0}, {"E4", "=AVERAGE(B4:D4)", F_FIXED},
    {"A5", "History", 0}, {"B5", "67", 0}, {"C5", "74", 0}, {"D5", "81", 0}, {"E5", "=AVERAGE(B5:D5)", F_FIXED},
    {"A7", "Overall", B}, {"E7", "=AVERAGE(E2:E5)", B | F_FIXED}, END};
#undef B
#undef CUR
#undef END
static const TCell *const templates[] = {0, t_budget, t_shopping, t_grades};
static const char *const template_names[] = {"Blank Sheet", "Monthly Budget", "Shopping List", "Grade Book"};
#define NTEMPLATES 4
static uint32_t *start_pics[NTEMPLATES];

/* fill the sheet with a template (colour 1 = the light green of the headings) */
static void use_template(int k) {
    clear_sheet();
    path[0] = 0;
    color_index(C_RGB(214, 240, 222));
    if (templates[k]) {
        for (const TCell *t = templates[k]; t->ref; t++) {
            int c, r;
            if (parse_ref(t->ref, &c, &r, 0, 0) > 0) raw_set(r * COLS + c, t->text, t->st);
        }
        colw[0] = 150;
    }
    need_recalc = 1;
    modified = 0;
}

/* small pictures of the templates (drawn once, like a little sheet) */
static void start_pictures(void) {
    int S = win.scale, TW = C_OFFICE_TILE_W, TH = C_OFFICE_TILE_H;
    for (int k = 0; k < NTEMPLATES; k++) {
        CWindow p;
        int rh = 15, hw = 18;
        if (start_pics[k]) continue;
        if (!(start_pics[k] = malloc((size_t)TW * S * TH * S * 4))) return;
        memset(&p, 0, sizeof(p));
        p.pixels = start_pics[k];
        p.w = TW; p.h = TH; p.scale = S; p.pw = TW * S; p.ph = TH * S;
        p.cx1 = p.pw; p.cy1 = p.ph;
        memset(p.pixels, 0xFF, (size_t)p.pw * p.ph * 4);
        use_template(k);
        recalc();
        c_fill(&p, 0, 0, TW, TH, C_RGB(255, 255, 255));
        c_fill(&p, 0, 0, TW, rh, C_RGB(244, 245, 248));
        c_fill(&p, 0, 0, hw, TH, C_RGB(244, 245, 248));
        for (int r = 0; r * rh < TH; r++) {
            for (int c = 0, x = hw; x < TW; x += colw[c] / 2, c++) {
                int i = r * COLS + c, how, red;
                char tx[MAXTEXT];
                if (r > 0 && S_FILL(style[(r - 1) * COLS + c])) c_fill(&p, x, r * rh, colw[c] / 2, rh, colors[S_FILL(style[(r - 1) * COLS + c])]);
                c_fill(&p, x + colw[c] / 2 - 1, 0, 1, TH, C_RGB(226, 228, 234));
                if (r == 0 || !cell[i - COLS]) continue;
                shown_text(i - COLS, tx, &how, &red);
                c_clip(&p, x + 2, r * rh, colw[c] / 2 - 4, rh);
                c_text(&p, x + 3, r * rh + (rh - c_font_height(of.font_tiny)) / 2, tx,
                       S_BOLD(style[i - COLS]) ? of.font_small_bold : of.font_tiny, C_RGB(40, 44, 52));
                c_clip(&p, 0, 0, 0, 0);
            }
            c_fill(&p, 0, (r + 1) * rh - 1, TW, 1, C_RGB(226, 228, 234));
        }
        c_fill(&p, hw - 1, 0, 1, TH, C_RGB(210, 212, 220));
    }
    use_template(0);
}

static void draw_start(void) {
    const char *rec[C_OFFICE_RECENT];
    COfficeStart st;
    int r;
    start_pictures();
    for (int i = 0; i < nrecent; i++) rec[i] = recent[i];
    memset(&st, 0, sizeof(st));
    st.app_name = "CountBird";
    st.subtitle = "Choose a template for your new sheet";
    st.names = template_names;
    st.pictures = start_pics;
    st.count = NTEMPLATES;
    st.recent = rec;
    st.recent_count = nrecent;
    r = c_office_start(&of, &st);
    if (r == C_OFFICE_START_OPEN) open_file_dialog(D_OPEN);
    else if (r >= C_OFFICE_START_RECENT) { char f[256]; snprintf(f, sizeof(f), "%s", recent[r - C_OFFICE_START_RECENT]); load(f); }
    else if (r >= 0) { use_template(r); start_screen = 0; update_title(); }
}

/* ------------------------------------------------------------------------ */
static void dialog_box(int w, int h, int *x, int *y) {
    *x = (win.w - w) / 2;
    *y = TOP + 30;
    if (*y + h > win.h - 20) *y = max(10, (win.h - h) / 2);
    /* (filling the whole window at once would replace it, not darken it) */
    c_fill(&win, 0, 0, win.w, 1, C_RGBA(0, 0, 0, 60));
    c_fill(&win, 0, 1, win.w, win.h - 1, C_RGBA(0, 0, 0, 60));
    c_round_rect(&win, *x - 1, *y + 3, w + 2, h + 2, 17, C_RGBA(0, 0, 0, 40));
    c_round_rect(&win, *x, *y, w, h, 16, c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(250, 250, 252));
    c_round_outline(&win, *x, *y, w, h, 16, c_theme.line);
}

static void after_confirmed(void) {
    int then = after_confirm;
    dialog = 0;
    after_confirm = 0;
    if (then == 1) quit();
    if (then == 2) new_sheet();
    if (then == 3) open_file_dialog(D_OPEN);
    if (then == 4) load(open_after);
}

static void draw_rules_dialog(void) {
    static const struct { const char *name; unsigned bit; } extras[] = {
        {"Bold", LOOK_BOLD}, {"Strikethrough", LOOK_STRIKE}, {"Colour the letters", LOOK_LETTERS}, {"Whole row", LOOK_ROW}};
    enum { W = 700, H = 590, SHOWN = 5 };
    int x, y, ask, ok = 0, n = 0, chosen = 0, changed = 0, scale;
    CColor c = 0;
    char *before;
    dialog_box(W, H, &x, &y);
    c_text(&win, x + 22, y + 20, rule_edit < 0 ? "New Colour Rule" : "Change Colour Rule", C_FONT_BOLD, c_theme.text);
    c_text(&win, x + W - 222, y + 20, "Cells", C_FONT_NORMAL, c_theme.text_dim);
    c_textfield(&win, &ui, 7, x + W - 172, y + 12, 150, rule_cells, sizeof(rule_cells), "B2:B20");

    /* what kind of rule: the page, then the rule */
    for (int k = 0; k < CATS; k++)
        if (BTN(x + 22 + k * 110, y + 52, 106, SMALL, rule_cats[k], 0, rule_cat == k) && rule_cat != k) {
            rule_cat = k;
            for (rule_op = 0; rule_kinds[rule_op].cat != k; rule_op++) {}
            changed = 1;
        }
    c_fill(&win, x + 22, y + 84, W - 44, 1, c_theme.line);
    for (int k = 0; k < RULE_KINDS; k++) {
        if (rule_kinds[k].cat != rule_cat) continue;
        if (BTN(x + 22 + n % 4 * 165, y + 92 + n / 4 * 30, 161, SMALL, rule_kinds[k].name, 0, rule_op == k)) { rule_op = k; changed = 1; }
        n++;
    }
    if (changed) { ui.focus = 3; ui.clicked = 0; }              /* straight on with typing */

    /* what it needs to know */
    ask = rule_kinds[rule_op].ask;
    scale = rule_kinds[rule_op].cat == CAT_SCALE;
    if (ask == ASK_NOTHING) c_text(&win, x + 22, y + 166, rule_kinds[rule_op].hint, C_FONT_NORMAL, c_theme.text_dim);
    else {
        int fw = ask == ASK_TEXT || ask == ASK_FORMULA ? 400 : 160;
        ok |= c_textfield(&win, &ui, 3, x + 22, y + 160, fw, rule_a, sizeof(rule_a), rule_kinds[rule_op].hint);
        if (ask == ASK_TWO) {
            c_text(&win, x + 196, y + 166, "and", C_FONT_NORMAL, c_theme.text);
            ok |= c_textfield(&win, &ui, 4, x + 236, y + 160, 160, rule_b, sizeof(rule_b), "e.g. 5000");
        }
        if (ask == ASK_COUNT) c_text(&win, x + 196, y + 166, rule_cat == CAT_DATE ? "days" : "numbers", C_FONT_NORMAL, c_theme.text);
    }

    /* how it looks then */
    if (rule_op != RULE_SCALE_UP && rule_op != RULE_SCALE_DOWN) {
        c_office_palette(&of, x + 22, y + 206, 0, 0, 0, 0, &chosen, &c);
        if (chosen) rule_color = c | 0xFF000000u;
    } else c_text(&win, x + 22, y + 206, "This scale has its own colours.", of.font_small, c_theme.text_dim);
    for (int k = 0; k < 4 && rule_op != RULE_BARS; k++) {
        if (extras[k].bit == LOOK_ROW && scale) continue;
        if (BTN(x + 300 + k % 2 * 152, y + 206 + k / 2 * 30, 148, SMALL, extras[k].name, 0, (rule_look & extras[k].bit) != 0)) rule_look ^= extras[k].bit;
    }
    {   /* a cell to try it on (a scale: low, middle, high) */
        static const char *const samples[] = {"10", "55", "100"};
        int cells = scale ? 3 : 1, cw = scale ? 60 : 180, fh = c_font_height(C_FONT_NORMAL);
        for (int k = 0; k < cells; k++) {
            int sx = x + 300 + k * cw, sy = y + 282, font = rule_look & LOOK_BOLD && rule_op != RULE_BARS ? C_FONT_BOLD : C_FONT_NORMAL, tw;
            const char *s = scale ? samples[k] : rule_cat == CAT_TEXT ? "Text" : rule_cat == CAT_DATE ? "24.12.2026" : "1,234.00";
            CColor col = scale && rule_op != RULE_BARS ? scale_color(rule_op, rule_color, k / 2.0) : rule_color, ink = c_theme.text;
            c_fill(&win, sx, sy, cw, ROW_H, sheet_color());
            if (rule_op == RULE_BARS) c_round_rect(&win, sx + 3, sy + 3, (cw - 7) * (k ? 45 * k + 10 : 10) / 100, ROW_H - 7, 3, (col & 0xFFFFFF) | 0x90000000u);
            else if (rule_look & LOOK_LETTERS) ink = col;
            else { c_fill(&win, sx, sy, cw, ROW_H, col); ink = ink_on(col); }
            c_round_outline(&win, sx, sy, cw + 1, ROW_H + 1, 0, c_theme.line);
            tw = c_text_width(s, font);
            c_text(&win, sx + cw - 8 - tw, sy + (ROW_H - fh) / 2, s, font, ink);
            if (rule_look & LOOK_STRIKE && rule_op != RULE_BARS) c_fill(&win, sx + cw - 8 - tw, sy + ROW_H / 2 + 1, tw, 1, ink);
        }
    }
    if (c_button(&win, &ui, x + W - 162, y + 320, 140, 32, rule_edit < 0 ? "Add Rule" : "Save Change", 1)) ok = 1;
    if (rule_edit >= 0 && c_button(&win, &ui, x + W - 272, y + 320, 100, 32, "Cancel", 0)) { rule_edit = -1; rule_a[0] = rule_b[0] = 0; }

    /* the rules there are */
    c_fill(&win, x + 22, y + 362, W - 44, 1, c_theme.line);
    c_text(&win, x + 22, y + 370, nrules ? "Rules in this sheet (the upper ones win)" : "No rules in this sheet yet", of.font_small_bold, c_theme.text);
    rule_top = max(0, min(nrules - SHOWN, rule_top - ui.wheel));
    before = extra_text(S, EXTRA_RULES);
    changed = 0;
    for (int k = rule_top, ly = y + 392; k < nrules && k < rule_top + SHOWN; k++, ly += 28) {
        char t[200];
        if (k == rule_edit) c_round_rect(&win, x + 16, ly, W - 32, 28, 6, c_office_tint(40));
        if (rules[k].op == RULE_SCALE_UP || rules[k].op == RULE_SCALE_DOWN)
            for (int j = 0; j < 3; j++) c_fill(&win, x + 22 + j * 6, ly + 5, 6, 18, scale_color(rules[k].op, 0, j / 2.0));
        else c_round_rect(&win, x + 22, ly + 5, 18, 18, 4, rules[k].fill);
        rule_text(&rules[k], t, sizeof(t));
        c_clip(&win, x + 50, ly, W - 50 - 196, 28);
        c_text(&win, x + 50, ly + (28 - c_font_height(C_FONT_NORMAL)) / 2, t, C_FONT_NORMAL, c_theme.text);
        c_clip(&win, 0, 0, 0, 0);
        if (changed) continue;                      /* (the list is another one now) */
        if (BTN(x + W - 190, ly + 1, 36, SMALL, "Up", 0, k ? 0 : -1)) {
            Rule u = rules[k];
            rules[k] = rules[k - 1];
            rules[k - 1] = u;
            changed = 1;
        } else if (BTN(x + W - 148, ly + 1, 48, SMALL, "Edit", 0, 0)) edit_rule(k);
        else if (BTN(x + W - 94, ly + 1, 72, SMALL, "Delete", 0, 0)) {
            memmove(&rules[k], &rules[k + 1], (nrules - k - 1) * sizeof(Rule));
            nrules--;
            changed = 1;
        }
    }
    if (changed) { rule_edit = -1; begin_group(); remember_extra(EXTRA_RULES, before); }
    else free(before);
    if (nrules > SHOWN) {
        char t[60];
        snprintf(t, sizeof(t), "%d to %d of %d - scroll for more", rule_top + 1, rule_top + SHOWN, nrules);
        c_text(&win, x + 22, y + H - 40, t, of.font_small, c_theme.text_dim);
    }
    if (c_button(&win, &ui, x + W - 122, y + H - 46, 100, 32, "Done", 0)) dialog = 0;
    if (ok) save_rule();
}

static void draw_dialog(void) {
    int x, y;
    if (dialog == D_CONFIRM) {
        char t[300];
        int r;
        snprintf(t, sizeof(t), "Save the changes to \"%s\"?", path[0] ? c_path_name(path) : "Untitled");
        r = c_office_ask(&of, t, "Otherwise they will be lost.", "Save", "Don't Save");
        if (r == 1) {
            if (path[0]) { if (save(path) == 0) after_confirmed(); }
            else { dialog = 0; open_file_dialog(D_SAVE); }        /* after_confirm stays: done after saving */
        } else if (r == 2) { modified = 0; after_confirmed(); }
        else if (r == 3) { dialog = 0; after_confirm = 0; }
        return;
    }
    if (dialog == D_SHEET_NAME) {
        int ok;
        dialog_box(400, 156, &x, &y);
        c_text(&win, x + 20, y + 18, "Rename Sheet", C_FONT_BOLD, c_theme.text);
        ok = c_textfield(&win, &ui, 6, x + 20, y + 50, 360, sheet_text, sizeof(sheet_text), "For example: January");
        if (c_button(&win, &ui, x + 400 - 120, y + 104, 100, 32, "Rename", 1)) ok = 1;
        if (c_button(&win, &ui, x + 20, y + 104, 100, 32, "Cancel", 0)) dialog = 0;
        if (ok) {
            char t[32];
            int a = 0, n;
            while (sheet_text[a] == ' ') a++;
            snprintf(t, sizeof(t), "%s", sheet_text + a);
            n = (int)strlen(t);
            while (n && t[n - 1] == ' ') t[--n] = 0;
            if (rename_sheet(cur, t)) dialog = 0;
        }
        return;
    }
    if (dialog == D_DEL_SHEET) {
        char t[120];
        int r;
        snprintf(t, sizeof(t), "Delete the sheet \"%s\"?", S->name);
        r = c_office_ask(&of, t, "This cannot be undone.", "Delete", "Cancel");
        if (r == 1) { dialog = 0; delete_sheet(cur); }
        else if (r == 2 || r == 3) dialog = 0;
        return;
    }
    if (dialog == D_FIND) {
        int ok;
        dialog_box(420, 150, &x, &y);
        c_text(&win, x + 20, y + 18, "Find", C_FONT_BOLD, c_theme.text);
        ok = c_textfield(&win, &ui, 2, x + 20, y + 48, 380, find_text, sizeof(find_text), "Text or number");
        if (c_button(&win, &ui, x + 420 - 120, y + 100, 100, 32, "Find Next", 1)) ok = 1;
        if (c_button(&win, &ui, x + 20, y + 100, 100, 32, "Done", 0)) dialog = 0;
        if (ok) find_next();
        return;
    }
    if (dialog == D_RATE) {
        int ok;
        dialog_box(460, 200, &x, &y);
        c_text(&win, x + 22, y + 18, "Exchange Rate", C_FONT_BOLD, c_theme.text);
        c_text(&win, x + 22, y + 46, "How many euros is 1 US dollar? CountBird has no internet,", of.font_small, c_theme.text_dim);
        c_text(&win, x + 22, y + 64, "so please type in today's rate. TOEUR and TOUSD use it.", of.font_small, c_theme.text_dim);
        c_text(&win, x + 22, y + 104, "1 $  =", C_FONT_BOLD, c_theme.text);
        ok = c_textfield(&win, &ui, 5, x + 84, y + 98, 140, rate_text, sizeof(rate_text), "0.86");
        c_text(&win, x + 234, y + 104, "\xE2\x82\xAC", C_FONT_BOLD, c_theme.text);
        if (c_button(&win, &ui, x + 460 - 122, y + 148, 100, 32, "Save", 1)) ok = 1;
        if (c_button(&win, &ui, x + 22, y + 148, 100, 32, "Cancel", 0)) dialog = 0;
        if (ok) {
            double v;
            int pct;
            if (parse_number(rate_text, &v, &pct) && !pct && v > 0 && v < 1e6) {
                char s[32];
                usd_eur = v;
                snprintf(s, sizeof(s), "%.10g", v);
                c_pref_set_text("usd_eur", s);
                need_recalc = 1;
                dialog = 0;
                say("Exchange rate saved");
            } else c_notify("Please type a number, for example 0.86");
        }
        return;
    }
    if (dialog == D_RULES) { draw_rules_dialog(); return; }
    if (dialog == D_HELP) {
        static const char *const lines[] = {
            "Typing", "Type in a cell, Enter = down, Tab = right, Esc = cancel, F2 = change the cell",
            "", "Shift+arrows choose a range, Ctrl+arrows jump to the end of the data",
            "Formulas", "Start with =   e.g.  =A1*2   =SUM(A1:A9)   =IF(B2>100, 1, 0)",
            "", "While typing a formula, click a cell (or drag) to put its name in",
            "", "+ - * / ^ %  and  = <> < > <= >=   $A$1 stays fixed when copied",
            "Functions", "SUM  AVERAGE  MIN  MAX  COUNT  COUNTA  PRODUCT  AND  OR  NOT  IF  ROUND  ABS  INT",
            "", "COUNTIF(B2:B9, \">100\")   SUMIF(A2:A9, \"Food\", B2:B9)   VLOOKUP(\"Rent\", A2:B9, 2, FALSE)",
            "Dates", "Type 24.12.2026.  TODAY()  DATE(y, m, d)  YEAR  MONTH  DAY  WEEKDAY  DAYS(end, start)",
            "Sheets", "+ at the bottom adds one.  Other sheets in a formula: =January!B10",
            "Money", "Type 12,50 \xE2\x82\xAC or $3.99.  TOEUR(x) dollars to euros, TOUSD(x) back (rate: Formulas tab)",
            "Keys", "Ctrl+Z undo, Ctrl+Y redo, Ctrl+C/X/V copy, cut (moves formulas along), paste",
            "", "Ctrl+D fill down, Ctrl+R fill right, Ctrl+B bold, Ctrl+U underline, Ctrl+F find",
            "Files", ".count keeps formulas, formats and colours; .csv opens in other spreadsheets too",
        };
        int w = min(win.w - 40, 800), h = 456, ly;
        dialog_box(w, h, &x, &y);
        c_text(&win, x + 24, y + 18, "CountBird - Functions and Keys", C_FONT_LARGE, c_theme.text);
        ly = y + 62;
        for (unsigned k = 0; k < sizeof(lines) / sizeof(lines[0]); k += 2) {
            if (lines[k][0]) { ly += 6; c_text(&win, x + 24, ly, lines[k], C_FONT_BOLD, c_theme.accent); }
            c_text(&win, x + 120, ly, lines[k + 1], C_FONT_NORMAL, c_theme.text);
            ly += 22;
        }
        if (c_button(&win, &ui, x + w - 120, y + h - 50, 100, 32, "Close", 1)) dialog = 0;
        return;
    }
}

static void draw(void) {
    static const char *const ctx_items[] = {"Cut", "Copy", "Paste", "Clear", "-", "Insert Row", "Delete Row",
                                            "Insert Column", "Delete Column", "-", "Sort A to Z", "Sort Z to A"};
    static const int ctx_cmd[] = {CMD_CUT, CMD_COPY, CMD_PASTE, CMD_CLEAR, 0, CMD_INS_ROW, CMD_DEL_ROW,
                                  CMD_INS_COL, CMD_DEL_COL, 0, CMD_SORT_UP, CMD_SORT_DOWN};
    int choice;
    if (need_recalc) recalc();
    c_menu_hide_input(&ui, &cmenu);
    dead = ui;
    dead.mx = dead.my = -10000;
    dead.clicked = dead.down = dead.key = dead.wheel = 0;
    c_office_input(&of, (of.popup || dialog) ? &dead : &ui);
    if (start_screen) {
        draw_start();
        c_office_input(&of, &ui);
        if (dialog) draw_dialog();
        return;
    }
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    draw_tabs();
    if (tab == 0) ribbon_home();
    else if (tab == 1) ribbon_insert();
    else if (tab == 2) ribbon_formulas();
    else ribbon_data();
    draw_formula_bar();
    draw_grid();
    draw_status();
    draw_suggestions();
    c_office_input(&of, &ui);
    if (of.popup) draw_popup();
    if (dialog) draw_dialog();
    choice = c_menu(&win, &ui, &cmenu, ctx_items, (int)(sizeof(ctx_items) / sizeof(ctx_items[0])));
    if (choice >= 0 && ctx_cmd[choice]) command(ctx_cmd[choice]);
    if (need_recalc) recalc();
}

/* ======================================================================== */
/* Mouse                                                                    */
/* ======================================================================== */
static int col_border_at(int x, int y) {
    if (y < GY || y >= CELLS_Y) return -1;
    for (int c = first_col(), xx = HEAD_W; c < COLS && xx < win.w; xx += colw[c], c = next_col(c))
        if (x >= xx + colw[c] - 5 && x <= xx + colw[c] + 4) return c;
    return -1;
}

static int x_in_formula(int mx) {
    int fx = 128 + 10, best = 0, n = (int)strlen(ebuf);
    char pre[MAXTEXT];
    for (int p = 0; p <= n; p = c_utf8_next(ebuf, -1, p)) {
        memcpy(pre, ebuf, p); pre[p] = 0;
        if (fx + c_text_width(pre, C_FONT_NORMAL) <= mx + 3) best = p;
        if (p == n) break;
    }
    return best;
}

static void mouse_down(int x, int y, int mods) {
    int c, r, b;
    unsigned long long now = c_millis();
    /* formula bar */
    if (y >= TOP && y < GY && x >= 128) {
        if (!editing) edit_cell(cr * COLS + cc);
        emode = 1;
        ecur = x_in_formula(x);
        pt_start = -1;
        return;
    }
    /* the fill handle */
    {
        int hx, hy;
        if (handle_pos(&hx, &hy) && x >= hx - 6 && x <= hx + 6 && y >= hy - 6 && y <= hy + 6) {
            sel_rect(&fh_c0, &fh_r0, &fh_c1, &fh_r1);
            fh_down = 1;
            fh_to = fh_r1;
            drag = 4;
            return;
        }
    }
    /* a chart: move it, or its corner: size */
    {
        int corner, k = chart_at(x, y, &corner);
        if (k >= 0 && !(editing && can_point())) {
            int bx, by;
            if (editing) commit_edit();
            chart_sel = k;
            chart_box(&charts[k], &bx, &by);
            drag_dx = x - bx; drag_dy = y - by;
            drag_x0 = x; drag_y0 = y;
            drag_w0c = charts[k].w; drag_h0c = charts[k].h;
            free(chart_before);
            chart_before = extra_text(S, -3);
            drag = corner ? 6 : 5;
            return;
        }
        if (y >= CELLS_Y) chart_sel = -1;
    }
    /* column border: change the width */
    if ((b = col_border_at(x, y)) >= 0) { drag = 3; drag_col = b; drag_x0 = x; drag_w0 = colw[b]; return; }
    /* corner, column letters, row numbers */
    if (y >= GY && y < CELLS_Y && x < HEAD_W) { if (editing) commit_edit(); cc = 0; cr = 0; ec = COLS - 1; er = ROWS - 1; return; }
    if (y >= GY && y < CELLS_Y && hit_cell(x, CELLS_Y, &c, &r)) {      /* a column letter: the whole column */
        if (editing) commit_edit();
        if (!(mods & MOD_SHIFT)) cc = c;
        ec = c; cr = 0; er = ROWS - 1;
        return;
    }
    if (x < HEAD_W && y >= CELLS_Y && y < grid_bottom()) {
        hit_cell(HEAD_W, y, &c, &r);
        if (editing) commit_edit();
        if (!(mods & MOD_SHIFT)) cr = r;
        cc = 0; ec = COLS - 1; er = r;
        return;
    }
    update_suggestions();
    if (editing && sug_n && x >= sug_x && x < sug_x + sug_w && y >= sug_y && y < sug_y + sug_n * SUG_ROW) {
        accept_suggestion((y - sug_y) / SUG_ROW);
        return;
    }
    if (!hit_cell(x, y, &c, &r)) return;
    if (editing && can_point()) {                 /* put the cell into the formula */
        pt_c = c; pt_r = r;
        point_at(c, r, c, r);
        drag = 2;
        return;
    }
    if (editing) commit_edit();
    if (now - last_click < 500 && c == last_click_c && r == last_click_r && !(mods & MOD_SHIFT)) {
        select_cell(c, r);
        edit_cell(cr * COLS + cc);
        last_click = 0;
        return;
    }
    last_click = now; last_click_c = c; last_click_r = r;
    if (mods & MOD_SHIFT) { ec = c; er = r; }
    else {
        int k = merge_at(c, r);
        cc = ec = c; cr = er = r;
        if (k >= 0) { cc = merges[k].c0; cr = merges[k].r0; ec = merges[k].c1; er = merges[k].r1; }
    }
    drag = 1;
}

static void mouse_move(int x, int y) {
    int c, r;
    if (drag == 3) {
        colw[drag_col] = max(MIN_COL_W, min(600, drag_w0 + x - drag_x0));
        layout_ver++;
        return;
    }
    if (!drag) return;
    if (drag == 5 && chart_sel >= 0) { anchor_chart(&charts[chart_sel], x - drag_dx, y - drag_dy); return; }
    if (drag == 6 && chart_sel >= 0) {
        charts[chart_sel].w = max(220, min(1600, drag_w0c + x - drag_x0));
        charts[chart_sel].h = max(150, min(1200, drag_h0c + y - drag_y0));
        return;
    }
    hit_cell_clamped(x, y, &c, &r);
    if (drag == 4) {                            /* down or to the right, whichever is further */
        int dr = r - fh_r1, dc = c - fh_c1;
        if (dr > 0 && dr >= dc) { fh_down = 1; fh_to = r; }
        else if (dc > 0) { fh_down = 0; fh_to = c; }
        else { fh_down = 1; fh_to = fh_r1; }
        scroll_to(c, r);
        return;
    }
    if (drag == 1) { ec = c; er = r; scroll_to(ec, er); }
    if (drag == 2) point_at(pt_c, pt_r, c, r);
}

static void run_file_dialog(void) {
    int which = pending_file;
    char out[256], suggest[256];
    pending_file = 0;
    if (which == D_OPEN) {
        if (c_open_dialog(&win, "Open", "count csv xlsx", out, sizeof(out))) load(out);
        return;
    }
    snprintf(suggest, sizeof(suggest), "%s", path[0] ? path : "Untitled.count");
    if (which == D_EXPORT) {
        char *dot = strrchr(suggest, '.');
        if (dot && dot > strrchr(suggest, '/')) *dot = 0;
        strcat(suggest, ".csv");
        if (c_save_dialog(&win, "Export as CSV (values only)", suggest, out, sizeof(out))) {
            if (write_csv(out, 1) == 0) say("Exported as CSV");
            else c_notify("Could not export");
        }
        return;
    }
    if (c_save_dialog(&win, "Save As", suggest, out, sizeof(out))) {
        if (save(out) == 0 && after_confirm) after_confirmed();
    } else after_confirm = 0;
}

/* what the picture depends on: buttons and dialogs act while drawing, so if
   this changes during draw() the picture is drawn once more right away */
static unsigned picture_state(void) {
    int v[] = {drag, fh_to, fh_down, dialog, of.popup, tab, start_screen, show_formulas, ncolors, nrules, rule_op, rule_cat, rule_edit, rule_top, (int)rule_look, (int)rule_color, (int)(usd_eur * 1e6), cc, cr, ec, er, top_row, left_col, hist_n, hist_pos, modified, editing, ecur,
               cmenu.open, (int)strlen(path), path[0] ? path[strlen(path) - 1] : 0, group_id, need_recalc,
               (int)(message_until & 0x7FFFFFFF), colw[cc], chart_sel, ncharts, nmerges, freeze_rows, freeze_cols, nsheets, cur,
               (int)layout_ver};
    unsigned h = 17;
    for (unsigned k = 0; k < sizeof(v) / sizeof(v[0]); k++) h = h * 31 + (unsigned)v[k];
    return h;
}

/* ======================================================================== */
int main(int argc, char **argv) {
    CEvent e;
    if (c_window_open(&win, 980, 640, "CountBird", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    c_office_init(&of, &win, &ui, APP_GREEN);
    of.app_icon = app_icon;
    icon_font_big = c_font("Inter-SemiBold", 22);
    icon_font_small = c_font("Inter-SemiBold", 14);
    icon_font_sort = c_font("Inter-SemiBold", 12);
    if (icon_font_big < 0) icon_font_big = C_FONT_LARGE;
    if (icon_font_small < 0) icon_font_small = C_FONT_BOLD;
    if (icon_font_sort < 0) icon_font_sort = C_FONT_NORMAL;
    clear_sheet();
    load_recent();
    {
        char s[32];
        if (c_pref_text("usd_eur", s, sizeof(s)) == 0 && strtod(s, 0) > 0) usd_eur = strtod(s, 0);
    }
    if (argc > 1 && argv[1][0]) {
        FILE *f = fopen(argv[1], "r");
        if (f) { fclose(f); load(argv[1]); }
        else snprintf(path, sizeof(path), "%s", argv[1]);       /* not there yet: Save makes it */
    } else start_screen = 1;                                     /* no file: choose a template first */
    update_title();
    draw();
    c_present(&win);
    for (;;) {
        int got = c_event(&e, editing || c_millis() < message_until ? 530 : -1), want_menu = 0;
        while (got) {
            int stop = 0;
            switch (e.type) {
            case EV_CLOSE:
                if (editing) commit_edit();
                if (!modified) return 0;
                dialog = D_CONFIRM;
                after_confirm = 1;
                break;
            case EV_RESIZE:
                c_window_resize(&win, e.x, e.y);
                break;
            case EV_MENU:
                command(e.x);
                break;
            case EV_KEY:
                if (start_screen && !dialog) {
                    if ((e.mods & MOD_CTRL) && tolower(e.key) == 'o') command(CMD_OPEN);
                    else if (e.key == K_ENTER || e.key == K_ESC) { use_template(0); start_screen = 0; }
                    else if (e.key == K_F1) dialog = D_HELP;
                    e.key = 0;
                } else if (of.popup && !dialog) {
                    if (e.key == K_ESC) of.popup = 0;
                    e.key = 0;
                } else if (dialog) {
                    if (e.key == K_ESC) { dialog = 0; after_confirm = 0; e.key = 0; }
                    else if (dialog == D_HELP && e.key == K_ENTER) { dialog = 0; e.key = 0; }
                    stop = 1;                   /* text fields take one key per picture */
                } else if (!cmenu.open) {
                    key(e.key, e.mods);
                    update_title();
                    e.key = 0;                  /* used up: a dialog opened by it must not get it too */
                }
                break;
            case EV_MOUSE_DOWN:
                if (!dialog && !cmenu.open && !of.popup && !start_screen) mouse_down(e.x, e.y, e.mods);
                /* clicks on the sheet are handled right away (so two quick ones are a double click);
                   buttons need a picture of their own */
                stop = dialog || cmenu.open || of.popup || start_screen || e.y < GY;
                break;
            case EV_MOUSE_MOVE:
                if (!dialog && !cmenu.open && !of.popup && !start_screen) mouse_move(e.x, e.y);
                break;
            case EV_MOUSE_UP:
                if (drag == 1 || drag == 2) drag = 0;
                if (drag == 3) { drag = 0; modified = 1; update_title(); }
                if (drag == 4) { drag = 0; fill_series(); update_title(); }
                if (drag == 5 || drag == 6) {
                    drag = 0;
                    begin_group();
                    if (chart_before) remember_extra(-3, chart_before);
                    chart_before = 0;
                    update_title();
                }
                stop = dialog || cmenu.open || of.popup || start_screen || ui.press_y < GY;
                break;
            case EV_RIGHT_CLICK:
                want_menu = 0;
                if (!dialog && !cmenu.open && !of.popup && !start_screen) {
                    int c, r, c0, r0, c1, r1;
                    sel_rect(&c0, &r0, &c1, &r1);
                    if (hit_cell(e.x, e.y, &c, &r)) {
                        if (editing) commit_edit();
                        if (c < c0 || c > c1 || r < r0 || r > r1) select_cell(c, r);
                        want_menu = 1;
                    }
                }
                stop = 1;
                break;
            case EV_WHEEL:
                if (!dialog && !of.popup && !start_screen) {
                    if (e.mods & MOD_SHIFT) left_col = max(freeze_cols, min(COLS - 1, left_col - e.wheel));
                    else top_row = max(freeze_rows, min(ROWS - 1, top_row - e.wheel * 3));
                }
                break;
            }
            c_ui_event(&ui, &e);
            if (e.type == EV_RIGHT_CLICK && want_menu) c_menu_open(&cmenu, &ui);
            if (stop) break;
            got = c_event(&e, 0);
        }
        {
            unsigned before = picture_state();
            draw();
            c_ui_end(&ui);
            if (picture_state() != before) { draw(); c_ui_end(&ui); }
        }
        c_present_changes(&win);        /* only what changed (showing the whole window is slow) */
        while (pending_file) {
            run_file_dialog();
            ui.clicked = 0;                 /* the click that opened the window must not count again */
            ui.down = 0;
            ui.key = 0;
            update_title();
            draw();
            c_ui_end(&ui);
            c_present_changes(&win);
        }
    }
}
