/* PageBird -- a word processor for Colibri OS (the window).
   Start with a file: argv[1] (.page, or .txt to import).
   Drawing: the whole window is drawn only when something changed. The
   blinking caret is drawn on its own: the pixels under it are kept and put
   back, and only that small strip goes to the screen. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <colibri.h>
#include "pagebird.h"

#define TB_H C_OFFICE_TOP        /* tabs and ribbon (the office layout of Colibri, like PowerBird) */
#define ST_H C_OFFICE_STATUS_H  /* status bar */
#define APP_COLOR C_RGB(47, 110, 230)

static CWindow win;
static CUi ui, dead;            /* dead: the input for the ribbon while a popup or question is open */
static COffice of;
static int tab, start_screen, bar_hot;
static int fit_width = 1;      /* zoom follows the window: "Page Width" */
/* what to draw again: everything, the document (only the paragraphs that changed),
   the toolbar together with the status bar */
enum { D_ALL = 1, D_DOC = 2, D_BAR = 4, D_OVERLAY = 8 };    /* overlay: an open list or dialog */
#define D_EDIT (D_DOC | D_BAR)
static int dirty = D_ALL, focused = 1;
static int scroll_y, scroll_x;
static int sticky_x = -1;       /* column the caret keeps when going up and down */
static int dragging, click_count;
static int resizing = -1, resize_x;     /* paragraph of the picture being resized, its left edge */
static unsigned long long last_click;
static int last_cx, last_cy;

/* --- Commands (also the ids of the menu bar) ------------------------------------- */
enum {
    C_NONE, C_NEW, C_OPEN, C_SAVE, C_SAVEAS, C_EXAMPLE, C_EXPORT, C_CLOSE,
    C_UNDO, C_REDO, C_CUT, C_COPY, C_PASTE, C_SELALL, C_WORDS,
    C_BOLD, C_ITALIC, C_UNDER, C_STRIKE, C_BIGGER, C_SMALLER,
    C_NORMAL, C_TITLE, C_H1, C_H2, C_H3,
    C_AL_L, C_AL_C, C_AL_R, C_AL_J,
    C_FONT0, C_FONT1, C_FONT2, C_FONT3,
    C_PAGEBREAK, C_BULLET, C_NUMBER,
    C_SYM_DASH, C_SYM_EURO, C_SYM_COPY, C_SYM_ARROW, C_SYM_DEGREE, C_SYM_BULLET,
    C_ZOOM_IN, C_ZOOM_OUT, C_ZOOM_100, C_ZOOM_FIT,
    C_TPL_LETTER, C_TPL_REPORT, C_TPL_TODO,
    C_FIND, C_REPLACE, C_FIND_NEXT,
    C_SUPER, C_SUB, C_HILITE, C_CLEAR, C_UPPER, C_LOWER, C_TITLECASE,
    C_SP100, C_SP115, C_SP150, C_SP200, C_INDENT, C_OUTDENT,
    C_CHECK, C_DATE, C_TIME, C_PICTURE,
};

/* popups of the ribbon (ids for c_office_popup) and own symbols */
enum { P_NONE, P_FILE, P_STYLE, P_FONT, P_SIZE, P_COLOR, P_HILITE, P_SPACING, P_SYMBOL, P_CONTEXT, P_ZOOM };
enum { I_NUMBERS = C_OFFICE_ICON_APP, I_CHECK, I_OUTDENT, I_INDENT, I_SPACING, I_SUPER, I_SUB, I_HILITE, I_CLEAR,
       I_FIND, I_REPLACE, I_PAGEBREAK, I_DATE, I_TIME, I_SYMBOL, I_ZOOMIN, I_ZOOMOUT, I_ZOOM100, I_WORDS, I_PAGEWIDTH };

/* (the menu bar takes at most 24 rows per menu) */
static const CMenuItem menu_items[] = {
    {"File", "New", "Ctrl+N", C_NEW}, {"File", "New Letter", "", C_TPL_LETTER},
    {"File", "New Report", "", C_TPL_REPORT}, {"File", "New To-Do List", "", C_TPL_TODO}, {"File", "-", "", 0},
    {"File", "Open...", "Ctrl+O", C_OPEN}, {"File", "Open Example", "", C_EXAMPLE}, {"File", "-", "", 0},
    {"File", "Save", "Ctrl+S", C_SAVE}, {"File", "Save As...", "Ctrl+Shift+S", C_SAVEAS},
    {"File", "Export as Text...", "", C_EXPORT}, {"File", "-", "", 0},
    {"File", "Close", "Ctrl+W", C_CLOSE},
    {"Edit", "Undo", "Ctrl+Z", C_UNDO}, {"Edit", "Redo", "Ctrl+Y", C_REDO}, {"Edit", "-", "", 0},
    {"Edit", "Cut", "Ctrl+X", C_CUT}, {"Edit", "Copy", "Ctrl+C", C_COPY}, {"Edit", "Paste", "Ctrl+V", C_PASTE},
    {"Edit", "-", "", 0}, {"Edit", "Select All", "Ctrl+A", C_SELALL}, {"Edit", "-", "", 0},
    {"Edit", "Find...", "Ctrl+F", C_FIND}, {"Edit", "Replace...", "Ctrl+H", C_REPLACE},
    {"Edit", "Find Next", "F3", C_FIND_NEXT}, {"Edit", "-", "", 0}, {"Edit", "Word Count", "", C_WORDS},
    {"Format", "Bold", "Ctrl+B", C_BOLD}, {"Format", "Italic", "Ctrl+I", C_ITALIC},
    {"Format", "Underline", "Ctrl+U", C_UNDER}, {"Format", "Strikethrough", "Ctrl+Shift+X", C_STRIKE},
    {"Format", "Superscript", "Ctrl+.", C_SUPER}, {"Format", "Subscript", "Ctrl+,", C_SUB},
    {"Format", "Highlight", "Ctrl+Shift+H", C_HILITE}, {"Format", "-", "", 0},
    {"Format", "Clear Formatting", "Ctrl+Space", C_CLEAR}, {"Format", "-", "", 0},
    {"Format", "Bigger", "Ctrl+]", C_BIGGER}, {"Format", "Smaller", "Ctrl+[", C_SMALLER}, {"Format", "-", "", 0},
    {"Format", "UPPERCASE", "", C_UPPER}, {"Format", "lowercase", "", C_LOWER},
    {"Format", "Title Case", "Shift+F3", C_TITLECASE}, {"Format", "-", "", 0},
    {"Format", "Font: Inter", "", C_FONT0}, {"Format", "Font: Source Serif", "", C_FONT1},
    {"Format", "Font: Nunito", "", C_FONT2}, {"Format", "Font: JetBrains Mono", "", C_FONT3},
    {"Paragraph", "Normal Text", "Ctrl+0", C_NORMAL}, {"Paragraph", "Title", "", C_TITLE},
    {"Paragraph", "Heading 1", "Ctrl+1", C_H1}, {"Paragraph", "Heading 2", "Ctrl+2", C_H2},
    {"Paragraph", "Heading 3", "Ctrl+3", C_H3}, {"Paragraph", "-", "", 0},
    {"Paragraph", "Align Left", "Ctrl+L", C_AL_L}, {"Paragraph", "Center", "Ctrl+E", C_AL_C},
    {"Paragraph", "Align Right", "Ctrl+R", C_AL_R}, {"Paragraph", "Justify", "Ctrl+J", C_AL_J}, {"Paragraph", "-", "", 0},
    {"Paragraph", "Line Spacing 1.0", "", C_SP100}, {"Paragraph", "Line Spacing 1.15", "", C_SP115},
    {"Paragraph", "Line Spacing 1.5", "", C_SP150}, {"Paragraph", "Line Spacing 2.0", "", C_SP200},
    {"Paragraph", "-", "", 0},
    {"Paragraph", "Increase Indent", "Ctrl+M", C_INDENT}, {"Paragraph", "Decrease Indent", "Ctrl+Shift+M", C_OUTDENT},
    {"Insert", "Picture...", "", C_PICTURE}, {"Insert", "Page Break", "Ctrl+Enter", C_PAGEBREAK}, {"Insert", "-", "", 0},
    {"Insert", "Bulleted List", "Ctrl+Shift+L", C_BULLET}, {"Insert", "Numbered List", "Ctrl+Shift+N", C_NUMBER},
    {"Insert", "Checklist", "Ctrl+Shift+C", C_CHECK}, {"Insert", "-", "", 0},
    {"Insert", "Today's Date", "", C_DATE}, {"Insert", "Time", "", C_TIME}, {"Insert", "-", "", 0},
    {"Insert", "Dash  \xE2\x80\x94", "", C_SYM_DASH}, {"Insert", "Euro  \xE2\x82\xAC", "", C_SYM_EURO},
    {"Insert", "Copyright  \xC2\xA9", "", C_SYM_COPY}, {"Insert", "Arrow  \xE2\x86\x92", "", C_SYM_ARROW},
    {"Insert", "Degree  \xC2\xB0", "", C_SYM_DEGREE}, {"Insert", "Bullet  \xE2\x80\xA2", "", C_SYM_BULLET},
    {"View", "Zoom In", "Ctrl++", C_ZOOM_IN}, {"View", "Zoom Out", "Ctrl+-", C_ZOOM_OUT},
    {"View", "Actual Size", "", C_ZOOM_100},
    {"View", "Page Width", "", C_ZOOM_FIT},
};

/* highlighter colours; 0 = take the highlighter off */
static const CColor marker[6] = {
    0, C_RGB(255, 236, 92), C_RGB(170, 240, 140), C_RGB(150, 222, 252), C_RGB(255, 178, 214), C_RGB(255, 204, 130),
};
static CColor last_marker = C_RGB(255, 236, 92);
/* line spacing rows of the list: 1.0, 1.15, 1.5, 2.0 (index into spacing_pct) */
static const int spacing_rows[4] = {1, 0, 2, 3};
static const char *const spacing_names[4] = {"1.0", "1.15", "1.5", "2.0"};
static const int size_list[] = {8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 48, 60, 72};
#define NSIZES ((int)(sizeof(size_list) / sizeof(size_list[0])))
static const int zooms[] = {50, 75, 100, 125, 150, 200};
#define NZOOMS ((int)(sizeof(zooms) / sizeof(zooms[0])))

/* --- Dialogs ------------------------------------------------------------------- */
enum { D_NONE, D_ASK, D_FIND, D_OPEN, D_SAVE, D_EXPORT, D_PICTURE };   /* the last four: system windows */
enum { A_NONE, A_NEW, A_OPEN, A_CLOSE, A_EXAMPLE, A_LETTER, A_REPORT, A_TODO, A_RECENT };
static char open_later[256];      /* A_RECENT: this file */
static int dialog, pending;
static char find_what[128], replace_with[128];
static int find_replace;        /* the find box also shows "Replace with" */
static int ask_whole;             /* the question is drawn on a fresh copy of the window (darken all of it) */
static int present_all = 1;      /* the whole window must go to the screen */
static int sys_want;             /* a system Open/Save window to show before the next picture */

static void command(int c);
static void after_change(void);
static void find_next(void);
static void set_zoom(int z);
static void ask_or_do(int a);
static void leave_start(void);

static void open_dialog(int d) {
    c_office_popup_close(&of);
    if (d != D_FIND) { sys_want = d; return; }      /* (runs from the main loop, not while drawing) */
    dialog = d;
    ui.focus = find_replace && find_what[0] ? 2 : 1;
}

/* --- Title ------------------------------------------------------------------------ */
static void update_title(void) { c_office_title(&of, doc_path, modified); }

/* --- Geometry of the desk with the pages ---------------------------------------------- */
static int view_h(void) { return win.h - TB_H - ST_H; }
static int page_x(void) {
    int pw = page_w();
    if (pw + 32 <= win.w) return (win.w - pw) / 2;
    return 16 - scroll_x;
}
static int page_oy(void) { return TB_H - scroll_y; }

static void clamp_scroll(void) {
    int max = doc_height() - view_h(), maxx = page_w() + 32 - win.w;
    if (scroll_y > max) scroll_y = max;
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_x > maxx) scroll_x = maxx;
    if (scroll_x < 0) scroll_x = 0;
}

static Line *cur_line(Para **pp) {
    Para *p = &paras[cur.p];
    *pp = p;
    return &p->ln[line_of(p, cur.b)];
}

