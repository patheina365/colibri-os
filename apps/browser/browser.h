/* Browser for Colibri OS -- shared types of the engine.

   How a page gets onto the screen:
     1. html.c     bytes -> DOM tree (tolerant, like real browsers)
     2. css.c      style sheets + inline styles -> a computed Style per element
     3. layout.c   DOM + styles -> a display list (boxes, text runs, images)
                   in page coordinates (points). Done once per page/resize.
     4. paint.c    display list -> pixels, only the part that is visible
     5. ui.c       tabs, address bar, scrolling, clicks
   Networking: net.c (HTTP/1.1), tls.c (HTTPS via BearSSL).
   No JavaScript. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <colibri.h>

/* --- Small helpers (util.c) ---------------------------------------------- */
typedef struct ArenaBlock ArenaBlock;
typedef struct {
    ArenaBlock *head;
    size_t used_total;
} Arena;
void *arena_alloc(Arena *a, size_t n);          /* zeroed, 8-aligned */
char *arena_strndup(Arena *a, const char *s, size_t n);
char *arena_strdup(Arena *a, const char *s);
void arena_free(Arena *a);

typedef struct {                                  /* growable byte buffer */
    char *data;
    size_t len, cap;
} Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_addc(Buf *b, char c);
void buf_adds(Buf *b, const char *s);
void buf_free(Buf *b);

int str_ieq(const char *a, const char *b);
int str_ieqn(const char *a, const char *b, size_t n);   /* a starts with b (first n of b) */
const char *str_istr(const char *hay, const char *needle);
void str_lower(char *s);
char *str_trim(char *s);

/* URLs */
typedef struct {
    char scheme[12];        /* http, https, file, about */
    char host[256];
    int port;
    char path[2048];        /* path + query, starts with '/' (file: the full path) */
    char fragment[256];
} Url;
int url_parse(const char *s, Url *u);            /* 0 = ok */
void url_format(const Url *u, char *out, int max);
/* resolve 'ref' against 'base' (a full URL) into out */
void url_resolve(const char *base, const char *ref, char *out, int max);
void url_encode_component(const char *s, Buf *out);

/* --- DOM (html.c) ------------------------------------------------------------ */
enum { N_DOCUMENT, N_ELEMENT, N_TEXT, N_COMMENT };   /* comments: kept for scripts, never shown */

typedef struct {
    char *name, *value;
} Attr;

struct Style;
struct Image;

typedef struct Node {
    unsigned char type;
    unsigned char flags;            /* NF_... */
    short tag;                      /* T_... */
    char *name;                     /* element: lowercase tag name */
    char *text;                     /* text node: UTF-8 */
    int text_len;
    Attr *attrs;
    int nattrs;
    struct Node *parent, *first, *last, *next, *prev;
    struct Style *style;            /* computed (css.c) */
    /* layout memo */
    int min_w, max_w;               /* min-/max-content width (-1 = not known) */
    int y;                          /* top in page coordinates (for #anchors) */
    struct Image *img;              /* <img>: the picture (when loaded) */
    char *form_value;               /* <input>/<textarea>: what was typed (0 = original) */
    /* for fast CSS matching (css.c) */
    const char **cls;
    unsigned *cls_hash;
    short ncls;
    char cls_ready;
    /* JavaScript (js.c) */
    int js_id;                      /* number of this node for scripts (0 = none yet) */
    int lx, lw, lh;                 /* the last layout: left, width, height of the border box (top: y) */
} Node;


#define NF_HAS_BLOCK  1             /* an inline element that contains blocks */
#define NF_CHECKED_BLOCK 2
#define NF_CHECKED    4             /* checkbox/radio state */
#define NF_PSEUDO     0x80          /* a ::before / ::after box (and its text) that css.c made: not in the document */

/* children and siblings as the document has them (without ::before / ::after boxes) */
static inline Node *dom_skip_next(Node *c) { while (c && (c->flags & NF_PSEUDO)) c = c->next; return c; }
static inline Node *dom_skip_prev(Node *c) { while (c && (c->flags & NF_PSEUDO)) c = c->prev; return c; }
#define dom_first(n) dom_skip_next((n)->first)
#define dom_last(n) dom_skip_prev((n)->last)
#define dom_next(n) dom_skip_next((n)->next)
#define dom_prev(n) dom_skip_prev((n)->prev)

