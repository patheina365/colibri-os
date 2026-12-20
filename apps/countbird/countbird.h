/* CountBird -- what its parts share: the sheets and their cells (formula.c works them out;
   countbird.c shows and edits them). */
#pragma once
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
extern const char *const err_name[];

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

extern Sheet *sheets[MAXSHEETS];
extern int nsheets, cur;                /* the sheet on screen */
extern Sheet *S;                        /* = sheets[cur] */
extern Sheet *D;                        /* the sheet whose cells are being looked at (formulas on other sheets) */
extern char **cell, **tres;
extern unsigned *style;
extern unsigned char *kind, *err, *state;
extern double *val;
extern int *colw;
extern short *rowh;
extern Rule *rules;
extern Merge *merges;
extern Chart *charts;
extern int need_recalc;
extern unsigned layout_ver;         /* goes up when cells, widths or the sheet change (row heights) */
extern double usd_eur;           /* 1 US dollar in euros (set by the user: no internet) */
#define nrules (S->n_rules)
#define nmerges (S->n_merges)
#define ncharts (S->n_charts)
#define freeze_rows (S->fz_rows)
#define freeze_cols (S->fz_cols)

/* --- formula.c: the cells worked out -------------------------------------- */
void bind_data(Sheet *s);                       /* look at the cells of sheet s (D, cell, val ...) */
void recalc(void);                              /* everything again, on all sheets */
double formula_value(const char *f, int *error, const char **text);   /* "=A1*2" on sheet D; error E_..., text: a text result */
const char *cell_text(int i);                   /* what a text cell holds (or the text its formula gave) */
int parse_ref(const char *s, int *c, int *r, int *absc, int *absr);   /* "A1", "$B$12" -> length, 0 = none */
int ref_may_start(const char *text, const char *at);
int xref(const char *s, Sheet **sh, int *c, int *r, int *absc, int *absr);
Sheet *find_sheet(const char *name);
int sheet_prefix(const char *s, Sheet **sh);
int parse_number(const char *t, double *v, int *percent);   /* "12.5", "15%", "1,234" -> 1 */
void format_number(double v, int f, char *out);  /* in the format f (F_GENERAL ...) */
void trim_zeros(char *s);                       /* "1.500" -> "1.5", "2.0" -> "2" */
void serial_date(double v, int *y, int *m, int *d);
double date_serial(int y, int m, int d);
double today(void);
