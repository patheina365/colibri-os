/* PowerBird -- presentations for Colibri OS: the editor window.

     +-------------------------------------------------------------+
     | File  Home  Insert  Design  Transitions  Slide Show   ↶ ↷ ▶ |  tabs
     | [ribbon: the buttons of the chosen tab, in groups]          |
     +---------+---------------------------------------------------+
     | 1 [===] |                                                   |
     | 2 [===] |            the slide (canvas)                     |
     | 3 [===] |                                                   |
     |         |---------------------------------------------------|
     |         | notes                                              |
     +---------+---------------------------------------------------+
     | Slide 2 of 5 · Midnight                                     |  status
     +-------------------------------------------------------------+

   Start with a file: powerbird /documents/talk.pbird (argv[1]). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include "powerbird.h"


/* the window follows the office layout of the SDK (the same in PowerBird, PageBird, CountBird) */
#define TABS_H C_OFFICE_TABS_H
#define TOP C_OFFICE_TOP
#define STATUS_H C_OFFICE_STATUS_H
#define PANEL_W C_OFFICE_PANEL_W
#define NOTES_H (notes_open ? 56 : 0)   /* the notes only take room when they are open */
#define BIG_H C_OFFICE_BIG_H
#define SMALL_H C_OFFICE_SMALL_H
#define TW 148                  /* slide strip pictures */
#define TH 83
#define ITEM_H (TH + 18)        /* one slide in the strip, as c_office_pages places them */
#define NOTES_ID 7

static CWindow win;
static CUi ui, dead;            /* dead: for controls behind an open menu or dialog */
static COffice office;
#define U (office.ui)           /* the input the controls look at now */
#define font_small (office.font_small)
#define font_small_bold (office.font_small_bold)
#define font_tiny (office.font_tiny)

enum { TAB_HOME, TAB_INSERT, TAB_DESIGN, TAB_TRANS, TAB_ANIM, TAB_SHOW, TABS };
#define DESIGNER_W 254          /* the Designer on the right */
static int designer_open, start_screen;
static int right_w(void) { return designer_open && !start_screen ? DESIGNER_W : 0; }
static int tab = TAB_HOME;

/* the slide on screen */
static int cv_x, cv_y, cv_w, cv_h;
static int notes_open;              /* the notes under the slide: opened with the button in the status bar */
static int panel_scroll, panel_focus;

/* selection and text editing */
static int edit = -1, caret, anchor, edit_pushed;
static unsigned long long blink_start;

/* mouse */
enum { M_NONE, M_MOVE, M_RESIZE, M_BAND, M_DRAW, M_TEXT, M_THUMB };
static int mode, handle, press_x, press_y, press_ux, press_uy, cur_ux, cur_uy, moved, pending_edit, press_hit;
static int orig_x[MAX_OBJS], orig_y[MAX_OBJS], orig_w[MAX_OBJS], orig_h[MAX_OBJS];
static int guide_x = -1, guide_y = -1;
static int insert_kind = -1;    /* shape to draw next, 100 = text box */
static int thumb_press = -1, thumb_drop = -1;
static unsigned long long last_down;
static int last_down_x, last_down_y, right_down;
static CMenu cmenu;                     /* the right-click menu, see context_menu */
static int cmenu_kind, cmenu_want;
static void context_menu(void);
static void toggle_designer(void);
static unsigned long long press_ms;     /* when the left button went down on the canvas */

/* clipboard */
static Obj clip[MAX_OBJS];
static int nclip;
static Slide *clip_slide;

/* messages */
static char message[128];
static unsigned long long message_until;

/* menus and dialogs */
enum { P_NONE, P_FILE, P_NEWSLIDE, P_LAYOUT, P_FONT, P_SIZE, P_TEXTCOLOR, P_FILL, P_LINE, P_BG, P_ALIGN };
enum { D_NONE, D_ASK, D_REPLACE };
static int dialog, ask_then;    /* ask_then: 1 quit, 2 new, 3 open, 4 sample, 5 open recent_file */
static char replace_path[400];  /* D_REPLACE: the file that is there already */
#define RECENT 4
static char recent[RECENT][256], recent_file[256];
static int nrecent;

static int present_full = 1;    /* show the whole window next time (not only the changes) */
static Slide *S(void) { return slides[cur]; }

static void msg(const char *t) {
    snprintf(message, sizeof(message), "%s", t);
    message_until = c_millis() + 2600;
}

static void update_title(void) { c_office_title(&office, path, modified); }

/* after every change of the current slide */
static unsigned long long last_touch;   /* its small picture waits until the changes pause */
static void touch(void) {
    anim_renumber(S());
    last_touch = c_millis();
    modified = 1;
    S()->thumb_dirty = 1;
    S()->version++;
}

/* --- Selection --------------------------------------------------------------- */
static int sel_count(void) { int n = 0; for (int i = 0; i < S()->n; i++) n += S()->o[i].sel; return n; }
static int first_sel(void) { for (int i = 0; i < S()->n; i++) if (S()->o[i].sel) return i; return -1; }
static void select_none(void) { for (int i = 0; i < S()->n; i++) S()->o[i].sel = 0; }
static int is_line(const Obj *o) { return o->type == O_SHAPE && (o->shape == SH_LINE || o->shape == SH_ARROWLINE); }
static int has_text(const Obj *o) { return o->type != O_IMAGE && !is_line(o); }

/* Objects the formatting buttons work on: the one being edited, else the selection */
static int target(int i) { return edit >= 0 ? i == edit : S()->o[i].sel; }
static Obj *first_target(void) {
    if (edit >= 0) return &S()->o[edit];
    int i = first_sel();
    return i >= 0 ? &S()->o[i] : 0;
}

static void fit_box(Obj *o);

static void stop_edit(void) {
    if (edit >= 0 && edit < S()->n) fit_box(&S()->o[edit]);
    edit = -1;
    edit_pushed = 0;
}

static void start_edit(int i, int at_end) {
    Obj *o = &S()->o[i];
    if (!has_text(o)) return;
    if (edit != i) stop_edit();
    select_none();
    o->sel = 1;
    edit = i;
    caret = anchor = at_end ? (int)strlen(o->text) : 0;
    edit_pushed = 0;
    blink_start = c_millis();
}

static void go_slide(int i) {
    if (i < 0) i = 0;
    if (i >= nslides) i = nslides - 1;
    if (i == cur) return;
    stop_edit();
    select_none();
    cur = i;
    select_none();
    insert_kind = -1;
    /* keep it visible in the strip */
    {
        int y = 12 + cur * ITEM_H, h = win.h - TOP - STATUS_H;
        if (y < panel_scroll) panel_scroll = y - 12;
        if (y + ITEM_H > panel_scroll + h) panel_scroll = y + ITEM_H - h + 6;
        if (panel_scroll < 0) panel_scroll = 0;
    }
}

/* --- Coordinates --------------------------------------------------------------- */
static void layout_canvas(void) {
    int ax = PANEL_W, ay = TOP, aw = win.w - PANEL_W - right_w(), ah = win.h - TOP - STATUS_H - NOTES_H;
    /* as big as fits, with a small edge all round (any size, steps of 16 keep 16:9 exact) */
    cv_w = aw - 32;
    if (cv_w > (ah - 24) * 16 / 9) cv_w = (ah - 24) * 16 / 9;
    cv_w &= ~15;
    if (cv_w < 192) cv_w = 192;
    cv_h = cv_w * 9 / 16;
    cv_x = ax + (aw - cv_w) / 2;
    cv_y = ay + (ah - cv_h) / 2;
}
static int sx(int u) { return cv_x + u * cv_w / SLIDE_W; }
static int sy(int u) { return cv_y + u * cv_w / SLIDE_W; }
static int ux(int x) { return (x - cv_x) * SLIDE_W / cv_w; }
static int uy(int y) { return (y - cv_y) * SLIDE_W / cv_w; }

/* --- Text boxes grow and shrink with their text --------------------------------- */
static void fit_box(Obj *o) {
    TLayout *L;
    int need;
    if (o->type != O_TEXT || o->role) return;
    L = malloc(sizeof(TLayout));
    if (!L) return;
    {
        Obj t = *o;
        t.valign = V_TOP;
        text_layout(&t, cv_x, cv_y, cv_w, L);
    }
    need = L->n ? L->l[L->n - 1].y + L->l[L->n - 1].h - sy(o->y) : L->lh;
    need = need * SLIDE_W / cv_w + 10;
    if (need < 30) need = 30;
    o->h = need;
    free(L);
}

/* --- Short names for the office controls of the SDK -------------------------------- */
#define hovering(x, y, w, h) c_office_hover(&office, x, y, w, h)
#define clicked(x, y, w, h) c_office_clicked(&office, x, y, w, h)
#define tint c_office_tint
#define hover_bg c_office_hover_color
#define rbtn(x, y, w, h, label, ic, state) c_office_button(&office, x, y, w, h, label, ic, state)
#define dropdown(x, y, w, h, text) c_office_dropdown(&office, x, y, w, h, text)
#define group_label(x0, x1, t) c_office_group(&office, x0, x1, t)
#define icon(id, x, y, s, c) c_office_icon(&office, id, x, y, s, c)
#define open_popup(kind, x, y) c_office_popup_open(&office, kind, x, y)
#define popup (office.popup)
#define popup_x (office.popup_x)
#define popup_y (office.popup_y)
#define popup_w (office.popup_w)
#define popup_frame(w, h) c_office_popup_frame(&office, w, h)
#define menu_item(i, h, label, hint, on) c_office_menu_item(&office, i, h, label, hint, on)

enum { I_NONE, I_DELETE = C_OFFICE_ICON_DELETE, I_PASTE = C_OFFICE_ICON_PASTE, I_CUT = C_OFFICE_ICON_CUT,
       I_COPY = C_OFFICE_ICON_COPY, I_BOLD = C_OFFICE_ICON_BOLD, I_UNDERLINE = C_OFFICE_ICON_UNDERLINE,
       I_LEFT = C_OFFICE_ICON_LEFT, I_CENTER = C_OFFICE_ICON_CENTER, I_RIGHT = C_OFFICE_ICON_RIGHT,
       I_BULLETS = C_OFFICE_ICON_BULLETS, I_VTOP = C_OFFICE_ICON_VTOP, I_VMID = C_OFFICE_ICON_VMID,
       I_VBOT = C_OFFICE_ICON_VBOT, I_FILL = C_OFFICE_ICON_FILL, I_OUTLINE = C_OFFICE_ICON_OUTLINE,
       I_FRONT = C_OFFICE_ICON_FRONT, I_BACK = C_OFFICE_ICON_BACK, I_TEXTBOX = C_OFFICE_ICON_TEXTBOX,
       I_PICTURE = C_OFFICE_ICON_PICTURE, I_PLAY = C_OFFICE_ICON_PLAY, I_PLAYCUR = C_OFFICE_ICON_PLAY_HERE,
       I_UNDO = C_OFFICE_ICON_UNDO, I_REDO = C_OFFICE_ICON_REDO, I_SAVE = C_OFFICE_ICON_SAVE,
       I_GROW = C_OFFICE_ICON_GROW, I_SHRINK = C_OFFICE_ICON_SHRINK, I_TEXTCOLOR = C_OFFICE_ICON_TEXTCOLOR,
       I_PREVIEW = C_OFFICE_ICON_PREVIEW, I_DUP = C_OFFICE_ICON_DUPLICATE, I_STAR = C_OFFICE_ICON_STAR,
       I_ALIGN = C_OFFICE_ICON_ALIGN,
       I_NEWSLIDE = C_OFFICE_ICON_APP, I_LAYOUT, I_BG, I_DESIGNER, I_NOTES };              /* PowerBird's own */

/* PowerBird's own symbols (the common ones come from the office layout of the SDK) */
static void app_icon(CWindow *w, int id, int x, int y, int s, CColor c) {
    switch (id) {
    case I_NEWSLIDE:
        c_round_outline(w, x + 2, y + s / 5, s - 8, s * 3 / 5, 3, c);
        c_fill(w, x + 5, y + s / 5 + 4, s / 3, 2, c);
        c_circle(w, x + s - 6, y + s - 7, 6, c_theme.accent);
        c_fill(w, x + s - 9, y + s - 8, 7, 2, C_RGB(255, 255, 255));
        c_fill(w, x + s - 7, y + s - 10, 2, 7, C_RGB(255, 255, 255));
        break;
    case I_LAYOUT:
        c_round_outline(w, x + 1, y + 3, s - 2, s - 6, 2, c);
        c_fill(w, x + 4, y + 6, s - 8, 3, c);
        c_fill(w, x + 4, y + 11, s / 2 - 5, s - 17, tint(150));
        c_fill(w, x + s / 2 + 1, y + 11, s / 2 - 5, s - 17, tint(150));
        break;
    case I_BG:
        c_gradient(w, x + 2, y + 3, s - 4, s - 6, c_theme.accent, c_shade(c_theme.accent, -50));
        break;
    case I_DESIGNER:            /* a slide with sparkles */
        c_round_rect(w, x + 1, y + s / 4, s * 3 / 4, s / 2 + 2, 3, c_theme.accent);
        c_fill(w, x + 5, y + s / 4 + 4, s / 3, 3, C_RGB(255, 255, 255));
        c_fill(w, x + 5, y + s / 4 + 10, s / 2 - 2, 2, C_RGBA(255, 255, 255, 180));
        gfx_shape(w, SH_STAR, x + s / 2, y, s / 2, s / 2, C_RGB(255, 196, 0), C_NONE, 0);
        gfx_shape(w, SH_STAR, x + s * 2 / 3, y + s * 2 / 3, s / 3, s / 3, C_RGB(255, 149, 0), C_NONE, 0);
        break;
    case I_NOTES:               /* a note sheet with lines */
        c_round_outline(w, x + 3, y + 2, s - 6, s - 4, 2, c);
        for (int k = 0; k < 3; k++) c_fill(w, x + 6, y + 6 + k * (s - 10) / 3, s - 12 - (k == 2) * 4, 1, c);
        break;
    }
}

static void color_button(int x, int y, int w, const char *label, int ic, CColor shown, int kind) {
    if (c_office_color_button(&office, x, y, w, label, ic, shown)) open_popup(kind, x, y + C_OFFICE_SMALL_H + 2);
}

/* --- Actions ------------------------------------------------------------------------ */
static void new_slide(int layout) {
    undo_push();
    stop_edit();
    slide_insert(cur + 1, slide_new(layout));
    slides[cur + 1]->trans = S()->trans;
    slides[cur + 1]->trans_ms = S()->trans_ms;
    go_slide(cur + 1);
    touch();
}

static void duplicate_slide(void) {
    undo_push();
    stop_edit();
    slide_insert(cur + 1, slide_copy(S()));
    go_slide(cur + 1);
    for (int i = 0; i < S()->n; i++) S()->o[i].sel = 0;
    touch();
    msg("Slide duplicated");
}

static void delete_slide(void) {
    stop_edit();
    if (nslides <= 1) { msg("The last slide stays"); return; }
    undo_push();
    slide_remove(cur);
    if (cur >= nslides) cur = nslides - 1;
    S()->thumb_dirty = 1;
    msg("Slide deleted");
}

static void delete_objects(void) {
    if (!sel_count()) return;
    undo_push();
    stop_edit();
    for (int i = S()->n - 1; i >= 0; i--) if (S()->o[i].sel) obj_remove(S(), i);
    touch();
}

