/* PowerBird -- presentations for Colibri OS.
   Shared parts of all files:
     gfx.c       pixels: shapes with smooth edges, pictures (PNG/BMP)
     render.c    designs, fonts, text layout, drawing a whole slide
     doc.c       the presentation itself: slides, objects, save/open, undo
     show.c      the full-screen slide show with transitions
     powerbird.c the editor window (ribbon, slide strip, canvas, dialogs) */
#pragma once
#include <stdint.h>
#include <colibri.h>

/* A slide is always 960 x 540 units (16:9); everything is scaled from that */

#define SLIDE_W 960
#define SLIDE_H 540
#define MAX_OBJS 80
#define NOTES_MAX 512

/* Special colours (all fully transparent, so nobody can pick them by accident) */
#define C_NONE 0x00000000u      /* no fill / no outline */
#define C_AUTO 0x00FFFFFEu      /* take the colour from the design */
/* A colour of the design (it changes along when another design is chosen);
   lvl 1..15 makes it see-through (opacity lvl * 16) */
enum { TC_BG1, TC_BG2, TC_TITLE, TC_TEXT, TC_ACCENT, TC_ACCENT2, TC_ON_ACCENT, TC_ACCENT_DARK, TC_ACCENT_LIGHT, TC_COUNT };
#define C_TH(k)       (0x00FFFF00u | (uint32_t)(k))
#define C_THA(k, lvl) (0x00FFFF00u | ((uint32_t)(lvl) << 4) | (uint32_t)(k))
int is_th_color(CColor c);
CColor th_color(CColor c);      /* the real colour of a design colour; other colours stay */

enum { O_TEXT, O_SHAPE, O_IMAGE };
enum { SH_RECT, SH_ROUND, SH_ELLIPSE, SH_TRIANGLE, SH_RTRIANGLE, SH_DIAMOND, SH_PENTAGON, SH_HEXAGON,
       SH_STAR, SH_ARROW, SH_CHEVRON, SH_HEART, SH_LINE, SH_ARROWLINE, SH_COUNT };
/* placeholders of a layout; R_ITEM: one point of a list the Designer spread out (cards, steps);
   R_DECO: decoration the Designer added (replaced by the next design) */
enum { R_NONE, R_TITLE, R_SUBTITLE, R_BODY, R_ITEM, R_DECO };
enum { A_LEFT, A_CENTER, A_RIGHT };
enum { V_TOP, V_MIDDLE, V_BOTTOM };
enum { L_TITLE, L_CONTENT, L_SECTION, L_TWO, L_TITLE_ONLY, L_BLANK, L_COUNT };
enum { T_NONE, T_FADE, T_PUSH, T_WIPE, T_SPLIT, T_COVER, T_UNCOVER, T_ZOOM, T_CIRCLE, T_BLINDS,
       T_CUBE, T_FLIP, T_DISSOLVE, T_BLACK, T_CLOCK, T_COUNT };
/* animations of single objects in the slide show */
enum { AN_NONE, AN_APPEAR, AN_FADE, AN_FLY, AN_ZOOM, AN_WIPE, AN_FLOAT, AN_COUNT };
enum { AS_CLICK, AS_WITH, AS_AFTER };   /* starts: on click, with the previous, after the previous */

/* Own formatting for a part of a text: valid from byte "at" up to the next part.
   Before the first part the values of the object itself count. */
#define MAX_RUNS 32
typedef struct { int at; short size; signed char font, bold, underline, pad; CColor color; } Run;
typedef struct { int font, size, bold, underline; CColor color; } TStyle;

typedef struct {
    int type, shape;
    int x, y, w, h;             /* slide units; lines: from (x,y) to (x+w,y+h), w/h may be negative */
    CColor fill, line;          /* C_NONE, C_AUTO or a colour */
    int line_w;                 /* outline thickness in slide units */
    char *text;                 /* UTF-8, never 0 */
    int font;                   /* family number, -1 = from the design */
    int size, bold, underline;  /* size in points (of the 960-wide slide) */
    CColor color;               /* text colour, C_AUTO = from the design */
    int align, valign, bullets;
    int role;                   /* R_... */
    char image[160];            /* picture file */
    int fit;                    /* pictures: 1 = fill the box and cut off what sticks out */
    int anim, anim_order, anim_start;   /* AN_..., place in the order (1, 2, ...), AS_... */
    int sel;                    /* selected in the editor */
    int nruns;                  /* parts of the text with their own size, font, bold ... (marked text) */
    Run runs[MAX_RUNS];
} Obj;

typedef struct {
    Obj o[MAX_OBJS];
    int n;
    int layout, trans, trans_ms;
    CColor bg;                  /* C_AUTO = from the design */
    char notes[NOTES_MAX];
    uint32_t *thumb;            /* small picture for the slide strip */
    int thumb_dirty;
    int version;                /* counts changes (the editor keeps a picture of the slide) */
} Slide;

/* --- The presentation (doc.c) ----------------------------------------------- */
extern Slide **slides;
extern int nslides, cur, theme;
extern char path[256];
extern int modified;
extern int deck_gen;            /* counts new/opened presentations and undo steps */

