/* PageBird -- a word processor for Colibri OS.
   Shared parts of all files:
     doc.c       the document: paragraphs, styles, editing, undo, clipboard, files
     layout.c    fonts, breaking paragraphs into lines, pages, drawing text
     pagebird.c  the window: toolbar, pages on the grey desk, menus, dialogs, keys */
#pragma once
#include <stdint.h>
#include <colibri.h>

/* --- Character styles -------------------------------------------------------
   Every byte of text carries a number into one shared table of styles. */
enum { FAM_INTER, FAM_SERIF, FAM_NUNITO, FAM_MONO, FAM_COUNT };
#define ST_BOLD    1
#define ST_ITALIC  2
#define ST_UNDER   4
#define ST_STRIKE  8
#define ST_SUPER   16
#define ST_SUB     32

typedef struct { uint8_t family, size, flags, pad; CColor color, hl; } Style;   /* size in pt; hl = highlighter, 0 = none */
#define MAX_STYLES 4096
extern Style styles[MAX_STYLES];
extern int nstyles;
int style_id(Style s);                  /* find or add; 0 = the default style */
extern const char *const family_names[FAM_COUNT];

/* --- Paragraphs --------------------------------------------------------------- */
enum { PK_NORMAL, PK_TITLE, PK_H1, PK_H2, PK_H3, PK_COUNT };     /* paragraph style */
enum { AL_LEFT, AL_CENTER, AL_RIGHT, AL_JUSTIFY };
enum { LS_NONE, LS_BULLET, LS_NUMBER, LS_CHECK };
#define MAX_INDENT 8
extern const int spacing_pct[4];      /* line spacing: 1.15 (the default), 1.0, 1.5, 2.0 */
extern const char *const kind_names[PK_COUNT];

typedef struct {
    int start, end;             /* bytes of the paragraph */
    int w;                      /* natural width (points), without trailing spaces */
    int asc, h;                 /* baseline from the top of the line, height */
    int x;                      /* offset from the paragraph's left edge (alignment) */
    int spaces, extra;          /* justified: extra room per space in 1/256 points */
    int page, y;                /* where pagination put it: page, absolute y (points) */
} Line;

/* A picture: the file as it was (kept for saving) and its pixels. Shared by the
   copies undo and the clipboard make, so it counts its users. */
typedef struct {
    int refs;
    unsigned char *data;        /* the PNG/JPEG/... bytes */
    long len;
    uint32_t *px;               /* 0xAARRGGBB, w x h (big photos are made smaller) */
    int w, h;
    uint32_t *cache;            /* scaled for the screen: cw x ch real pixels */
    int cw, ch;
} Pic;

typedef struct {
    char *t;                    /* UTF-8, always 0-terminated */
    uint16_t *st;               /* style of every byte */
    int n, cap;
    uint8_t kind, align, list, pbreak;     /* pbreak: starts on a new page */
    uint16_t pstyle;            /* style for typing into an empty paragraph */
    uint8_t spacing, indent, checked;      /* spacing_pct index, indent level, ticked (checklist) */
    Pic *pic;                   /* a picture paragraph (it has no text) */
    int pic_w;                  /* its width in points at 100% */
    /* layout (layout.c), not saved, not copied */
    Line *ln;
    int nln, lncap, valid;
    int words, chars;
    int before, after;          /* spacing in points at the current zoom */
    int num;                    /* number in a numbered list */
    int ver;                    /* new number each time its lines are worked out (for redrawing) */
} Para;

typedef struct { int p, b; } Pos;   /* paragraph, byte */

extern Para *paras;
extern int npara;
extern Pos cur, anc;                /* caret and the other end of the selection */
extern char doc_path[256];
extern int modified;
extern int typing_style;            /* -1, or the style chosen with no selection (Ctrl+B ...) */