static void copy_objects(void) {
    if (!sel_count()) return;
    for (int i = 0; i < nclip; i++) obj_free(&clip[i]);
    nclip = 0;
    for (int i = 0; i < S()->n; i++) if (S()->o[i].sel) obj_copy(&clip[nclip++], &S()->o[i]);
    if (clip_slide) { slide_free(clip_slide); clip_slide = 0; }
}

static void paste(void) {
    if (clip_slide && !nclip) {
        undo_push();
        slide_insert(cur + 1, slide_copy(clip_slide));
        go_slide(cur + 1);
        touch();
        return;
    }
    if (!nclip) { msg("Nothing to paste"); return; }
    undo_push();
    stop_edit();
    select_none();
    for (int i = 0; i < nclip && S()->n < MAX_OBJS; i++) {
        Obj *o = &S()->o[S()->n++];
        obj_copy(o, &clip[i]);
        o->role = R_NONE;
        o->x += 20; o->y += 20;
        clip[i].x += 20; clip[i].y += 20;
        o->sel = 1;
    }
    touch();
}

static void duplicate_objects(void) {
    if (!sel_count()) { duplicate_slide(); return; }
    copy_objects();
    paste();
}

static void arrange(int front) {
    Obj tmp[MAX_OBJS];
    int n = 0, i;
    if (!sel_count()) return;
    undo_push();
    stop_edit();
    if (front) {
        for (i = 0; i < S()->n; i++) if (!S()->o[i].sel) tmp[n++] = S()->o[i];
        for (i = 0; i < S()->n; i++) if (S()->o[i].sel) tmp[n++] = S()->o[i];
    } else {
        for (i = 0; i < S()->n; i++) if (S()->o[i].sel) tmp[n++] = S()->o[i];
        for (i = 0; i < S()->n; i++) if (!S()->o[i].sel) tmp[n++] = S()->o[i];
    }
    memcpy(S()->o, tmp, n * sizeof(Obj));
    touch();
}

/* change a setting of every target object; field: what to change */
enum { SET_FONT, SET_SIZE, SET_BOLD, SET_UNDERLINE, SET_ALIGN, SET_VALIGN, SET_BULLETS, SET_COLOR, SET_FILL, SET_LINE, SET_LINE_W, SET_GROW };
/* one size step up (+1) or down (-1) */
static int grow_size(int size, int d) {
    static const int steps[] = {8, 10, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 44, 48, 54, 60, 66, 72, 80, 88, 96, 120};
    int k, n = sizeof(steps) / sizeof(steps[0]);
    if (d > 0) { for (k = 0; k < n && steps[k] <= size; k++) continue; return k < n ? steps[k] : size; }
    for (k = n - 1; k >= 0 && steps[k] >= size; k--) continue;
    return k >= 0 ? steps[k] : size;
}

static int is_text_field(int field) {
    return field == SET_FONT || field == SET_SIZE || field == SET_GROW || field == SET_BOLD || field == SET_UNDERLINE || field == SET_COLOR;
}

/* the text look of one part */
static void set_run(Run *r, int field, long v) {
    switch (field) {
    case SET_FONT: r->font = (signed char)v; break;
    case SET_SIZE: r->size = (short)v; break;
    case SET_GROW: r->size = (short)grow_size(r->size, (int)v); break;
    case SET_BOLD: r->bold = (signed char)(v != 0); break;
    case SET_UNDERLINE: r->underline = (signed char)(v != 0); break;
    case SET_COLOR: r->color = (CColor)v; break;
    }
}

/* marked text: only the marked part gets the new look (like in PowerPoint) */
static int set_marked(int field, long v) {
    Obj *o;
    int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
    if (edit < 0 || a == b || !is_text_field(field)) return 0;
    o = &S()->o[edit];
    if (runs_split(o, a) == -1 || (b < (int)strlen(o->text) && runs_split(o, b) == -1)) {
        runs_tidy(o);
        msg("Too many different looks in this text box");
        return 1;
    }
    for (int k = 0; k < o->nruns; k++) if (o->runs[k].at >= a && o->runs[k].at < b) set_run(&o->runs[k], field, v);
    runs_tidy(o);
    fit_box(o);
    return 1;
}

/* how the text looks where the user works: at the start of the marked text, else the whole box */
static void target_style(TStyle *st) {
    Obj *t = first_target();
    if (!t) { st->font = -1; st->size = 24; st->bold = st->underline = 0; st->color = C_AUTO; return; }
    if (edit >= 0) {    /* no marked text: the character before the caret (new typing looks like it) */
        int at = caret < anchor ? caret : anchor;
        if (caret == anchor && at > 0 && t->text[at - 1] != '\n') at--;
        obj_style_at(t, at, st);
    }
    else obj_style_at(t, -1, st);
}

/* the font family of a look */
static int style_family(const Obj *t, const TStyle *st) {
    if (st->font >= 0 && st->font < family_count) return st->font;
    return t && t->role == R_TITLE ? themes[theme].title_font : themes[theme].body_font;
}

static void set_all(int field, long v) {
    int any = 0;
    for (int i = 0; i < S()->n; i++) if (target(i)) any = 1;
    if (!any) { msg("Select something on the slide first"); return; }
    if (edit < 0 || !edit_pushed) undo_push();
    if (edit >= 0) edit_pushed = 1;
    if (set_marked(field, v)) { touch(); return; }
    for (int i = 0; i < S()->n; i++) {
        Obj *o = &S()->o[i];
        if (!target(i)) continue;
        if (is_text_field(field)) {                 /* the whole box: its own look and every part */
            for (int k = 0; k < o->nruns; k++) set_run(&o->runs[k], field, v);
        }
        switch (field) {
        case SET_FONT: o->font = (int)v; break;
        case SET_SIZE: o->size = (int)v; break;
        case SET_GROW: o->size = grow_size(o->size, (int)v); break;
        case SET_BOLD: o->bold = (int)v; break;
        case SET_UNDERLINE: o->underline = (int)v; break;
        case SET_ALIGN: o->align = (int)v; break;
        case SET_VALIGN: o->valign = (int)v; break;
        case SET_BULLETS: o->bullets = (int)v; break;
        case SET_COLOR: o->color = (CColor)v; break;
        case SET_FILL: if (o->type != O_IMAGE) o->fill = (CColor)v; break;
        case SET_LINE: o->line = (CColor)v; if (v != C_NONE && o->line_w == 0) o->line_w = 3; if (v == C_NONE) o->line_w = 0; break;
        case SET_LINE_W: o->line_w = (int)v; if (v && o->line == C_NONE) o->line = C_AUTO; break;
        }
        runs_tidy(o);
        fit_box(o);
    }
    touch();
}

static void apply_layout(int l) {
    undo_push();
    stop_edit();
    select_none();
    slide_set_layout(S(), l);
    touch();
}

static void set_theme(int t) {
    if (t == theme) return;
    undo_push();
    theme = t;
    deck_dirty_all();
    modified = 1;
    msg(themes[t].name);
}

static void insert_object(int kind, int x0, int y0, int x1, int y1) {
    Obj *o;
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1, w = abs(x1 - x0), h = abs(y1 - y0);
    if (S()->n >= MAX_OBJS) { c_notify("This slide is full. Put the rest on a new slide."); return; }
    undo_push();
    stop_edit();
    select_none();
    if (kind == 100) {
        o = obj_add(S(), O_TEXT);
        if (w < 40) { w = 400; }
        o->x = x; o->y = y; o->w = w; o->h = 40;
        o->size = 24;
        fit_box(o);
        o->sel = 1;
        start_edit(S()->n - 1, 1);
        touch();
        return;
    }
    o = obj_add(S(), O_SHAPE);
    o->shape = kind;
    if (kind == SH_LINE || kind == SH_ARROWLINE) {
        if (w + h < 8) { o->x = x0 - 100; o->y = y0; o->w = 200; o->h = 0; }
        else { o->x = x0; o->y = y0; o->w = x1 - x0; o->h = y1 - y0; }
        o->line_w = 4;
    } else {
        if (w < 8 || h < 8) { w = 200; h = kind == SH_RECT || kind == SH_ROUND || kind == SH_ARROW || kind == SH_CHEVRON ? 120 : 200; x = x0 - w / 2; y = y0 - h / 2; }
        o->x = x; o->y = y; o->w = w; o->h = h;
    }
    o->sel = 1;
    touch();
}

static void insert_picture(const char *file) {
    Pic *p = pic_get(file);
    Obj *o;
    int w, h;
    if (!p || p->failed) { c_notify("Could not read this picture (PNG, JPEG, GIF or BMP)."); return; }
    if (S()->n >= MAX_OBJS) { c_notify("This slide is full. Put the rest on a new slide."); return; }
    undo_push();
    stop_edit();
    select_none();
    o = obj_add(S(), O_IMAGE);
    w = p->w; h = p->h;
    while (w > 640 || h > 400) { w = w * 4 / 5; h = h * 4 / 5; }
    if (w < 60) { h = h * 60 / (w ? w : 1); w = 60; }
    o->x = (SLIDE_W - w) / 2; o->y = (SLIDE_H - h) / 2; o->w = w; o->h = h;
    o->line = C_NONE;
    snprintf(o->image, sizeof(o->image), "%s", file);
    o->sel = 1;
    touch();
    if (!designer_open) { toggle_designer(); msg("The Designer has ideas for slides with pictures"); }
}

/* --- Recent presentations (the SDK keeps them in the settings of Colibri) ------------------ */
static void load_recent(void) { nrecent = c_office_recent_load(recent, RECENT, path); }

/* --- Saving and opening -------------------------------------------------------------- */
static void open_deck(const char *file) {
    int r = deck_load(file);
    if (r == 0) {
        dialog = 0;
        select_none();
        edit = -1;
        mode = M_NONE;
        panel_scroll = 0;
        c_office_recent_remember(file);
        start_screen = 0;
        update_title();
        msg("Opened");
    } else c_notify(r == -2 ? "This is not a PowerBird presentation." : "Could not open the presentation.");
}

/* the system's Open and Save windows wait until the user is done; the click
   that opened them must not count again afterwards */
static void after_system_dialog(void) {
    ui.clicked = 0;
    ui.down = 0;
    ui.key = 0;
    present_full = 1;
}

static void open_dialog(void) {
    char f[256];
    int ok = c_open_dialog(&win, "Open Presentation", "pbird", f, sizeof(f));
    after_system_dialog();
    if (ok) open_deck(f);
}

static void insert_picture_dialog(void) {
    char f[256];
    int ok = c_open_dialog(&win, "Insert Picture", "png jpg jpeg gif bmp", f, sizeof(f));
    after_system_dialog();
    if (ok) insert_picture(f);
}

static int save_to(const char *file);
static void then_continue(void);

/* Save As: what was waiting (ask_then) goes on after saving */
static void save_as_dialog(void) {
    char f[256];
    int ok = c_save_dialog(&win, "Save As", path[0] ? path : "Presentation.pbird", f, sizeof(f) - 8);
    after_system_dialog();
    if (!ok) { ask_then = 0; return; }
    if (!c_ends_with(f, ".pbird")) {
        FILE *e;
        strcat(f, ".pbird");                    /* the ending was added: the system window did not ask about this name */
        if (strcmp(f, path) && (e = fopen(f, "r"))) {
            fclose(e);
            snprintf(replace_path, sizeof(replace_path), "%s", f);
            dialog = D_REPLACE;
            return;
        }
    }
    if (save_to(f)) then_continue();
    else ask_then = 0;
}

/* 1 = saved */
static int save_to(const char *file) {
    int r = deck_save(file);
    if (r == 0) {
        c_office_recent_remember(file);
        msg("Saved");
        update_title();
        return 1;
    }
    c_notify("Could not save here. Is the stick full or read-only?");
    return 0;
}

/* what waited for "save the changes?" (quit, new, open, sample, open recent) */
static void then_continue(void) {
    int then = ask_then;
    ask_then = 0;
    if (then == 1) exit(0);
    if (then == 2) { deck_new(); start_screen = 1; load_recent(); }
    if (then == 3) open_dialog();
    if (then == 4) deck_sample();
    if (then == 5) open_deck(recent_file);
    update_title();
}

/* asks first when there are unsaved changes */
static void maybe_then(int what) {
    if (modified) { dialog = D_ASK; ask_then = what; return; }
    ask_then = what;
    then_continue();
}

static void do_save(void) {
    if (!path[0]) { save_as_dialog(); return; }
    save_to(path);
}

static void start_show(int from) {
    stop_edit();
    popup = 0;
    cur = show_run(&win, from);
    S()->thumb_dirty = 1;
}

/* --- Text editing --------------------------------------------------------------------- */
static Obj *E(void) { return &S()->o[edit]; }

static void edit_change(void) {
    if (!edit_pushed) { undo_push(); edit_pushed = 1; }
}

static void delete_selected_text(void) {
    int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
    char *t = E()->text;
    if (a == b) return;
    memmove(t + a, t + b, strlen(t + b) + 1);
    runs_delete(E(), a, b);
    caret = anchor = a;
}

static void insert_text(const char *s) {
    char *t, *n;
    int len, add = (int)strlen(s);
    edit_change();
    delete_selected_text();
    t = E()->text;
    len = (int)strlen(t);
    n = malloc(len + add + 1);
    memcpy(n, t, caret);
    memcpy(n + caret, s, add);
    memcpy(n + caret + add, t + caret, len - caret + 1);
    free(E()->text);
    E()->text = n;
    runs_insert(E(), caret, add);
    caret += add;
    anchor = caret;
    fit_box(E());
    touch();
}

static TLayout *edit_layout(void) {
    static TLayout L;
    text_layout(E(), cv_x, cv_y, cv_w, &L);
    return &L;
}

static int caret_line(const TLayout *L, int b) {
    int line = 0;
    for (int i = 0; i < L->n; i++) if (L->l[i].start <= b) line = i;
    return line;
}

static void edit_key(int k, int mods) {
    char *t = E()->text;
    int shift = mods & MOD_SHIFT, len = (int)strlen(t);
    blink_start = c_millis();
    if (k == K_ESC) { stop_edit(); return; }
    if (k == K_LEFT || k == K_RIGHT || k == K_HOME || k == K_END || k == K_UP || k == K_DOWN) {
        if (!shift && caret != anchor && (k == K_LEFT || k == K_RIGHT)) {
            int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
            caret = anchor = k == K_LEFT ? a : b;
            return;
        }
        if (k == K_LEFT) caret = c_utf8_prev(t, caret);
        else if (k == K_RIGHT) caret = c_utf8_next(t, -1, caret);
        else {
            TLayout *L = edit_layout();
            int line = caret_line(L, caret);
            if (k == K_HOME) caret = L->l[line].start;
            else if (k == K_END) { caret = L->l[line].end; if (line + 1 < L->n && caret == L->l[line + 1].start && caret > L->l[line].start) caret = c_utf8_prev(t, caret); }
            else {
                int x = text_x_at(E(), L, line, caret), nl = line + (k == K_UP ? -1 : 1);
                if (nl < 0) caret = 0;
                else if (nl >= L->n) caret = len;
                else caret = text_hit(E(), L, x, L->l[nl].y + 1);
            }
        }
        if (!shift) anchor = caret;
        return;
    }
    if (k == K_BACKSPACE || k == K_DELETE) {
        edit_change();
        if (caret == anchor) {
            if (k == K_BACKSPACE) { if (!caret) return; anchor = c_utf8_prev(t, caret); }
            else { if (caret >= len) return; anchor = c_utf8_next(t, -1, caret); }
        }
        delete_selected_text();
        fit_box(E());
        touch();
        return;
    }
    if (k == K_ENTER) { insert_text("\n"); return; }
    if (k == K_TAB) return;
    if ((k >= 32 && k < 0x100 && k != 127) || (k >= 0x2000 && k < 0xFFFF)) {
        char s[5];
        s[c_utf8_encode(s, k)] = 0;
        insert_text(s);
    }
}