static void ensure_visible(void) {
    Para *p;
    Line *l = cur_line(&p);
    int vh = view_h(), x = Z(MARGIN_X) + x_at(p, l, cur.b);
    if (l->y - 12 < scroll_y) scroll_y = l->y - 12;
    if (l->y + l->h + 12 > scroll_y + vh) scroll_y = l->y + l->h + 12 - vh;
    if (page_w() + 32 > win.w) {
        if (x + 16 - scroll_x > win.w - 20) scroll_x = x + 16 - win.w + 40;
        if (x + 16 - scroll_x < 20) scroll_x = x - 20;
    }
    clamp_scroll();
}

/* --- The caret (drawn on its own so blinking is cheap) ----------------------------- */
static int caret_on, cx0, cy0, cw0, ch0;      /* real pixels */
static uint32_t *caret_save;
static int caret_save_cap, caret_alpha;
static unsigned long long caret_t0;             /* when it was shown fresh: the blinking counts from there */
#define CARET_COLOR C_RGB(34, 92, 210)

/* a..b, t 0..256 (the caret and the tab fade count to 256) */
static inline uint32_t mix(uint32_t a, uint32_t b, int t) { return c_color_mix(a, b, t - (t >> 8)); }

static void caret_paint(int alpha) {            /* over the kept pixels */
    caret_alpha = alpha;
    for (int j = 0; j < ch0; j++)
        for (int i = 0; i < cw0; i++)
            win.pixels[(long)(cy0 + j) * win.pw + cx0 + i] = mix(caret_save[j * cw0 + i], CARET_COLOR, alpha);
}

static int caret_allowed(void) { return focused && !dialog && !of.popup && !start_screen && !has_sel(); }

static void caret_rect_points(int *x, int *y, int *w, int *h) {
    int S = win.scale;
    *x = cx0 / S - 1; *y = cy0 / S - 1; *w = cw0 / S + 3; *h = ch0 / S + 3;
}

static void caret_show(void) {
    Para *p;
    Line *l;
    int S = win.scale, x, y, h, top = TB_H * S, bottom = (win.h - ST_H) * S;
    if (caret_on || !caret_allowed()) return;
    l = cur_line(&p);
    if (p->pic) return;                     /* a marked picture shows a frame instead */
    x = page_x() + Z(MARGIN_X) + x_at(p, l, cur.b);
    y = l->y + page_oy() + 1;
    h = l->h - 2;
    cx0 = x * S; cy0 = y * S; cw0 = S == 2 ? 3 : 2; ch0 = h * S;
    if (cy0 < top) { ch0 -= top - cy0; cy0 = top; }
    if (cy0 + ch0 > bottom) ch0 = bottom - cy0;
    if (cx0 < 0 || cx0 + cw0 > win.pw || ch0 <= 0) return;
    if (cw0 * ch0 > caret_save_cap) { caret_save_cap = cw0 * ch0; caret_save = realloc(caret_save, caret_save_cap * 4); }
    for (int j = 0; j < ch0; j++)
        for (int i = 0; i < cw0; i++) {
            uint32_t *px = &win.pixels[(long)(cy0 + j) * win.pw + cx0 + i];
            caret_save[j * cw0 + i] = *px;
        }
    caret_on = 1;
    caret_paint(256);
    caret_t0 = c_millis();
}

static void caret_hide(void) {
    if (!caret_on) return;
    for (int j = 0; j < ch0; j++)
        for (int i = 0; i < cw0; i++) win.pixels[(long)(cy0 + j) * win.pw + cx0 + i] = caret_save[j * cw0 + i];
    caret_on = 0;
}

/* Blinking softly: on, fade out, off, fade in (1.1 s). Returns how long to wait for the next step. */
#define BLINK 1100
static int caret_alpha_at(int t) {
    t %= BLINK;
    if (t < 560) return 256;
    if (t < 720) return 256 - (t - 560) * 256 / 160;
    if (t < 940) return 0;
    return (t - 940) * 256 / 160;
}

static int caret_blink(void) {
    int x, y, w, h, t, a;
    if (!caret_on) {                        /* (hidden for a reason, or not shown yet) */
        caret_show();
        if (!caret_on) return 530;
        caret_rect_points(&x, &y, &w, &h);
        c_present_rect(&win, x, y, w, h);
        return 40;
    }
    t = (int)(c_millis() - caret_t0);
    a = caret_alpha_at(t);
    if (a != caret_alpha) {
        caret_paint(a);
        caret_rect_points(&x, &y, &w, &h);
        c_present_rect(&win, x, y, w, h);
    }
    t %= BLINK;
    if (t < 560) return 560 - t;            /* fully there: nothing to do until it fades */
    if (t >= 720 && t < 940) return 940 - t;
    return 33;                              /* while fading: about 30 pictures a second */
}

/* --- Small animations ----------------------------------------------------------------
   All short. While one runs, the main loop waits only 16 ms between pictures;
   otherwise it sleeps as before (nothing costs time when nothing moves). */
#define POP_MS 120          /* popups fade in */
#define TAB_MS 150          /* the ribbon fades to the new tab */
#define SCROLL_MS 150       /* the wheel glides; a slow computer simply takes fewer, bigger steps */
static int scroll_goal, scroll_from, scroll_anim, scroll_set;
static unsigned long long scroll_t0;
static int pop_fading, pop_id;
static unsigned long long pop_t0;
static int tab_fading, tab_r0, tab_r1;          /* rows (real pixels) of the ribbon */
static unsigned long long tab_t0;
static uint32_t *tab_old;
static long tab_old_cap;


static int fade_alpha(unsigned long long t0, int ms) {
    int t = (int)(c_millis() - t0);
    if (t >= ms) return 256;
    t = t * 256 / ms;
    return t * (512 - t) / 256;             /* quick at first, soft at the end */
}

/* the wheel: glide to a goal within SCROLL_MS (by the clock, not by pictures) */
static void scroll_by(int dy) {
    int max = doc_height() - view_h();
    if (!scroll_anim || scroll_y != scroll_set) scroll_goal = scroll_y;
    scroll_goal += dy;
    if (scroll_goal > max) scroll_goal = max;
    if (scroll_goal < 0) scroll_goal = 0;
    scroll_from = scroll_y;
    scroll_t0 = c_millis();
    scroll_anim = scroll_goal != scroll_y;
    scroll_set = scroll_y;
}

static void scroll_step(void) {
    int a;
    if (!scroll_anim) return;
    if (scroll_y != scroll_set) { scroll_anim = 0; return; }   /* something else moved the page */
    a = fade_alpha(scroll_t0, SCROLL_MS);
    scroll_y = scroll_from + (scroll_goal - scroll_from) * a / 256;
    if (a >= 256) { scroll_y = scroll_goal; scroll_anim = 0; }
    scroll_set = scroll_y;
    dirty |= D_DOC;
}

static int anim_busy(void) { return scroll_anim || pop_fading || tab_fading; }

static void anim_tick(void) {
    scroll_step();
    if (pop_fading) dirty |= D_OVERLAY;
    if (tab_fading) dirty |= D_BAR;
}

/* blend the rectangle (points) from the kept pixels (old) to what is drawn now */
static void fade_rect(const uint32_t *old, int ostride, int ox, int oy, int x, int y, int w, int h, int a) {
    int S = win.scale, x0 = x * S, y0 = y * S, x1 = (x + w) * S, y1 = (y + h) * S;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > win.pw) x1 = win.pw;
    if (y1 > win.ph) y1 = win.ph;
    for (int j = y0; j < y1; j++) {
        uint32_t *row = win.pixels + (long)j * win.pw;
        const uint32_t *o = old + (long)(j - oy) * ostride - ox;
        for (int i = x0; i < x1; i++) row[i] = mix(o[i], row[i], a);
    }
}

/* --- Drawing ------------------------------------------------------------------------ */

/* Fill without mixing: writes the colour straight into the pixels (inside the clip) */
static void raw_fill(int x, int y, int w, int h, CColor c) {
    int S = win.scale, x0 = x * S, y0 = y * S, x1 = (x + w) * S, y1 = (y + h) * S;
    if (x0 < win.cx0) x0 = win.cx0;
    if (y0 < win.cy0) y0 = win.cy0;
    if (x1 > win.cx1) x1 = win.cx1;
    if (y1 > win.cy1) y1 = win.cy1;
    for (int j = y0; j < y1; j++) {
        uint32_t *row = win.pixels + (long)j * win.pw;
        for (int i = x0; i < x1; i++) row[i] = c;
    }
}

/* The desk between y0 and y1 (window points): grey, pages, text */
static void draw_desk(int y0, int y1) {
    int ox = page_x(), oy = page_oy(), pw = page_w(), ph = page_h();
    Pos s0, s1;
    CColor sel = c_theme.accent;
    if (y0 < TB_H) y0 = TB_H;
    if (y1 > win.h - ST_H) y1 = win.h - ST_H;
    if (y1 <= y0) return;
    c_clip(&win, 0, y0, win.w, y1 - y0);
    raw_fill(0, y0, win.w, y1 - y0, c_theme.dark ? C_RGB(36, 39, 49) : C_RGB(223, 228, 238));
    for (int pg = 0; pg < npages; pg++) {
        int y = page_top(pg) + oy;
        char num[16];
        if (y + ph + 3 < y0 || y - 1 > y1) continue;
        /* a soft shadow, a little below the page (light from above): thin rings only,
           big see-through fills are slow */
        for (int k = 6; k >= 1; k--) {
            static const int a[7] = {0, 30, 20, 13, 8, 5, 3};
            int sx = ox - k, sy = y - k + 3, sw = pw + 2 * k, sh = ph + 2 * k - 1;
            CColor c = C_RGBA(20, 30, 60, a[k]);
            c_fill(&win, sx + 1, sy, sw - 2, 1, c);
            c_fill(&win, sx + 1, sy + sh - 1, sw - 2, 1, c);
            c_fill(&win, sx, sy + 1, 1, sh - 2, c);
            c_fill(&win, sx + sw - 1, sy + 1, 1, sh - 2, c);
        }
        raw_fill(ox, y, pw, ph, C_RGB(255, 255, 255));
        snprintf(num, sizeof(num), "%d", pg + 1);
        c_text(&win, ox + (pw - c_text_width(num, C_FONT_NORMAL)) / 2, y + ph - Z(MARGIN_Y) / 2 - 8, num, C_FONT_NORMAL, C_RGB(150, 154, 162));
    }
    sel_range(&s0, &s1);
    sel = (sel & 0xFFFFFF) | 0x50000000u;
    for (int i = 0; i < npara; i++) {
        Para *p = &paras[i];
        if (!p->nln) continue;
        if (p->ln[p->nln - 1].y + p->ln[p->nln - 1].h + oy < y0) continue;
        if (p->ln[0].y + oy > y1) break;
        draw_para_lines(&win, ox, oy, i, y0, y1, s0, s1, sel);
    }
    c_clip(&win, 0, 0, 0, 0);
}

/* What every paragraph looked like when it was last drawn. Comparing tells
   which band of the desk has to be drawn again (typing: just one paragraph). */
typedef struct { int ver, y, h, sa, sb, num, marked; } Sig;   /* marked: a picture with its frame */
static Sig *drawn;
static int ndrawn, drawn_cap, drawn_ox = -1000000000, drawn_oy, drawn_pages;

static Sig para_sig(int i, Pos s0, Pos s1, int oy) {
    Para *p = &paras[i];
    Sig g;
    g.ver = p->ver;
    g.y = p->ln[0].y + oy;
    g.h = p->ln[p->nln - 1].y + p->ln[p->nln - 1].h - p->ln[0].y;
    g.num = p->num;
    g.marked = p->pic && cur.p == i && !has_sel();
    g.sa = g.sb = -1;
    if (pos_cmp(s0, s1) < 0 && i >= s0.p && i <= s1.p) {
        g.sa = i == s0.p ? s0.b : 0;
        g.sb = i == s1.p ? s1.b : p->n + 1;
    }
    return g;
}

static void record_drawn(void) {
    Pos s0, s1;
    int oy = page_oy();
    sel_range(&s0, &s1);
    if (npara > drawn_cap) { drawn_cap = npara + 64; drawn = realloc(drawn, drawn_cap * sizeof(Sig)); }
    for (int i = 0; i < npara; i++) drawn[i] = para_sig(i, s0, s1, oy);
    ndrawn = npara;
    drawn_ox = page_x(); drawn_oy = oy; drawn_pages = npages;
}

/* Scrolled up or down only: move the pixels of the desk that stay and draw just the
   strip that comes in (smooth scrolling then costs little). */