/* doc.c */
void doc_new(void);
int pos_cmp(Pos a, Pos b);
int has_sel(void);
void sel_range(Pos *a, Pos *b);
int style_at(Pos p);                /* style of the text before the caret */
int cur_style(void);                /* what typing would use */
void kind_style(int kind, Style *s);    /* make a style look like this paragraph style */
void insert_text(const char *s);    /* at the caret, replaces the selection; '\n' = new paragraph */
void delete_sel(void);
void delete_back(int word);
void delete_fwd(int word);
void enter_key(void);
typedef void (*StyleFn)(Style *s, int arg);
void apply_style(StyleFn fn, int arg);  /* to the selection, or the typing style */
void fn_flag(Style *s, int flag);       /* flag > 0 sets it, < 0 clears it */
void fn_family(Style *s, int f);
void fn_size(Style *s, int size);
void fn_grow(Style *s, int dir);
void fn_color(Style *s, int color);
void fn_hilite(Style *s, int color);    /* 0 = no highlighter */
void fn_script(Style *s, int flag);     /* ST_SUPER, ST_SUB, or 0 for normal */
int sel_all_have(int flag);         /* every character of the selection has the flag */
void set_kind(int kind);
void set_align(int align);
void toggle_list(int list);
void insert_page_break(void);
void set_spacing(int sp);
void change_indent(int dir);
void toggle_check(int p);
void clear_format(void);
void change_case(int mode);         /* 0 UPPER, 1 lower, 2 Title Case */
/* find: 1 = found (a..b), searches from 'from' to the end, then from the start */
int find_text(const char *needle, Pos from, Pos *a, Pos *b);
int replace_sel(const char *needle, const char *with);    /* 1 = the selection matched and was replaced */
int replace_all(const char *needle, const char *with);
void doc_template(int t);
/* pictures */
int insert_picture(const char *file);   /* 0 ok, -1 cannot read, -2 not a picture */
void pic_grow(int dir);                 /* the picture at the caret bigger (1) or smaller (-1) */
void pic_unref(Pic *p);
uint32_t *pic_scale(const uint32_t *src, int sw, int sh, int dw, int dh);
void pic_size(const Para *p, int *w, int *h);   /* shown size in points at the current zoom */
void date_text(char *out, int max, int what);   /* 0 date, 1 time */           /* 0 letter, 1 report, 2 to-do list */
int next_char(const Para *p, int b);
int prev_char(const Para *p, int b);
int word_left(const Para *p, int b);     /* the start of this or the last word */
int word_right(const Para *p, int b);    /* the start of the next word */
int is_space_at(const Para *p, int b);
/* undo: call BEFORE a change. kind 1 = typing (joins with the one before) */
void undo_push(int kind);
void undo_break(void);
int undo(void);
int redo(void);
int can_undo(void);
int can_redo(void);
/* clipboard */
void copy_sel(void);
void cut_sel(void);
void paste(void);
int clip_empty(void);
/* files: 0 = ok, -1 = can't read/write, -2 = not a PageBird file */
int doc_save(const char *file);
int doc_load(const char *file);
int doc_export_txt(const char *file);
int doc_import_txt(const char *file);
void doc_sample(void);

/* --- Layout (layout.c) --------------------------------------------------------- */
/* An A4 page in points at 100 %: 794 x 1123 (like 96 dpi) */
#define PAGE_W 794
#define PAGE_H 1123
#define MARGIN_X 90
#define Z0_TEXT_W (PAGE_W - 2 * MARGIN_X)     /* the width for text at 100% */
#define MARGIN_Y 96
#define PAGE_GAP 24
#define LIST_INDENT 28
extern int zoom;                    /* percent */
extern int npages;
#define Z(v) ((v) * zoom / 100)
int page_w(void);
int page_h(void);
int page_top(int page);             /* absolute y of a page */
int doc_height(void);
int text_width(void);               /* room for text on a page */
int para_indent(const Para *p);
int font_for(int style);            /* font slot for a style at the current zoom */
int font_get(int fam, int bold, int px);   /* any family/size in points */
int font_asc(int font);             /* baseline from the top (points) */
void layout_invalidate_all(void);
void relayout(void);                /* lays out changed paragraphs, then the pages */
int measure(const Para *p, int a, int b);
int x_at(const Para *p, const Line *l, int b);    /* from the left edge of the text column */
int hit_line(const Para *p, const Line *l, int x);
int line_of(const Para *p, int b);  /* which line the caret at b is on */
Pos hit_doc(int x, int y);          /* x from the page's left edge, y absolute */
void draw_text_run(CWindow *w, int x, int y, const char *t, int n, int font, CColor c, int italic, int fasc);
void line(CWindow *w, int x0, int y0, int x1, int y1, CColor c);   /* (instead of c_line) */
void draw_para_lines(CWindow *w, int ox, int oy, int p, int y0, int y1, Pos s0, Pos s1, CColor selcol);
int total_words(void);