static void select_word(void) {
    char *t = E()->text;
    int a = caret, b = caret, n = (int)strlen(t);
    while (a > 0 && t[a - 1] != ' ' && t[a - 1] != '\n') a--;
    while (b < n && t[b] != ' ' && t[b] != '\n') b++;
    anchor = a;
    caret = b;
}

/* --- Canvas: mouse ------------------------------------------------------------------------ */
static int inside(const Obj *o, int x, int y, int margin) {
    if (is_line(o)) {
        float x0 = o->x, y0 = o->y, dx = o->w, dy = o->h, l2 = dx * dx + dy * dy, t;
        float px, py;
        t = l2 > 0 ? ((x - x0) * dx + (y - y0) * dy) / l2 : 0;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        px = x0 + t * dx - x; py = y0 + t * dy - y;
        return px * px + py * py <= (float)(margin + 8) * (margin + 8);
    }
    return x >= o->x - margin && x < o->x + o->w + margin && y >= o->y - margin && y < o->y + o->h + margin;
}

static int object_at(int x, int y) {
    for (int i = S()->n - 1; i >= 0; i--) if (inside(&S()->o[i], x, y, 0)) return i;
    return -1;
}

/* the 8 handles (lines: 2) of the selected object, in window points */
static int handle_pos(const Obj *o, int h, int *hx, int *hy) {
    int x0 = sx(o->x), y0 = sy(o->y), x1 = sx(o->x + o->w), y1 = sy(o->y + o->h);
    if (is_line(o)) {
        if (h > 1) return 0;
        *hx = h ? x1 : x0; *hy = h ? y1 : y0;
        return 1;
    }
    {
        int xs[8] = {x0, (x0 + x1) / 2, x1, x1, x1, (x0 + x1) / 2, x0, x0};
        int ys[8] = {y0, y0, y0, (y0 + y1) / 2, y1, y1, y1, (y0 + y1) / 2};
        *hx = xs[h]; *hy = ys[h];
    }
    return 1;
}

static int handle_at(int mx, int my) {
    int i = first_sel(), hx, hy;
    if (i < 0 || sel_count() != 1) return -1;
    for (int h = 0; h < 8; h++)
        if (handle_pos(&S()->o[i], h, &hx, &hy) && abs(mx - hx) <= 6 && abs(my - hy) <= 6) return h;
    return -1;
}

static void remember_positions(void) {
    for (int i = 0; i < S()->n; i++) { orig_x[i] = S()->o[i].x; orig_y[i] = S()->o[i].y; orig_w[i] = S()->o[i].w; orig_h[i] = S()->o[i].h; }
}

static void canvas_down(int mx, int my, int mods) {
    int x = ux(mx), y = uy(my), hit, dbl;
    unsigned long long now = c_millis();
    dbl = now - last_down < 450 && abs(mx - last_down_x) < 5 && abs(my - last_down_y) < 5;
    last_down = now; last_down_x = mx; last_down_y = my;
    press_x = mx; press_y = my; press_ux = x; press_uy = y; cur_ux = x; cur_uy = y;
    press_ms = now;
    moved = 0;
    pending_edit = 0;
    panel_focus = 0;
    ui.focus = 0;
    if (insert_kind >= 0) { mode = M_DRAW; return; }
    if ((handle = handle_at(mx, my)) >= 0) {
        if (edit >= 0) stop_edit();
        remember_positions();
        press_hit = first_sel();
        mode = M_RESIZE;
        return;
    }
    if (edit >= 0 && inside(E(), x, y, 0)) {
        TLayout *L = edit_layout();
        int edge = 5 * SLIDE_W / cv_w;
        Obj *o = E();
        if (x < o->x + edge || x > o->x + o->w - edge || y < o->y + edge || y > o->y + o->h - edge) {
            /* on the border: move the box */
            remember_positions();
            mode = M_MOVE;
            return;
        }
        caret = text_hit(E(), L, mx, my);
        if (!(mods & MOD_SHIFT)) anchor = caret;
        if (dbl) select_word();
        blink_start = now;
        mode = M_TEXT;
        return;
    }
    hit = object_at(x, y);
    if (hit >= 0) {
        Obj *o = &S()->o[hit];
        int was = o->sel && sel_count() == 1;
        if (edit >= 0 && edit != hit) stop_edit();
        if (mods & (MOD_SHIFT | MOD_CTRL)) o->sel = !o->sel;
        else if (!o->sel) { select_none(); o->sel = 1; }
        if (dbl && has_text(o)) {
            start_edit(hit, 1);
            caret = anchor = text_hit(o, edit_layout(), mx, my);
            select_word();
            mode = M_NONE;
            return;
        }
        /* text boxes: a click goes straight into the text; shapes: the second click */
        pending_edit = has_text(o) && !(mods & (MOD_SHIFT | MOD_CTRL)) && (o->type == O_TEXT || was);
        press_hit = hit;
        remember_positions();
        mode = M_MOVE;
        return;
    }
    stop_edit();
    if (!(mods & (MOD_SHIFT | MOD_CTRL))) select_none();
    mode = M_BAND;
}

static void snap(int *dx, int *dy) {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30), i, best, tol = 7 * SLIDE_W / cv_w;
    int cand_x[3 * MAX_OBJS + 3], cand_y[3 * MAX_OBJS + 3], nx = 0, ny = 0;
    guide_x = guide_y = -1;
    for (i = 0; i < S()->n; i++) {
        Obj *o = &S()->o[i];
        int ax = orig_x[i] + *dx, ay = orig_y[i] + *dy, bx = ax + o->w, by = ay + o->h;
        if (!o->sel) {
            cand_x[nx++] = o->x; cand_x[nx++] = o->x + o->w / 2; cand_x[nx++] = o->x + o->w;
            cand_y[ny++] = o->y; cand_y[ny++] = o->y + o->h / 2; cand_y[ny++] = o->y + o->h;
            continue;
        }
        if (ax > bx) { int t = ax; ax = bx; bx = t; }
        if (ay > by) { int t = ay; ay = by; by = t; }
        if (ax < x0) x0 = ax;
        if (ay < y0) y0 = ay;
        if (bx > x1) x1 = bx;
        if (by > y1) y1 = by;
    }
    cand_x[nx++] = 0; cand_x[nx++] = SLIDE_W / 2; cand_x[nx++] = SLIDE_W;
    cand_y[ny++] = 0; cand_y[ny++] = SLIDE_H / 2; cand_y[ny++] = SLIDE_H;
    {
        int mine_x[3] = {x0, (x0 + x1) / 2, x1}, mine_y[3] = {y0, (y0 + y1) / 2, y1}, bd = tol + 1, adj = 0;
        best = -1;
        for (int a = 0; a < 3; a++)
            for (i = 0; i < nx; i++) {
                int d = cand_x[i] - mine_x[a];
                if (abs(d) < bd) { bd = abs(d); adj = d; best = cand_x[i]; }
            }
        if (best >= 0 || bd <= tol) { if (bd <= tol) { *dx += adj; guide_x = best; } }
        bd = tol + 1; adj = 0; best = -1;
        for (int a = 0; a < 3; a++)
            for (i = 0; i < ny; i++) {
                int d = cand_y[i] - mine_y[a];
                if (abs(d) < bd) { bd = abs(d); adj = d; best = cand_y[i]; }
            }
        if (bd <= tol) { *dy += adj; guide_y = best; }
    }
}

static void canvas_drag(int mx, int my, int mods) {
    int x = ux(mx), y = uy(my), dx = x - press_ux, dy = y - press_uy;
    cur_ux = x; cur_uy = y;
    if (!moved && abs(mx - press_x) + abs(my - press_y) < 4) return;
    if (mode == M_MOVE) {
        if (!moved) { undo_push(); stop_edit(); }
        moved = 1;
        pending_edit = 0;
        if (mods & MOD_SHIFT) { if (abs(dx) > abs(dy)) dy = 0; else dx = 0; }
        snap(&dx, &dy);
        for (int i = 0; i < S()->n; i++)
            if (S()->o[i].sel) { S()->o[i].x = orig_x[i] + dx; S()->o[i].y = orig_y[i] + dy; }
        touch();
    } else if (mode == M_RESIZE) {
        Obj *o = &S()->o[press_hit];
        int i = press_hit, x0 = orig_x[i], y0 = orig_y[i], x1 = orig_x[i] + orig_w[i], y1 = orig_y[i] + orig_h[i];
        if (!moved) undo_push();
        moved = 1;
        if (is_line(o)) {
            if (handle == 0) { o->x = x0 + dx; o->y = y0 + dy; o->w = x1 - o->x; o->h = y1 - o->y; }
            else { o->w = orig_w[i] + dx; o->h = orig_h[i] + dy; }
            if (mods & MOD_SHIFT) { if (abs(o->w) > abs(o->h) * 2) o->h = 0; else if (abs(o->h) > abs(o->w) * 2) o->w = 0; }
        } else {
            int corner = handle == 0 || handle == 2 || handle == 4 || handle == 6;
            if (handle == 0 || handle == 6 || handle == 7) x0 += dx;
            if (handle == 2 || handle == 3 || handle == 4) x1 += dx;
            if (handle == 0 || handle == 1 || handle == 2) y0 += dy;
            if (handle == 4 || handle == 5 || handle == 6) y1 += dy;
            if (x1 - x0 < 10) { if (handle == 0 || handle == 6 || handle == 7) x0 = x1 - 10; else x1 = x0 + 10; }
            if (y1 - y0 < 10) { if (handle == 0 || handle == 1 || handle == 2) y0 = y1 - 10; else y1 = y0 + 10; }
            if (corner && ((mods & MOD_SHIFT) || o->type == O_IMAGE) && orig_w[i] > 0 && orig_h[i] > 0) {
                int nw = x1 - x0, nh = nw * orig_h[i] / orig_w[i];
                if (handle == 0 || handle == 2) y0 = y1 - nh; else y1 = y0 + nh;
            }
            o->x = x0; o->y = y0; o->w = x1 - x0; o->h = y1 - y0;
            fit_box(o);
        }
        touch();
    } else if (mode == M_TEXT && edit >= 0) {
        caret = text_hit(E(), edit_layout(), mx, my);
        moved = 1;
    } else moved = 1;
}

static void canvas_up(int mx, int my, int mods) {
    if (mode == M_MOVE && pending_edit && !moved && press_hit >= 0 && press_hit < S()->n) {
        start_edit(press_hit, 1);
        caret = anchor = text_hit(E(), edit_layout(), mx, my);
    } else if (mode == M_BAND && moved) {
        int x0 = press_ux < cur_ux ? press_ux : cur_ux, x1 = press_ux < cur_ux ? cur_ux : press_ux;
        int y0 = press_uy < cur_uy ? press_uy : cur_uy, y1 = press_uy < cur_uy ? cur_uy : press_uy;
        for (int i = 0; i < S()->n; i++) {
            Obj *o = &S()->o[i];
            int ax = o->w < 0 ? o->x + o->w : o->x, ay = o->h < 0 ? o->y + o->h : o->y;
            if (ax >= x0 && ay >= y0 && ax + abs(o->w) <= x1 && ay + abs(o->h) <= y1) o->sel = 1;
        }
    } else if (mode == M_DRAW) {
        int x1 = cur_ux, y1 = cur_uy;
        if (mods & MOD_SHIFT) {
            int d = abs(x1 - press_ux) > abs(y1 - press_uy) ? abs(x1 - press_ux) : abs(y1 - press_uy);
            x1 = press_ux + (x1 < press_ux ? -d : d);
            y1 = press_uy + (y1 < press_uy ? -d : d);
        }
        insert_object(insert_kind, press_ux, press_uy, x1, y1);
        insert_kind = -1;
    }
    mode = M_NONE;
    guide_x = guide_y = -1;
}

/* --- Slide strip: mouse ---------------------------------------------------------------- */
static COfficePages pages_now(void);
static int thumb_at(int my) {
    COfficePages p = pages_now();
    return c_office_page_at(&p, my, panel_scroll);
}

static void panel_down(int mx, int my) {
    int i = thumb_at(my);
    panel_focus = 1;
    ui.focus = 0;
    if (i >= 0 && i < nslides) { go_slide(i); thumb_press = i; press_y = my; mode = M_THUMB; thumb_drop = -1; }
}

static void panel_up(void) {
    if (mode == M_THUMB && thumb_drop >= 0 && thumb_press >= 0) {
        int to = thumb_drop > thumb_press ? thumb_drop - 1 : thumb_drop;
        if (to != thumb_press) {
            Slide *s = slides[thumb_press];
            undo_push();
            memmove(slides + thumb_press, slides + thumb_press + 1, (nslides - thumb_press - 1) * sizeof(Slide *));
            memmove(slides + to + 1, slides + to, (nslides - 1 - to) * sizeof(Slide *));
            slides[to] = s;
            cur = to;
            modified = 1;
        }
    }
    thumb_press = thumb_drop = -1;
    mode = M_NONE;
}

/* --- Drawing: tabs and ribbon ----------------------------------------------------------- */
static void draw_tabs(void) {
    static const char *names[TABS] = {"Home", "Insert", "Design", "Transitions", "Animations", "Slide Show"};
    int was = tab;
    if (c_office_tabs(&office, names, TABS, &tab)) open_popup(P_FILE, 12, 36);
    if (tab != was) insert_kind = -1;
    if (c_office_primary(&office, 104, "Present", I_PREVIEW)) start_show(cur);
    if (c_office_quick(&office, I_SAVE, 0)) do_save();
    if (c_office_quick(&office, I_REDO, can_redo() ? 0 : -1)) { stop_edit(); mode = M_NONE; if (redo()) msg("Redo"); }
    if (c_office_quick(&office, I_UNDO, can_undo() ? 0 : -1)) { stop_edit(); mode = M_NONE; if (undo()) msg("Undo"); }
}