static void draw_desk(int y0, int y1);
static void shift_desk(void) {
    int oy = page_oy(), dy = oy - drawn_oy, top = TB_H, bot = win.h - ST_H, S = win.scale;
    long rowb = (long)win.pw * 4;
    if (!dy || page_x() != drawn_ox || npages != drawn_pages || dy >= bot - top || -dy >= bot - top) return;
    if (dy > 0)                             /* the page goes down: from the bottom up */
        for (int r = bot * S - 1; r >= (top + dy) * S; r--) memcpy(win.pixels + (long)r * win.pw, win.pixels + (long)(r - dy * S) * win.pw, rowb);
    else
        for (int r = top * S; r < (bot + dy) * S; r++) memcpy(win.pixels + (long)r * win.pw, win.pixels + (long)(r - dy * S) * win.pw, rowb);
    for (int i = 0; i < ndrawn; i++) drawn[i].y += dy;
    drawn_oy = oy;
    if (dy > 0) draw_desk(top, top + dy);
    else draw_desk(bot + dy, bot);
}

/* 0 = nothing changed, 1 = the band y0..y1, 2 = the whole desk */
static int doc_band(int *y0, int *y1) {
    Pos s0, s1;
    int oy = page_oy(), n = npara > ndrawn ? npara : ndrawn, a = 1 << 30, b = -(1 << 30);
    if (page_x() != drawn_ox || oy != drawn_oy || npages != drawn_pages) return 2;
    sel_range(&s0, &s1);
    for (int i = 0; i < n; i++) {
        Sig g;
        if (i < npara) g = para_sig(i, s0, s1, oy);
        if (i < npara && i < ndrawn && !memcmp(&g, &drawn[i], sizeof(Sig))) continue;
        if (i < ndrawn) { if (drawn[i].y < a) a = drawn[i].y; if (drawn[i].y + drawn[i].h > b) b = drawn[i].y + drawn[i].h; }
        if (i < npara) { if (g.y < a) a = g.y; if (g.y + g.h > b) b = g.y + g.h; }
    }
    if (a > b) return 0;
    *y0 = a - 4;
    *y1 = b + 8;            /* paragraph spacing and underlines below the last line */
    return 1;
}

/* --- Own symbols in the ribbon (the rest come from the office layout) ------------------ */
#define P(v) ((v) * s / 20)
static void ring(CWindow *w, int cx, int cy, int ro, int ri, CColor c) {   /* points; drawn smooth */
    float xy[96];
    int counts[2] = {24, 24}, S = w->scale;
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 24; i++) {
            float r = (float)(k ? ri : ro) * S;
            /* (no maths library: a small table of sine is enough for 24 corners) */
            static const float sn[24] = {0, .2588f, .5f, .7071f, .866f, .9659f, 1, .9659f, .866f, .7071f, .5f, .2588f,
                                         0, -.2588f, -.5f, -.7071f, -.866f, -.9659f, -1, -.9659f, -.866f, -.7071f, -.5f, -.2588f};
            xy[(k * 24 + i) * 2] = cx * S + r * sn[(i + 6) % 24];
            xy[(k * 24 + i) * 2 + 1] = cy * S + r * sn[i];
        }
    c_office_polygon(w, xy, counts, 2, c, 1);
}

static void thick(CWindow *w, int x0, int y0, int x1, int y1, CColor c) {
    line(w, x0, y0, x1, y1, c);
    line(w, x0 + 1, y0, x1 + 1, y1, c);
}

static void magnifier(CWindow *w, int x, int y, int s, CColor c) {
    ring(w, x + P(8), y + P(8), P(7), P(5), c);
    for (int i = 0; i < P(3); i++) thick(w, x + P(13), y + P(13) + i - 1, x + P(18), y + P(18) + i - 1, c);
}

static void app_icon(CWindow *w, int icon, int x, int y, int s, CColor c) {
    int fs = font_get(FAM_INTER, 1, P(8) < 7 ? 7 : P(8)), fb = font_get(FAM_INTER, 1, P(15));
    switch (icon) {
    case I_NUMBERS:
        for (int i = 0; i < 3; i++) {
            char n[2] = {(char)('1' + i), 0};
            c_text(w, x + P(2), y + P(1) + i * P(6), n, fs, c);
            c_fill(w, x + P(8), y + P(4) + i * P(6), P(11), P(2), c);
        }
        break;
    case I_CHECK:
        for (int i = 0; i < 2; i++) {
            int by = y + P(2) + i * P(9);
            c_round_outline(w, x + P(1), by, P(7), P(7), 2, c);
            c_fill(w, x + P(11), by + P(3), P(8), P(2), c);
        }
        thick(w, x + P(2), y + P(5), x + P(4), y + P(7), c);
        thick(w, x + P(4), y + P(7), x + P(8), y + P(1), c);
        break;
    case I_OUTDENT: case I_INDENT:
        for (int i = 0; i < 4; i++)
            c_fill(w, x + (i == 0 || i == 3 ? P(1) : P(9)), y + P(2) + i * P(5), i == 0 || i == 3 ? P(18) : P(10), P(2), c);
        for (int i = 0; i < P(4); i++)
            c_fill(w, icon == I_INDENT ? x + P(1) + i : x + P(5) - i, y + P(7) + i, 1, P(8) - 2 * i, c);
        break;
    case I_SPACING:
        c_fill(w, x + P(3), y + P(3), P(2), P(14), c);
        for (int i = 0; i < P(3); i++) {
            c_fill(w, x + P(4) - i, y + P(2) + i, 2 * i, 1, c);
            c_fill(w, x + P(4) - i, y + P(17) - i, 2 * i, 1, c);
        }
        for (int i = 0; i < 3; i++) c_fill(w, x + P(8), y + P(4) + i * P(5), P(11), P(2), c);
        break;
    case I_SUPER: case I_SUB:
        c_text(w, x + P(1), y + P(3), "x", fb, c);
        c_text(w, x + P(11), icon == I_SUPER ? y : y + P(9), "2", fs, c);
        break;
    case I_HILITE: {        /* a marker pen */
        int S = w->scale;
        float pen[8] = {(x + P(6)) * S, (y + P(12)) * S, (x + P(13)) * S, (y + P(3)) * S,
                        (x + P(17)) * S, (y + P(7)) * S, (x + P(9)) * S, (y + P(15)) * S};
        float tip[6] = {(x + P(6)) * S, (y + P(12)) * S, (x + P(9)) * S, (y + P(15)) * S, (x + P(3)) * S, (y + P(16)) * S};
        int n4 = 4, n3 = 3;
        c_office_polygon(w, pen, &n4, 1, c, 0);
        c_office_polygon(w, tip, &n3, 1, c, 0);
        break;
    }
    case I_CLEAR:
        c_text(w, x + P(2), y + P(1), "A", fb, c);
        thick(w, x + P(11), y + P(17), x + P(18), y + P(10), C_RGB(214, 48, 49));
        thick(w, x + P(11), y + P(10), x + P(18), y + P(17), C_RGB(214, 48, 49));
        break;
    case I_FIND: magnifier(w, x, y, s, c); break;
    case I_REPLACE:
        c_text(w, x, y - P(1), "a", fb, c);
        c_text(w, x + P(10), y + P(7), "b", fb, c);
        thick(w, x + P(3), y + P(16), x + P(8), y + P(16), c);
        thick(w, x + P(12), y + P(3), x + P(17), y + P(3), c);
        break;
    case I_PAGEBREAK:
        c_round_outline(w, x + P(4), y, P(12), P(7), 2, c);
        c_round_outline(w, x + P(4), y + P(13), P(12), P(7), 2, c);
        for (int i = 0; i < 5; i++) c_fill(w, x + P(1) + i * P(4), y + P(10), P(2), P(1) > 0 ? P(1) : 1, c);
        break;
    case I_DATE:
        c_round_outline(w, x + P(2), y + P(3), P(16), P(15), 3, c);
        c_fill(w, x + P(2), y + P(3), P(16), P(4), c);
        for (int i = 0; i < 6; i++) c_fill(w, x + P(5) + (i % 3) * P(4), y + P(9) + (i / 3) * P(4), P(2), P(2), c);
        break;
    case I_TIME:
        ring(w, x + P(10), y + P(10), P(9), P(7), c);
        thick(w, x + P(10), y + P(10), x + P(10), y + P(5), c);
        thick(w, x + P(10), y + P(10), x + P(14), y + P(12), c);
        break;
    case I_SYMBOL: {
        int f = font_get(FAM_SERIF, 0, P(19));
        c_text(w, x + (s - c_text_width("\xCE\xA9", f)) / 2, y - P(2), "\xCE\xA9", f, c);
        break;
    }
    case I_ZOOMIN: case I_ZOOMOUT: case I_ZOOM100:
        magnifier(w, x, y, s, c);
        if (icon == I_ZOOM100) { c_fill(w, x + P(5), y + P(6), P(6) + 1, P(1) + 1, c); c_fill(w, x + P(5), y + P(9), P(6) + 1, P(1) + 1, c); break; }
        c_fill(w, x + P(5), y + P(7), P(6) + 1, P(2), c);
        if (icon == I_ZOOMIN) c_fill(w, x + P(7), y + P(5), P(2), P(6) + 1, c);
        break;
    case I_PAGEWIDTH:                       /* a page with arrows to both sides */
        c_round_outline(w, x + P(5), y + P(1), P(10), P(18), 2, c);
        for (int i = 0; i < P(3); i++) {
            c_fill(w, x + i, y + P(10) - i, 1, 2 * i + 1, c);
            c_fill(w, x + P(19) - i, y + P(10) - i, 1, 2 * i + 1, c);
        }
        break;
    case I_WORDS: {
        int f = font_get(FAM_INTER, 1, P(10));
        c_text(w, x + (s - c_text_width("123", f)) / 2, y + P(4), "123", f, c);
        c_fill(w, x + P(2), y + P(16), P(16), P(2), c);
        break;
    }
    }
}
#undef P

/* --- Tabs and ribbon (the office layout of Colibri, like PowerBird) -------------------- */
#define R1 C_OFFICE_ROW1
#define R2 C_OFFICE_ROW2
#define BIG C_OFFICE_BIG_H
#define SM C_OFFICE_SMALL_H

static void popup(int id, int x, int y) {
    c_office_popup_open(&of, id, x, y);
    dirty |= D_OVERLAY;
}

static int btn(int x, int y, int w, int h, const char *label, int icon, int state) {
    return c_office_button(&of, x, y, w, h, label, icon, state);
}

/* a button that opens a list: the symbol with a small arrow */
static int list_btn(int x, int y, int w, int icon, int on) {
    int r = btn(x, y, w, SM, 0, icon, on);
    c_text(&win, x + w - 14, y + (SM - c_font_height(of.font_tiny)) / 2, "\xE2\x96\xBE", of.font_tiny, c_theme.text_dim);
    return r;
}