/* tags the engine knows by number */
enum {
    T_UNKNOWN, T_HTML, T_HEAD, T_BODY, T_TITLE, T_META, T_LINK, T_STYLE, T_SCRIPT, T_NOSCRIPT,
    T_BASE, T_DIV, T_P, T_SPAN, T_A, T_IMG, T_BR, T_HR, T_H1, T_H2, T_H3, T_H4, T_H5, T_H6,
    T_UL, T_OL, T_LI, T_DL, T_DT, T_DD, T_TABLE, T_CAPTION, T_THEAD, T_TBODY, T_TFOOT, T_TR, T_TD, T_TH,
    T_COL, T_COLGROUP, T_PRE, T_CODE, T_BLOCKQUOTE, T_FORM, T_INPUT, T_BUTTON, T_SELECT, T_OPTION,
    T_TEXTAREA, T_LABEL, T_IFRAME, T_SVG, T_CANVAS, T_VIDEO, T_AUDIO, T_TEMPLATE, T_OBJECT, T_EMBED,
    T_SOURCE, T_PICTURE, T_AREA, T_WBR, T_NAV, T_HEADER, T_FOOTER, T_MAIN, T_SECTION, T_ARTICLE, T_ASIDE,
    T_FIGURE, T_FIGCAPTION, T_CENTER, T_FONT, T_B, T_STRONG, T_I, T_EM, T_U, T_S, T_SMALL, T_BIG, T_SUB, T_SUP,
    T_TT, T_KBD, T_SAMP, T_MARK, T_ABBR, T_ADDRESS, T_DETAILS, T_SUMMARY, T_FIELDSET, T_LEGEND, T_OPTGROUP,
    T_PARAM, T_TRACK, T_MATH, T_DIALOG, T_MENU, T_DEL, T_INS, T_Q, T_CITE, T_VAR, T_DFN, T_TIME, T_BDI,
    T_COUNT
};

typedef struct Document {
    Arena arena;
    Node *root;                     /* N_DOCUMENT */
    Node *html, *body;
    char title[256];
    char base_url[2048];
    /* style sheets in document order: <style> text, or <link rel=stylesheet>
       (url set; text 0 until it is loaded) */
    struct { char *url; char *text; struct Sheet *sheet; } css[64];
    int ncss;
    int has_refresh;                /* <meta http-equiv=refresh> */
    int charset_latin1;
    char refresh_url[1024];
    char icon_url[1024];            /* the best <link rel=icon> (PNG preferred), "" = none */
    int icon_score;
    Arena style_arena;              /* style sheets and computed styles (freed at each css_compute) */
    Arena sheet_arena;              /* the page's parsed sheets (kept while the width and the sheets stay the same) */
    int sheets_w, sheets_n;
    int root_font;                  /* <html>'s font size at the last restyle (for rem) */
    const char *sheets_text[64];
    int scripting;                  /* JavaScript runs on this page */
} Document;

Document *html_parse(const char *data, size_t len, const char *url);
void doc_free(Document *d);
const char *node_attr(const Node *n, const char *name);
int tag_lookup(const char *name);
Node *doc_find_id(Node *root, const char *id);
/* text of all text below n (e.g. <title>, <option>), trimmed into out */
void node_text(const Node *n, char *out, int max);
/* changing the tree (JavaScript): nodes live in the document's arena until it goes */
Node *dom_create_element(Document *d, const char *name);
Node *dom_create_text(Document *d, const char *s, size_t len);
int dom_insert(Node *parent, Node *child, Node *before);      /* 0 ok, -1 not allowed */
void dom_remove(Node *n);
void dom_set_attr(Document *d, Node *n, const char *name, const char *value);
void dom_remove_attr(Node *n, const char *name);
void dom_set_text(Document *d, Node *n, const char *s, size_t len);
void html_parse_fragment(Document *d, Node *parent, Node *before, const char *html, size_t len);
void html_serialize(const Node *n, Buf *b, int outer);