static void ribbon_home(void) {
    int x = 10, y = C_OFFICE_ROW1, y2 = C_OFFICE_ROW2, x0;
    Obj *t = first_target();
    char size[16];
    /* Slides */
    x0 = x;
    if (rbtn(x, y, 66, BIG_H, "New Slide", I_NEWSLIDE, 0)) open_popup(P_NEWSLIDE, x, y + BIG_H + 2);
    x += 70;
    if (rbtn(x, y, 104, SMALL_H, "Layout", I_LAYOUT, 0)) open_popup(P_LAYOUT, x, y + SMALL_H + 2);
    if (rbtn(x, y2, 104, SMALL_H, "Delete", I_DELETE, 0)) delete_slide();
    x += 108;
    group_label(x0, x, "Slides");
    x += 14;
    /* Clipboard */
    x0 = x;
    if (rbtn(x, y, 54, BIG_H, "Paste", I_PASTE, nclip || clip_slide ? 0 : -1)) paste();
    x += 58;
    if (rbtn(x, y, 74, SMALL_H, "Cut", I_CUT, sel_count() ? 0 : -1)) { copy_objects(); delete_objects(); }
    if (rbtn(x, y2, 74, SMALL_H, "Copy", I_COPY, sel_count() ? 0 : -1)) { copy_objects(); msg("Copied"); }
    x += 78;
    group_label(x0, x, "Clipboard");
    x += 14;
    /* Font */
    x0 = x;
    {
        TStyle st;
        const char *fname;
        target_style(&st);
        fname = families[style_family(t, &st)].name;
        if (dropdown(x, y, 150, SMALL_H, fname)) open_popup(P_FONT, x, y + SMALL_H + 2);
        snprintf(size, sizeof(size), "%d", st.size);
        if (dropdown(x + 154, y, 54, SMALL_H, size)) open_popup(P_SIZE, x + 154, y + SMALL_H + 2);
        if (rbtn(x + 212, y, 28, SMALL_H, 0, I_GROW, 0)) set_all(SET_GROW, 1);
        if (rbtn(x + 242, y, 28, SMALL_H, 0, I_SHRINK, 0)) set_all(SET_GROW, -1);
        if (rbtn(x, y2, 30, SMALL_H, 0, I_BOLD, t && st.bold)) set_all(SET_BOLD, !(t && st.bold));
        if (rbtn(x + 32, y2, 30, SMALL_H, 0, I_UNDERLINE, t && st.underline)) set_all(SET_UNDERLINE, !(t && st.underline));
        color_button(x + 64, y2, 46, 0, I_TEXTCOLOR, !t ? C_AUTO : st.color == t->color ? obj_text_color(t, S()) : st.color == C_AUTO ? C_AUTO : th_color(st.color), P_TEXTCOLOR);
    }
    x += 272;
    group_label(x0, x, "Font");
    x += 14;
    /* Paragraph */
    x0 = x;
    if (rbtn(x, y, 28, SMALL_H, 0, I_BULLETS, t && t->bullets)) set_all(SET_BULLETS, !(t && t->bullets));
    if (rbtn(x + 32, y, 28, SMALL_H, 0, I_LEFT, t && t->align == A_LEFT)) set_all(SET_ALIGN, A_LEFT);
    if (rbtn(x + 62, y, 28, SMALL_H, 0, I_CENTER, t && t->align == A_CENTER)) set_all(SET_ALIGN, A_CENTER);
    if (rbtn(x + 92, y, 28, SMALL_H, 0, I_RIGHT, t && t->align == A_RIGHT)) set_all(SET_ALIGN, A_RIGHT);
    if (rbtn(x + 32, y2, 28, SMALL_H, 0, I_VTOP, t && t->valign == V_TOP)) set_all(SET_VALIGN, V_TOP);
    if (rbtn(x + 62, y2, 28, SMALL_H, 0, I_VMID, t && t->valign == V_MIDDLE)) set_all(SET_VALIGN, V_MIDDLE);
    if (rbtn(x + 92, y2, 28, SMALL_H, 0, I_VBOT, t && t->valign == V_BOTTOM)) set_all(SET_VALIGN, V_BOTTOM);
    x += 122;
    group_label(x0, x, "Paragraph");
    x += 14;
    /* Drawing */
    x0 = x;
    color_button(x, y, 96, "Fill", I_FILL, t ? obj_fill(t) : C_AUTO, P_FILL);
    color_button(x, y2, 96, "Outline", I_OUTLINE, t ? (t->line_w ? obj_line(t) : C_NONE) : C_AUTO, P_LINE);
    x += 98;
    group_label(x0, x, "Drawing");
    x += 14;
    /* Arrange */
    x0 = x;
    if (rbtn(x, y, 82, SMALL_H, "Front", I_FRONT, sel_count() ? 0 : -1)) arrange(1);
    if (rbtn(x, y2, 82, SMALL_H, "Back", I_BACK, sel_count() ? 0 : -1)) arrange(0);
    if (rbtn(x + 84, y, 82, SMALL_H, "Align", I_ALIGN, sel_count() ? 0 : -1)) open_popup(P_ALIGN, x + 84, y + SMALL_H + 2);
    x += 168;
    group_label(x0, x, "Arrange");
    x += 14;
    x0 = x;
    if (rbtn(x, y, 74, BIG_H, "Designer", I_DESIGNER, designer_open)) toggle_designer();
    x += 76;
    group_label(x0, x, "Designer");
}

static void ribbon_insert(void) {
    int x = 10, y = C_OFFICE_ROW1, x0;
    x0 = x;
    if (rbtn(x, y, 66, BIG_H, "New Slide", I_NEWSLIDE, 0)) open_popup(P_NEWSLIDE, x, y + BIG_H + 2);
    x += 68;
    group_label(x0, x, "Slides");
    x += 14;
    x0 = x;
    if (rbtn(x, y, 66, BIG_H, "Text Box", I_TEXTBOX, insert_kind == 100)) { stop_edit(); insert_kind = insert_kind == 100 ? -1 : 100; }
    x += 68;
    group_label(x0, x, "Text");
    x += 14;
    x0 = x;
    if (rbtn(x, y, 62, BIG_H, "Picture", I_PICTURE, 0)) insert_picture_dialog();
    x += 64;
    group_label(x0, x, "Images");
    x += 14;
    x0 = x;
    for (int s = 0; s < SH_COUNT; s++) {
        int bx = x + (s % 7) * 34, by = y + (s / 7) * 28, on = insert_kind == s, hov = hovering(bx, by, 32, 26);
        CColor c = c_theme.text;
        if (on) c_round_rect(&win, bx, by, 32, 26, 6, tint(60));
        else if (hov) c_round_rect(&win, bx, by, 32, 26, 6, hover_bg());
        if (s == SH_LINE || s == SH_ARROWLINE) c_thick_line(&win, bx + 8, by + 20, bx + 24, by + 6, 2, c, s == SH_ARROWLINE);
        else gfx_shape(&win, s, bx + 8, by + 5, 16, 16, C_NONE, c, 1.5f);
        if (clicked(bx, by, 32, 26)) { stop_edit(); insert_kind = on ? -1 : s; msg(on ? "" : "Drag on the slide to draw"); }
    }
    x += 7 * 34;
    group_label(x0, x, "Shapes");
    x += 20;
    if (insert_kind >= 0) {
        char t[96];
        snprintf(t, sizeof(t), "%s: drag on the slide (Shift = even)", insert_kind == 100 ? "Text Box" : shape_name(insert_kind));
        c_text(&win, x, y + 18, t, font_small, c_theme.accent);
    }
}

static void ribbon_design(void) {
    int x = 10, y = C_OFFICE_ROW1, x0 = x;
    for (int t = 0; t < theme_count; t++) {
        int h = BIG_H - 14, w = h * 16 / 9, hov = hovering(x, y, w, h + 14);
        render_theme_preview(&win, x, y, w, h, t);
        c_round_outline(&win, x - 1, y - 1, w + 2, h + 2, 3, t == theme ? c_theme.accent : hov ? c_theme.text_dim : c_theme.line);
        if (t == theme) c_round_outline(&win, x - 2, y - 2, w + 4, h + 4, 4, c_theme.accent);
        c_text(&win, x + 1, y + h + 1, themes[t].name, font_tiny, t == theme ? c_theme.accent : c_theme.text_dim);
        if (clicked(x, y, w, h + 14)) set_theme(t);
        x += w + 8;
    }
    group_label(x0, x - 8, "Themes");
    x += 14;
    x0 = x;
    color_button(x, y, 150, "Background", I_BG, S()->bg == C_AUTO ? C_AUTO : th_color(S()->bg), P_BG);
    if (rbtn(x, C_OFFICE_ROW2, 150, SMALL_H, "Reset Background", 0, S()->bg == C_AUTO ? -1 : 0)) { undo_push(); S()->bg = C_AUTO; touch(); }
    x += 152;
    group_label(x0, x, "Customize");
    x += 14;
    x0 = x;
    if (rbtn(x, y, 74, BIG_H, "Designer", I_DESIGNER, designer_open)) toggle_designer();
    x += 76;
    group_label(x0, x, "Designer");
}

/* a small picture of a transition halfway through */
static void trans_icon(int x, int y, int w, int h, int type) {
    static uint32_t *a, *b, *o;
    int S2 = win.scale, W = w * S2, H = h * S2, p = type == T_FLIP ? 80 : type == T_BLACK ? 170 : type == T_CUBE ? 100 : 118;
    a = realloc(a, (size_t)W * H * 4); b = realloc(b, (size_t)W * H * 4); o = realloc(o, (size_t)W * H * 4);
    if (!a || !b || !o) return;
    for (int j = 0; j < H; j++)
        for (int i = 0; i < W; i++) {
            int line = (j > H / 5 && j < H / 5 + 3 * S2 && i > W / 8 && i < W * 3 / 4) || (j > H / 2 && j < H / 2 + 2 * S2 && i > W / 8 && i < W * 5 / 8);
            a[j * W + i] = line ? C_RGB(120, 124, 136) : C_RGB(226, 228, 234);
            b[j * W + i] = line ? C_RGB(255, 255, 255) : (c_theme.accent | 0xFF000000u);
        }
    if (type == T_NONE) memcpy(o, a, (size_t)W * H * 4);
    else trans_frame(o, W, a, b, W, H, type, p);
    blit(&win, x * S2, y * S2, o, W, H);
}

static void ribbon_trans(void) {
    int x = 10, y = C_OFFICE_ROW1, x0 = x;
    char t[32];
    if (rbtn(x, y, 62, BIG_H, "Preview", I_PREVIEW, 0)) {
        layout_canvas();
        show_preview(&win, cv_x, cv_y, cv_w);
    }
    x += 64;
    group_label(x0, x, "Preview");
    x += 14;
    x0 = x;
    for (int k = 0; k < T_COUNT; k++) {
        int w = 56, h = BIG_H, on = S()->trans == k, hov = hovering(x, y, w, h);
        if (on) c_round_rect(&win, x, y, w, h, 6, tint(60));
        else if (hov) c_round_rect(&win, x, y, w, h, 6, hover_bg());
        trans_icon(x + 8, y + 5, 40, 24, k);
        c_round_outline(&win, x + 8, y + 5, 40, 24, 2, c_theme.line);
        c_text(&win, x + (w - c_text_width(trans_name(k), font_small)) / 2, y + h - 20, trans_name(k), font_small, on ? c_theme.accent : c_theme.text);
        if (clicked(x, y, w, h)) {
            undo_push();
            S()->trans = k;
            touch();
            if (k != T_NONE) { layout_canvas(); show_preview(&win, cv_x, cv_y, cv_w); }
        }
        x += w + 2;
    }
    group_label(x0, x - 2, "Transition to This Slide");
    x += 14;
    x0 = x;
    c_text(&win, x, y + 5, "Duration", font_small, c_theme.text);
    if (rbtn(x + 62, y, 26, SMALL_H, "-", 0, S()->trans_ms > 200 ? 0 : -1)) { undo_push(); S()->trans_ms -= 100; modified = 1; }
    snprintf(t, sizeof(t), "%d.%d s", S()->trans_ms / 1000, S()->trans_ms / 100 % 10);
    c_text(&win, x + 94, y + 5, t, font_small_bold, c_theme.text);
    if (rbtn(x + 138, y, 26, SMALL_H, "+", 0, S()->trans_ms < 3000 ? 0 : -1)) { undo_push(); S()->trans_ms += 100; modified = 1; }
    if (rbtn(x, C_OFFICE_ROW2, 164, SMALL_H, "Apply To All Slides", 0, 0)) {
        undo_push();
        for (int i = 0; i < nslides; i++) { slides[i]->trans = S()->trans; slides[i]->trans_ms = S()->trans_ms; }
        modified = 1;
        msg("Transition used on all slides");
    }
    x += 166;
    group_label(x0, x, "Timing");
}

/* --- Animations of single objects -------------------------------------------------------------
   The user sees steps (anim_steps): the same number on the slide = starts at the same time.
   Changes work on keys = step * 100, so there is room for new steps in between. */
#define STEP_ROOM 100           /* more than MAX_OBJS */
enum { HOW_TOGETHER, HOW_IN_TURN, HOW_EACH_CLICK };     /* several selected objects */

static int anim_keys(int *key, int *start) {
    int n = anim_steps(S(), key, start);
    for (int i = 0; i < S()->n; i++) key[i] *= STEP_ROOM;
    return n;
}

static int animated_selected(void) {
    int n = 0;
    for (int i = 0; i < S()->n; i++) n += S()->o[i].sel && S()->o[i].anim;
    return n;
}

/* the selected objects: all in one step, one step after the other, or each on its own click */
static void arrange_steps(int how) {
    int key[MAX_OBJS], start[MAX_OBJS], first = -1, n = 0;
    anim_keys(key, start);
    for (int i = 0; i < S()->n; i++)
        if (S()->o[i].sel && key[i] && (first < 0 || S()->o[i].anim_order < S()->o[first].anim_order)) first = i;
    if (first < 0) return;
    {
        int k0 = key[first], s0 = how == HOW_EACH_CLICK ? AS_CLICK : start[first];
        for (int ord = 1; ord <= anim_count(S()); ord++)
            for (int i = 0; i < S()->n; i++) {
                if (S()->o[i].anim_order != ord || !S()->o[i].sel || !S()->o[i].anim) continue;
                key[i] = how == HOW_TOGETHER ? k0 : k0 + n;
                start[i] = !n || how == HOW_TOGETHER ? s0 : how == HOW_IN_TURN ? AS_AFTER : AS_CLICK;
                n++;
            }
        for (int i = 0; i < S()->n; i++) if (key[i] == k0) start[i] = s0;
    }
    anim_set_steps(S(), key, start);
}

static void set_anim(int kind) {
    int added = 0, n = sel_count();
    if (!n) { msg("Click something on the slide first"); return; }
    undo_push();
    stop_edit();
    for (int i = 0; i < S()->n; i++) {
        Obj *o = &S()->o[i];
        if (!o->sel) continue;
        if (kind && !o->anim) { o->anim_order = 1 << 20; o->anim_start = AS_CLICK; added = 1; }   /* new ones come last */
        o->anim = kind;
    }
    anim_renumber(S());
    if (added && n > 1) {                               /* picked together: they start together */
        char t[64];
        arrange_steps(HOW_TOGETHER);
        snprintf(t, sizeof(t), "These %d start together", n);
        msg(t);
    }
    touch();
}

static void set_steps(int how) {
    undo_push();
    arrange_steps(how);
    touch();
}

/* one object: on a click, together with the step before, or after it */
static void set_anim_start(int how) {
    int key[MAX_OBJS], start[MAX_OBJS], i = first_sel(), shared = 0, before = -1;
    if (i < 0 || !S()->o[i].anim) return;
    anim_keys(key, start);
    for (int k = 0; k < S()->n; k++) {
        if (k != i && key[k] == key[i]) shared = 1;
        if (key[k] == key[i] - STEP_ROOM && key[k]) before = k;
    }
    if (how == AS_WITH && shared) return;               /* it is together with others already */
    undo_push();
    if (how == AS_WITH && before >= 0) { key[i] = key[before]; start[i] = start[before]; }
    else {
        if (shared) key[i]++;                           /* leaves the others: its own step after them */
        start[i] = how;
    }
    anim_set_steps(S(), key, start);
    touch();
}

/* the whole step one place earlier (-1) or later (+1) */
static void move_anim(int d) {
    int key[MAX_OBJS], start[MAX_OBJS], i = first_sel(), n = anim_keys(key, start), from, to;
    if (i < 0 || !S()->o[i].anim) return;
    from = key[i]; to = from + d * STEP_ROOM;
    if (to < STEP_ROOM || to > n * STEP_ROOM) return;
    undo_push();
    for (int k = 0; k < S()->n; k++) {
        if (key[k] == from) key[k] = to;
        else if (key[k] == to) key[k] = from;
    }
    anim_set_steps(S(), key, start);
    touch();
}