static void ribbon_home(void) {
    int x = C_OFFICE_LEFT, x0, sel = has_sel(), pic = paras[cur.p].pic && !sel;
    const Style *s = &styles[cur_style()];
    Para *p = &paras[cur.p];
    char t[16];
    x0 = x;                                                 /* Clipboard */
    if (btn(x, R1, 54, BIG, "Paste", C_OFFICE_ICON_PASTE, clip_empty() ? -1 : 0)) command(C_PASTE);
    if (btn(x + 58, R1, 74, SM, "Cut", C_OFFICE_ICON_CUT, sel ? 0 : -1)) command(C_CUT);
    if (btn(x + 58, R2, 74, SM, "Copy", C_OFFICE_ICON_COPY, sel ? 0 : -1)) command(C_COPY);
    x = c_office_group(&of, x0, x + 132, "Clipboard");
    x0 = x;                                                 /* Font */
    if (c_office_dropdown(&of, x, R1, 140, SM, family_names[s->family])) popup(P_FONT, x, R1 + SM + 2);
    snprintf(t, sizeof(t), "%d", s->size);
    if (c_office_dropdown(&of, x + 144, R1, 52, SM, t)) popup(P_SIZE, x + 144, R1 + SM + 2);
    if (btn(x + 200, R1, 28, SM, 0, C_OFFICE_ICON_GROW, 0)) command(C_BIGGER);
    if (btn(x + 230, R1, 28, SM, 0, C_OFFICE_ICON_SHRINK, 0)) command(C_SMALLER);
    if (btn(x, R2, 28, SM, 0, C_OFFICE_ICON_BOLD, (s->flags & ST_BOLD) != 0)) command(C_BOLD);
    if (btn(x + 30, R2, 28, SM, 0, C_OFFICE_ICON_ITALIC, (s->flags & ST_ITALIC) != 0)) command(C_ITALIC);
    if (btn(x + 60, R2, 28, SM, 0, C_OFFICE_ICON_UNDERLINE, (s->flags & ST_UNDER) != 0)) command(C_UNDER);
    if (btn(x + 90, R2, 28, SM, 0, C_OFFICE_ICON_STRIKE, (s->flags & ST_STRIKE) != 0)) command(C_STRIKE);
    if (btn(x + 120, R2, 28, SM, 0, I_SUPER, (s->flags & ST_SUPER) != 0)) command(C_SUPER);
    if (btn(x + 150, R2, 28, SM, 0, I_SUB, (s->flags & ST_SUB) != 0)) command(C_SUB);
    if (c_office_color_button(&of, x + 182, R2, 46, 0, I_HILITE, s->hl ? s->hl : C_OFFICE_COLOR_NONE)) popup(P_HILITE, x + 182, R2 + SM + 2);
    if (c_office_color_button(&of, x + 230, R2, 46, 0, C_OFFICE_ICON_TEXTCOLOR, s->color)) popup(P_COLOR, x + 230, R2 + SM + 2);
    x = c_office_group(&of, x0, x + 276, "Font");
    x0 = x;                                                 /* Paragraph */
    if (btn(x, R1, 28, SM, 0, C_OFFICE_ICON_BULLETS, p->list == LS_BULLET)) command(C_BULLET);
    if (btn(x + 30, R1, 28, SM, 0, I_NUMBERS, p->list == LS_NUMBER)) command(C_NUMBER);
    if (btn(x + 60, R1, 28, SM, 0, I_CHECK, p->list == LS_CHECK)) command(C_CHECK);
    if (btn(x + 94, R1, 28, SM, 0, I_OUTDENT, p->indent ? 0 : -1)) command(C_OUTDENT);
    if (btn(x + 124, R1, 28, SM, 0, I_INDENT, 0)) command(C_INDENT);
    for (int a = 0; a < 4; a++)
        if (btn(x + a * 30, R2, 28, SM, 0, C_OFFICE_ICON_LEFT + a, p->align == a)) command(C_AL_L + a);
    if (list_btn(x + 124, R2, 44, I_SPACING, 0)) popup(P_SPACING, x + 124, R2 + SM + 2);
    x = c_office_group(&of, x0, x + 168, "Paragraph");
    x0 = x;                                                 /* Styles */
    if (c_office_dropdown(&of, x, R1, 116, SM, pic ? "Picture" : kind_names[p->kind])) popup(P_STYLE, x, R1 + SM + 2);
    if (btn(x, R2, 116, SM, "Clear Format", I_CLEAR, 0)) command(C_CLEAR);
    x = c_office_group(&of, x0, x + 116, "Styles");
    x0 = x;                                                 /* Editing */
    if (btn(x, R1, 92, SM, "Find", I_FIND, dialog == D_FIND && !find_replace)) command(C_FIND);
    if (btn(x, R2, 92, SM, "Replace", I_REPLACE, dialog == D_FIND && find_replace)) command(C_REPLACE);
    c_office_group(&of, x0, x + 92, "Editing");
}

static void ribbon_insert(void) {
    int x = C_OFFICE_LEFT, x0;
    Para *p = &paras[cur.p];
    x0 = x;
    if (btn(x, R1, 72, BIG, "Page Break", I_PAGEBREAK, 0)) command(C_PAGEBREAK);
    x = c_office_group(&of, x0, x + 72, "Pages");
    x0 = x;
    if (btn(x, R1, 62, BIG, "Picture", C_OFFICE_ICON_PICTURE, 0)) command(C_PICTURE);
    x = c_office_group(&of, x0, x + 62, "Pictures");
    x0 = x;
    if (btn(x, R1, 70, BIG, "Checklist", I_CHECK, p->list == LS_CHECK)) command(C_CHECK);
    if (btn(x + 74, R1, 118, SM, "Bulleted List", C_OFFICE_ICON_BULLETS, p->list == LS_BULLET)) command(C_BULLET);
    if (btn(x + 74, R2, 118, SM, "Numbered List", I_NUMBERS, p->list == LS_NUMBER)) command(C_NUMBER);
    x = c_office_group(&of, x0, x + 192, "Lists");
    x0 = x;
    if (btn(x, R1, 92, SM, "Date", I_DATE, 0)) command(C_DATE);
    if (btn(x, R2, 92, SM, "Time", I_TIME, 0)) command(C_TIME);
    x = c_office_group(&of, x0, x + 92, "Date & Time");
    x0 = x;
    if (btn(x, R1, 62, BIG, "Symbol", I_SYMBOL, of.popup == P_SYMBOL)) popup(P_SYMBOL, x, R1 + BIG + 2);
    c_office_group(&of, x0, x + 62, "Symbols");
}

static void ribbon_layout(void) {
    static const char *const short_kind[PK_COUNT] = {"Normal", "Title", "Heading 1", "Heading 2", "Heading 3"};
    int x = C_OFFICE_LEFT, x0;
    Para *p = &paras[cur.p];
    x0 = x;
    for (int k = 0; k < PK_COUNT; k++)
        if (btn(x + (k % 3) * 82, k < 3 ? R1 : R2, 80, SM, short_kind[k], 0, p->kind == k)) command(C_NORMAL + k);
    x = c_office_group(&of, x0, x + 244, "Styles");
    x0 = x;
    for (int a = 0; a < 4; a++)
        if (btn(x + a * 30, R1, 28, SM, 0, C_OFFICE_ICON_LEFT + a, p->align == a)) command(C_AL_L + a);
    x = c_office_group(&of, x0, x + 118, "Align");
    x0 = x;
    for (int i = 0; i < 4; i++)
        if (btn(x + (i % 2) * 66, i < 2 ? R1 : R2, 64, SM, spacing_names[i], I_SPACING, p->spacing == spacing_rows[i]))
            command(C_SP100 + i);
    x = c_office_group(&of, x0, x + 130, "Line Spacing");
    x0 = x;
    if (btn(x, R1, 108, SM, "Increase", I_INDENT, 0)) command(C_INDENT);
    if (btn(x, R2, 108, SM, "Decrease", I_OUTDENT, p->indent ? 0 : -1)) command(C_OUTDENT);
    x = c_office_group(&of, x0, x + 108, "Indent");
    x0 = x;
    if (btn(x, R1, 72, BIG, "Page Break", I_PAGEBREAK, 0)) command(C_PAGEBREAK);
    c_office_group(&of, x0, x + 72, "Page");
}

static void ribbon_view(void) {
    int x = C_OFFICE_LEFT, x0 = x;
    if (btn(x, R1, 66, BIG, "Zoom In", I_ZOOMIN, 0)) command(C_ZOOM_IN);
    if (btn(x + 68, R1, 66, BIG, "Zoom Out", I_ZOOMOUT, 0)) command(C_ZOOM_OUT);
    if (btn(x + 136, R1, 66, BIG, "100 %", I_ZOOM100, zoom == 100 && !fit_width)) command(C_ZOOM_100);
    if (btn(x + 204, R1, 84, BIG, "Page Width", I_PAGEWIDTH, fit_width)) command(C_ZOOM_FIT);
    x = c_office_group(&of, x0, x + 288, "Zoom");
    x0 = x;
    if (btn(x, R1, 78, BIG, "Word Count", I_WORDS, 0)) command(C_WORDS);
    c_office_group(&of, x0, x + 78, "Document");
}

static void draw_ribbon(void) {
    static const char *const names[4] = {"Home", "Insert", "Layout", "View"};
    int old_tab = tab;
    if (c_office_tabs(&of, names, 4, &tab)) popup(P_FILE, 12, 36);
    if (tab != old_tab) {                   /* (the tabs were drawn before the click was seen) */
        int S = win.scale;
        long n;
        dirty |= D_BAR;
        tab_r0 = (C_OFFICE_TABS_H + 1) * S;
        tab_r1 = (TB_H - 1) * S;
        n = (long)(tab_r1 - tab_r0) * win.pw;
        if (n > tab_old_cap) { free(tab_old); tab_old = malloc(n * 4); tab_old_cap = tab_old ? n : 0; }
        if (tab_old && win.shown && win.shown != win.pixels) {     /* the old ribbon: what the screen shows */
            memcpy(tab_old, win.shown + (long)tab_r0 * win.pw, n * 4);
            tab_t0 = c_millis();
            tab_fading = 1;
        }
    }
    if (c_office_quick(&of, C_OFFICE_ICON_SAVE, 0)) command(C_SAVE);
    if (c_office_quick(&of, C_OFFICE_ICON_REDO, can_redo() ? 0 : -1)) command(C_REDO);
    if (c_office_quick(&of, C_OFFICE_ICON_UNDO, can_undo() ? 0 : -1)) command(C_UNDO);
    switch (tab) {
    case 0: ribbon_home(); break;
    case 1: ribbon_insert(); break;
    case 2: ribbon_layout(); break;
    default: ribbon_view(); break;
    }
    c_fill(&win, 0, TB_H - 1, win.w, 1, c_theme.line);
}

/* --- Status bar ---------------------------------------------------------------------- */
/* words in the marked text */
static int sel_words(void) {
    Pos a, b;
    int n = 0;
    sel_range(&a, &b);
    for (int i = a.p; i <= b.p && i < npara; i++) {
        const Para *p = &paras[i];
        int s0 = i == a.p ? a.b : 0, s1 = i == b.p ? b.b : p->n, in = 0;
        for (int k = s0; k < s1; k++) {
            int sp = p->t[k] == ' ' || p->t[k] == '\t';
            if (!sp && !in) n++;
            in = !sp;
        }
    }
    return n;
}

static void draw_status(void) {
    char left[32], mid[48], right[16];
    Para *p;
    Line *l = cur_line(&p);
    snprintf(left, sizeof(left), "Page %d of %d", l->page + 1, npages);
    const char *msg = modified ? "Edited" : doc_path[0] ? "Saved" : "";
    int words = total_words();
    if (has_sel()) snprintf(mid, sizeof(mid), "%d of %d words", sel_words(), words);
    else snprintf(mid, sizeof(mid), "%d %s", words, words == 1 ? "word" : "words");
    snprintf(right, sizeof(right), "%d %%", zoom);
    c_office_status(&of, left, mid, msg, right);
    if (c_office_clicked(&of, win.w - 70, win.h - ST_H, 70, ST_H)) popup(P_ZOOM, win.w - 160, win.h - ST_H - (NZOOMS + 1) * 30 - 16);
}

/* --- Popups ------------------------------------------------------------------------- */
static char recent[C_OFFICE_RECENT][256];
static int nrecent;

/* the recent documents that are still there, newest first (the open one too: the start
   screen replaces it) */
static void load_recent(void) { nrecent = c_office_recent_load(recent, C_OFFICE_RECENT, 0); }

static void close_popup(void) { c_office_popup_close(&of); }

/* one row of a list popup: highlighted under the mouse; 1 = chosen */
static int row(int i, int h, int *x, int *y, int *w, int on, CColor *fg) {
    int hov;
    *x = of.popup_x + 6; *y = of.popup_y + 6 + i * h; *w = of.popup_w - 12;
    hov = c_office_hover(&of, *x, *y, *w, h);
    *fg = hov ? C_RGB(255, 255, 255) : c_theme.text;
    if (hov) c_round_rect(&win, *x, *y, *w, h, 6, c_theme.accent);
    else if (on) c_round_rect(&win, *x, *y, *w, h, 6, c_office_tint(40));
    return c_office_clicked(&of, *x, *y, *w, h);
}

/* the File menu: new, open (with the last files), save, export, close */
static void file_menu(int fresh) {
    int h = 34, i = 0;
    if (fresh) load_recent();
    c_office_popup_frame(&of, nrecent ? 320 : 250, (6 + nrecent) * h + 12);
    if (c_office_menu_item(&of, i++, h, "New", "Ctrl+N", 0)) { close_popup(); command(C_NEW); }
    if (c_office_menu_item(&of, i++, h, "Open...", "Ctrl+O", 0)) { close_popup(); command(C_OPEN); }
    for (int r = 0; r < nrecent; r++) {
        if (c_office_menu_item(&of, i++, h, c_path_name(recent[r]), "", 0)) {
            close_popup();
            snprintf(open_later, sizeof(open_later), "%s", recent[r]);
            ask_or_do(A_RECENT);
        }
    }
    if (nrecent) c_office_menu_line(&of, i, h);
    if (c_office_menu_item(&of, i++, h, "Save", "Ctrl+S", 0)) { close_popup(); command(C_SAVE); }
    if (c_office_menu_item(&of, i++, h, "Save As...", "Ctrl+Shift+S", 0)) { close_popup(); command(C_SAVEAS); }
    if (c_office_menu_item(&of, i++, h, "Export as Text...", "", 0)) { close_popup(); command(C_EXPORT); }
    if (c_office_menu_item(&of, i++, h, "Close", "Ctrl+W", 0)) { close_popup(); command(C_CLOSE); }
}

