/* Colibri SDK -- inside of the text area (textview.c: showing, textedit.c: changing) */
#pragma once
#include "colibri.h"

#define LINE_MAX_ (1 << 20)             /* of a longer line only the start is shown */
#define TAB 4
#define TV_WORD(c) (isalnum((unsigned char)(c)) || (c) == '_' || (unsigned char)(c) >= 0x80)   /* part of a word (needs ctype.h) */
#define BAR 14                          /* the strip at the right for the scroll bar */

typedef struct { int line, at; } Place; /* at: a byte of the line */
typedef struct {                        /* one change: at this byte `out` went away and `in` came */
    size_t at;
    char *out, *in;
    int out_n, in_n;
    Place from, to;                     /* what was marked before */
    int joins;                          /* 1 = undone together with the one before */
} Change;

struct CTextView {
    const char *text;                   /* c_textview_text: the whole text, and where its lines start */
    size_t n;
    size_t *start;                      /* start[lines] = the end + 1 */
    int line_cap;                       /* room in start (and state) */
    int (*line)(void *who, int i, char *out, unsigned char *kind, int max);
    void *who;
    char *buf;                          /* the line from line() */
    unsigned char *kind;                /* its colours */
    int buf_line, buf_n, kind_line;
    int lines;
    const CCodeLang *lang;
    int *state;                         /* the colours' state at the start of each line ... */
    int state_n;                        /* ... known up to here */
    int how, font, size;
    float cw;                           /* width of a character, points */
    int lh;
    Place *row;                         /* with C_TEXT_WRAP: where each row on the screen starts (0 = row i is line i) */
    int rows, row_cap, wrap_cols;
    int longest;                        /* characters in the longest line seen */
    long top;                           /* first visible row */
    float left;                         /* points scrolled to the right */
    Place from, to;                     /* marked: from where the mouse went down to where it is. Editing: to = the cursor */
    int marking;
    Place *hit;                         /* c_textview_find */
    int hits, hit_at, hit_len;
    int x, y, w, h;                     /* where it was drawn last */
    /* editing */
    char *own;                          /* = text, when it belongs to us (c_textview_load, or after the first change) */
    size_t own_cap;
    Change *change;                     /* everything done so far; the first `done` are in the text, the rest can be done again */
    int changes, change_cap, done, saved;   /* saved: how many were done when it was saved (-1 = that state is gone) */
    int typing;                         /* what the last change was: typing in one go is undone in one go */
    uint64_t typed;                     /* when (the cursor does not blink while typing) */
    int want_col;                       /* up and down keep this column (-1 = none) */
    int code, crlf, tabs;               /* the file: C_ENC_..., Windows line ends, indented with tabs */
};

const char *tv_get(CTextView *t, int i, int *n);
void tv_lay_out(CTextView *t);
void tv_lines_changed(CTextView *t, int a, int was, int now);
void tv_show_cursor(CTextView *t);
void tv_cursor_rows(CTextView *t, int by);
static inline int tv_before(Place a, Place b) { return a.line < b.line || (a.line == b.line && a.at < b.at); }
void tv_forget_edits(CTextView *t);
int tv_edit_key(CTextView *t, const CEvent *e);