/* how the selected objects start now: HOW_..., -1 = mixed */
static int steps_now(const int *step, const int *start) {
    int last = 0, same = 1, turn = 1, click = 1;
    for (int ord = 1; ord <= anim_count(S()); ord++)
        for (int i = 0; i < S()->n; i++) {
            if (S()->o[i].anim_order != ord || !S()->o[i].sel || !step[i]) continue;
            if (last) {
                if (step[i] != last) same = 0;
                if (step[i] != last + 1) turn = click = 0;
                if (start[i] != AS_AFTER) turn = 0;
            }
            if (start[i] != AS_CLICK) click = 0;
            last = step[i];
        }
    return same ? HOW_TOGETHER : turn ? HOW_IN_TURN : click ? HOW_EACH_CLICK : -1;
}

/* the buttons say in words what will happen, with the numbers seen on the slide */
static int ribbon_anim_start(int x, int y) {
    int step[MAX_OBJS], start[MAX_OBJS], i = first_sel(), w = 134, n = animated_selected(), steps = anim_steps(S(), step, start);
    if (n > 1) {
        static const char *names[3] = {"Together", "One After Another", "Each on a Click"};
        int now = steps_now(step, start);
        for (int k = 0; k < 3; k++) if (rbtn(x, y + k * 18, w, 18, names[k], 0, now == k)) { set_steps(k); break; }
    } else {
        int k = i >= 0 ? step[i] : 0, shared = 0, how;
        char with[40] = "With the Slide", after[40] = "After Another";
        for (int j = 0; j < S()->n; j++) if (j != i && k && step[j] == k) shared = 1;
        if (shared) { snprintf(with, sizeof(with), "Together (%d)", k); snprintf(after, sizeof(after), "After %d", k); }
        else if (k > 1) { snprintf(with, sizeof(with), "Together With %d", k - 1); snprintf(after, sizeof(after), "After %d", k - 1); }
        how = !k ? -1 : shared ? AS_WITH : start[i];
        if (rbtn(x, y, w, 18, "On a Click", 0, !k ? -1 : how == AS_CLICK)) set_anim_start(AS_CLICK);
        else if (rbtn(x, y + 18, w, 18, with, 0, !k ? -1 : how == AS_WITH)) set_anim_start(AS_WITH);
        else if (rbtn(x, y + 36, w, 18, after, 0, !k || (k == 1 && !shared) ? -1 : how == AS_AFTER)) set_anim_start(AS_AFTER);
    }
    x = group_label(x, x + w + 2, "Start");
    {
        int k = i >= 0 ? step[i] : 0;
        if (rbtn(x, y, 108, SMALL_H, "Move Earlier", 0, k > 1 ? 0 : -1)) move_anim(-1);
        else if (rbtn(x, C_OFFICE_ROW2, 108, SMALL_H, "Move Later", 0, k && k < steps ? 0 : -1)) move_anim(1);
    }
    return group_label(x, x + 110, "Order");
}

/* a short help for what is selected right now, where the ribbon is empty */
static void ribbon_anim_help(int x, int y) {
    char a[64];
    const char *b;
    int n = sel_count();
    if (n > 1) { snprintf(a, sizeof(a), "%d selected: pick an animation", n); b = "and they start together."; }
    else if (n == 1) { snprintf(a, sizeof(a), "Several at the same time?"); b = "Hold Shift and click the others too."; }
    else if (anim_count(S())) { snprintf(a, sizeof(a), "Same number on the slide"); b = "= starts at the same time."; }
    else { snprintf(a, sizeof(a), "Click something on the slide,"); b = "then pick an animation."; }
    if (animated_selected() > 1) { snprintf(a, sizeof(a), "Same number on the slide"); b = "= starts at the same time."; }
    if (x + c_text_width(a, font_small) > win.w - 10 || x + c_text_width(b, font_small) > win.w - 10) return;
    c_text(&win, x, y + 9, a, font_small, c_theme.text_dim);
    c_text(&win, x, y + 27, b, font_small, c_theme.text_dim);
}

static void ribbon_anim(void) {
    int x = 10, y = C_OFFICE_ROW1, x0 = x;
    Obj *t = first_target();
    int on_kind = t ? t->anim : -1;
    if (rbtn(x, y, 62, BIG_H, "Preview", I_PREVIEW, anim_count(S()) ? 0 : -1)) {
        stop_edit();
        layout_canvas();
        anim_preview(&win, cv_x, cv_y, cv_w);
    }
    x += 64;
    group_label(x0, x, "Preview");
    x += 14;
    x0 = x;
    for (int k = 0; k < AN_COUNT; k++) {
        int w = 62, h = BIG_H, on = on_kind == k, hov = hovering(x, y, w, h);
        CColor fg = k == 0 ? c_theme.text_dim : c_theme.accent;
        if (on) c_round_rect(&win, x, y, w, h, 6, tint(60));
        else if (hov) c_round_rect(&win, x, y, w, h, 6, hover_bg());
        /* a small star shows what the animation does */
        switch (k) {
        case AN_NONE: c_round_outline(&win, x + 21, y + 8, 20, 20, 10, fg); c_fill(&win, x + 24, y + 17, 14, 2, fg); break;
        case AN_APPEAR: gfx_shape(&win, SH_STAR, x + 19, y + 6, 24, 24, fg, C_NONE, 0); break;
        case AN_FADE: gfx_shape(&win, SH_STAR, x + 19, y + 6, 24, 24, (fg & 0xFFFFFF) | 0x60000000u, C_NONE, 0); break;
        case AN_FLY:
            gfx_shape(&win, SH_STAR, x + 19, y + 4, 24, 24, fg, C_NONE, 0);
            c_fill(&win, x + 30, y + 28, 2, 6, (fg & 0xFFFFFF) | 0x80000000u);
            break;
        case AN_ZOOM: gfx_shape(&win, SH_STAR, x + 25, y + 11, 13, 13, fg, C_NONE, 0); c_round_outline(&win, x + 17, y + 4, 28, 28, 14, (fg & 0xFFFFFF) | 0x70000000u); break;
        case AN_WIPE: gfx_shape(&win, SH_STAR, x + 19, y + 6, 24, 24, (fg & 0xFFFFFF) | 0x40000000u, C_NONE, 0);
            c_clip(&win, x + 19, y + 6, 12, 24); gfx_shape(&win, SH_STAR, x + 19, y + 6, 24, 24, fg, C_NONE, 0); c_clip(&win, 0, 0, 0, 0); break;
        case AN_FLOAT: gfx_shape(&win, SH_STAR, x + 19, y + 3, 24, 24, (fg & 0xFFFFFF) | 0xA0000000u, C_NONE, 0);
            c_fill(&win, x + 22, y + 30, 18, 2, (fg & 0xFFFFFF) | 0x50000000u); break;
        }
        c_text(&win, x + (w - c_text_width(anim_name(k), font_small)) / 2, y + h - 19, anim_name(k), font_small, on ? c_theme.accent : c_theme.text);
        if (clicked(x, y, w, h)) set_anim(k);
        x += w + 2;
    }
    group_label(x0, x - 2, "Animation");
    x += 14;
    x = ribbon_anim_start(x, y);
    ribbon_anim_help(x + 4, y);
}

/* --- Align: several objects to each other, a single one to the slide ------------------------- */
enum { AL_LEFT, AL_CENTER, AL_RIGHT, AL_TOP, AL_MIDDLE, AL_BOTTOM, AL_DIST_H, AL_DIST_V };
static void align(int how) {
    int n = sel_count(), x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30), i;
    int idx[MAX_OBJS], m = 0;
    if (!n) return;
    undo_push();
    stop_edit();
    for (i = 0; i < S()->n; i++) {
        Obj *o = &S()->o[i];
        int ax = o->w < 0 ? o->x + o->w : o->x, ay = o->h < 0 ? o->y + o->h : o->y;
        if (!o->sel) continue;
        idx[m++] = i;
        if (ax < x0) x0 = ax;
        if (ay < y0) y0 = ay;
        if (ax + abs(o->w) > x1) x1 = ax + abs(o->w);
        if (ay + abs(o->h) > y1) y1 = ay + abs(o->h);
    }
    if (n == 1) { x0 = 0; y0 = 0; x1 = SLIDE_W; y1 = SLIDE_H; }          /* alone: to the slide */
    if (how == AL_DIST_H || how == AL_DIST_V) {
        int total = 0, pos;
        if (m < 3) { msg("Select three or more objects to spread them evenly"); return; }
        for (i = 1; i < m; i++)                                         /* sort by place */
            for (int j = i; j > 0; j--) {
                Obj *a = &S()->o[idx[j - 1]], *b = &S()->o[idx[j]];
                if ((how == AL_DIST_H ? a->x <= b->x : a->y <= b->y)) break;
                int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t;
            }
        for (i = 0; i < m; i++) total += how == AL_DIST_H ? abs(S()->o[idx[i]].w) : abs(S()->o[idx[i]].h);
        pos = how == AL_DIST_H ? x0 : y0;
        for (i = 0; i < m; i++) {
            Obj *o = &S()->o[idx[i]];
            int gap = ((how == AL_DIST_H ? x1 - x0 : y1 - y0) - total) / (m - 1);
            if (how == AL_DIST_H) { o->x = pos + (o->w < 0 ? -o->w : 0); pos += abs(o->w) + gap; }
            else { o->y = pos + (o->h < 0 ? -o->h : 0); pos += abs(o->h) + gap; }
        }
        touch();
        return;
    }
    for (i = 0; i < m; i++) {
        Obj *o = &S()->o[idx[i]];
        int w = abs(o->w), h = abs(o->h), nx, ny;
        nx = how == AL_LEFT ? x0 : how == AL_CENTER ? (x0 + x1 - w) / 2 : how == AL_RIGHT ? x1 - w : -1;
        ny = how == AL_TOP ? y0 : how == AL_MIDDLE ? (y0 + y1 - h) / 2 : how == AL_BOTTOM ? y1 - h : -1;
        if (nx >= -100000 && how <= AL_RIGHT) o->x = nx + (o->w < 0 ? w : 0);
        if (how >= AL_TOP && how <= AL_BOTTOM) o->y = ny + (o->h < 0 ? h : 0);
    }
    touch();
}

static void ribbon_show(void) {
    int x = 10, y = C_OFFICE_ROW1, x0 = x;
    if (rbtn(x, y, 108, BIG_H, "From Beginning", I_PLAY, 0)) start_show(0);
    x += 112;
    if (rbtn(x, y, 132, BIG_H, "From Current Slide", I_PLAYCUR, 0)) start_show(cur);
    x += 134;
    group_label(x0, x, "Start Slide Show");
    x += 20;
    c_text(&win, x, y + 1, "During the show:", font_small_bold, c_theme.text);
    c_text(&win, x, y + 19, "Click, Space or \xE2\x86\x92  next slide      \xE2\x86\x90  back      Esc  end", font_small, c_theme.text_dim);
    c_text(&win, x, y + 36, "B  black screen      W  white screen      number + Enter  jump to slide", font_small, c_theme.text_dim);
}

/* --- Drawing: slide strip, canvas, notes, status ------------------------------------------- */
static CWindow thumbbuf, canvas, base;
static const Slide *canvas_slide, *base_slide;
static int canvas_version = -1, canvas_theme = -1, canvas_gen = -1;
static int base_from = -1, base_w = -1, base_theme = -1;
static uint32_t base_hash;

/* A fingerprint of the background and of the objects 0..from-1 */
static uint32_t hash_below(const Slide *s, int from) {
    uint32_t h = 2166136261u;
#define HB(v) (h = (h ^ (uint32_t)(v)) * 16777619u)
    HB(s->bg); HB(theme); HB(from);
    for (int i = 0; i < from; i++) {
        Obj t = s->o[i];
        const unsigned char *b = (const unsigned char *)&t;
        t.text = 0;
        t.sel = 0;
        for (size_t k = 0; k < sizeof(t); k++) HB(b[k]);
        for (const char *c = s->o[i].text; *c; c++) HB(*c);
        HB(0xFF);
    }
#undef HB
    return h;
}

/* The slide is only drawn again when it changed; the editor shows a copy.
   Most changes touch the selected objects only (moving, resizing, typing):
   everything underneath them is kept as a picture ("base") and only the rest
   is drawn on top again. The fingerprint makes sure the base is still right. */
static void canvas_picture(void) {
    Slide *s = S();
    int from = s->n;
    uint32_t h;
    if (canvas.pixels && canvas.w == cv_w && canvas_slide == s && canvas_version == s->version && canvas_theme == theme && canvas_gen == deck_gen) return;
    off_init(&canvas, cv_w, cv_h);
    off_init(&base, cv_w, cv_h);
    if (!canvas.pixels || !base.pixels) return;
    for (int i = 0; i < s->n; i++) if (s->o[i].sel || i == edit) { from = i; break; }
    h = hash_below(s, from);
    if (base_slide != s || base_from != from || base_w != cv_w || base_theme != theme || base_hash != h) {
        render_part(&base, 0, 0, cv_w, s, RM_EDIT, 1, 0, from);
        base_slide = s; base_from = from; base_w = cv_w; base_theme = theme; base_hash = h;
    }
    memcpy(canvas.pixels, base.pixels, (size_t)canvas.pw * canvas.ph * 4);
    render_part(&canvas, 0, 0, cv_w, s, RM_EDIT, 0, from, s->n);
    canvas_slide = s; canvas_version = s->version; canvas_theme = theme; canvas_gen = deck_gen;
}

#define THUMB_PAUSE 600            /* ms without changes before the current slide's small picture follows */
static void update_thumbs(int budget) {
    int S2 = win.scale;
    for (int k = 0; k < nslides && budget > 0; k++) {
        int i = (cur + k) % nslides;
        Slide *s = slides[i];
        if (!s->thumb_dirty) continue;
        CWindow *src = &thumbbuf;
        if (i == cur && (mode != M_NONE || c_millis() - last_touch < THUMB_PAUSE)) continue;   /* not while typing or dragging */
        if (i == cur) { canvas_picture(); src = &canvas; }  /* the current slide is drawn already */
        else {
            off_init(&thumbbuf, cv_w, cv_h);
            if (!thumbbuf.pixels) return;
            render_slide(&thumbbuf, 0, 0, cv_w, s, RM_THUMB);
        }
        if (!src->pixels) return;
        if (!s->thumb) s->thumb = malloc((size_t)TW * S2 * TH * S2 * 4);
        if (s->thumb) c_downscale(src->pixels, src->pw, src->ph, src->pw, s->thumb, TW * S2, TH * S2);
        s->thumb_dirty = 0;
        budget--;
    }
}

/* how long the main loop may sleep before a small picture is due: -1 = none waits */
static int thumbs_wait(void) {
    int w = -1;
    if (mode != M_NONE) return -1;              /* the mouse brings the next picture anyway */
    for (int i = 0; i < nslides; i++) {
        int t;
        if (!slides[i]->thumb_dirty) continue;
        if (i != cur) return 10;
        t = (int)((long long)(last_touch + THUMB_PAUSE) - (long long)c_millis());
        t = t < 0 ? 0 : t + 1;
        if (w < 0 || t < w) w = t;
    }
    return w;
}