/* a grid of special characters; a click types one */
static void symbol_popup(void) {
    static const char *const sym[20] = {"\xE2\x80\x94", "\xE2\x80\x93", "\xE2\x82\xAC", "\xC2\xA3", "\xC2\xA9",
        "\xC2\xAE", "\xE2\x84\xA2", "\xC2\xB0", "\xC2\xB1", "\xC3\x97", "\xC3\xB7", "\xE2\x86\x92", "\xE2\x86\x90",
        "\xE2\x80\xA2", "\xE2\x80\xA6", "\xC2\xA7", "\xC2\xBD", "\xC2\xBC", "\xC2\xBE", "\xE2\x9C\x93"};
    int cs = 40, f = font_get(FAM_INTER, 0, 20);
    c_office_popup_frame(&of, 5 * cs + 12, 4 * cs + 12);
    for (int i = 0; i < 20; i++) {
        int cx = of.popup_x + 6 + (i % 5) * cs, cy = of.popup_y + 6 + (i / 5) * cs, hov = c_office_hover(&of, cx, cy, cs, cs);
        if (hov) c_round_rect(&win, cx, cy, cs, cs, 6, c_theme.accent);
        c_text(&win, cx + (cs - c_text_width(sym[i], f)) / 2, cy + (cs - c_font_height(f)) / 2, sym[i], f,
               hov ? C_RGB(255, 255, 255) : c_theme.text);
        if (c_office_clicked(&of, cx, cy, cs, cs)) { close_popup(); insert_text(sym[i]); undo_break(); after_change(); }
    }
}

/* the right-click menu (another one on a picture) */
static void context_menu(int st) {
    int h = 30, i = 0, pic = paras[cur.p].pic && !has_sel(), sel = has_sel();
    c_office_popup_frame(&of, 230, (pic ? 6 : 7) * h + 12);
    if (pic) {
        if (c_office_menu_item(&of, i++, h, "Picture Bigger", "Ctrl+]", 0)) { close_popup(); command(C_BIGGER); }
        if (c_office_menu_item(&of, i++, h, "Picture Smaller", "Ctrl+[", 0)) { close_popup(); command(C_SMALLER); }
        if (c_office_menu_item(&of, i++, h, "Remove Picture", "Del", 0)) { close_popup(); delete_fwd(0); after_change(); }
        c_office_menu_line(&of, i, h);
    } else {
        if (c_office_menu_item(&of, i++, h, "Cut", "Ctrl+X", 0) && sel) { close_popup(); command(C_CUT); }
        if (c_office_menu_item(&of, i++, h, "Copy", "Ctrl+C", 0) && sel) { close_popup(); command(C_COPY); }
    }
    if (c_office_menu_item(&of, i++, h, "Paste", "Ctrl+V", 0)) { close_popup(); command(C_PASTE); }
    c_office_menu_line(&of, i, h);
    if (c_office_menu_item(&of, i++, h, "Select All", "Ctrl+A", 0)) { close_popup(); command(C_SELALL); }
    if (!pic) {
        if (c_office_menu_item(&of, i++, h, "Bold", "Ctrl+B", (styles[st].flags & ST_BOLD) != 0)) { close_popup(); command(C_BOLD); }
        if (c_office_menu_item(&of, i++, h, "Italic", "Ctrl+I", (styles[st].flags & ST_ITALIC) != 0)) { close_popup(); command(C_ITALIC); }
        if (c_office_menu_item(&of, i++, h, "Underline", "Ctrl+U", (styles[st].flags & ST_UNDER) != 0)) { close_popup(); command(C_UNDER); }
    } else if (c_office_menu_item(&of, i++, h, "Insert Picture...", "", 0)) { close_popup(); command(C_PICTURE); }
}

static void draw_popup(void) {
    int fresh = of.popup_fresh, x, y, w, chosen = 0, st = cur_style();
    CColor fg, out = 0;
    switch (c_office_popup(&of, &ui)) {
    case P_FILE: file_menu(fresh); break;
    case P_STYLE:
        c_office_popup_frame(&of, 220, PK_COUNT * 38 + 12);
        for (int i = 0; i < PK_COUNT; i++) {
            Style s = styles[st];
            int f, px, hit = row(i, 38, &x, &y, &w, paras[cur.p].kind == i, &fg);
            kind_style(i, &s);
            px = s.size * 4 / 3;
            if (px > 22) px = 22;
            f = font_get(s.family, (s.flags & ST_BOLD) != 0, px);
            c_text(&win, x + 10, y + (38 - c_font_height(f)) / 2, kind_names[i], f, fg == c_theme.text ? s.color : fg);
            if (hit) { close_popup(); command(C_NORMAL + i); }
        }
        break;
    case P_FONT:
        c_office_popup_frame(&of, 220, FAM_COUNT * 32 + 12);
        for (int i = 0; i < FAM_COUNT; i++) {
            int f = font_get(i, 0, 16), hit = row(i, 32, &x, &y, &w, styles[st].family == i, &fg);
            c_text(&win, x + 10, y + (32 - c_font_height(f)) / 2, family_names[i], f, fg);
            if (hit) { close_popup(); command(C_FONT0 + i); }
        }
        break;
    case P_SIZE:
        c_office_popup_frame(&of, 96, NSIZES * 26 + 12);
        for (int i = 0; i < NSIZES; i++) {
            char t[8];
            snprintf(t, sizeof(t), "%d", size_list[i]);
            if (c_office_menu_item(&of, i, 26, t, 0, styles[st].size == size_list[i])) {
                close_popup();
                apply_style(fn_size, size_list[i]);
                after_change();
            }
        }
        break;
    case P_SPACING:
        c_office_popup_frame(&of, 150, 4 * 32 + 12);
        for (int i = 0; i < 4; i++)
            if (c_office_menu_item(&of, i, 32, spacing_names[i], 0, paras[cur.p].spacing == spacing_rows[i])) {
                close_popup();
                command(C_SP100 + i);
            }
        break;
    case P_ZOOM:
        c_office_popup_frame(&of, 150, (NZOOMS + 1) * 30 + 12);
        if (c_office_menu_item(&of, 0, 30, "Page Width", 0, fit_width)) { close_popup(); command(C_ZOOM_FIT); }
        for (int i = 0; i < NZOOMS; i++) {
            char t[16];
            snprintf(t, sizeof(t), "%d %%", zooms[i]);
            if (c_office_menu_item(&of, i + 1, 30, t, 0, !fit_width && zoom == zooms[i])) {
                close_popup();
                fit_width = 0;
                set_zoom(zooms[i]);
                dirty |= D_ALL;
            }
        }
        break;
    case P_COLOR:
        c_office_popup_frame(&of, 264, 6 + 32 + 6 + 132 + 6);
        if (c_office_menu_item(&of, 0, 32, "Automatic", 0, (styles[st].color & 0xFFFFFF) == 0x18181C)) {
            close_popup();
            apply_style(fn_color, 0x18181C);
            after_change();
        }
        c_office_palette(&of, of.popup_x + 14, of.popup_y + 44, 0, 0, 0, 0, &chosen, &out);
        if (chosen) { close_popup(); apply_style(fn_color, (int)(out & 0xFFFFFF)); after_change(); }
        break;
    case P_HILITE:
        c_office_popup_frame(&of, 264, 6 + 32 + 6 + 178 + 6);
        if (c_office_menu_item(&of, 0, 32, "No Highlight", 0, !styles[st].hl)) { close_popup(); apply_style(fn_hilite, 0); after_change(); }
        c_office_palette(&of, of.popup_x + 14, of.popup_y + 44, "Highlighter", marker + 1, 0, 5, &chosen, &out);
        if (chosen) {
            close_popup();
            last_marker = out | 0xFF000000u;
            apply_style(fn_hilite, (int)(out & 0xFFFFFF));
            after_change();
        }
        break;
    case P_SYMBOL: symbol_popup(); break;
    case P_CONTEXT: context_menu(st); break;
    }
    c_office_popup_end(&of, &ui);           /* a click outside closes it */
}

/* --- Files ------------------------------------------------------------------------- */
static void finish_pending(void);

static void reset_view(void) {
    scroll_y = scroll_x = 0;
    sticky_x = -1;
    layout_invalidate_all();
    relayout();
}

static void open_file(const char *file) {
    int r;
    if (c_ends_with(file, ".txt")) {
        r = doc_import_txt(file);
        if (r == 0) c_notify("Text imported. Use Save As to keep it as a PageBird document.");
    } else {
        r = doc_load(file);
        if (r == -2 && !c_ends_with(file, ".page")) {
            r = doc_import_txt(file);
            if (r == 0) c_notify("This is not a PageBird document, so it was opened as plain text.");
        }
    }
    if (r == -1) c_notify("Could not open the file. Does it exist?");
    else if (r == -2) c_notify("This file is not a PageBird document (or it is damaged).");
    if (r < 0) { doc_new(); reset_view(); return; }       /* (the start screen stays) */
    c_office_recent_remember(file);
    leave_start();
    reset_view();
}

static int save_to(const char *file) {
    int r = doc_save(file);
    if (r == 0) {
        char t[300];
        snprintf(t, sizeof(t), "Saved \"%s\"", c_path_name(file));
        c_notify(t);
        c_office_recent_remember(file);
        return 0;
    }
    c_notify("Could not save here. The old file is unchanged.");
    return -1;
}

static void insert_picture_from(const char *file) {
    int r = insert_picture(file);
    if (r == -1) c_notify("Could not open the picture.");
    else if (r == -2) c_notify("This picture cannot be read. PNG, JPEG, GIF and BMP work.");
    else after_change();
}

/* the system's Open and Save windows (they wait until the user has chosen) */
static void run_sys_dialog(void) {
    int d = sys_want;
    char out[256], sug[256];
    sys_want = 0;
    if (d == D_OPEN) {
        if (c_open_dialog(&win, "Open", "page txt", out, sizeof(out))) open_file(out);
        else pending = A_NONE;
    } else if (d == D_PICTURE) {
        if (c_open_dialog(&win, "Insert Picture", "png jpg jpeg gif bmp", out, sizeof(out))) insert_picture_from(out);
    } else {
        char *dot;
        snprintf(sug, sizeof(sug), "%s", doc_path[0] ? doc_path : "Untitled.page");
        if (d == D_EXPORT) {
            dot = strrchr(sug, '.');
            if (dot && dot > strrchr(sug, '/')) *dot = 0;
            strncat(sug, ".txt", sizeof(sug) - strlen(sug) - 1);
        }
        if (!c_save_dialog(&win, d == D_EXPORT ? "Export as Text" : "Save As", sug, out, sizeof(out))) pending = A_NONE;
        else {
            if (!strrchr(c_path_name(out), '.')) strncat(out, d == D_EXPORT ? ".txt" : ".page", sizeof(out) - strlen(out) - 1);
            if (d == D_EXPORT || c_ends_with(out, ".txt")) {
                if (doc_export_txt(out) == 0) c_notify("Exported as plain text (without formatting).");
                else c_notify("Could not export here. Does the folder exist?");
                pending = A_NONE;
            } else if (save_to(out) == 0) finish_pending();
            else pending = A_NONE;
        }
    }
    ui.clicked = ui.down = 0;               /* (the window ate the mouse and the keys) */
    ui.mx = ui.my = -10000;                 /* nothing lights up until the mouse moves again */
    ui.key = 0;
    present_all = 1;
    dirty |= D_ALL;
}

/* --- Start screen: choose a template first (like PowerBird) ------------------------- */
#define NSTART 5
static const char *const start_names[NSTART] = {"Blank Document", "Letter", "Report", "To-Do List", "Take a Tour"};
static uint32_t *start_pics[NSTART];

static void start_doc(int t) {
    if (t == 0) doc_new();
    else if (t == NSTART - 1) doc_sample();
    else doc_template(t - 1);
}