/* --- Styles (css.c) -------------------------------------------------------- */
enum { U_AUTO, U_PX, U_PCT, U_NONE, U_FR };
typedef struct { float v; float add; unsigned char u; } Len;   /* v (unit u) + add px: calc(100% - 20px) */

enum { D_NONE, D_INLINE, D_BLOCK, D_INLINE_BLOCK, D_LIST_ITEM, D_TABLE, D_INLINE_TABLE, D_TABLE_ROW,
       D_TABLE_CELL, D_TABLE_ROW_GROUP, D_TABLE_CAPTION, D_TABLE_COLUMN, D_FLEX, D_INLINE_FLEX, D_GRID,
       D_CONTENTS };
enum { WS_NORMAL, WS_PRE, WS_NOWRAP, WS_PRE_WRAP, WS_PRE_LINE };
enum { TA_LEFT, TA_CENTER, TA_RIGHT, TA_JUSTIFY };
enum { FAM_SANS, FAM_SERIF, FAM_MONO, FAM_ROUND };
enum { LS_DISC, LS_CIRCLE, LS_SQUARE, LS_DECIMAL, LS_LOWER_ALPHA, LS_UPPER_ALPHA, LS_LOWER_ROMAN,
       LS_UPPER_ROMAN, LS_NONE };
#define GRID_SPAN 1000
enum { POS_STATIC, POS_RELATIVE, POS_ABSOLUTE, POS_FIXED, POS_STICKY };
enum { FL_NONE, FL_LEFT, FL_RIGHT };
enum { VA_BASELINE, VA_MIDDLE, VA_TOP, VA_BOTTOM, VA_SUB, VA_SUPER, VA_TEXT_TOP, VA_TEXT_BOTTOM };
enum { JC_START, JC_CENTER, JC_END, JC_BETWEEN, JC_AROUND, JC_EVENLY };
enum { AI_STRETCH, AI_START, AI_CENTER, AI_END, AI_BASELINE };
enum { TT_NONE, TT_UPPER, TT_LOWER, TT_CAPITALIZE };
#define DEC_UNDERLINE 1
#define DEC_LINE_THROUGH 2
#define DEC_OVERLINE 4

typedef struct CssVar {
    const char *name, *value;
    struct CssVar *next;
} CssVar;

typedef struct Style {
    unsigned char display, position, floating, clear, white_space, text_align, family, bold, italic;
    unsigned char decoration, list_style, list_inside, visibility, text_transform, border_box;
    unsigned char flex_row, flex_wrap, justify, align_items, align_self, valign, overflow_hidden;
    unsigned char clip_x, clip_y;   /* overflow other than visible, per direction */
    unsigned char border_collapse, table_fixed, hidden_attr, col_reverse;
    short font_size;                /* px */
    short line_height;              /* px; 0 = normal */
    short lh_factor;                /* line-height as a plain number x 100 (inherits as a factor) */
    short border_w[4];              /* top right bottom left */
    unsigned char border_s[4];      /* 0 = none */
    uint32_t border_c[4];
    uint32_t color, bg;             /* 0xAARRGGBB; bg alpha 0 = none */
    short radius;
    short gap_row, gap_col, letter_spacing, text_indent, border_spacing;
    short order;
    float grow, shrink;
    Len basis;
    Len width, height, min_w, max_w, min_h, max_h;
    Len margin[4], padding[4];
    Len inset[4];                   /* top right bottom left (relative positioning) */
    short grid_cols;                /* number of columns; < 0: auto-fill with tracks of at least -grid_cols px */
    Len grid_track[16];
    short grid_rows;                /* grid-template-rows (same encoding) */
    Len grid_row_track[16];
    short grid_line[4];             /* column start, column end, row start, row end:
                                       0 auto, n line n, -n n-th line from the end, GRID_SPAN + n span n */
    const char *grid_name[4];       /* the same parts given as names (grid areas) */
    const char *grid_areas;         /* grid-template-areas: "a a" "b c" */
    unsigned char justify_self, justify_items;   /* AI_..., 255 = not set */
    short z_index;
    unsigned char z_auto;           /* z-index: auto */
    unsigned char transparent;      /* opacity: 0 or transform: scale(0): takes space, shows nothing */
    unsigned char sr_only;          /* clip: rect(0 0 0 0) and the like: a screen-reader helper */
    unsigned char has_transform;    /* transform: translate(tx, ty) */
    float aspect;                   /* aspect-ratio (width / height), 0 = none */
    Len tx, ty;                     /* (percentages of the box itself) */
    struct Image *bg_image;         /* background-image (only plain url()) */
    char *bg_url;
    CssVar *vars;
} Style;