/* the slides on the left, drawn by the office layout */
static COfficePages pages_now(void) {
    static uint32_t **pics;
    static unsigned char *marks;
    static int cap;
    COfficePages p;
    memset(&p, 0, sizeof(p));
    if (nslides > cap) {
        uint32_t **np = realloc(pics, (size_t)nslides * sizeof(*np));
        unsigned char *nm = np ? realloc(marks, (size_t)nslides) : 0;
        if (np) pics = np;
        if (nm) { marks = nm; cap = nslides; }
    }
    for (int i = 0; i < nslides && i < cap; i++) { pics[i] = slides[i]->thumb; marks[i] = slides[i]->trans != T_NONE; }
    p.pictures = pics;
    p.marks = marks;
    p.count = nslides < cap ? nslides : cap;
    p.current = cur;
    p.thumb_w = TW;
    p.thumb_h = TH;
    p.focused = panel_focus;
    p.drop = mode == M_THUMB ? thumb_drop : -1;
    return p;
}

static void draw_panel(void) {
    COfficePages p = pages_now();
    c_office_pages(&office, &p, &panel_scroll);
}

static void draw_canvas(void) {
    int ax = PANEL_W, ay = TOP, aw = win.w - PANEL_W - right_w(), ah = win.h - TOP - STATUS_H - NOTES_H;
    Slide *s = S();
    CColor dim = c_theme.dark ? C_RGBA(0, 0, 0, 60) : C_RGBA(0, 0, 0, 22);
    /* darken only around the slide (half-transparent filling is slow, the slide covers the rest);
       on a solid background the darker colour is worked out once and filled solid (fast) */
    if ((c_theme.background >> 24) == 255) dim = c_shade(c_theme.background, -(int)(dim >> 24) * 100 / 255);
    c_fill(&win, ax, ay, aw, cv_y - ay, dim);
    c_fill(&win, ax, cv_y + cv_h, aw, ay + ah - cv_y - cv_h, dim);
    c_fill(&win, ax, cv_y, cv_x - ax, cv_h, dim);
    c_fill(&win, cv_x + cv_w, cv_y, ax + aw - cv_x - cv_w, cv_h, dim);
    c_fill(&win, cv_x + 3, cv_y + cv_h, cv_w, 3, C_RGBA(0, 0, 0, 40));        /* shadow */
    c_fill(&win, cv_x + cv_w, cv_y + 3, 3, cv_h, C_RGBA(0, 0, 0, 40));
    canvas_picture();
    c_clip(&win, ax, ay, aw, ah);
    blit(&win, cv_x * win.scale, cv_y * win.scale, canvas.pixels, canvas.pw, canvas.ph);
    render_hints(&win, cv_x, cv_y, cv_w, s, edit);
    c_clip(&win, ax, ay, aw, ah);
    /* selection */
    for (int i = 0; i < s->n; i++) {
        Obj *o = &s->o[i];
        int x0, y0, x1, y1;
        if (!o->sel) continue;
        x0 = sx(o->w < 0 ? o->x + o->w : o->x); y0 = sy(o->h < 0 ? o->y + o->h : o->y);
        x1 = x0 + abs(o->w) * cv_w / SLIDE_W; y1 = y0 + abs(o->h) * cv_w / SLIDE_W;
        if (!is_line(o)) {
            if (i == edit) {        /* dashed while typing */
                for (int k = x0; k < x1; k += 6) { c_fill(&win, k, y0 - 1, 3, 1, c_theme.accent); c_fill(&win, k, y1, 3, 1, c_theme.accent); }
                for (int k = y0; k < y1; k += 6) { c_fill(&win, x0 - 1, k, 1, 3, c_theme.accent); c_fill(&win, x1, k, 1, 3, c_theme.accent); }
            } else c_round_outline(&win, x0 - 1, y0 - 1, x1 - x0 + 2, y1 - y0 + 2, 1, c_theme.accent);
        }
        if (sel_count() == 1 && i != edit)
            for (int h = 0; h < 8; h++) {
                int hx, hy;
                if (!handle_pos(o, h, &hx, &hy)) continue;
                c_circle(&win, hx, hy, 6, C_RGBA(0, 0, 0, 50));
                c_circle(&win, hx, hy, 5, C_RGB(255, 255, 255));
                c_round_outline(&win, hx - 5, hy - 5, 10, 10, 5, c_theme.accent);
            }
    }
    /* text being edited: selection and blinking caret */
    if (edit >= 0) {
        TLayout *L = edit_layout();
        int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
        if (a != b)
            for (int i = 0; i < L->n; i++) {
                TLine *l = &L->l[i];
                int la = a > l->start ? a : l->start, lb = b < l->end ? b : l->end;
                if (la > lb || (la == lb && !(b > l->end && a <= l->end))) continue;
                {
                    int xa = text_x_at(E(), L, i, la), xb = text_x_at(E(), L, i, lb);
                    if (b > l->end) xb += 6;
                    c_fill(&win, xa, l->y, xb - xa, l->h, tint(90));
                }
            }
        if (((c_millis() - blink_start) / 530) % 2 == 0) {
            int line = caret_line(L, caret), x = text_x_at(E(), L, line, caret);
            c_fill(&win, x, L->l[line].y, 2, L->l[line].h - 2, obj_text_color(E(), s) == C_RGB(255, 255, 255) ? C_RGB(255, 255, 255) : c_theme.accent);
        }
    }
    /* Animations tab: the step of every animated object (same number = same time) */
    if (tab == TAB_ANIM) {
        int step[MAX_OBJS], start[MAX_OBJS];
        anim_steps(s, step, start);
        for (int i = 0; i < s->n; i++) {
            Obj *o = &s->o[i];
            char t[8];
            int bx, by, bw;
            if (!o->anim) continue;
            bx = sx(o->w < 0 ? o->x + o->w : o->x) - 10;
            by = sy(o->h < 0 ? o->y + o->h : o->y) - 9;
            snprintf(t, sizeof(t), "%d", step[i]);
            bw = c_text_width(t, font_small_bold) + 12;
            c_round_rect(&win, bx, by, bw, 18, 5, start[i] == AS_CLICK ? c_theme.accent : c_shade(c_theme.accent, -30));
            c_text(&win, bx + 6, by + 1, t, font_small_bold, C_RGB(255, 255, 255));
        }
    }
    /* guides while moving */
    if (mode == M_MOVE && moved) {
        CColor g = C_RGB(255, 59, 48);
        if (guide_x >= 0) for (int k = cv_y; k < cv_y + cv_h; k += 6) c_fill(&win, sx(guide_x), k, 1, 3, g);
        if (guide_y >= 0) for (int k = cv_x; k < cv_x + cv_w; k += 6) c_fill(&win, k, sy(guide_y), 3, 1, g);
    }
    /* rubber band / shape being drawn */
    if ((mode == M_BAND || mode == M_DRAW) && moved) {
        int x0 = sx(press_ux < cur_ux ? press_ux : cur_ux), y0 = sy(press_uy < cur_uy ? press_uy : cur_uy);
        int w = abs(cur_ux - press_ux) * cv_w / SLIDE_W, h = abs(cur_uy - press_uy) * cv_w / SLIDE_W;
        if (mode == M_BAND) { c_fill(&win, x0, y0, w, h, tint(40)); c_round_outline(&win, x0, y0, w, h, 1, c_theme.accent); }
        else if (insert_kind == SH_LINE || insert_kind == SH_ARROWLINE)
            c_thick_line(&win, sx(press_ux), sy(press_uy), sx(cur_ux), sy(cur_uy), 2, c_theme.accent, insert_kind == SH_ARROWLINE);
        else if (insert_kind == 100) c_round_outline(&win, x0, y0, w, h, 1, c_theme.accent);
        else gfx_shape(&win, insert_kind, x0, y0, w, h, tint(80), c_theme.accent, 1);
    }
    c_clip(&win, 0, 0, 0, 0);
}

static void draw_notes(void) {
    int y = win.h - STATUS_H - NOTES_H, x = PANEL_W;
    if (!notes_open) return;
    c_fill(&win, x, y, win.w - x, 1, c_theme.line);
    c_fill(&win, x, y + 1, win.w - x, NOTES_H - 1, c_theme.dark ? C_RGBA(0, 0, 0, 40) : C_RGBA(255, 255, 255, 90));
    {
        char before[NOTES_MAX];
        memcpy(before, S()->notes, NOTES_MAX);
        c_textfield(&win, U, NOTES_ID, x + 14, y + 10, win.w - right_w() - x - 28, S()->notes, NOTES_MAX, "Click to add notes");
        if (memcmp(before, S()->notes, NOTES_MAX)) modified = 1;
    }
}

static void notes_button(int *x, int *y, int *w, int *h) {
    *w = 76; *h = STATUS_H - 6;
    *x = win.w - 66 - *w; *y = win.h - STATUS_H + 3;
}
/* before anything is laid out, so the slide gets its new size in the same picture */
static void notes_button_click(void) {
    int bx, by, bw, bh;
    notes_button(&bx, &by, &bw, &bh);
    if (!clicked(bx, by, bw, bh)) return;
    notes_open = !notes_open;
    if (!notes_open && ui.focus == NOTES_ID) ui.focus = 0;
}

static void draw_status(void) {
    char left[32], middle[128], right[16];
    snprintf(left, sizeof(left), "Slide %d of %d", cur + 1, nslides);
    snprintf(middle, sizeof(middle), "Design: %s     Layout: %s", themes[theme].name, layout_name(S()->layout));
    snprintf(right, sizeof(right), "%d %%", cv_w * 100 / SLIDE_W);
    c_office_status(&office, left, middle, c_millis() < message_until ? message : 0, right);
    {   /* the notes button, left of the zoom (the click is taken in notes_button_click) */
        int bx, by, bw, bh;
        notes_button(&bx, &by, &bw, &bh);
        (void)rbtn(bx, by, bw, bh, "Notes", I_NOTES, notes_open);
        if (!notes_open && S()->notes[0]) c_circle(&win, bx + bw - 9, by + bh / 2, 3, c_theme.accent);   /* this slide has notes */
    }
}

/* --- Menus --------------------------------------------------------------------------------- */
static void layout_picture(int x, int y, int w, int h, int l, CColor c) {
    CColor f = (c & 0xFFFFFF) | 0x50000000u;
    c_fill(&win, x, y, w, h, c_theme.dark ? C_RGB(70, 74, 86) : C_RGB(255, 255, 255));
    c_round_outline(&win, x, y, w, h, 2, (c & 0xFFFFFF) | 0x80000000u);
    switch (l) {
    case L_TITLE: c_fill(&win, x + w / 6, y + h / 3, w * 2 / 3, h / 6, f); c_fill(&win, x + w / 4, y + h * 3 / 5, w / 2, h / 10, f); break;
    case L_CONTENT: c_fill(&win, x + 4, y + 4, w - 8, h / 6, f); c_fill(&win, x + 4, y + h / 3, w - 8, h * 3 / 5, f); break;
    case L_SECTION: c_fill(&win, x + 4, y + h / 3, w * 3 / 4, h / 5, f); c_fill(&win, x + 4, y + h * 3 / 5, w / 2, h / 10, f); break;
    case L_TWO: c_fill(&win, x + 4, y + 4, w - 8, h / 6, f); c_fill(&win, x + 4, y + h / 3, w / 2 - 6, h * 3 / 5, f); c_fill(&win, x + w / 2 + 2, y + h / 3, w / 2 - 6, h * 3 / 5, f); break;
    case L_TITLE_ONLY: c_fill(&win, x + 4, y + 4, w - 8, h / 6, f); break;
    }
}

static int palette_pick(int x, int y, int *chosen, CColor *out) {
    CColor row[6] = {C_TH(TC_BG1), C_TH(TC_TITLE), C_TH(TC_TEXT), C_TH(TC_ACCENT), C_TH(TC_ACCENT2), C_TH(TC_ON_ACCENT)}, shown[6];
    for (int i = 0; i < 6; i++) shown[i] = th_color(row[i]);
    return c_office_palette(&office, x, y, "Design colours", row, shown, 6, chosen, out);
}

/* the File menu: new, open (with the last presentations), save, show, quit */
static void file_menu(int fresh) {
    int h = 34, i = 0, rows = 7 + nrecent;
    if (fresh) load_recent();
    rows = 7 + nrecent;
    popup_frame(nrecent ? 300 : 230, rows * h + 12);
    if (menu_item(i++, h, "New", "Ctrl+N", 0)) { popup = 0; maybe_then(2); }
    if (menu_item(i++, h, "Open...", "Ctrl+O", 0)) { popup = 0; maybe_then(3); }
    for (int r = 0; r < nrecent; r++) {          /* the last presentations, one click away */
        char label[80], folder[160];
        const char *b = c_path_name(recent[r]);
        snprintf(label, sizeof(label), "%s", b);
        snprintf(folder, sizeof(folder), "%.*s", (int)(b - recent[r] > 1 ? b - recent[r] - 1 : 1), recent[r]);
        if (menu_item(i++, h, label, folder, 0)) {
            popup = 0;
            snprintf(recent_file, sizeof(recent_file), "%s", recent[r]);
            maybe_then(5);
        }
    }
    if (nrecent) c_office_menu_line(&office, i, h);
    if (menu_item(i++, h, "Save", "Ctrl+S", 0)) { popup = 0; do_save(); }
    if (menu_item(i++, h, "Save As...", "Ctrl+Shift+S", 0)) { popup = 0; save_as_dialog(); }
    if (menu_item(i++, h, "Sample Presentation", "", 0)) { popup = 0; maybe_then(4); }
    if (menu_item(i++, h, "Start Slide Show", "F5", 0)) { popup = 0; start_show(0); }
    if (menu_item(i++, h, "Quit", "", 0)) { popup = 0; maybe_then(1); }
}

/* the layouts as small pictures: for a new slide or to change this one */
static void layout_popup(void) {
    int cols = 3, tw = 104, th = 58, w = cols * (tw + 12) + 12, h = 2 * (th + 30) + 40;
    popup_frame(w, h);
    c_text(&win, popup_x + 14, popup_y + 10, popup == P_NEWSLIDE ? "New slide with layout" : "Change the layout", C_FONT_BOLD, c_theme.text);
    for (int l = 0; l < L_COUNT; l++) {
        int x = popup_x + 12 + (l % cols) * (tw + 12), y = popup_y + 38 + (l / cols) * (th + 30);
        int hov = hovering(x - 4, y - 4, tw + 8, th + 26), on = popup == P_LAYOUT && S()->layout == l;
        if (hov || on) c_round_rect(&win, x - 4, y - 4, tw + 8, th + 26, 6, on ? tint(60) : hover_bg());
        layout_picture(x, y, tw, th, l, c_theme.text);
        c_text(&win, x, y + th + 3, layout_name(l), font_small, c_theme.text);
        if (clicked(x - 4, y - 4, tw + 8, th + 26)) {
            int kind = popup;
            popup = 0;
            if (kind == P_NEWSLIDE) new_slide(l); else apply_layout(l);
        }
    }
}