/* the top of the first page of every template, small (made once, before a document is open) */
static void start_pictures(void) {
    int S = win.scale, old_zoom = zoom;
    CWindow off;
    Pos none = {0, 0};
    memset(&off, 0, sizeof(off));
    zoom = 100;
    off.id = -1;
    off.scale = S;
    off.w = page_w();
    off.h = off.w * C_OFFICE_TILE_H / C_OFFICE_TILE_W;
    off.pw = off.w * S;
    off.ph = off.h * S;
    off.pixels = malloc((size_t)off.pw * off.ph * 4);
    for (int t = 0; t < NSTART && off.pixels; t++) {
        start_doc(t);
        layout_invalidate_all();
        relayout();
        for (long i = 0; i < (long)off.pw * off.ph; i++) off.pixels[i] = 0xFFFFFFFFu;
        c_clip(&off, 0, 0, 0, 0);
        for (int i = 0; i < npara; i++)
            if (paras[i].nln) draw_para_lines(&off, 0, -page_top(0), i, 0, off.h, none, none, 0);
        start_pics[t] = pic_scale(off.pixels, off.pw, off.ph, C_OFFICE_TILE_W * S, C_OFFICE_TILE_H * S);
    }
    free(off.pixels);
    zoom = old_zoom;
    doc_new();
}

static void leave_start(void) {
    if (!start_screen) return;
    start_screen = 0;
    present_all = 1;
    dirty |= D_ALL;
}

static void draw_start(void) {
    const char *rec[C_OFFICE_RECENT];
    COfficeStart st;
    int r;
    for (int i = 0; i < nrecent; i++) rec[i] = recent[i];
    memset(&st, 0, sizeof(st));
    st.app_name = "PageBird";
    st.subtitle = "Choose a template for your new document";
    st.names = start_names;
    st.pictures = start_pics;
    st.count = NSTART;
    st.recent = rec;
    st.recent_count = nrecent;
    c_office_input(&of, &ui);
    r = c_office_start(&of, &st);
    if (r == C_OFFICE_START_OPEN) open_dialog(D_OPEN);
    else if (r >= C_OFFICE_START_RECENT && r - C_OFFICE_START_RECENT < nrecent) {
        snprintf(open_later, sizeof(open_later), "%s", recent[r - C_OFFICE_START_RECENT]);
        open_file(open_later);
    } else if (r >= 0 && r < NSTART) {
        start_doc(r);
        reset_view();
        leave_start();
    }
}

static void do_action(int a) {
    switch (a) {
    case A_NEW:                         /* the start screen with the templates */
        start_screen = 1;
        load_recent();
        present_all = 1;
        dirty |= D_ALL;
        break;
    case A_OPEN: open_dialog(D_OPEN); break;
    case A_RECENT: open_file(open_later); break;
    case A_EXAMPLE: doc_sample(); leave_start(); break;
    case A_LETTER: case A_REPORT: case A_TODO: doc_template(a - A_LETTER); leave_start(); break;
    case A_CLOSE: exit(0);
    }
}

static void finish_pending(void) {
    int a = pending;
    pending = A_NONE;
    if (a) do_action(a);
}

static void ask_or_do(int a) {
    if (modified) { pending = a; dialog = D_ASK; c_office_popup_close(&of); return; }
    do_action(a);
}

static void dialog_rect(int *dx, int *dy, int *dw, int *dh) {
    if (dialog == D_FIND) {             /* top right, so the found words stay visible */
        *dw = find_replace ? 480 : 400;
        *dh = find_replace ? 192 : 146;
        *dx = win.w - *dw - 24;
        *dy = TB_H + 12;
        return;
    }
    *dw = 520;                          /* the question card of the office layout (c_office_ask) */
    *dh = 165;
    *dx = (win.w - *dw) / 2;
    *dy = (win.h - 160) / 2;
}

static void draw_dialog(void) {
    int dw, dh, dx, dy;
    CColor bg = c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(250, 250, 252);
    if (!dialog) return;
    dialog_rect(&dx, &dy, &dw, &dh);
    if (dialog == D_FIND) {
        c_round_rect(&win, dx + 1, dy + 6, dw, dh, 16, C_RGBA(0, 0, 0, 40));
        c_round_rect(&win, dx, dy, dw, dh, 16, bg);
        c_round_outline(&win, dx, dy, dw, dh, 16, c_theme.line);
        int by = dy + dh - 50, rx = dx + dw - 20, go = 0, rep = 0, all = 0;
        c_text(&win, dx + 22, dy + 16, find_replace ? "Find and replace" : "Find", C_FONT_BOLD, c_theme.text);
        if (c_textfield(&win, &ui, 1, dx + 22, dy + 44, dw - 44, find_what, sizeof(find_what), "What to look for")) { go = 1; ui.focus = 1; }
        if (find_replace && c_textfield(&win, &ui, 2, dx + 22, dy + 90, dw - 44, replace_with, sizeof(replace_with), "Replace with")) {
            rep = 1; ui.focus = 2;
        }
        rx -= 110;
        if (c_button(&win, &ui, rx, by, 110, 32, "Find Next", 1)) go = 1;
        if (find_replace) {
            rx -= 98;
            if (c_button(&win, &ui, rx, by, 90, 32, "Replace", 0)) rep = 1;
            rx -= 118;
            if (c_button(&win, &ui, rx, by, 110, 32, "Replace All", 0)) all = 1;
        }
        if (c_button(&win, &ui, dx + 20, by, 80, 32, "Close", 0)) { dialog = D_NONE; dirty |= D_OVERLAY; return; }
        if (!find_what[0] && (go || rep || all)) { c_notify("Type what to look for first."); return; }
        if (rep) { replace_sel(find_what, replace_with); find_next(); }
        else if (all) {
            int n = replace_all(find_what, replace_with);
            char t[200];
            if (n) snprintf(t, sizeof(t), "Replaced %d %s.", n, n == 1 ? "time" : "times");
            else snprintf(t, sizeof(t), "\"%s\" was not found.", find_what);
            c_notify(t);
        } else if (go) find_next();
        if (go || rep || all) { after_change(); dirty |= D_ALL | D_OVERLAY; }
        return;
    }
    if (dialog == D_ASK) {
        char t[200];
        int r;
        snprintf(t, sizeof(t), "Save the changes to \"%s\"?", doc_path[0] ? c_path_name(doc_path) : "Untitled");
        c_office_input(&of, &ui);
        if (!ask_whole) c_clip(&win, dx, dy, dw, dh);   /* the window behind is darkened once, not every time */
        r = c_office_ask(&of, t, "Otherwise they will be lost.", "Save", "Don't Save");
        c_clip(&win, 0, 0, 0, 0);
        if (r == 1) {
            dialog = D_NONE;
            if (doc_path[0]) { if (save_to(doc_path) == 0) finish_pending(); else pending = A_NONE; }
            else open_dialog(D_SAVE);           /* pending goes on after saving */
        } else if (r == 2) { dialog = D_NONE; modified = 0; finish_pending(); }
        else if (r == 3) { dialog = D_NONE; pending = A_NONE; }
        if (r) dirty |= D_OVERLAY;
    }
}


/* An open list or dialog: the window under it is kept once (backdrop), then only
   the list or dialog is drawn again on every mouse move or key. */
static uint32_t *backdrop;
static long backdrop_cap;
static int backdrop_ok, backdrop_dimmed, ov_on, ov_x, ov_y, ov_w, ov_h;

static void overlay_rect(int *x, int *y, int *w, int *h) {
    if (of.popup) { *x = of.popup_x - 3; *y = of.popup_y - 2; *w = of.popup_w + 6; *h = of.popup_h + 8; return; }
    dialog_rect(x, y, w, h);
    if (dialog == D_ASK) return;        /* (its shadow is inside) */
    *x -= 2; *y -= 2; *w += 6; *h += 12;
}

static void restore_rect(int x, int y, int w, int h) {
    int S = win.scale, x0 = x * S, y0 = y * S, x1 = (x + w) * S, y1 = (y + h) * S;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > win.pw) x1 = win.pw;
    if (y1 > win.ph) y1 = win.ph;
    for (int j = y0; j < y1 && x1 > x0; j++)
        memcpy(win.pixels + (long)j * win.pw + x0, backdrop + (long)j * win.pw + x0, (size_t)(x1 - x0) * 4);
}

/* ribbon and status bar; while a popup or question is open they only look, without the mouse */
static void draw_bars(void) {
    dead = ui;
    dead.mx = dead.my = -10000;
    dead.clicked = dead.down = dead.right_clicked = 0;
    dead.key = dead.wheel = 0;
    c_office_input(&of, (of.popup || dialog) ? &dead : &ui);
    draw_ribbon();
    if (tab_fading) {
        int a = fade_alpha(tab_t0, TAB_MS), S = win.scale;
        if (a >= 256) tab_fading = 0;
        else fade_rect(tab_old, win.pw, 0, tab_r0, 0, tab_r0 / S, win.w, (tab_r1 - tab_r0) / S, a);
    }
    draw_status();
    c_office_input(&of, &ui);
}

static void draw_base(void) {
    caret_on = 0;
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    draw_desk(TB_H, win.h - ST_H);
    draw_bars();
    record_drawn();
}

/* a dialog dims the window behind it (cheap: once, on the kept copy) */
static void dim_pixels(uint32_t *p, long n) {
    for (long i = 0; i < n; i++) {
        uint32_t v = p[i];
        p[i] = (v & 0xFF000000u) | (((v & 0xFEFEFEu) >> 1) + ((v & 0xFCFCFCu) >> 2));
    }
}

/* returns 1 if the whole window was drawn again, else 0 */
static int draw(int what) {
    int whole = 0;
    if (what & D_ALL) backdrop_ok = 0;
    if (start_screen) {
        backdrop_ok = ov_on = caret_on = 0;
        draw_start();
        update_title();
        return 1;
    }
    if (of.popup || dialog) {
        long n = (long)win.pw * win.ph;
        int dim = dialog && dialog != D_FIND;       /* the find box leaves the pages bright */
        if (!backdrop_ok || dim != backdrop_dimmed) {
            if (backdrop_ok && !backdrop_dimmed) restore_rect(0, 0, win.w, win.h);
            else draw_base();
            if (n > backdrop_cap) { backdrop_cap = n; free(backdrop); backdrop = malloc(n * 4); }
            if (!backdrop) { backdrop_cap = 0; draw_base(); draw_popup(); draw_dialog(); return 1; }
            if (dim && dialog != D_ASK) dim_pixels(win.pixels, n);     /* (the question darkens itself) */
            memcpy(backdrop, win.pixels, n * 4);
            backdrop_ok = 1;
            backdrop_dimmed = dim;
            whole = 1;
        } else if (ov_on) restore_rect(ov_x, ov_y, ov_w, ov_h);
        caret_on = 0;
        overlay_rect(&ov_x, &ov_y, &ov_w, &ov_h);
        ov_on = 1;
        ask_whole = whole;
        draw_popup();
        draw_dialog();
        if (of.popup || dialog) overlay_rect(&ov_x, &ov_y, &ov_w, &ov_h);     /* (drawing a dialog may close it) */
        {   /* a new popup (or the find box) fades in over the kept window */
            int id = of.popup ? of.popup : dialog == D_FIND ? 100 : 0;
            if (id != pop_id) { pop_id = id; pop_fading = id != 0; pop_t0 = c_millis(); }
            if (pop_fading) {
                int a = fade_alpha(pop_t0, POP_MS);
                if (a >= 256 || !backdrop_ok || backdrop_dimmed) pop_fading = 0;
                else fade_rect(backdrop, win.pw, 0, 0, ov_x, ov_y, ov_w, ov_h, a);
            }
        }
        update_title();
        return whole;
    }
    if (ov_on) {                            /* a list or dialog just closed */
        ov_on = 0;
        pop_id = pop_fading = 0;
        if (backdrop_ok && !backdrop_dimmed && !(what & D_ALL)) {
            restore_rect(ov_x, ov_y, ov_w, ov_h);
            caret_on = 0;
            what |= D_EDIT;
        } else what = D_ALL;
        backdrop_ok = 0;
    }
    if (what & D_ALL) {
        draw_base();
        update_title();
        caret_show();
        return 1;
    }
    if (caret_on) caret_hide();
    if (what & D_DOC) {
        int y0 = 0, y1 = 0, r;
        shift_desk();
        r = doc_band(&y0, &y1);
        if (r == 2) { y0 = TB_H; y1 = win.h - ST_H; }
        if (r) {
            if (y0 < TB_H) y0 = TB_H;
            if (y1 > win.h - ST_H) y1 = win.h - ST_H;
            draw_desk(y0, y1);
        }
        record_drawn();
    }
    if (what & D_BAR) {
        c_clip(&win, 0, 0, 0, 0);
        raw_fill(0, 0, win.w, TB_H, c_theme.background);
        raw_fill(0, win.h - ST_H, win.w, ST_H, c_theme.background);
        draw_bars();
    }
    update_title();
    caret_show();
    return 0;
}