Slide *slide_new(int layout);
void slide_free(Slide *s);
Slide *slide_copy(const Slide *s);
void slide_insert(int at, Slide *s);
void slide_remove(int at);
void slide_set_layout(Slide *s, int layout);
Obj *obj_add(Slide *s, int type);
void obj_init(Obj *o, int type);
void obj_copy(Obj *dst, const Obj *src);
void obj_free(Obj *o);
void obj_remove(Slide *s, int i);
void obj_set_text(Obj *o, const char *t);     /* also forgets the own formatting of parts */
/* formatting of parts of the text */
void obj_style_at(const Obj *o, int byte, TStyle *st);   /* how the character at this byte looks */
int runs_split(Obj *o, int at);         /* a part starts here: its index, -1 = too many parts, -2 = at the end */
void runs_insert(Obj *o, int at, int n);        /* n bytes were put in at "at" (they look like the byte before) */
void runs_delete(Obj *o, int a, int b);         /* bytes a..b-1 were taken out */
void runs_tidy(Obj *o);                         /* joins parts that look the same, drops empty ones */
void runs_scale(Obj *o, float k);               /* all sizes times k (the Designer makes text smaller) */
void runs_take(Obj *dst, const Obj *src);       /* the parts of src, sizes in step with dst->size */
void obj_sub_text(Obj *dst, const Obj *src, int a, int b);  /* dst = bytes a..b-1 of src with their look */
void deck_new(void);
void deck_clear(void);
char *deck_to_string(void);
int deck_from_string(const char *s);
int deck_save(const char *file);
int deck_load(const char *file);
void deck_dirty_all(void);
void deck_sample(void);
void anim_renumber(Slide *s);    /* animation order 1..n again, without gaps */
int anim_count(const Slide *s);
/* The animations as steps: everything in one step starts at the same time.
   step[i] = 1, 2, ... (0 = object i is not animated), start[i] = how that step starts
   (AS_CLICK, AS_AFTER: after the step before, AS_WITH: only step 1, by itself with the slide).
   Returns the number of steps. */
int anim_steps(const Slide *s, int *step, int *start);
/* The way back: key[i] says which objects belong together and in which order (any numbers) */
void anim_set_steps(Slide *s, const int *key, const int *start);
uint32_t slide_look(const Slide *s);    /* a fingerprint of everything seen on a slide */
/* undo / redo: snapshot BEFORE a change */
void undo_push(void);
int undo(void);
int redo(void);
void undo_reset(void);
int can_undo(void);
int can_redo(void);

/* --- Drawing (gfx.c): real pixels ----------------------------------------- */
typedef struct { float x, y; } Pt;
void gfx_poly(CWindow *w, const Pt *p, const int *counts, int contours, CColor c, int even_odd);
int shape_points(int shape, float x, float y, float w, float h, Pt *out);   /* max 160 points */
void gfx_shape(CWindow *w, int shape, float x, float y, float wd, float ht, CColor fill, CColor line, float lw);
void gfx_ellipse(CWindow *w, float cx, float cy, float rx, float ry, CColor c);
typedef struct { char path[160]; int w, h, failed; uint32_t *px; } Pic;
Pic *pic_get(const char *file);
void off_init(CWindow *o, int w, int h);       /* an unseen picture to draw into */
/* one picture of a transition from a to b, p = 0..256 (show.c) */
void trans_frame(uint32_t *out, int ostride, const uint32_t *a, const uint32_t *b, int w, int h, int type, int p);
void blit(CWindow *dst, int x, int y, const uint32_t *src, int sw, int sh);    /* real pixels, opaque */

/* --- Designs, fonts and text (render.c) ------------------------------------- */
typedef struct {
    const char *name;
    CColor bg1, bg2, title, text, accent, accent2, on_accent;
    int title_font, body_font;
    int deco;
} Theme;
extern const Theme themes[];
extern const int theme_count;
typedef struct { char name[40]; char regular[48], bold[48]; } Family;
extern Family families[];
extern int family_count;
void fonts_init(void);
int pb_font(int family, int bold, int size);
const char *trans_name(int t);
const char *layout_name(int l);
const char *shape_name(int s);
int obj_family(const Obj *o);
CColor obj_text_color(const Obj *o, const Slide *s);
CColor obj_fill(const Obj *o);
CColor obj_line(const Obj *o);

#define MAX_LINES 200
typedef struct { int start, end, x, y, w, bullet, h, asc; } TLine;   /* h, asc: height and baseline of this line */
typedef struct {
    int font, lh, n, ascent;    /* font and line height of the object's own look */
    int dw;                     /* the slide width it was laid out for */
    TLine l[MAX_LINES];
} TLayout;
/* Text of an object laid out for a slide drawn at (ox,oy) with width dw (points) */
void text_layout(const Obj *o, int ox, int oy, int dw, TLayout *L);
int text_x_at(const Obj *o, const TLayout *L, int line, int byte);
int text_hit(const Obj *o, const TLayout *L, int mx, int my);
int text_measure(const char *t, int n, int font);
enum { RM_EDIT, RM_SHOW, RM_THUMB };
void render_slide(CWindow *dst, int ox, int oy, int dw, const Slide *s, int mode);
/* only a part: the background (bg = 1) and the objects from..to-1 */
void render_part(CWindow *dst, int ox, int oy, int dw, const Slide *s, int mode, int bg, int from, int to);
extern int (*render_skip)(const Obj *o);     /* the slide show hides objects that come later */
void render_hints(CWindow *d, int ox, int oy, int dw, const Slide *s, int skip);
void render_theme_preview(CWindow *dst, int x, int y, int w, int h, int t);

/* --- Designer (designer.c): ideas for the look of a slide ------------------------ */
#define MAX_IDEAS 12
int designer_ideas(const Slide *s, Slide **out, const char **names, int max);   /* fills out[], returns how many */
int designer_has_content(const Slide *s);
/* --- Slide show (show.c) ------------------------------------------------------------ */
int show_run(CWindow *editor, int start);
void show_preview(CWindow *win, int x, int y, int dw);
void anim_preview(CWindow *win, int x, int y, int dw);
const char *anim_name(int a);