/* colours for text, fill, outline (with its weight) or the background */
static void color_popup(void) {
    int x, y, chosen = 0, h = popup == P_LINE ? 330 : 296;
    CColor c = 0;
    const char *first = popup == P_FILL ? "No Fill" : popup == P_LINE ? "No Outline" : 0;
    popup_frame(258, h);
    x = popup_x + 14; y = popup_y + 10;
    if (rbtn(x - 6, y, first ? 110 : 236, 26, "Automatic", 0, 0)) { c = C_AUTO; chosen = 1; }
    if (first && rbtn(x + 110, y, 126, 26, first, 0, 0)) { c = C_NONE; chosen = 1; }
    y = palette_pick(x, y + 34, &chosen, &c);
    if (popup == P_LINE) {
        static const int widths[6] = {1, 2, 3, 5, 8, 12};
        c_text(&win, x, y, "Weight", font_tiny, c_theme.text_dim);
        for (int i = 0; i < 6; i++) {
            int bx = x + i * 38, by = y + 16;
            Obj *t = first_target();
            if (rbtn(bx, by, 34, 24, 0, 0, t && t->line_w == widths[i])) { popup = 0; set_all(SET_LINE_W, widths[i]); }
            c_fill(&win, bx + 6, by + 12 - widths[i] / 4, 22, widths[i] / 2 + 1, c_theme.text);
        }
    }
    if (chosen) {
        int kind = popup;
        popup = 0;
        if (kind == P_TEXTCOLOR) set_all(SET_COLOR, c);
        else if (kind == P_FILL) set_all(SET_FILL, c);
        else if (kind == P_LINE) set_all(SET_LINE, c);
        else { undo_push(); S()->bg = c == C_NONE ? C_AUTO : c; touch(); }
    }
}

static void draw_popup(void) {
    int fresh = office.popup_fresh;
    switch (c_office_popup(&office, &ui)) {
    case P_FILE: file_menu(fresh); break;
    case P_NEWSLIDE: case P_LAYOUT: layout_popup(); break;
    case P_FONT: {
        int h = 30;
        popup_frame(230, family_count * h + 12);
        for (int f = 0; f < family_count; f++) {
            int x = popup_x + 6, y = popup_y + 6 + f * h, w = popup_w - 12, hov = hovering(x, y, w, h);
            int font = pb_font(f, 0, 16);
            Obj *t = first_target();
            TStyle st;
            target_style(&st);
            if (hov) c_round_rect(&win, x, y, w, h, 6, c_theme.accent);
            if (t && style_family(t, &st) == f) c_text(&win, x + 6, y + 6, "\xE2\x9C\x93", C_FONT_NORMAL, hov ? C_RGB(255, 255, 255) : c_theme.accent);
            c_text(&win, x + 24, y + (h - c_font_height(font)) / 2, families[f].name, font, hov ? C_RGB(255, 255, 255) : c_theme.text);
            if (clicked(x, y, w, h)) { popup = 0; set_all(SET_FONT, f); }
        }
        break;
    }
    case P_SIZE: {
        static const int sizes[] = {10, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 44, 48, 54, 60, 72, 88, 96};
        int n = sizeof(sizes) / sizeof(sizes[0]), h = 24;
        Obj *t = first_target();
        TStyle st;
        target_style(&st);
        popup_frame(90, n * h + 12);
        for (int i = 0; i < n; i++) {
            char s[8];
            snprintf(s, sizeof(s), "%d", sizes[i]);
            if (menu_item(i, h, s, 0, t && st.size == sizes[i])) { popup = 0; set_all(SET_SIZE, sizes[i]); }
        }
        break;
    }
    case P_ALIGN: {
        static const char *names[8] = {"Align Left", "Align Center", "Align Right", "Align Top", "Align Middle", "Align Bottom",
                                       "Distribute Horizontally", "Distribute Vertically"};
        int h = 32;
        popup_frame(250, 8 * h + 12);
        for (int i = 0; i < 8; i++)
            if (menu_item(i, h, names[i], i == 0 && sel_count() == 1 ? "to slide" : 0, 0)) { popup = 0; align(i); }
        break;
    }
    case P_TEXTCOLOR: case P_FILL: case P_LINE: case P_BG: color_popup(); break;
    }
    c_office_popup_end(&office, &ui);      /* a click outside closes it */
}

/* --- Dialogs ---------------------------------------------------------------------------------- */
static void draw_dialog(void) {
    int r;
    if (dialog == D_ASK) {
        r = c_office_ask(&office, "Save the changes to this presentation?", "Otherwise they will be lost.", "Save", "Don't Save");
        if (r == 1) {
            dialog = 0;
            if (!path[0]) { save_as_dialog(); return; }        /* ask_then stays: it goes on after saving */
            if (save_to(path)) then_continue();
            else ask_then = 0;                                  /* not saved: nothing gets lost */
        } else if (r == 2) { dialog = 0; modified = 0; then_continue(); }
        else if (r == 3) { dialog = 0; ask_then = 0; }
        return;
    }
    if (dialog == D_REPLACE) {
        char t[200];
        snprintf(t, sizeof(t), "\"%s\" already exists.", c_path_name(replace_path));
        r = c_office_ask(&office, t, "Do you want to replace it with this presentation?", "Replace", 0);
        if (r == 1) {
            dialog = 0;
            if (save_to(replace_path)) then_continue();
            else ask_then = 0;
        } else if (r == 3) { dialog = 0; ask_then = 0; }
    }
}

/* --- Designer: ideas for the current slide, on the right ------------------------------------------
   The ideas are made again when the slide changed and the changes pause; their
   small pictures are drawn one per picture of the window, so it stays quick. */
#define IW 222
#define IH 125
#define IDEA_H (IH + 34)
static Slide *ideas[MAX_IDEAS];
static const char *idea_names[MAX_IDEAS];
static uint32_t *idea_pics[MAX_IDEAS];
static int nideas, ideas_ready, idea_scroll, idea_current = -1, ideas_valid;
static const Slide *ideas_for;
static int ideas_version, ideas_theme, ideas_gen;

static void ideas_free(void) {
    for (int i = 0; i < nideas; i++) { slide_free(ideas[i]); free(idea_pics[i]); ideas[i] = 0; idea_pics[i] = 0; }
    nideas = ideas_ready = 0;
}

static int ideas_stale(void) {
    Slide *s = S();
    return !ideas_valid || ideas_for != s || ideas_version != s->version || ideas_theme != theme || ideas_gen != deck_gen;
}

/* how long the main loop may sleep before the Designer has work: -1 = none */
static int ideas_wait(void) {
    if (!designer_open || start_screen) return -1;
    if (ideas_stale()) {
        long long t = (long long)(last_touch + 400) - (long long)c_millis();
        return mode != M_NONE ? -1 : t > 0 ? (int)t + 1 : 0;
    }
    return ideas_ready < nideas ? 5 : -1;
}

static void update_ideas(void) {
    Slide *s = S();
    int S2 = win.scale;
    if (!designer_open || start_screen) return;
    if (ideas_stale()) {
        uint32_t look;
        if (mode != M_NONE || c_millis() - last_touch < 400) return;   /* wait until the changes pause */
        ideas_free();
        nideas = designer_ideas(s, ideas, idea_names, MAX_IDEAS);
        ideas_for = s; ideas_version = s->version; ideas_theme = theme; ideas_gen = deck_gen; ideas_valid = 1;
        look = slide_look(s);
        idea_current = -1;
        for (int i = 0; i < nideas; i++) if (slide_look(ideas[i]) == look) idea_current = i;
        return;
    }
    if (ideas_ready < nideas) {
        int i = ideas_ready++;
        off_init(&thumbbuf, cv_w, cv_h);
        if (!thumbbuf.pixels) return;
        render_slide(&thumbbuf, 0, 0, cv_w, ideas[i], RM_THUMB);
        if (!idea_pics[i]) idea_pics[i] = malloc((size_t)IW * S2 * IH * S2 * 4);
        if (idea_pics[i]) c_downscale(thumbbuf.pixels, thumbbuf.pw, thumbbuf.ph, thumbbuf.pw, idea_pics[i], IW * S2, IH * S2);
    }
}

static void apply_idea(int i) {
    Slide *s = S(), *d = ideas[i];
    if (!d) return;
    undo_push();
    stop_edit();
    for (int k = 0; k < s->n; k++) obj_free(&s->o[k]);
    for (int k = 0; k < d->n; k++) { obj_copy(&s->o[k], &d->o[k]); s->o[k].sel = 0; }
    s->n = d->n;
    touch();
    msg("Design idea used - Ctrl+Z brings the old look back");
}

static void toggle_designer(void) {
    designer_open = !designer_open;
    idea_scroll = 0;
}

static void draw_designer(void) {
    int x = win.w - DESIGNER_W, y = TOP, h = win.h - TOP - STATUS_H, S2 = win.scale, ly = y + 62;
    c_fill(&win, x, y, DESIGNER_W, h, c_sidebar_color());
    c_fill(&win, x, y, 1, h, c_theme.line);
    icon(I_DESIGNER, x + 14, y + 12, 22, c_theme.text);
    c_text(&win, x + 42, y + 13, "Designer", C_FONT_BOLD, c_theme.text);
    if (rbtn(x + DESIGNER_W - 38, y + 9, 28, 28, "\xC3\x97", 0, 0)) { toggle_designer(); return; }
    c_text(&win, x + 16, y + 38, nideas ? "Click an idea to use it" : "Ideas for this slide", font_small, c_theme.text_dim);
    if (!nideas) {
        static const char *hint[] = {"Type a title, a few points or", "insert pictures - ideas for", "the look of the slide", "show up here."};
        if (!ideas_stale() || !designer_has_content(S()))
            for (int k = 0; k < 4; k++) c_text(&win, x + 16, ly + 10 + k * 20, hint[k], font_small, c_theme.text_dim);
        else c_text(&win, x + 16, ly + 10, "Thinking ...", font_small, c_theme.text_dim);
        return;
    }
    {
        int max_scroll = nideas * IDEA_H + 12 - (h - (ly - y));
        if (U->wheel && hovering(x, ly, DESIGNER_W, h - (ly - y))) idea_scroll -= U->wheel * 60;
        if (idea_scroll > max_scroll) idea_scroll = max_scroll;
        if (idea_scroll < 0) idea_scroll = 0;
    }
    c_clip(&win, x + 1, ly, DESIGNER_W - 1, h - (ly - y));
    for (int i = 0; i < nideas; i++) {
        int ix = x + (DESIGNER_W - IW) / 2, iy = ly + i * IDEA_H - idea_scroll, hov;
        if (iy + IDEA_H < ly || iy > y + h) continue;
        hov = hovering(ix - 5, iy - 5, IW + 10, IH + 30) && U->my >= ly;
        if (i == idea_current) c_round_rect(&win, ix - 5, iy - 5, IW + 10, IH + 10, 8, c_theme.accent);
        else if (hov) c_round_rect(&win, ix - 5, iy - 5, IW + 10, IH + 10, 8, hover_bg());
        c_fill(&win, ix + 2, iy + 3, IW, IH, C_RGBA(0, 0, 0, 40));                 /* shadow */
        if (i < ideas_ready && idea_pics[i]) blit(&win, ix * S2, iy * S2, idea_pics[i], IW * S2, IH * S2);
        else c_fill(&win, ix, iy, IW, IH, c_theme.dark ? C_RGB(60, 64, 76) : C_RGB(226, 228, 234));
        c_text(&win, ix + 2, iy + IH + 8, idea_names[i], i == idea_current ? font_small_bold : font_small, i == idea_current ? c_theme.accent : c_theme.text);
        if (i == idea_current) c_text(&win, ix + IW - 16, iy + IH + 8, "\xE2\x9C\x93", font_small_bold, c_theme.accent);
        if (U->my >= ly && clicked(ix - 5, iy - 5, IW + 10, IH + 30) && i != idea_current) apply_idea(i);
    }
    c_clip(&win, 0, 0, 0, 0);
}

/* --- Start screen: choose a design first (like the real PowerPoint) ----------------------------- */
#define ST_W C_OFFICE_TILE_W
#define ST_H C_OFFICE_TILE_H
static uint32_t *start_pics[16];

static void start_pictures(void) {
    int S2 = win.scale, old = theme;
    for (int t = 0; t <= theme_count && t < 16; t++) {
        Slide *s;
        if (start_pics[t]) continue;
        if (!(s = slide_new(L_TITLE))) return;
        theme = t < theme_count ? t : 1;
        if (t == theme_count) {                 /* the sample presentation */
            obj_set_text(&s->o[0], "Take a Tour");
            obj_set_text(&s->o[1], "A sample presentation");
        } else if (t > 0) {
            obj_set_text(&s->o[0], themes[t].name);
            obj_set_text(&s->o[1], "Presentation title");
        }
        off_init(&thumbbuf, cv_w, cv_h);
        if (thumbbuf.pixels) {
            render_slide(&thumbbuf, 0, 0, cv_w, s, RM_THUMB);
            start_pics[t] = malloc((size_t)ST_W * S2 * ST_H * S2 * 4);
            if (start_pics[t]) c_downscale(thumbbuf.pixels, thumbbuf.pw, thumbbuf.ph, thumbbuf.pw, start_pics[t], ST_W * S2, ST_H * S2);
        }
        slide_free(s);
        theme = old;
        return;                                 /* one per picture of the window */
    }
}

static int start_pending(void) {
    for (int t = 0; t <= theme_count && t < 16; t++) if (!start_pics[t]) return 1;
    return 0;
}

static void choose_design(int t) {
    deck_new();
    theme = t;
    deck_dirty_all();
    start_screen = 0;
    update_title();
}

static void draw_start(void) {
    const char *names[16], *rec[RECENT];
    COfficeStart st;
    int n = theme_count + 1 < 16 ? theme_count + 1 : 16, r;
    for (int i = 0; i < n; i++) names[i] = i == 0 ? "Blank Presentation" : i == theme_count ? "Take a Tour" : themes[i].name;
    for (int i = 0; i < nrecent; i++) rec[i] = recent[i];
    memset(&st, 0, sizeof(st));
    st.app_name = "PowerBird";
    st.subtitle = "Choose a design for your new presentation";
    st.names = names;
    st.pictures = start_pics;
    st.count = n;
    st.recent = rec;
    st.recent_count = nrecent;
    r = c_office_start(&office, &st);
    if (r == C_OFFICE_START_OPEN) open_dialog();
    else if (r >= C_OFFICE_START_RECENT) {
        char f[256];
        snprintf(f, sizeof(f), "%s", recent[r - C_OFFICE_START_RECENT]);
        open_deck(f);
        if (!strcmp(path, f)) start_screen = 0;
    } else if (r == theme_count) { deck_sample(); start_screen = 0; update_title(); }
    else if (r >= 0) choose_design(r);
}

/* --- One whole picture of the window ------------------------------------------------------------ */
static void draw(void) {
    c_menu_hide_input(&ui, &cmenu);     /* nothing behind an open menu gets clicks */
    dead = ui;
    dead.mx = dead.my = -10000;
    dead.clicked = 0;
    dead.down = 0;
    dead.key = 0;
    dead.wheel = 0;
    c_office_input(&office, (popup || dialog) ? &dead : &ui);
    if (!start_screen) notes_button_click();
    layout_canvas();
    if (start_screen) {
        start_pictures();
        draw_start();
        c_office_input(&office, &ui);
        if (dialog) draw_dialog();
        update_title();
        return;
    }
    update_thumbs(mode == M_NONE ? 2 : 0);
    update_ideas();
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    draw_tabs();
    if (tab == TAB_HOME) ribbon_home();
    else if (tab == TAB_INSERT) ribbon_insert();
    else if (tab == TAB_DESIGN) ribbon_design();
    else if (tab == TAB_TRANS) ribbon_trans();
    else if (tab == TAB_ANIM) ribbon_anim();
    else ribbon_show();
    c_fill(&win, 0, TOP - 1, win.w, 1, c_theme.line);
    draw_panel();
    draw_canvas();
    draw_notes();
    if (right_w()) draw_designer();
    draw_status();
    c_office_input(&office, &ui);
    if (popup) draw_popup();
    if (dialog) draw_dialog();
    context_menu();
    update_title();
}