/* --- Moving the caret ------------------------------------------------------------- */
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

static void vertical(int dir, int page) {
    Para *p;
    Line *l = cur_line(&p);
    int li = line_of(p, cur.b);
    if (sticky_x < 0) sticky_x = x_at(p, l, cur.b);
    if (page) {
        int y = l->y + dir * (view_h() - 40);
        cur = hit_doc(sticky_x + Z(MARGIN_X), y);
        scroll_y += dir * (view_h() - 40);
        return;
    }
    li += dir;
    if (li < 0) {
        if (cur.p == 0) { cur.b = 0; return; }
        cur.p--;
        p = &paras[cur.p];
        li = p->nln - 1;
    } else if (li >= p->nln) {
        if (cur.p == npara - 1) { cur.b = p->n; return; }
        cur.p++;
        p = &paras[cur.p];
        li = 0;
    }
    cur.b = hit_line(p, &p->ln[li], sticky_x);
}

static void move_caret(int k, int shift, int ctrl) {
    Para *p = &paras[cur.p];
    if (!shift && has_sel() && (k == K_LEFT || k == K_RIGHT)) {
        Pos a, b;
        sel_range(&a, &b);
        cur = anc = k == K_LEFT ? a : b;
        sticky_x = -1;
        return;
    }
    switch (k) {
    case K_LEFT:
        if (cur.b > 0) cur.b = ctrl ? word_left(p, cur.b) : prev_char(p, cur.b);
        else if (cur.p > 0) { cur.p--; cur.b = paras[cur.p].n; }
        break;
    case K_RIGHT:
        if (cur.b < p->n) cur.b = ctrl ? word_right(p, cur.b) : next_char(p, cur.b);
        else if (cur.p < npara - 1) { cur.p++; cur.b = 0; }
        break;
    case K_UP: vertical(-1, 0); break;
    case K_DOWN: vertical(1, 0); break;
    case K_PAGE_UP: vertical(-1, 1); break;
    case K_PAGE_DOWN: vertical(1, 1); break;
    case K_HOME:
        if (ctrl) { cur.p = 0; cur.b = 0; }
        else cur.b = p->ln[line_of(p, cur.b)].start;
        break;
    case K_END:
        if (ctrl) { cur.p = npara - 1; cur.b = paras[cur.p].n; }
        else {
            int li = line_of(p, cur.b);
            cur.b = li == p->nln - 1 ? p->n : prev_char(p, p->ln[li].end);
        }
        break;
    }
    if (k != K_UP && k != K_DOWN && k != K_PAGE_UP && k != K_PAGE_DOWN) sticky_x = -1;
    if (!shift) anc = cur;
}

static void select_word(Pos at) {
    Para *p = &paras[at.p];
    int a = at.b, b = at.b;
    if (a < p->n && p->t[a] == ' ') {
        while (a > 0 && p->t[a - 1] == ' ') a--;
        while (b < p->n && p->t[b] == ' ') b++;
    } else {
        while (a > 0 && p->t[a - 1] != ' ') a = prev_char(p, a);
        while (b < p->n && p->t[b] != ' ') b = next_char(p, b);
    }
    anc.p = cur.p = at.p;
    anc.b = a;
    cur.b = b;
}

/* --- Find --------------------------------------------------------------------------- */
static void find_next(void) {
    Pos a, b, from;
    sel_range(&a, &from);                   /* look after the caret (or after the marked words) */
    if (find_text(find_what, from, &a, &b)) { anc = a; cur = b; sticky_x = -1; }
    else {
        char t[200];
        snprintf(t, sizeof(t), "\"%s\" was not found.", find_what);
        c_notify(t);
    }
}

/* --- Commands ------------------------------------------------------------------------ */
static void set_zoom(int z) {
    int keep = scroll_y * 100 / (zoom ? zoom : 100);
    zoom = z;
    layout_invalidate_all();
    relayout();
    scroll_y = keep * zoom / 100;
    clamp_scroll();
}

/* "Page Width": the page as wide as the window allows (the default: the page has priority) */
static int fit_zoom(void) {
    int z = (win.w - 48) * 100 / PAGE_W;
    return z < 50 ? 50 : z > 200 ? 200 : z;
}
static void refit(void) {
    if (fit_width && zoom != fit_zoom()) set_zoom(fit_zoom());
}

static void zoom_step(int dir) {
    int i = 0;
    while (i < NZOOMS - 1 && zooms[i] < zoom) i++;
    if (dir > 0 && zooms[i] <= zoom && i < NZOOMS - 1) i++;
    if (dir < 0 && i > 0) i--;
    set_zoom(zooms[i]);
}

static void after_change(void) {
    relayout();
    ensure_visible();
    dirty |= D_EDIT;
}

static void command(int c) {
    c_office_popup_close(&of);
    switch (c) {
    case C_NEW: ask_or_do(A_NEW); break;
    case C_OPEN: ask_or_do(A_OPEN); break;
    case C_EXAMPLE: ask_or_do(A_EXAMPLE); break;
    case C_SAVE: if (doc_path[0]) save_to(doc_path); else open_dialog(D_SAVE); break;
    case C_SAVEAS: open_dialog(D_SAVE); break;
    case C_EXPORT: open_dialog(D_EXPORT); break;
    case C_CLOSE: ask_or_do(A_CLOSE); break;
    case C_UNDO: if (!undo()) c_notify("Nothing to undo."); layout_invalidate_all(); break;
    case C_REDO: if (!redo()) c_notify("Nothing to redo."); layout_invalidate_all(); break;
    case C_CUT: cut_sel(); break;
    case C_COPY: copy_sel(); break;
    case C_PASTE: if (clip_empty()) c_notify("The clipboard is empty. Copy some text first."); else paste(); break;
    case C_SELALL: anc.p = 0; anc.b = 0; cur.p = npara - 1; cur.b = paras[cur.p].n; break;
    case C_WORDS: {
        char t[96];
        int chars = 0;
        for (int i = 0; i < npara; i++) chars += paras[i].chars;
        snprintf(t, sizeof(t), "%d words, %d characters, %d %s", total_words(), chars, npages, npages == 1 ? "page" : "pages");
        c_notify(t);
        break;
    }
    case C_BOLD: apply_style(fn_flag, sel_all_have(ST_BOLD) ? -ST_BOLD : ST_BOLD); break;
    case C_ITALIC: apply_style(fn_flag, sel_all_have(ST_ITALIC) ? -ST_ITALIC : ST_ITALIC); break;
    case C_UNDER: apply_style(fn_flag, sel_all_have(ST_UNDER) ? -ST_UNDER : ST_UNDER); break;
    case C_STRIKE: apply_style(fn_flag, sel_all_have(ST_STRIKE) ? -ST_STRIKE : ST_STRIKE); break;
    case C_BIGGER: if (paras[cur.p].pic && !has_sel()) pic_grow(1); else apply_style(fn_grow, 1); break;
    case C_SMALLER: if (paras[cur.p].pic && !has_sel()) pic_grow(-1); else apply_style(fn_grow, -1); break;
    case C_PICTURE: open_dialog(D_PICTURE); return;
    case C_NORMAL: case C_TITLE: case C_H1: case C_H2: case C_H3: set_kind(c - C_NORMAL); break;
    case C_AL_L: case C_AL_C: case C_AL_R: case C_AL_J: set_align(c - C_AL_L); break;
    case C_FONT0: case C_FONT1: case C_FONT2: case C_FONT3: apply_style(fn_family, c - C_FONT0); break;
    case C_PAGEBREAK: insert_page_break(); break;
    case C_BULLET: toggle_list(LS_BULLET); break;
    case C_NUMBER: toggle_list(LS_NUMBER); break;
    case C_SYM_DASH: insert_text("\xE2\x80\x94"); break;
    case C_SYM_EURO: insert_text("\xE2\x82\xAC"); break;
    case C_SYM_COPY: insert_text("\xC2\xA9"); break;
    case C_SYM_ARROW: insert_text("\xE2\x86\x92"); break;
    case C_SYM_DEGREE: insert_text("\xC2\xB0"); break;
    case C_SYM_BULLET: insert_text("\xE2\x80\xA2"); break;
    case C_ZOOM_IN: fit_width = 0; zoom_step(1); break;
    case C_ZOOM_OUT: fit_width = 0; zoom_step(-1); break;
    case C_ZOOM_100: fit_width = 0; set_zoom(100); break;
    case C_ZOOM_FIT: fit_width = 1; refit(); break;
    case C_TPL_LETTER: case C_TPL_REPORT: case C_TPL_TODO:
        ask_or_do(A_LETTER + (c - C_TPL_LETTER));
        break;
    case C_FIND: case C_REPLACE:
        if (has_sel()) {                    /* the marked words are what to look for */
            Pos a, b;
            sel_range(&a, &b);
            if (a.p == b.p && b.b - a.b < (int)sizeof(find_what)) {
                memcpy(find_what, paras[a.p].t + a.b, b.b - a.b);
                find_what[b.b - a.b] = 0;
            }
        }
        find_replace = c == C_REPLACE;
        open_dialog(D_FIND);
        dirty |= D_ALL;
        return;
    case C_FIND_NEXT: if (!find_what[0]) { command(C_FIND); return; } find_next(); break;
    case C_SUPER: apply_style(fn_script, sel_all_have(ST_SUPER) ? 0 : ST_SUPER); break;
    case C_SUB: apply_style(fn_script, sel_all_have(ST_SUB) ? 0 : ST_SUB); break;
    case C_HILITE: apply_style(fn_hilite, styles[cur_style()].hl ? 0 : (int)(last_marker & 0xFFFFFF)); break;
    case C_CLEAR: clear_format(); break;
    case C_UPPER: change_case(0); break;
    case C_LOWER: change_case(1); break;
    case C_TITLECASE: change_case(2); break;
    case C_SP100: case C_SP115: case C_SP150: case C_SP200: set_spacing(spacing_rows[c - C_SP100]); break;
    case C_INDENT: change_indent(1); break;
    case C_OUTDENT: change_indent(-1); break;
    case C_CHECK: toggle_list(LS_CHECK); break;
    case C_DATE: case C_TIME: {
        char t[40];
        date_text(t, sizeof(t), c == C_TIME);
        insert_text(t);
        break;
    }
    }
    if (c != C_SAVE && c != C_SAVEAS && c != C_EXPORT && c != C_WORDS && c != C_COPY && c != C_FIND_NEXT) undo_break();
    if (c != C_ZOOM_IN && c != C_ZOOM_OUT && c != C_ZOOM_100 && c != C_ZOOM_FIT) after_change();
    else dirty |= D_ALL;
    dirty |= D_EDIT;
}