typedef struct Sheet Sheet;
Sheet *css_parse_sheet(Arena *a, const char *text, int origin, const char *base_url);
/* compute styles of all elements; view_w = viewport width (for @media) */
void css_compute(Document *d, int view_w);
void css_free_sheets(Document *d);               /* drop the parsed sheets (doc_free does it) */
uint32_t css_parse_color(const char *s, int *ok);
extern const char *ua_stylesheet;
/* selectors for scripts: 1 match, 0 no, -1 the selector is not understood */
int css_matches(const Node *n, const char *selector);
int css_query(const Node *root, const char *selector, Node **out, int max);
int css_media_query(const char *q, int width);

/* --- Images (image.c: decoding is in the SDK) ------------------------------------------- */
typedef struct Image {
    int w, h;                       /* pixels in px[] */
    int nat_w, nat_h;               /* the picture's real size (px[] may be smaller) */
    uint32_t *px;                   /* 0xAARRGGBB, w*h */
    int has_alpha;
    int state;                      /* IMG_... */
    char *url;
    /* cache of the picture at the size it is shown */
    uint32_t *scaled;
    int sw, sh;
    int relayout;                   /* the layout guessed its size: lay out again when it arrives */
    struct Image *next;
} Image;
enum { IMG_WAITING, IMG_LOADING, IMG_OK, IMG_FAILED };
int image_decode(const unsigned char *data, size_t len, Image *out);   /* 0 = ok */
void image_free_pixels(Image *im);
/* (unpacking gzip/deflate: c_inflate_gzip/c_inflate_zlib from the SDK) */

/* --- Layout (layout.c) ------------------------------------------------------- */
enum { IT_BOX, IT_TEXT, IT_IMAGE, IT_BULLET, IT_LINE, IT_FIELD };

typedef struct Item {
    unsigned char kind;
    unsigned char decoration;       /* text */
    unsigned char sub;              /* bullet: LS_...; field: kind */
    short font;                     /* text: c_font number */
    short radius;
    int x, y, w, h;
    uint32_t color, bg;
    short bw[4];                    /* box: border widths */
    uint32_t bc[4];                 /* box: border colours */
    const char *text;               /* text: NUL-terminated (arena) */
    Image *img;
    short base;                     /* text: baseline below y */
    unsigned char clipped;          /* clip[] is set (overflow: hidden) */
    unsigned char layer;            /* paint order: 0 = block backgrounds, 1 = the rest of the flow,
                                       2.. = positioned boxes by z-index (the list is sorted by it) */
    int clip[4];                    /* x0 y0 x1 y1 */
    Node *link;                     /* the <a> this belongs to (clicks) */
    Node *node;                     /* form fields */
    Node *owner;                    /* the element it was made for (where a click goes, for scripts) */
} Item;

typedef struct {
    Item *items;
    int n, cap;
    int width, height;              /* whole page in points */
    Arena text;                     /* text of the runs */
    uint32_t page_bg;
} Layout;

void layout_document(Document *d, Layout *l, int view_w, int view_h);
/* given by the program (ui.c): the picture for a URL, shared and loaded later */
Image *image_get(const char *url);
void layout_free(Layout *l);
int font_for(int family, int bold, int size);     /* c_font number */
int font_ascent_pt(int font_family, int size, int font);

/* --- Painting (paint.c) ------------------------------------------------------ */
/* Draw the part [top, top + h) of the page into win (points), at window y = y0 */
void paint_layout(CWindow *win, const Layout *l, int x0, int y0, int w, int top, int h);
void paint_image(CWindow *win, Image *im, int x, int y, int w, int h);

/* Networking: c_dns_lookup, c_tcp_connect, c_tcp_send, c_tcp_recv, c_tcp_close
   come from the SDK (colibri.h). HTTP is in net.c, HTTPS in tls.c. */