/* --- Showing: only the parts of the window that changed (c_present_changes compares with what is
   on screen, so resizing or a new theme is caught by itself). The whole window is shown only when the
   system asks for it again (EV_REDRAW) or after an Open/Save window. */
static void present_changes(void) {
    if (present_full) { c_present(&win); present_full = 0; }
    else c_present_changes(&win);
}

/* --- Keys ----------------------------------------------------------------------------------- */
static void nudge(int dx, int dy) {
    static unsigned long long last;
    if (!sel_count()) return;
    if (c_millis() - last > 800) undo_push();       /* one undo step for a series of nudges */
    last = c_millis();
    for (int i = 0; i < S()->n; i++) if (S()->o[i].sel) { S()->o[i].x += dx; S()->o[i].y += dy; }
    touch();
}

static void key(int k, int mods) {
    int ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT;
    if (k == K_F5) { start_show(shift ? cur : 0); return; }
    if (ctrl) {
        int c = k < 0x100 ? tolower(k) : k;
        if (c == 'z' || c == 'y') {
            int r = (c == 'y' || shift);                 /* Ctrl+Y and Ctrl+Shift+Z: redo */
            stop_edit();
            mode = M_NONE;                                 /* the objects being dragged are gone */
            guide_x = guide_y = -1;
            if (r ? redo() : undo()) msg(r ? "Redo" : "Undo");
            else msg(r ? "Nothing to redo" : "Nothing to undo");
        }
        else if (c == 's') { if (shift) save_as_dialog(); else do_save(); }
        else if (c == 'o') maybe_then(3);
        else if (c == 'n') maybe_then(2);
        else if (c == 'm') new_slide(L_CONTENT);
        else if (c == 'd') duplicate_objects();
        else if (c == 'b' && (edit >= 0 || sel_count())) { TStyle st; target_style(&st); set_all(SET_BOLD, !st.bold); }
        else if (c == 'u' && (edit >= 0 || sel_count())) { TStyle st; target_style(&st); set_all(SET_UNDERLINE, !st.underline); }
        else if (c == 'l') set_all(SET_ALIGN, A_LEFT);
        else if (c == 'e') set_all(SET_ALIGN, A_CENTER);
        else if (c == 'r') set_all(SET_ALIGN, A_RIGHT);
        else if (c == 'a') {
            if (edit >= 0) { anchor = 0; caret = (int)strlen(E()->text); }
            else for (int i = 0; i < S()->n; i++) S()->o[i].sel = 1;
        } else if (c == 'c' || c == 'x') {
            if (edit >= 0 && caret != anchor) {          /* text: as a new text box later */
                int a = caret < anchor ? caret : anchor, b = caret < anchor ? anchor : caret;
                Obj t;
                obj_sub_text(&t, E(), a, b);
                t.role = 0; t.sel = 0;
                for (int i = 0; i < nclip; i++) obj_free(&clip[i]);
                clip[0] = t; nclip = 1;
                if (c == 'x') { edit_change(); delete_selected_text(); fit_box(E()); touch(); }
            } else if (panel_focus && !sel_count()) {
                if (clip_slide) slide_free(clip_slide);
                clip_slide = slide_copy(S());
                for (int i = 0; i < nclip; i++) obj_free(&clip[i]);
                nclip = 0;
                if (c == 'x') delete_slide();
                msg("Slide copied");
            } else {
                copy_objects();
                if (c == 'x') delete_objects();
                else if (sel_count()) msg("Copied");
            }
        } else if (c == 'v') {
            if (edit >= 0 && nclip == 1 && clip[0].type == O_TEXT) insert_text(clip[0].text);
            else paste();
        }
        return;
    }
    if (edit >= 0) { edit_key(k, mods); return; }
    if (sel_count()) {
        int step = shift ? 20 : 4;
        if (k == K_DELETE || k == K_BACKSPACE) delete_objects();
        else if (k == K_ESC) select_none();
        else if (k == K_LEFT) nudge(-step, 0);
        else if (k == K_RIGHT) nudge(step, 0);
        else if (k == K_UP) nudge(0, -step);
        else if (k == K_DOWN) nudge(0, step);
        else if (k == K_TAB) {
            int i = first_sel();
            select_none();
            S()->o[(i + (shift ? S()->n - 1 : 1)) % S()->n].sel = 1;
        } else if (sel_count() == 1 && has_text(&S()->o[first_sel()])) {
            if (k == K_ENTER) start_edit(first_sel(), 1);
            else if ((k >= 32 && k < 0x100 && k != 127) || k >= 0x2000) {   /* typing goes into the text */
                start_edit(first_sel(), 1);
                edit_key(k, mods);
            }
        }
        return;
    }
    if (k == K_ESC) { insert_kind = -1; return; }
    if (k == K_TAB && S()->n) { S()->o[shift ? S()->n - 1 : 0].sel = 1; return; }
    if (k == K_PAGE_DOWN || k == K_DOWN || (k == K_RIGHT && panel_focus)) go_slide(cur + 1);
    else if (k == K_PAGE_UP || k == K_UP || (k == K_LEFT && panel_focus)) go_slide(cur - 1);
    else if (k == K_HOME) go_slide(0);
    else if (k == K_END) go_slide(nslides - 1);
    else if ((k == K_DELETE || k == K_BACKSPACE) && panel_focus) delete_slide();
    else if (k == K_ENTER && panel_focus) new_slide(L_CONTENT);
}

/* --- Events ------------------------------------------------------------------------------------- */
/* --- Right-click menu (the shared one of Colibri: CMenu) ----------------------------------------
   On an object or the empty slide: the object menu. On a slide in the strip: the slide menu.
   Holding the left button still on the slide for a moment opens it too (like a long tap). */
enum { MENU_OBJECTS = 1, MENU_SLIDES };
enum { A_CUT = 1, A_COPY, A_PASTE, A_DUP, A_DEL, A_FRONT, A_BACK, A_EDIT, A_NEW_SLIDE, A_DUP_SLIDE, A_DEL_SLIDE, A_SHOW_HERE };

static void want_menu(int kind, int x, int y) {
    if (kind == MENU_OBJECTS) {
        int hit = object_at(ux(x), uy(y));
        if (hit >= 0 && !S()->o[hit].sel) { stop_edit(); select_none(); S()->o[hit].sel = 1; }
    } else {
        int i = thumb_at(y);
        if (i >= 0 && i < nslides && i != cur) go_slide(i);
    }
    cmenu_kind = kind;
    cmenu_want = 1;
}

/* last thing in draw(): opens, draws and runs the menu */
static void context_menu(void) {
    const char *items[16];
    char text[16][40];
    int act[16], n = 0, any = sel_count() > 0, one = sel_count() == 1;
#define ITEM(label, a, on) do { snprintf(text[n], sizeof(text[n]), "%s%s", (on) ? "" : "!", label); items[n] = text[n]; act[n++] = a; } while (0)
#define LINE() do { items[n] = "-"; act[n++] = 0; } while (0)
    if (cmenu_kind == MENU_SLIDES) {
        ITEM("New Slide", A_NEW_SLIDE, 1);
        ITEM("Duplicate Slide", A_DUP_SLIDE, 1);
        ITEM("Delete Slide", A_DEL_SLIDE, nslides > 1);
        LINE();
        ITEM("Paste", A_PASTE, nclip > 0 || clip_slide);
        LINE();
        ITEM("Start Show Here", A_SHOW_HERE, 1);
    } else {
        ITEM("Cut", A_CUT, any);
        ITEM("Copy", A_COPY, any);
        ITEM("Paste", A_PASTE, nclip > 0 || clip_slide);
        LINE();
        ITEM("Duplicate", A_DUP, any);
        ITEM("Delete", A_DEL, any);
        LINE();
        ITEM("Bring to Front", A_FRONT, any);
        ITEM("Send to Back", A_BACK, any);
        LINE();
        ITEM("Edit Text", A_EDIT, one && has_text(&S()->o[first_sel()]));
    }
#undef ITEM
#undef LINE
    if (cmenu_want) { c_menu_open(&cmenu, &ui); cmenu_want = 0; }
    int i = c_menu(&win, &ui, &cmenu, items, n);
    if (i < 0) return;
    switch (act[i]) {
    case A_CUT: copy_objects(); delete_objects(); break;
    case A_COPY: copy_objects(); msg("Copied"); break;
    case A_PASTE: paste(); break;
    case A_DUP: duplicate_objects(); break;
    case A_DEL: delete_objects(); break;
    case A_FRONT: arrange(1); break;
    case A_BACK: arrange(0); break;
    case A_EDIT: start_edit(first_sel(), 1); break;
    case A_NEW_SLIDE: new_slide(L_CONTENT); break;
    case A_DUP_SLIDE: duplicate_slide(); break;
    case A_DEL_SLIDE: delete_slide(); break;
    case A_SHOW_HERE: start_show(cur); break;
    }
}

#define LONG_PRESS_MS 650
static int long_press_wait(void) {
    if ((mode != M_MOVE && mode != M_BAND) || moved || popup || dialog || cmenu.open) return -1;
    long long left = (long long)(press_ms + LONG_PRESS_MS) - (long long)c_millis();
    return left > 0 ? (int)left : 0;
}
static void long_press(void) {
    if (long_press_wait() != 0) return;
    mode = M_NONE;
    pending_edit = 0;
    guide_x = guide_y = -1;
    right_down = 1;                     /* the release of this press must not click in the menu */
    want_menu(MENU_OBJECTS, press_x, press_y);
}

static int in_canvas_area(int x, int y) { return x >= PANEL_W && x < win.w - right_w() && y >= TOP && y < win.h - STATUS_H - NOTES_H; }
static int in_panel(int x, int y) { return x < PANEL_W && y >= TOP && y < win.h - STATUS_H; }

static void on_event(CEvent *e) {
    if (e->type == EV_MOUSE_UP && right_down) { right_down = 0; return; }   /* end of a long press */
    if (start_screen && !dialog) {                  /* the start screen only needs clicks and Esc */
        if (e->type == EV_KEY && e->key == K_ESC) { start_screen = 0; e->key = 0; }
        else if (e->type == EV_KEY && (e->mods & MOD_CTRL) && (e->key == 'o' || e->key == 'O')) { open_dialog(); e->key = 0; }
        else if (e->type == EV_KEY) e->key = 0;
        if (e->type == EV_RIGHT_CLICK) return;
        if (e->type == EV_CLOSE) exit(0);
        if (e->type == EV_RESIZE) { c_window_resize(&win, e->x, e->y); }
        c_ui_event(&ui, e);
        return;
    }
    if (cmenu.open && (e->type == EV_KEY || e->type == EV_MOUSE_DOWN || e->type == EV_MOUSE_UP ||
                       e->type == EV_MOUSE_MOVE || e->type == EV_WHEEL || e->type == EV_RIGHT_CLICK)) {
        c_ui_event(&ui, e);             /* an open menu gets everything */
        return;
    }
    switch (e->type) {
    case EV_CLOSE:
        if (!modified) exit(0);
        dialog = D_ASK;
        ask_then = 1;
        break;
    case EV_RESIZE:
        c_window_resize(&win, e->x, e->y);
        break;
    case EV_REDRAW:
        present_full = 1;
        break;
    case EV_KEY:
        if (dialog) {
            if (e->key == K_ESC) { dialog = 0; ask_then = 0; ui.focus = 0; e->key = 0; }
            break;
        }
        if (popup) { if (e->key == K_ESC) popup = 0; e->key = 0; break; }
        if (ui.focus == NOTES_ID && !(e->mods & MOD_CTRL) && e->key != K_F5) break;   /* the notes field types */
        key(e->key, e->mods);
        e->key = 0;
        break;
    case EV_RIGHT_CLICK:
        if (popup || dialog || mode != M_NONE) break;
        if (in_canvas_area(e->x, e->y)) want_menu(MENU_OBJECTS, e->x, e->y);
        else if (in_panel(e->x, e->y) && thumb_at(e->y) < nslides) want_menu(MENU_SLIDES, e->x, e->y);
        break;
    case EV_MOUSE_DOWN:
        right_down = 0;
        if (popup || dialog) break;
        if (in_canvas_area(e->x, e->y)) canvas_down(e->x, e->y, e->mods);
        else if (in_panel(e->x, e->y)) panel_down(e->x, e->y);
        break;
    case EV_MOUSE_MOVE:
        if (mode == M_THUMB) {
            if (abs(e->y - press_y) > 8) {
                thumb_drop = (e->y - TOP - 12 + panel_scroll + ITEM_H / 2) / ITEM_H;
                if (thumb_drop < 0) thumb_drop = 0;
                if (thumb_drop > nslides) thumb_drop = nslides;
            }
        } else if (mode != M_NONE) canvas_drag(e->x, e->y, e->mods);
        break;
    case EV_MOUSE_UP:
        if (mode == M_THUMB) panel_up();
        else if (mode != M_NONE) canvas_up(e->x, e->y, e->mods);
        break;
    case EV_WHEEL:
        if (dialog || popup) break;
        if (in_panel(ui.mx, ui.my)) panel_scroll -= e->wheel * 40;
        else if (in_canvas_area(ui.mx, ui.my) && edit < 0) go_slide(cur - e->wheel);
        break;
    case EV_FOCUS:
        if (!e->x && mode != M_NONE) { mode = M_NONE; guide_x = guide_y = -1; }
        break;
    }
    c_ui_event(&ui, e);
}

int main(int argc, char **argv) {
    CEvent e;
    CSysInfo info;
    int w = 1240, h = 700;
    c_sysinfo(&info);
    if (w > info.screen_w - 24) w = info.screen_w - 24;
    if (h > info.screen_h - 32 - 40 - 74 - 6) h = info.screen_h - 32 - 40 - 74 - 6;
    if (w < 800) w = 800;
    if (h < 500) h = 500;
    if (c_window_open(&win, w, h, "PowerBird", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    fonts_init();
    c_office_init(&office, &win, &ui, C_RGB(229, 84, 44));      /* PowerBird orange */
    office.app_icon = app_icon;
    deck_new();
    if (argc > 1 && argv[1][0]) {
        FILE *f = fopen(argv[1], "r");
        if (!f) snprintf(path, sizeof(path), "%s", argv[1]);     /* not there yet: Save makes it */
        else {
            fclose(f);
            open_deck(argv[1]);                                    /* a foreign file is never overwritten */
        }
    } else {
        start_screen = 1;                                          /* first choose a design */
        load_recent();
    }
    draw();
    c_present(&win);
    for (;;) {
        int timeout = (edit >= 0 || ui.focus || dialog || c_millis() < message_until) ? 530 : -1;
        int lp = long_press_wait(), tw = thumbs_wait(), iw = ideas_wait();
        if (lp >= 0 && (timeout < 0 || lp < timeout)) timeout = lp;
        if (tw >= 0 && (timeout < 0 || tw < timeout)) timeout = tw;
        if (iw >= 0 && (timeout < 0 || iw < timeout)) timeout = iw;
        if (start_screen && start_pending()) timeout = 5;
        if (c_event(&e, timeout)) {
            on_event(&e);
            /* take everything that is already waiting before drawing again
               (but text fields need one key per picture) */
            if (!ui.focus && !dialog)
                while (e.type != EV_KEY && c_event(&e, 0)) on_event(&e);
        }
        long_press();
        draw();
        c_ui_end(&ui);
        present_changes();
    }
}