/* --- Keys ----------------------------------------------------------------------------- */
static void key(int k, int mods) {
    int ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT, alt = mods & MOD_ALT;
    if (ctrl && !alt) {
        int c = k < 0x100 ? tolower(k) : k;
        switch (c) {
        case 'n': command(shift ? C_NUMBER : C_NEW); return;
        case 'f': command(C_FIND); return;
        case 'h': command(shift ? C_HILITE : C_REPLACE); return;
        case 'g': command(C_FIND_NEXT); return;
        case 'm': command(shift ? C_OUTDENT : C_INDENT); return;
        case '.': command(C_SUPER); return;
        case ',': command(C_SUB); return;
        case ' ': command(C_CLEAR); return;
        case 'o': command(C_OPEN); return;
        case 's': command(shift ? C_SAVEAS : C_SAVE); return;
        case 'w': command(C_CLOSE); return;
        case 'z': command(shift ? C_REDO : C_UNDO); return;
        case 'y': command(C_REDO); return;
        case 'x': command(shift ? C_STRIKE : C_CUT); return;
        case 'c': command(shift ? C_CHECK : C_COPY); return;
        case 'v': command(C_PASTE); return;
        case 'a': command(C_SELALL); return;
        case 'b': command(C_BOLD); return;
        case 'i': command(C_ITALIC); return;
        case 'u': command(C_UNDER); return;
        case 'l': command(shift ? C_BULLET : C_AL_L); return;
        case 'e': command(C_AL_C); return;
        case 'r': command(C_AL_R); return;
        case 'j': command(C_AL_J); return;
        case '0': command(C_NORMAL); return;
        case '1': command(C_H1); return;
        case '2': command(C_H2); return;
        case '3': command(C_H3); return;
        case ']': case '>': command(C_BIGGER); return;
        case '[': case '<': command(C_SMALLER); return;
        case '+': case '=': command(C_ZOOM_IN); return;
        case '-': command(C_ZOOM_OUT); return;
        case K_ENTER: command(C_PAGEBREAK); return;
        case K_BACKSPACE: delete_back(1); after_change(); return;
        case K_DELETE: delete_fwd(1); after_change(); return;
        case K_LEFT: case K_RIGHT: case K_HOME: case K_END: case K_UP: case K_DOWN:
            break;
        default: return;
        }
    }
    switch (k) {
    case K_LEFT: case K_RIGHT: case K_UP: case K_DOWN:
    case K_HOME: case K_END: case K_PAGE_UP: case K_PAGE_DOWN:
        move_caret(k, shift, ctrl);
        typing_style = -1;
        undo_break();
        break;
    case K_ENTER: enter_key(); break;
    case K_BACKSPACE: delete_back(0); break;
    case K_DELETE: delete_fwd(0); break;
    case K_F3: command(shift ? C_TITLECASE : C_FIND_NEXT); return;
    case K_TAB: {                           /* in a list (or several lines marked): a level in or out */
        Pos a, b;
        sel_range(&a, &b);
        if (shift) { change_indent(-1); break; }
        if (a.p != b.p || (paras[cur.p].list && cur.b == 0)) { change_indent(1); break; }
        insert_text("    ");
        break;
    }
    case K_ESC: anc = cur; break;
    default:
        if ((k >= 32 && k < 0x100 && k != 127) || k >= 0xA0) {
            char s[5];
            s[c_utf8_encode(s, k)] = 0;
            insert_text(s);
            if (k == ' ') undo_break();
        } else return;
    }
    after_change();
}

/* --- Mouse --------------------------------------------------------------------------- */
static int in_desk(int y) { return y >= TB_H && y < win.h - ST_H; }

static Pos mouse_pos(int x, int y) {
    return hit_doc(x - page_x(), y - page_oy());
}

static void mouse_down(const CEvent *e) {
    unsigned long long now = c_millis();
    if (of.popup || !in_desk(e->y)) return;         /* (the ribbon reacts when the button is let go) */
    if (paras[cur.p].pic && !has_sel()) {  /* the handle of the marked picture: drag to resize */
        Para *p = &paras[cur.p];
        int pw, ph, x = page_x() + Z(MARGIN_X) + para_indent(p) + p->ln[0].x, y = p->ln[0].y + page_oy() + Z(6);
        pic_size(p, &pw, &ph);
        if (abs(e->x - (x + pw)) <= 8 && abs(e->y - (y + ph)) <= 8) {
            undo_push(0);
            undo_break();
            resizing = cur.p;
            resize_x = x;
            return;
        }
    }
    if (now - last_click < 450 && abs(e->x - last_cx) < 5 && abs(e->y - last_cy) < 5) click_count++;
    else click_count = 1;
    last_click = now; last_cx = e->x; last_cy = e->y;
    cur = mouse_pos(e->x, e->y);
    {   /* a click on the box of a checklist ticks it */
        Para *p = &paras[cur.p];
        int x = e->x - page_x() - Z(MARGIN_X) - para_indent(p), y = e->y - page_oy();
        if (p->list == LS_CHECK && p->nln && y >= p->ln[0].y && y < p->ln[0].y + p->ln[0].h && x >= -Z(36) && x < -Z(2)) {
            toggle_check(cur.p);
            anc = cur;
            dragging = 0;
            after_change();
            return;
        }
    }
    if (click_count == 2) select_word(cur);
    else if (click_count >= 3) { anc.p = cur.p; anc.b = 0; cur.b = paras[cur.p].n; }
    else if (!(e->mods & MOD_SHIFT)) anc = cur;
    dragging = click_count == 1;
    typing_style = -1;
    sticky_x = -1;
    undo_break();
    dirty |= D_EDIT;
}

static void mouse_move(const CEvent *e) {
    if (resizing >= 0 && resizing < npara && paras[resizing].pic) {
        Para *p = &paras[resizing];
        int w = (e->x - resize_x) * 100 / (zoom ? zoom : 100);
        p->pic_w = w < 16 ? 16 : w > Z0_TEXT_W ? Z0_TEXT_W : w;
        p->valid = 0;
        relayout();
        dirty |= D_EDIT;
        return;
    }
    if (dragging) {
        int y = e->y;
        if (y < TB_H) scroll_y -= (TB_H - y) / 2 + 8;
        if (y >= win.h - ST_H) scroll_y += (y - win.h + ST_H) / 2 + 8;
        clamp_scroll();
        cur = mouse_pos(e->x, y);
        dirty |= D_EDIT;
        return;
    }
}

static void right_click(const CEvent *e) {
    if (!in_desk(e->y) || of.popup) return;
    if (!has_sel()) { cur = anc = mouse_pos(e->x, e->y); typing_style = -1; }
    else {
        Pos p = mouse_pos(e->x, e->y), a, b;
        sel_range(&a, &b);
        if (pos_cmp(p, a) < 0 || pos_cmp(p, b) > 0) { cur = anc = p; typing_style = -1; }
    }
    popup(P_CONTEXT, e->x, e->y);
    dirty |= D_EDIT;
}

#ifndef PGB_DEBUG
#define PGB_DEBUG 0              /* 1: time of every picture into the kernel log */
#endif

static void on_event(CEvent *ep);

/* --- Main loop -------------------------------------------------------------------------- */
int main(int argc, char **argv) {
    CEvent e;
    int caret_wait = 560;
    if (c_window_open(&win, 1000, 700, "PageBird", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    c_office_init(&of, &win, &ui, APP_COLOR);
    of.app_icon = app_icon;
    start_pictures();
    refit();
    if (argc > 1 && argv[1][0]) {
        open_file(argv[1]);
        if (!doc_path[0] && c_ends_with(argv[1], ".page")) snprintf(doc_path, sizeof(doc_path), "%s", argv[1]);
    } else {                                /* no file: first the start screen with the templates */
        start_screen = 1;
        load_recent();
    }
    relayout();
    for (;;) {
        if (sys_want) run_sys_dialog();
        if (dirty) {
            int guard = 0, whole = 0, what;
            unsigned long long t0 = c_millis(), t1;
            do { what = dirty; dirty = 0; whole |= draw(what); c_ui_end(&ui); } while (dirty && ++guard < 3);
            dirty = 0;
            t1 = c_millis();
            if (present_all) c_present(&win);
            else c_present_changes(&win);       /* (only the changed bands go to the screen) */
            present_all = 0;
            caret_wait = 560;                   /* (drawing shows the caret fresh) */
            if (PGB_DEBUG) printf("PageBird frame %d ms (draw %d, present %d) %s\n", (int)(c_millis() - t0), (int)(t1 - t0),
                                 (int)(c_millis() - t1), whole ? "all" : "part");
        }
        if (!c_event(&e, anim_busy() ? 16 : dialog || !caret_on ? 530 : caret_wait)) {
            if (anim_busy()) anim_tick();
            else if (dialog) dirty |= D_OVERLAY;     /* the text field's caret blinks */
            else caret_wait = caret_blink();
            continue;
        }
        on_event(&e);
        if (sys_want) continue;
        /* take everything that is already waiting before drawing again
           (a text field in a dialog needs one key per picture) */
        while (!dialog && !sys_want && c_event(&e, 0)) on_event(&e);
    }
}

static int is_mouse(int t) {
    return t == EV_MOUSE_DOWN || t == EV_MOUSE_UP || t == EV_MOUSE_MOVE || t == EV_RIGHT_CLICK || t == EV_WHEEL;
}

static void on_event(CEvent *ep) {
    CEvent e = *ep;
    if (start_screen) {
        switch (e.type) {
        case EV_CLOSE: if (!modified) exit(0); leave_start(); ask_or_do(A_CLOSE); break;
        case EV_RESIZE: c_window_resize(&win, e.x, e.y); refit(); clamp_scroll(); present_all = 1; break;
        case EV_REDRAW: present_all = 1; break;
        case EV_MENU:                       /* only what makes sense without a document */
            if (e.x == C_OPEN || e.x == C_CLOSE || e.x == C_EXAMPLE || (e.x >= C_TPL_LETTER && e.x <= C_TPL_TODO)) command(e.x);
            break;
        case EV_KEY:
            if (e.key == K_ESC) { leave_start(); break; }
            if ((e.mods & MOD_CTRL) && tolower(e.key) == 'o') { command(C_OPEN); break; }
            if ((e.mods & MOD_CTRL) && tolower(e.key) == 'q') { command(C_CLOSE); break; }
            c_ui_event(&ui, &e);
            break;
        default: c_ui_event(&ui, &e); break;
        }
        dirty |= D_ALL;
        return;
    }
    if (dialog == D_FIND) {                 /* the find box: the document can still be used */
        int dx, dy, dw, dh;
        dialog_rect(&dx, &dy, &dw, &dh);
        if (e.type == EV_MENU) { command(e.x); return; }
        if (e.type == EV_WHEEL) { scroll_y -= e.wheel * 60; clamp_scroll(); dirty |= D_ALL; return; }
        if (e.type == EV_MOUSE_DOWN && (e.x < dx || e.x >= dx + dw || e.y < dy || e.y >= dy + dh)) {
            dialog = D_NONE;                /* a click on the page or the ribbon closes it */
            dirty |= D_OVERLAY | D_BAR;
            c_ui_event(&ui, &e);
            mouse_down(&e);
            return;
        }
        if (e.type == EV_KEY) {
            int c = e.key < 0x100 ? tolower(e.key) : e.key;
            if (e.key == K_F3 || ((e.mods & MOD_CTRL) && c == 'g')) { command(C_FIND_NEXT); dirty |= D_ALL | D_OVERLAY; return; }
            if ((e.mods & MOD_CTRL) && (c == 'f' || c == 'h')) { command(c == 'f' ? C_FIND : C_REPLACE); return; }
            if (e.key == K_TAB && find_replace) { ui.focus = ui.focus == 1 ? 2 : 1; dirty |= D_OVERLAY; return; }
        }
    }
    if (dialog) {
        if (e.type == EV_KEY && e.key == K_ESC) { dialog = D_NONE; pending = A_NONE; }
        else if (e.type == EV_CLOSE) { dialog = D_NONE; ask_or_do(A_CLOSE); }
        else if (e.type == EV_RESIZE) { c_window_resize(&win, e.x, e.y); refit(); present_all = 1; dirty |= D_ALL; }
        else c_ui_event(&ui, &e);
        dirty |= D_OVERLAY;
        return;
    }
    if (is_mouse(e.type)) {                 /* the ribbon and the popups use the mouse through ui */
        int bar = e.y < TB_H || e.y >= win.h - ST_H;
        c_ui_event(&ui, &e);
        if (of.popup) dirty |= D_OVERLAY;
        else if (bar || bar_hot) dirty |= D_BAR;
        bar_hot = bar;
    }
    switch (e.type) {
    case EV_CLOSE: ask_or_do(A_CLOSE); dirty |= D_OVERLAY; break;
    case EV_RESIZE: c_window_resize(&win, e.x, e.y); refit(); clamp_scroll(); present_all = 1; dirty = 1; break;
    case EV_REDRAW: present_all = 1; dirty = 1; break;
    case EV_FOCUS:
        focused = e.x;
        if (!focused) { int x, y, w, h; if (caret_on) { caret_rect_points(&x, &y, &w, &h); caret_hide(); c_present_rect(&win, x, y, w, h); } }
        else dirty = D_ALL;
        break;
    case EV_KEY:
        if (of.popup) { c_office_popup_close(&of); dirty |= D_OVERLAY; if (e.key == K_ESC) break; }
        key(e.key, e.mods);
        break;
    case EV_MENU: command(e.x); break;
    case EV_MOUSE_DOWN: mouse_down(&e); break;
    case EV_MOUSE_MOVE: mouse_move(&e); break;
    case EV_MOUSE_UP: dragging = 0; resizing = -1; break;
    case EV_RIGHT_CLICK: right_click(&e); break;
    case EV_WHEEL:
        if (of.popup) { c_office_popup_close(&of); dirty |= D_OVERLAY; }
        if (e.mods & MOD_SHIFT) { scroll_x -= e.wheel * 40; clamp_scroll(); dirty |= D_DOC; }
        else { scroll_by(-e.wheel * 80); scroll_step(); }       /* (the first step at once) */
        break;
    }
}
