/* CountBird -- the formulas: "=SUM(A1:A4)*2", text, dates, other sheets, and how numbers are shown.
   Only the cells (countbird.h), no window: the tests on the Mac (tests/host/countbird_test.c) use it alone. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include "countbird.h"

const char *const err_name[] = {"", "#VALUE!", "#DIV/0!", "#REF!", "#NAME?", "#CIRC!", "#ERROR!", "#NUM!", "#N/A"};

Sheet *sheets[MAXSHEETS];
int nsheets, cur;                /* the sheet on screen */
Sheet *S;                        /* = sheets[cur] */
Sheet *D;                        /* the sheet whose cells are being looked at (formulas on other sheets) */
char **cell, **tres;
unsigned *style;
unsigned char *kind, *err, *state;
double *val;
int *colw;
short *rowh;
Rule *rules;
Merge *merges;
Chart *charts;
int need_recalc = 1;
unsigned layout_ver = 1;         /* goes up when cells, widths or the sheet change (row heights) */
double usd_eur = 0.86;           /* 1 US dollar in euros (set by the user: no internet) */

/* look at the cells of sheet s (for formulas that point to another sheet) */
void bind_data(Sheet *s) {
    D = s;
    cell = s->cell; tres = s->tres; style = s->style;
    kind = s->kind; err = s->err; state = s->state; val = s->val;
}

/* ======================================================================== */
/* Formulas                                                                 */
/* ======================================================================== */

/* "A1", "$B$12": returns the length (0 = no reference). A row outside the
   sheet gives *r = -1 (shown as #REF!). */
int parse_ref(const char *s, int *c, int *r, int *absc, int *absr) {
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
int ref_may_start(const char *text, const char *at) {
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
const char *cell_text(int i) {
    if (!cell[i]) return "";
    if (cell[i][0] == '=') return tres[i] ? tres[i] : "";
    return cell[i];
}

/* --- Other sheets: "January!B10", "'My money'!A1:A5" ----------------------------- */
Sheet *find_sheet(const char *name) {
    for (int k = 0; k < nsheets; k++) if (!strcasecmp(sheets[k]->name, name)) return sheets[k];
    return 0;
}

/* the sheet name in front of a reference, with its "!": returns the length (0 = none);
   *sh = the sheet (0 = there is no sheet with that name) */
int sheet_prefix(const char *s, Sheet **sh) {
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
int xref(const char *s, Sheet **sh, int *c, int *r, int *absc, int *absr) {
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
double date_serial(int y, int m, int d) {
    /* months past 12 or below 1 roll into the next or last year, like Excel's DATE; days past the month's
       end roll on too. Counted (c_days), not mktime: that one would use the time zone of wherever it runs */
    y += (m - 1) / 12; m = (m - 1) % 12 + 1;
    if (m < 1) { m += 12; y--; }
    return (double)(c_days(y, m, 1) + d - 1 + SERIAL_1970);
}

void serial_date(double s, int *y, int *m, int *d) {
    time_t t = ((time_t)floor(s) - SERIAL_1970) * 86400;
    struct tm *g = gmtime(&t);
    *y = g->tm_year + 1900; *m = g->tm_mon + 1; *d = g->tm_mday;
}

double today(void) {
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

/* SUM, AVERAGE, MIN, MAX, COUNT, PRODUCT, AND, OR (k: the place in the list in function) */
static double fn_aggregate(unsigned k) {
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

/* IF(condition, yes, no) */
static double fn_if(void) {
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

/* COUNTA: how many cells are not empty */
static double fn_counta(void) {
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

/* the functions with plain number arguments (ABS, ROUND, DATE ...) */
static double fn_scalar(const char *name) {
    double v[4] = {0, 0, 0, 0};
    int n = args_scalar(v, 4);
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

static double function(const char *name) {
    static const char *const aggs[] = {"SUM", "AVERAGE", "AVG", "MIN", "MAX", "COUNT", "PRODUCT", "AND", "OR"};
    for (unsigned k = 0; k < sizeof(aggs) / sizeof(aggs[0]); k++)
        if (!strcmp(name, aggs[k])) return fn_aggregate(k);
    if (!strcmp(name, "IF")) return fn_if();
    if (!strcmp(name, "COUNTIF")) return count_if(0);
    if (!strcmp(name, "SUMIF")) return count_if(1);
    if (!strcmp(name, "AVERAGEIF")) return count_if(2);
    if (!strcmp(name, "VLOOKUP")) return vlookup();
    if (!strcmp(name, "COUNTA")) return fn_counta();                   /* how many cells are not empty */
    return fn_scalar(name);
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
int parse_number(const char *t, double *v, int *percent) {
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

/* a formula ("=A1*2", "=IF(B2>0,\"yes\",\"no\")") worked out on the sheet bound now (bind_data), without a cell
   of its own: a number; *error E_... (0 = fine); *text (may be 0) = its text when the result is text.
   The parser's state is kept: it may be asked while a cell is being worked out. */
double formula_value(const char *f, int *error, const char **text) {
    const char *save_pp = pp, *save_tx = tx;
    int save_err = perr;
    double v = 0;
    pp = f[0] == '=' ? f + 1 : f;
    perr = 0;
    tx = 0;
    v = compare();
    skip();
    if (*pp && !perr) perr = E_SYNTAX;
    if (error) *error = perr;
    if (text) *text = tx;
    pp = save_pp; perr = save_err; tx = save_tx;
    return v;
}

/* everything worked out again, on all sheets (formulas may point from one to another) */
void recalc(void) {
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


void trim_zeros(char *s) {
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

void format_number(double v, int f, char *out) {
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

