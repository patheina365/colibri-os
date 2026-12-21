/* Colibri OS -- everything a program needs for windows and controls.
   See sdk/GUIDE.md. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "../abi.h"
#include "../shared.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- Raw system call ------------------------------------------------------ */
long c_syscall(long nr, long a, long b, long c, long d, long e);

/* --- Colours: 0xAARRGGBB (AA = opacity, FF = solid) ----------------------- */
typedef uint32_t CColor;
#define C_RGB(r, g, b) (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define C_RGBA(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
/* "#RGB", "#RGBA", "#RRGGBB", "#RRGGBBAA" (the # may be missing) -> *c; how many letters it took, 0 = no colour */
int c_color_hex(const char *s, uint32_t *c);
/* CSS: "#hex", "rgb(...)", "rgba(...)", "hsl(...)", "hsla(...)", the 148 names, system colours, "transparent". 1 = it is one */
int c_color_css(const char *s, uint32_t *c);
/* Traffic lights: good, warning, bad (the system colours, like on the Mac) */
#define C_COLOR_GOOD C_RGB(52, 199, 89)
#define C_COLOR_WARN C_RGB(255, 159, 10)
#define C_COLOR_BAD  C_RGB(255, 69, 58)
#define C_COLOR_LEVEL(pct) ((pct) >= 85 ? C_COLOR_BAD : (pct) >= 60 ? C_COLOR_WARN : C_COLOR_GOOD)   /* a load in percent */

/* --- Fonts ------------------------------------------------------------------
   Real TrueType fonts from /system/fonts, in any size, for every program.
   The standard ones are ready to use; any other: c_font("Name", size). */
#define C_FONT_NORMAL 0         /* Inter 15 */
#define C_FONT_BOLD   1         /* Inter SemiBold 15 */
#define C_FONT_LARGE  2         /* Inter Display SemiBold 24 */
#define C_FONT_TITLE  3         /* Inter Display Bold 46 */
#define C_FONT_MONO   4         /* JetBrains Mono 14, fixed width */
/* A font from /system/fonts by file name without ".ttf" (e.g. "Nunito-Bold",
   "SourceSerif4-Regular", "Colibri"), size in points. Returns the number to
   give to c_text, or -1 if there is no such font. Same name + size = same number. */
int c_font(const char *name, int size);
/* The font's own full name, e.g. "Source Serif 4 Bold"; returns its length */
int c_font_name(int font, char *out, int max);
/* Names of all fonts in /system/fonts (sorted); returns how many */
int c_font_list(char names[][48], int max);
/* Special characters of the Colibri font */
#define C_CHAR_BIRD      "\xEE\x80\x80"     /* U+E000 hummingbird */
#define C_CHAR_DEAD_BIRD "\xEE\x80\x81"     /* U+E001 dead hummingbird */
#define C_CHAR_FLOWER    "\xEE\x80\x82"     /* U+E002 flower */

/* --- Windows ---------------------------------------------------------------- */
/* Sizes and positions are in POINTS. On a Retina screen (scale 2) one point
   is 2 x 2 real pixels: the SDK draws everything twice as fine by itself,
   programs do not have to care. Only whoever writes into "pixels" directly
   (or passes images to c_image) works with real pixels: pw x ph. */
typedef struct {
    int id;                     /* id at the kernel */
    int w, h;                   /* size of the content in points */
    uint32_t *pixels;           /* pw * ph real pixels, row by row (drawn unseen) */
    uint32_t *shown;            /* what the screen shows; c_present copies pixels there */
    int flags;
    /* drawing only inside this rectangle (in real pixels, see c_clip) */
    int cx0, cy0, cx1, cy1;
    int scale;                  /* 1, or 2 on Retina screens */
    int pw, ph;                 /* real pixels: w * scale, h * scale */
} CWindow;

/* flags: 0, WINDOW_RESIZABLE, WINDOW_TRANSPARENT (or both) */
int c_window_open(CWindow *win, int width, int height, const char *title, int flags);
/* Full screen for your window (a slide show, a game, a film), or back: an EV_RESIZE follows. Or open it so
   at once with WINDOW_FULLSCREEN. The person can always leave it: mouse at the top, Win, F11. 0 = ok */
int c_window_fullscreen(CWindow *win, int on);
void c_window_title(CWindow *win, const char *title);
void c_window_min_size(CWindow *win, int width, int height);   /* the user cannot make it smaller (content size; 0, 0 = the usual 200 x 120) */
void c_window_title_color(CWindow *win, CColor color);    /* title bar in your colour (0 = glass as usual) */
int c_window_resize(CWindow *win, int width, int height);  /* call after EV_RESIZE */
void c_window_close(CWindow *win);
/* Drawing happens out of sight; only c_present puts the finished picture on
   the screen -- so nobody ever sees a half-drawn window. */
void c_present(CWindow *win);                               /* show the whole window again */
void c_present_rect(CWindow *win, int x, int y, int w, int h);
void c_present_changes(CWindow *win);                       /* only what changed: fast for big windows */

/* Get an event. timeout_ms: 0 = don't wait, -1 = wait until one arrives.
   Returns 1 = event, 0 = none. */
int c_event(CEvent *e, int timeout_ms);
/* A file number that poll() sees readable while an event waits: a program that also waits for connections
   or pipes (a server) waits for all of them at once, then takes the events with c_event(e, 0). */
int c_event_fd(void);

/* Services: programs that run for others (the desktop, Wayland, Xwayland ...). Each package can bring one
   (its file service.txt, see kernel/services.c). c_service_get: the index-th one -> how many there are (<0: none
   such). c_service_set(C_SERVICES_START / STOP / OFF / ON, name): needs sudo; the system's own cannot go off. */
int c_service_get(int index, CService *out);
int c_service_set(int what, const char *name);

/* --- Drawing into the window ------------------------------------------------ */
void c_clip(CWindow *win, int x, int y, int w, int h);      /* w or h = 0: whole window */
/* Filling the WHOLE window replaces its pixels (start of a new frame);
   smaller fills blend on top. */
void c_fill(CWindow *win, int x, int y, int w, int h, CColor color);
void c_round_rect(CWindow *win, int x, int y, int w, int h, int radius, CColor color);
void c_round_outline(CWindow *win, int x, int y, int w, int h, int radius, CColor color);
void c_circle(CWindow *win, int cx, int cy, int radius, CColor color);
void c_line(CWindow *win, int x0, int y0, int x1, int y1, CColor color);
void c_gradient(CWindow *win, int x, int y, int w, int h, CColor top, CColor bottom);
void c_image(CWindow *win, int x, int y, int w, int h, const uint32_t *pixels);   /* with alpha; pixels: (w*scale) x (h*scale) */
int c_text(CWindow *win, int x, int y, const char *text, int font, CColor color);  /* returns width */
int c_text_width(const char *text, int font);
int c_text_right(CWindow *win, int right, int y, const char *text, int font, CColor color);  /* ends at x = right */
int c_font_height(int font);
/* Text cut to w points with "..." at the end when it is longer (names in rows, lists) */
int c_text_fit(CWindow *win, int x, int y, int w, const char *text, int font, CColor color);
void c_text_cut(const char *text, int font, int w, char *out, int max);       /* the same, only the text */
/* Text that wraps at width w. Returns the height used; win 0 only measures it */
int c_text_wrap(CWindow *win, int x, int y, int w, const char *text, int font, CColor color);

/* Copy and paste between programs. n bytes of text (at most C_CLIPBOARD_MAX) */
int c_copy_text(const char *text, size_t n);                     /* 0 = ok */
char *c_paste_text(size_t *n);                                   /* malloc'd, with a 0 behind it; 0 = nothing was copied. n may be 0 */
/* Small helpers that many apps need */
void c_size_text(char *out, int max, unsigned long long bytes);  /* "512 bytes", "1.5 KB", "12.3 MB", "2.0 GB" */
float c_ease(float t);                        /* animations: 0..1 -> 0..1, slow at both ends (outside 0..1: clamped) */
/* The hummingbird's journey, for while people wait: it flies on and on, in colour, through a forest,
   a desert and a meadow and back, with no seam. One whole picture at time t (seconds), over the window. */
void c_journey_frame(CWindow *win, float t);
float c_journey_length(void);                   /* seconds for one round (then it is the same again) */

/* --- Theme: the colours to draw with -----------------------------------------
   c_theme follows the settings (light or dark, glass or not) by itself: draw with c_theme.text,
   c_theme.surface ... and every control does too. c_theme.dark / c_theme.glass say how it looks
   now; system_dark / system_glass what the settings say (also when the app chose otherwise).
   An app decides for itself:
     c_look(C_LOOK_LIGHT, C_LOOK_SYSTEM);   always light (a drawing program), glass as the settings say
     c_look(C_LOOK_SYSTEM, C_LOOK_OFF);     light or dark as the settings say, never glass
     c_look(C_LOOK_SYSTEM, C_LOOK_SYSTEM);  back to following the settings (the start value)
   Only one part looks different (a dark picture area in a light window):
     CTheme keep = c_theme;  c_theme_make(&c_theme, 1, 0);  ...draw that part...  c_theme = keep;
   When the settings change, the window gets EV_REDRAW and c_theme is made again. */
typedef struct {
    CColor background;          /* window background (transparent with glass) */
    CColor surface;             /* cards, fields */
    CColor surface2;            /* a bit stronger: buttons */
    CColor text, text_dim;
    CColor line;
    CColor accent, accent_text;
    int glass, dark;            /* how it looks in this app now */
    int system_glass, system_dark;  /* what the settings say */
} CTheme;
extern CTheme c_theme;
void c_theme_load(void);        /* c_event calls it on EV_REDRAW, c_window_open too */
enum { C_LOOK_SYSTEM, C_LOOK_LIGHT, C_LOOK_DARK, C_LOOK_OFF };
void c_look(int dark, int glass);                    /* dark: C_LOOK_SYSTEM / LIGHT / DARK; glass: C_LOOK_SYSTEM / OFF */
void c_theme_make(CTheme *out, int dark, int glass); /* the colours for a part that looks different */

/* --- Controls (immediate mode: draw everything again each frame) ------------ */
#define C_DOUBLE_CLICK 450      /* two clicks within so many milliseconds are a double click */
typedef struct {
    int mx, my;                 /* mouse inside the window */
    int down;                   /* left button held right now */
    int clicked;                /* released during this frame */
    int press_x, press_y;       /* where the button went down */
    int key, mods;              /* key typed during this frame (0 = none); mods: MOD_... held right now */
    int wheel;
    int focus;                  /* which text field is typing (its id) */
    int right_clicked;          /* right button pressed during this frame ... */
    int right_x, right_y;       /* ... here */
} CUi;

/* Give an event to the controls; then draw, then c_ui_end */
void c_ui_event(CUi *ui, const CEvent *e);
void c_ui_end(CUi *ui);
int c_ui_hover(CUi *ui, int x, int y, int w, int h);        /* mouse over the rectangle? */

/* style: 0 = normal, 1 = accent colour, 2 = greyed out (cannot be clicked now). Returns 1 = clicked */
void c_clear(CWindow *win, CColor c);                 /* the whole picture anew in c (see-through too: replaces) */
int c_button(CWindow *win, CUi *ui, int x, int y, int w, int h, const char *text, int style);
int c_button_width(const char *label, int min);       /* wide enough for its translated label, at least min */
int c_name_order(int a_folder, const char *a, int b_folder, const char *b);   /* folders first, then by name (qsort) */
/* iOS-style switch. Returns 1 = toggled */
int c_switch(CWindow *win, CUi *ui, int x, int y, int *value);
void c_wifi_power(int on);      /* Wi-Fi on/off after a switch's knob has slid; c_wifi_power_due() each frame does it */
int c_wifi_power_due(void);     /* 1 = just switched (read the state again) */
/* A slider w points wide: drag or click the line; *value from lo to hi. Returns 1 = changed */
int c_slider(CWindow *win, CUi *ui, int x, int y, int w, int *value, int lo, int hi);
/* A scroll bar, w points wide (14 is usual): *at = the first line (or point) shown, of total, shown fit
   into the view. Nothing is drawn when all fits. 1 = the user moved it */
int c_scrollbar(CWindow *win, CUi *ui, int x, int y, int w, int h, long total, long shown, long *at);
/* One-line text field. id = your own number > 0. Returns 1 = Enter */
int c_textfield(CWindow *win, CUi *ui, int id, int x, int y, int w, char *text, int max, const char *placeholder);
/* The same for passwords: shows only dots */
int c_password_field(CWindow *win, CUi *ui, int id, int x, int y, int w, char *text, int max, const char *placeholder);
int c_sudo_window(const char *title, const char *text);   /* the system's password window (own window, in front): 1 = may, 3 = cancelled */
int c_ask_window(const char *title, const char *text, const char *yes, const char *no);   /* a question in its own window (c_ask uses it for the desktop and bars) */

/* Context menu (right click). Use it like this:
     static CMenu menu;
     draw(): c_menu_hide_input(&ui, &menu);         first: controls behind an open menu get no clicks
             ... all your controls, using ui.right_clicked to call c_menu_open(&menu, &ui) ...
             i = c_menu(&win, &ui, &menu, items, n);  last: draws it, i = chosen item or -1
   Items: text; "-" = a line; text starting with "!" = greyed out.
   The menu closes on a choice, a click outside it or Esc. */
typedef struct {
    int open, x, y;
    int hidden;                 /* c_menu_hide_input took the input away this frame */
    CUi saved;                  /* the real input while the menu is open */
} CMenu;
void c_menu_open(CMenu *m, CUi *ui);
void c_menu_hide_input(CUi *ui, CMenu *m);
int c_menu(CWindow *win, CUi *ui, CMenu *m, const char *const *items, int n);

/* A question on a card in the middle of the window (the rest darkened), e.g. "Delete ...?".
   Draw it last, every frame while it is asked. Returns 1 = yes (accent button, right),
   2 = no (next to it; no = 0: none), 3 = Cancel (left, or Esc), 0 = nothing yet.
   text may be 0; title and text wrap on the card. c_ask_room leaves room (points high) below the text
   for your own controls (a password field ...): they go at *rx, *ry, at most *rw wide.
   yes starting with "!": that button is greyed out (e.g. until a name is typed). */
int c_ask(CWindow *win, CUi *ui, const char *title, const char *text, const char *yes, const char *no);
int c_ask_room(CWindow *win, CUi *ui, const char *title, const char *text, const char *yes, const char *no,
               int room, int *rx, int *ry, int *rw);

/* A message on the same card with only OK: something went wrong, or something to know.
   1 = OK (or Enter, Esc), 0 = not yet. Draw it last, every frame while it shows */
int c_tell(CWindow *win, CUi *ui, const char *title, const char *text);

/* A bigger card for your own controls ("New ...", "Sign in"), w points wide (0 = 480), room points high
   for them at *rx, *ry, *rw. While it is open the controls behind it get no input:
     static CSheet sheet;            open it: c_sheet_open(&sheet, &ui) (then ui.focus = your field)
     draw(): c_sheet_hide_input(&ui, &sheet);        first
             ... the window's controls ...
             a = c_sheet(&win, &ui, &sheet, "New Note", 0, 560, 200, "Make", 0, &rx, &ry, &rw);   last
             ... the controls on the card, at rx, ry ...
             if (a == 1 && done) sheet.open = 0;
   Returns like c_ask; Cancel and Esc (3) close it by themselves. */
typedef struct { int open, hidden; CUi saved; } CSheet;
void c_sheet_open(CSheet *s, CUi *ui);
void c_sheet_hide_input(CUi *ui, CSheet *s);
void c_sheet_input(CUi *ui, CSheet *s);     /* the input back (c_sheet does it; before c_ask or c_tell in its place) */
int c_sheet(CWindow *win, CUi *ui, CSheet *s, const char *title, const char *text, int w, int room,
            const char *yes, const char *no, int *rx, int *ry, int *rw);

/* A progress bar w points wide, 8 high, in the accent colour: done of total. total <= 0: how long is not
   known, a stripe runs along (it keeps the window drawing) */
void c_progress(CWindow *win, int x, int y, int w, long long done, long long total);
/* A message strip in a page ("Sodium installed", "No connection"): a dot and the text, which wraps.
   kind C_NOTICE_NEWS / _GOOD / _BAD. Returns its height; win 0 = only measure */
enum { C_NOTICE_NEWS, C_NOTICE_GOOD, C_NOTICE_BAD };
int c_notice(CWindow *win, int x, int y, int w, int kind, const char *text);

/* The same card for the sudo password, e.g. before saving into /system: draw it last, every frame.
   1 = allowed now (for 5 minutes; at once when it still is), 3 = Cancel, 0 = nothing yet. A wrong
   password is said on the card */
#define C_ASK_SUDO_FIELD 63         /* the field's number (c_textfield id) */
int c_ask_sudo(CWindow *win, CUi *ui, const char *title, const char *text);

/* Before closing or opening another one: "Save the changes?" (what: "to this presentation", may be 0).
   1 = Save, 2 = Don't Save, 3 = Cancel, 0 = nothing yet. Draw it last, every frame */
int c_ask_save(CWindow *win, CUi *ui, const char *what);

/* A window of your own that waits until the person is done (like Open and Save): open it, then
   c_dialog_begin(); loop with c_dialog_event (only the events of that window; your other windows
   get no clicks or keys, their other events wait for later); close it, then c_dialog_end(). */
void c_dialog_begin(void);
void c_dialog_end(void);
int c_dialog_event(CWindow *w, CEvent *e, int timeout_ms);  /* like c_event; 0 = nothing came */
/* The window's title for a document: its file's name ("untitled" when there is none yet), a dot
   when changed. Call it every frame: it only tells the system when the title changes */
void c_window_document(CWindow *win, const char *path, const char *untitled, int modified);

/* The search strip at the bottom of a window (Ctrl+F): the field, "3 of 12", ‹ › and Done.
   c_find_bar draws it (C_FINDBAR_H high, at y) and says what to do; c_find_step is the same for
   F3 / Shift+F3. C_FINDBAR_NEW: look for f->text from the start; NEXT / BEFORE: go on; DONE: it closed
   (light nothing up any more). found / at: what was found, from the text area or viewer */
typedef struct { char text[128], searched[128]; int on; } CFindBar;
enum { C_FINDBAR_NOTHING, C_FINDBAR_NEW, C_FINDBAR_NEXT, C_FINDBAR_BEFORE, C_FINDBAR_DONE };
#define C_FINDBAR_H 52
#define C_FINDBAR_FIELD 62             /* the field's number (c_textfield id) */
void c_find_bar_open(CFindBar *f, CUi *ui);
void c_find_bar_close(CFindBar *f, CUi *ui);
int c_find_step(CFindBar *f, int dir);
int c_find_bar(CWindow *win, CUi *ui, CFindBar *f, int x, int y, int w, int found, int at);

/* --- System ------------------------------------------------------------------ */
int c_spawn(const char *path);
/* Start a program with a file: it gets the file as argv[1] */
int c_spawn_with(const char *path, const char *file);
int c_setting(int nr);
void c_setting_set(int nr, int value);
int c_sysinfo(CSysInfo *info);
int c_meminfo(CMemInfo *m);                 /* where the working memory goes: programs, files, shared, packed (0 = ok) */
int c_processes(CProcess *list, int max);
int c_kill(int pid);
uint64_t c_millis(void);        /* since boot */
void c_animate(int ms);         /* something moves for so long: c_event comes back every picture meanwhile, so you draw again */
int c_animating(void);          /* 1 = something asked for that and still moves (draw again even without an event) */

/* --- Languages: every text a person reads in the language they chose ------------
   Write texts in English and pass them through c_tr:
       c_text(&win, x, y, c_tr("No files here"), C_FONT_NORMAL, c_theme.text);
       snprintf(t, sizeof(t), c_tr("%d files"), n);      the format is translated, not the result
   c_tr gives the text in the system language, or the English text itself when there is no
   translation. Translations: /system/lang/<code>.txt (the system's) and <your program's
   folder>/lang/<code>.txt (your own: apps/<name>/lang/de.txt in the source, it wins); the
   file is described in sdk/langtab.h. The returned text stays valid.
   The SDK's controls translate their labels themselves: c_button, c_menu, c_menu_set, c_ask...,
   placeholders of fields, c_sidebar, c_toolbar..., c_group..., window titles. c_text never does
   (it draws names and what people wrote).
   When the language changes, every window gets EV_REDRAW: draw again, the texts follow (menus
   and window titles are sent again by the SDK). Texts you keep yourself: build them again then. */
const char *c_tr(const char *english);
void c_tr_with(const char *lang_text, size_t n, const char *english, char *out, int max);   /* with a language file in memory (a package's) */
int c_language(void);                       /* C_LANG_EN, C_LANG_DE ... */
void c_language_set(int lang);              /* for everyone, at once (Setup, Settings, the command "language") */
const char *c_language_code(int lang);      /* "en", "de" ("" = no such language) */
const char *c_language_name(int lang);      /* "English", "Deutsch" -- each in its own language */
int c_language_check(void);                 /* (c_event) asks again: 1 = it changed since the last time */
/* Region: the cities to pick a time zone by (one list for Setup, Settings and "timezone") */
typedef struct { const char *city, *country; int minutes, dst; } CCity;   /* minutes ahead of UTC; dst 1 = Europe's summer time, 2 = North America's */
int c_city_count(void);
const CCity *c_city(int i);                 /* 0 = no such */
int c_city_find(const char *name);          /* "berlin", "Mün", "Munich" -> its number, -1 = none */
int c_city_offset(int city, long long utc); /* minutes ahead of UTC there at that moment (with summer time) */
int c_time_zone(void);                      /* the city the clock follows, -1 = none chosen */
int c_time_zone_set(int city);              /* the clock follows that city from now on; 0 = ok */
long long c_days(int y, int m, int d);      /* days since 1 January 1970 */
const char *c_keyboard_name(int layout);    /* C_KEYS_DE -> "German (QWERTZ)" (pass it through c_tr); the layout: c_setting(SET_KEYBOARD) */
char c_decimal_point(void);                 /* '.' or ',' (German: 1,5 MB) */
const char *c_tr_keys(const char *keys, char *out, int max);   /* "Ctrl+Shift+S" -> "Strg+Umschalt+S" (the key names translated); -> out */

/* --- Shell (desktop and taskbar) ---------------------------------------------- */
void c_window_move(CWindow *win, int x, int y);             /* WINDOW_PANEL and WINDOW_OVERLAY only */
int c_windows(CWindowInfo *list, int max);                  /* all normal windows */
int c_window_action(int id, int action);                    /* WA_ACTIVATE / WA_MINIMIZE / WA_CLOSE */
void c_reboot(void);
int c_lock(void);               /* show the lock screen; <0 = no password set yet */
typedef struct { uint16_t vendor, device; int wireless; } CNetCard;
int c_net_cards(CNetCard *list, int max);   /* network cards in the PC (no driver yet) */
/* The menu bar at the top (like on the Mac): an app lists its menus once;
   a chosen item arrives as EV_MENU with e.x = its id. item "-" = a line.
   Example: {"File", "Save", "Ctrl+S", 2}  */
typedef struct { const char *menu, *item, *keys; int id; } CMenuItem;
int c_menu_set(CWindow *win, const CMenuItem *items, int count);
int c_menu_get(int window_id, char *text, int max);       /* (taskbar) */
int c_menu_pick(int window_id, int item);                 /* (taskbar) */

/* --- Open and Save: the same system windows in every app (like on the Mac) ----
   They wait until the user is done; while open, your window gets no input.
   types: file endings that can be opened, e.g. "txt md" (0 or "" = all files).
   suggested: a name ("Notes.txt") or a whole path ("/documents/Notes.txt").
   1 = chosen (out has the full path), 0 = cancelled. Save asks before replacing a file. */
int c_open_dialog(CWindow *parent, const char *title, const char *types, char *out, int max);
int c_save_dialog(CWindow *parent, const char *title, const char *suggested, char *out, int max);

/* --- Pictures (PNG, JPEG, GIF, BMP, ICO, QOI) and unpacking (DEFLATE) --------------
   Pixels are 0xAARRGGBB, w * h of them, from malloc: free() them. 0 = cannot read. */
uint32_t *c_image_load(const char *path, int *w, int *h);
uint32_t *c_image_decode(const unsigned char *data, size_t len, int *w, int *h, int *has_alpha);
/* A picture in any size: it keeps smaller copies of itself, so that it is smooth and fast when small */
typedef struct { int w, h, levels; uint32_t *px[16]; } CPicture;
int c_picture_make(CPicture *p, uint32_t *px, int w, int h);     /* takes px over (from malloc). 0 = ok */
void c_picture_free(CPicture *p);
void c_picture_draw(CWindow *win, const CPicture *p, int x, int y, int w, int h);   /* points; from 4 times its size on one sees its pixels */
uint32_t *c_image_turned(uint32_t *px, int *w, int *h, int quarters);               /* to the right; frees px; 0 = no memory */
unsigned char *c_inflate_most(const unsigned char *in, size_t len, size_t *out_len, size_t most);   /* raw deflate, all or nothing: more than most bytes = 0 */
unsigned char *c_inflate_raw(const unsigned char *in, size_t len, size_t *out_len);    /* malloc'd, 0 = broken; forgiving: a cut end gives what could be read */
unsigned char *c_inflate_zlib(const unsigned char *in, size_t len, size_t *out_len);
unsigned char *c_inflate_gzip(const unsigned char *in, size_t len, size_t *out_len);
/* the same, at most most bytes out (more: 0) -- for what comes from the network (a small packed answer can unpack huge) */
unsigned char *c_inflate_zlib_most(const unsigned char *in, size_t len, size_t *out_len, size_t most);
unsigned char *c_inflate_gzip_most(const unsigned char *in, size_t len, size_t *out_len, size_t most);
unsigned char *c_deflate_zlib(const unsigned char *in, size_t len, size_t *out_len);    /* packs (for PNG, zip ...); malloc'd */
uint32_t c_crc32(const void *data, size_t len);     /* the zip/PNG checksum (fast, with a table) */

int c_image_save(const char *path, const uint32_t *pixels, int w, int h);   /* as PNG (without alpha). 0 = ok */

/* --- Seeing the screen: screenshots, recording, streaming ------------------------------
   Every program may ask; the system shows the question in a small window of its own, and the
   person allows it or not. After a yes your program sees the whole screen and decides itself
   what it makes of it: one photo, a film, a stream, all of it or a part (c_capture_area). The
   menu bar shows it until you end it; a click there shows what you see, or ends it.
     int h = c_capture_ask("Streams the screen to your Mac");      (< 0: not possible now)
     in your loop: CCapture c;
       if (c_capture_state(h, &c) == C_CAPTURE_ASKING) ... wait;   REFUSED or ENDED: stop
       ON: pixels = malloc(c.w * c.h * 4), then for every picture
           n = c_capture_frame(h, &c, pixels, 0);   parts that changed (0 = nothing new), c.changed[]
     c_capture_end(h);
   The size stays the same from ON to the end, unless you call c_capture_area. all = 1 writes the whole picture
   (the first time anyway). Give it the same pixels every time: it compares with them. */
int c_capture_ask(const char *what);
int c_capture_state(int h, CCapture *c);                                      /* -> C_CAPTURE_... */
int c_capture_frame(int h, CCapture *c, uint32_t *pixels, int all);           /* -> changed parts, < 0 = it has ended */
void c_capture_end(int h);
int c_capture_area(int h, CRect area);      /* only this part of the screen (points) from now on: c.w / c.h change. 0 = ok */
CRect c_capture_mouse(const CCapture *c, uint32_t *pixels);                   /* draws the pointer into a picture (into a copy!); -> where */
int c_captures(CCaptureUse list[C_CAPTURES]);                                 /* who sees the screen now, or asks for it -> how many */

/* --- Video: pictures to H.264 (every browser, phone and computer plays it) ----------------
   Made for screens: what did not change costs nothing. One picture at a time, in order. */
typedef struct CVideo CVideo;
CVideo *c_video_new(int w, int h, int quality);         /* even sizes up to 4096 x 4096; quality 1..100 (75 is good) */
/* One picture (w * h pixels). changed: the parts that are new (n = 0: look everywhere). key = 1: it can be
   shown without the ones before (always so for the first). -> bytes, *data is valid until the next call;
   Annex B ("00 00 00 01" units, a key picture begins with SPS and PPS) */
int c_video_frame(CVideo *v, const uint32_t *pixels, const CRect *changed, int n, int key, const uint8_t **data);
void c_video_quality(CVideo *v, int quality);           /* from the next picture on (a slow line: less) */
/* Nothing new on the screen, but time: what was written in a lower quality than now is made better, about
   "most" bytes of it at once. Call it again until it gives 0 (everything is as good as the quality says). */
int c_video_sharpen(CVideo *v, int most, const uint8_t **data);
void c_video_free(CVideo *v);
/* ... and into an .mp4 file. Times in milliseconds, growing; a picture stays until the next one. */
typedef struct CMovie CMovie;
CMovie *c_movie_new(const char *path, int w, int h);
int c_movie_add(CMovie *m, const uint8_t *data, int bytes, int key, uint64_t time_ms);   /* what c_video_frame gave. < 0 = no room */
int c_movie_end(CMovie *m, uint64_t time_ms);           /* 0 = the file is whole */

/* --- Painting shapes (sdk/lib/paint.c) -----------------------------------------------------------
   Lines and curves with smooth edges, thick lines, clipping to any shape, see-through colours, turned
   pictures. In REAL pixels of a window or canvas, after a matrix:
     CPath p = {0};  c_path_move(&p, 10, 10); c_path_curve(&p, ...); c_path_close(&p);
     CPaint g;  c_paint_start(&g, &win);  c_paint_fill(&g, &p, c_matrix_none, 0, c_theme.accent);
     c_paint_end(&g);  c_path_free(&p); */
typedef struct { float a, b, c, d, e, f; } CMatrix;                 /* x' = a x + c y + e,  y' = b x + d y + f */
extern const CMatrix c_matrix_none;
CMatrix c_matrix_mul(CMatrix first, CMatrix then);
int c_matrix_invert(CMatrix m, CMatrix *out);                       /* 0 = there is no way back */
void c_matrix_point(CMatrix m, float x, float y, float *ox, float *oy);
float c_matrix_scale(CMatrix m);
typedef struct { unsigned char *op; float *xy; int ops, op_cap, n, cap; float x, y, sx, sy; } CPath;      /* all 0 = empty */
void c_path_move(CPath *p, float x, float y);
void c_path_line(CPath *p, float x, float y);
void c_path_curve(CPath *p, float x1, float y1, float x2, float y2, float x3, float y3);
void c_path_quad(CPath *p, float x1, float y1, float x2, float y2);
void c_path_close(CPath *p);
void c_path_rect(CPath *p, float x, float y, float w, float h);
void c_path_circle(CPath *p, float cx, float cy, float rx, float ry);
void c_path_add(CPath *p, const CPath *q, CMatrix m);
void c_path_clear(CPath *p);
void c_path_free(CPath *p);
int c_path_box(const CPath *p, CMatrix m, float *x0, float *y0, float *x1, float *y1);      /* 0 = empty */
#define C_DASHES 16
typedef struct { float width; int cap, join; float miter; float dash[C_DASHES]; int dashes; float dash_start; } CStroke;   /* cap 0 flat, 1 round, 2 square; join 0 pointed, 1 round, 2 cut off */
enum { C_BLEND_NORMAL, C_BLEND_MULTIPLY, C_BLEND_SCREEN, C_BLEND_OVERLAY, C_BLEND_DARKEN, C_BLEND_LIGHTEN, C_BLEND_DODGE, C_BLEND_BURN,
       C_BLEND_HARD_LIGHT, C_BLEND_SOFT_LIGHT, C_BLEND_DIFFERENCE, C_BLEND_EXCLUSION };
typedef struct CMask CMask;
typedef struct { CWindow *win; int x0, y0, x1, y1; CMask *mask; int opacity; int blend; } CPaint;    /* opacity 0..255, blend: C_BLEND_... (set them as you like) */
void c_paint_start(CPaint *p, CWindow *win);                        /* draws inside the window's c_clip */
void c_paint_keep(CPaint *to, const CPaint *from);                  /* a copy, to go back to later (c_paint_end on both) */
void c_paint_end(CPaint *p);
typedef void (*CShade)(void *who, int x, int y, int n, uint32_t *out);      /* the colours of n pixels from x, y on: for colour runs, patterns ... */
void c_paint_fill(const CPaint *p, const CPath *path, CMatrix m, int even_odd, CColor color);
void c_paint_fill_with(const CPaint *p, const CPath *path, CMatrix m, int even_odd, CColor color, CShade shade, void *who);   /* shade 0: color */
void c_paint_stroke(const CPaint *p, const CPath *path, CMatrix m, const CStroke *s, CColor color);
void c_paint_stroke_with(const CPaint *p, const CPath *path, CMatrix m, const CStroke *s, CColor color, CShade shade, void *who);
void c_paint_clip(CPaint *p, const CPath *path, CMatrix m, int even_odd);   /* from now on only inside this shape, too */
void c_paint_clip_alpha(CPaint *p, const CWindow *alpha);           /* ... and only as much as this canvas (as big as the window) is opaque */
void c_paint_picture(const CPaint *p, const CPicture *pic, CMatrix m, CColor tint);    /* m: the picture's pixels -> the window's. tint: only this colour, where the picture is opaque (0 = as it is) */

/* --- The letters of a font file in memory, as paths (sdk/lib/outline.c) --------------------------------
   TrueType, OpenType, and the kinds inside PDF files (CFF, Type 1). The data stays yours and must stay.
   Letters have numbers ("glyphs"); 1 unit = the size of the font, y goes up. */
typedef struct COutline COutline;
enum { C_OUTLINE_TRUETYPE, C_OUTLINE_CFF, C_OUTLINE_CFF_CID, C_OUTLINE_TYPE1 };
COutline *c_outline_open(const void *data, size_t n);               /* 0 = not a font it knows */
void c_outline_free(COutline *o);
int c_outline_kind(const COutline *o);
int c_outline_count(const COutline *o);
int c_outline_char(const COutline *o, int unicode);                 /* the glyph of a letter, 0 = it has none */
int c_outline_named(const COutline *o, const char *name);           /* ... by its name in the font ("Aacute"), -1 = none */
int c_outline_code(const COutline *o, int code);                    /* ... by the font's own table of 256 (CFF, Type 1); -1 = none */
int c_outline_cid(const COutline *o, int cid);                      /* ... by its number in a big Asian font */
int c_outline_mapped(const COutline *o, int platform, int encoding, int code);      /* ... by one of a TrueType file's tables */
int c_outline_glyph(const COutline *o, int glyph, CPath *p, CMatrix m);     /* added to p. < 0 = there is no such glyph */
float c_outline_advance(const COutline *o, int glyph);              /* how far to the next letter */
int c_outline_name(const COutline *o, int which, char *out, int max);   /* its own name (TrueType, OpenType): 1 family, 2 style, 4 full name, 5 version. -> length, 0 = none */
void c_outline_lines(const COutline *o, float *up, float *down);    /* above and below the line (down < 0) */

/* --- Reading files: the system's file reader (/system/bin/open, source reader/) ---------------------------
   Nothing in a program reads pictures, PDF, 3D models, Office files, archives ... itself: it asks the reader,
   which runs confined (it may read only the file's folder; C_READ_FOLDERS: also the folders below it, for a
   glTF model's pictures). A broken or wicked file can only end the reader: the answer is then 0 and why
   says so; the next question starts a new reader. The questions are the same as the command's:
     open --info FILE    "info"            what it is: lines "name TAB value" (type, kind, size, pages, width ...)
     open --text FILE    "text"            its text, UTF-8 (documents, PDF, text files)
     open --list FILE    "list"            an archive: a head line "kind TAB files", then "size TAB how TAB name"
                         "part N"          the bytes of file N of an archive (checked)
     open --table FILE   "table"           a table: "rows TAB cols", then the cells, TSV (\t \n \\ inside are written so)
                         "picture W H"     pixels that fit into W x H (0 0 = as big as it is): pictures, drawings, PDF
                         "page N SCALE X Y W H"  page N of a PDF, SCALE pixels per point (its part X, Y, W x H; W 0 = all)
                         "pagesizes"       a line "w h" (points) for each page; "note": what a page could not show
                         "pagetext N"      its letters and where they are (CPdfChar); "links N" (CPdfLink)
                         "drawing K X Y W H"  an SVG drawing, K pixels per point: its part X, Y, W x H
                         "sample W K"      a font's letters and sentences, W real pixels wide, K pixels per point
                         "workbook"        an Excel workbook (.xlsx) to take over: sheets, cells, formulas, looks (reader/workbook.c)
                         "model"           a 3D model (c_read_model)
                         "markdown W ZOOM" Markdown laid out for a width (c_read_markdown)
   CRead *r = c_read_open(path, 0); char *t = c_read_text(r, &n, why, sizeof(why)); ... c_read_close(r); */
typedef struct CRead CRead;
enum { C_READ_FOLDERS = 1 };
CRead *c_read_open(const char *path, int how);                      /* starts the reader at the first question; 0 = no memory */
void c_read_close(CRead *r);
void c_read_wait(CRead *r, int ms);                                 /* how long one answer may take (60 s at first) */
void *c_read_ask(CRead *r, const char *question, size_t *n, char *why, int max);   /* malloc'd, a 0 behind it; 0 = no (why) */
void *c_read_ask_data(CRead *r, const char *question, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max);   /* about these bytes (name: for its kind) */
int c_read_fact(const char *info, const char *name, char *out, int max);    /* one line of an "info" answer -> 1 = there */
int c_read_fields(char *line, char **f, int most);                 /* a line of an answer into its fields (in place, \t \n \\ undone) -> how many */
typedef struct { const char *name; uint64_t size; int folder, link, locked, readable; } CReadEntry;   /* locked: a password */
typedef struct { char kind[32], single[256]; int n; CReadEntry *e; char *text; } CReadList;    /* single: a lone .gz, what is in it */
CReadList *c_read_list(CRead *r, char *why, int max);              /* what is in an archive ("list") */
void c_read_list_free(CReadList *l);
char *c_read_text(CRead *r, size_t *n, char *why, int max);
uint32_t *c_read_pixels(CRead *r, const char *question, int *w, int *h, char *why, int max);         /* any question whose answer is a picture */
uint32_t *c_read_picture(CRead *r, int w, int h, int *pw, int *ph, int *alpha, char *why, int max);   /* malloc'd pixels */
uint32_t *c_read_page(CRead *r, int page, float scale, int x, int y, int w, int h, char *why, int max);    /* a PDF page (1 ...): its part x, y, w x h
                                                                    (real pixels) at scale pixels per point, w * h pixels; w = 0: all of it */
typedef struct CTable CTable;                                       /* a table: CSV, TSV (sdk/lib/table.c) */
CTable *c_read_table(CRead *r, char *why, int max);
void c_table_size(const CTable *t, int *rows, int *cols);
const char *c_table_cell(const CTable *t, int row, int col);        /* a cell that is not there: "" */
void c_table_free(CTable *t);
/* Unpacking, like the Mac's Archive Utility: into a new folder next to the archive ("Photos", "Photos 2"
   ...; where nothing may be written: in Documents), a single .gz file as its file. Nothing is ever
   overwritten, the archive stays. First all is checked -- names with .. or from the top, passwords,
   the room in memory and on the stick -- then it goes into a hidden folder that gets its name only
   when all is there; on any problem nothing is left behind. step (may be 0): how far; 0 back = stop.
   0 = done (made: where; why: a note, e.g. links that were left out), < 0 = not (why says why) */
int c_unpack(const char *path, char *made, int made_max, char *why, int max, int (*step)(void *ctx, uint64_t done, uint64_t all), void *ctx);

/* --- 3D models, drawn (sdk/lib/model.c); the reader reads them: c_read_model -------------------------------
   Up is +Y; models made for 3D printers (+Z up) are turned. Drawing: into a rectangle of a window, over what
   is there; fine = smooth edges (slower, when still) */
typedef struct CModel CModel;
typedef struct { int points, triangles, parts, pictures; float size[3]; char format[24], units[16], note[160]; } CModelInfo;   /* size: x, y (up), z */
typedef struct { float turn, tilt, distance, x, y; } CModelView;     /* turn about up, tilt (radians); how far; moved (model units) */
CModel *c_read_model(CRead *r, char *why, int max);
CModel *c_model_unpack(const void *data, size_t n, char *why, int max);   /* as the reader sends it: every number is checked */
void c_model_free(CModel *m);
void c_model_info(const CModel *m, CModelInfo *info);
void c_model_view_fit(const CModel *m, CModelView *v);                /* all of it, a little from above */
void c_model_draw(CModel *m, const CModelView *v, CWindow *c, int x, int y, int w, int h, int fine);

/* --- Markdown to read (sdk/lib/markdown.c): laid out by the reader for a width (points) and a zoom (1 =
   normal); c_markdown_draw draws it at x, y, scrolled by scroll, h high */
typedef struct CMarkdown CMarkdown;
CMarkdown *c_read_markdown(CRead *r, int width, float zoom, char *why, int max);
CMarkdown *c_markdown_unpack(const void *data, size_t n, float zoom);
int c_markdown_height(const CMarkdown *m);
void c_markdown_draw(CMarkdown *m, CWindow *c, int x, int y, int scroll, int h);
int c_markdown_find(CMarkdown *m, const char *what);        /* lights up where it is -> how many; "" = none */
int c_markdown_found(CMarkdown *m, int which, int *y);      /* the place to show (1 ... found): its y; -> which, 0 = none */
void c_markdown_free(CMarkdown *m);

/* --- PDF pages: their letters and links, as "pagetext N" and "links N" send them -------------------------- */
typedef struct { int code; float x0, y0, x1, y1; } CPdfChar;             /* a letter (Unicode) and its box on the page, in points from the top left; '\n' and ' ' are put in where they belong */
typedef struct { float x0, y0, x1, y1; int page; } CPdfLink;             /* a place to click, and the page it leads to */
CPdfChar *c_read_page_text(CRead *r, int page, int *n);                  /* malloc'd, 0 = none */
int c_read_page_links(CRead *r, int page, CPdfLink *out, int max);       /* -> how many */

/* A number (12, -3.5e-2) at s, not reading at or behind end. *after: behind it, = s when there is none */
double c_number_read(const char *s, const char *end, const char **after);
/* base64 (sdk/lib/base64.c): what is not a base64 letter is passed over; also the kind for links (- _). malloc'd */
unsigned char *c_base64_decode(const char *s, size_t n, size_t *out_n);
char *c_base64_encode(const void *data, size_t n);                              /* with = at the end, and a 0 */

/* --- What is this file? ------------------------------------------------------------
   By its first bytes and by its ending: the file reader knows (reader/types.c has the tables). */
enum { C_TYPE_DATA, C_TYPE_IMAGE, C_TYPE_VECTOR, C_TYPE_PDF, C_TYPE_OFFICE, C_TYPE_COLIBRI, C_TYPE_MODEL, C_TYPE_TABLE,
       C_TYPE_ARCHIVE, C_TYPE_FONT, C_TYPE_SOUND, C_TYPE_FILM, C_TYPE_PROGRAM,
       C_TYPE_MARKDOWN, C_TYPE_TEXT, C_TYPE_CODE };         /* (from here on: text) */
typedef struct {
    const char *id;                 /* "png", "python" ... */
    int group;                      /* C_TYPE_... */
    const char *name;               /* for people: "PNG picture", "Python" */
} CFileType;
const CFileType *c_file_type(const char *path);                                     /* looks into the file; 0 = cannot be read */
const CFileType *c_file_type_of(const char *name, const void *head, size_t n);      /* you have its first bytes (4 KB are plenty) */
const CFileType *c_file_type_name(const char *name);                                /* only by the ending (for lists: no file is opened) */
const char *c_type_group(int group);                                                /* "image", "code" ... */
const char *c_type_group_name(int group);                                           /* for people: "Pictures", "Program code" */
int c_file_type_list(int i, const CFileType **t, const char **endings);             /* all types, i = 0, 1 ...; endings "jpg jpeg" ("=Makefile": a whole name). 0 = no more */
int c_is_text(const void *data, size_t n);                                          /* do these bytes look like text? */
void *c_file_load(const char *path, size_t most, size_t *n, int *cut);   /* a whole file (malloc'd, a 0 behind it). Longer than most: 0, or with cut: its start and *cut = 1 */
char *c_text_to_utf8(const void *data, size_t n, size_t *out_n);         /* UTF-16, Latin 1, UTF-8 with errors -> clean UTF-8 (malloc'd) */
enum { C_ENC_UTF8, C_ENC_UTF8_BOM, C_ENC_UTF16LE, C_ENC_UTF16BE, C_ENC_LATIN1 };
char *c_text_decode(const void *data, size_t n, size_t *out_n, int *code);              /* the same, and what it was (C_ENC_...) */
char *c_text_encode(const char *t, size_t n, int code, int crlf, size_t *out_n);        /* the way back; crlf = 1: Windows line ends. 0 = a letter does not exist there (Latin 1) */
const char *c_text_code_name(int code);                                                 /* "UTF-16" */

/* --- The colours of program code ------------------------------------------------------
   const CCodeLang *l = c_code_lang("python");    the id of a file type; 0 = no such language
   state = c_code_line(l, state, line, n, kind);  one line -> kind[i] for every byte; give the state
                                                  to the next line (the first one gets 0)
   c_code_text(win, x, y, line, n, kind, C_FONT_MONO);   draws it; the colours fit light and dark */
enum { C_CODE_PLAIN, C_CODE_KEYWORD, C_CODE_TYPE, C_CODE_STRING, C_CODE_NUMBER, C_CODE_COMMENT, C_CODE_FUNCTION, C_CODE_PREPROC,
       C_CODE_TAG, C_CODE_KEY, C_CODE_VARIABLE, C_CODE_KINDS };
typedef struct CCodeLang CCodeLang;
const CCodeLang *c_code_lang(const char *id);
int c_code_line(const CCodeLang *l, int state, const char *text, int n, unsigned char *kind);
CColor c_code_color(int kind);
void c_code_text(CWindow *win, int x, int y, const char *text, int n, const unsigned char *kind, int font);   /* a font with a fixed width */
float c_mono_width(int font);       /* ... and how wide one of its characters is, exactly (c_text_width rounds up) */

/* --- Long text: scrolls, marks, searches, can be changed (sdk/lib/textview.c, textedit.c) ----- */
enum { C_TEXT_NUMBERS = 1,          /* line numbers on the left */
       C_TEXT_WRAP = 2,             /* long lines go on in the next row (else: scroll sideways) */
       C_TEXT_EDIT = 4 };           /* it can be changed: cursor, undo, cut and paste ... (draw again every 530 ms: the cursor blinks) */
typedef struct CTextView CTextView;
CTextView *c_textview_new(int how);
void c_textview_free(CTextView *t);
int c_textview_text(CTextView *t, const char *text, size_t n, const CCodeLang *lang);   /* text stays yours and must stay; lang may be 0 */
/* or the lines one by one, when they are needed: write line i to out (at most max bytes), its colours to
   kind (C_CODE_..., all 0 at first for 256 bytes), return its length */
void c_textview_lines(CTextView *t, int lines, int (*line)(void *who, int i, char *out, unsigned char *kind, int max), void *who);
void c_textview_draw(CTextView *t, CWindow *win, CUi *ui, int x, int y, int w, int h);
int c_textview_event(CTextView *t, const CEvent *e);             /* 1 = draw again */
void c_textview_size(CTextView *t, int size);                    /* letters in points (14 at first) */
int c_textview_font_size(const CTextView *t);
int c_textview_count(const CTextView *t);                        /* lines */
void c_textview_go(CTextView *t, int line);
int c_textview_find(CTextView *t, const char *what);             /* -> how many; the first one is shown */
int c_textview_find_next(CTextView *t, int dir);                 /* 1 = the next one, -1 = the one before */
void c_textview_found(const CTextView *t, int *count, int *at);  /* at: 1 ... count */
void c_textview_find_bar(CTextView *t, const CFindBar *f, int what);   /* does what c_find_bar / c_find_step said */
void c_textview_mark_all(CTextView *t);
char *c_textview_marked(CTextView *t, size_t *n);                /* malloc'd, 0 = nothing is marked */
int c_textview_do(CTextView *t, int what, int number, const char *text);    /* what: C_VIEW_ZOOM_IN, C_VIEW_FIND ... (c_view_do, below) */
/* A text file. It keeps its encoding (UTF-8, UTF-16, Latin 1) and its line ends. -> 0 = fine, 1 = only for
   reading (*why says why: too big, not clean text ...; C_TEXT_EDIT is off then), -1 = cannot */
int c_textview_load(CTextView *t, const char *path, size_t most, const char **why);
int c_textview_save(CTextView *t, const char *path);             /* safely, like c_save_file. 0 = saved */
int c_textview_modified(const CTextView *t);                     /* changed since it was loaded or saved? */
int c_textview_command(CTextView *t, int key);                   /* 'z' undo, 'y' redo, 'x' cut, 'c' copy, 'v' paste, 'a' mark all (the Ctrl keys do it by themselves) */
void c_textview_insert(CTextView *t, const char *text);          /* at the cursor, instead of what is marked */
void c_textview_cursor(const CTextView *t, int *line, int *column);     /* from 1 */
const char *c_textview_get(const CTextView *t, size_t *n);       /* the whole text (until the next change) */
void c_textview_named(CTextView *t, const char *name);           /* the colours for a file of this name */

/* --- A view: any file inside your window ----------------------------------------------
     CView *v = c_view_open("/documents/plan.pdf", 0);
     loop:  c_event(&e, c_view_wait(v, -1));   wait, but not longer than the view may
            c_view_event(v, &e);               mouse, wheel and keys (1 = it was for the view)
            if (c_view_run(v)) ...             something new: draw again
            c_view_draw(v, &win, x, y, w, h);
   A viewer program for this kind of file does the work (docs/PREVIEW.md); a broken file can
   only end the viewer, never you. c_view_info says what is shown. */
enum { C_VIEW_LOADING, C_VIEW_READY, C_VIEW_FAILED };
enum { C_VIEW_CAN_ZOOM = 1, C_VIEW_CAN_FIND = 2, C_VIEW_CAN_COPY = 4, C_VIEW_CAN_TURN = 8,
       C_VIEW_CAN_ARROWS = 16 };            /* the left and right keys are for the viewer */
typedef struct {
    int state;                              /* C_VIEW_... */
    int can;                                /* C_VIEW_CAN_... */
    int page, pages;                        /* pages 0: it has none */
    int zoom;                               /* percent, 0 = unknown */
    int found, found_at;                    /* the search: how many, which one (1 ...) is shown */
    char kind[80];                          /* "Python, 120 lines" */
    char facts[1024];                       /* more about the file: lines "name<TAB>value" */
    char why[200];                          /* C_VIEW_FAILED: the reason. C_VIEW_READY: something it could not show, or "" */
} CViewInfo;
/* for a c_textview: "Python, 120 lines", words, encoding ... */
void c_textview_facts(const CTextView *t, const char *type, CViewInfo *info);
typedef struct CView CView;
CView *c_view_open(const char *path, const char *viewer);        /* viewer: 0 = the one that fits, or its name ("bytes") */
void c_view_close(CView *v);
const CViewInfo *c_view_info(CView *v);
const CFileType *c_view_type(CView *v);
int c_view_run(CView *v);
int c_view_wait(CView *v, int most);                             /* for c_event: milliseconds; most: your own limit, -1 = none */
void c_view_draw(CView *v, CWindow *win, int x, int y, int w, int h);
int c_view_event(CView *v, const CEvent *e);
enum { C_VIEW_ZOOM_IN = 1, C_VIEW_ZOOM_OUT, C_VIEW_ZOOM_FIT, C_VIEW_ZOOM_REAL, C_VIEW_PAGE /* number: 1 ... */, C_VIEW_FIND /* text */,
       C_VIEW_FIND_NEXT /* number: 1 or -1 */, C_VIEW_SELECT_ALL, C_VIEW_COPY /* the marked text goes to the clipboard */,
       C_VIEW_TURN /* a quarter to the right */ };
void c_view_do(CView *v, int what, int number, const char *text);
int c_viewer_for(const CFileType *t, char *path, int max);       /* is there a viewer? 3 = names this type, 2 its group, 1 = shows everything, 0 = no */
/* A window that shows files and closes again (space or Esc), like Quick Look on the Mac. Up and down
   go through the files; *at = the one to start with, and the one shown last. Enter opens it. */
int c_quick_look(CWindow *parent, const char *const *files, int n, int *at);

/* Writing a viewer: a program in /system/viewers/<name>/ (or viewer.app in an app's folder) with a
   file views.txt: the types it shows (ids, groups or "*"). Its main is: return c_viewer_main(&viewer, argc, argv);
   It runs confined (C_SPAWN_CONFINED): it reads the file and draws, nothing else. Functions may be 0. */
#define C_VIEWER_MEMORY 1024        /* MB, at most */
typedef struct {
    int can;                                                     /* C_VIEW_CAN_... (open may change it: info->can) */
    int (*open)(const char *path, int w, int h, CViewInfo *info);/* < 0 = cannot: the reason in info->why. Fill in kind and facts */
    void (*draw)(CWindow *c, CUi *ui);                           /* all of it, c->w x c->h */
    int (*event)(const CEvent *e, CUi *ui);                      /* 1 = draw again (0 = always draw again) */
    int (*command)(int what, int number, const char *text);      /* C_VIEW_ZOOM_IN ...; 1 = draw again */
    void (*info)(CViewInfo *info);                               /* after each picture: page, zoom, found ... */
    int (*work)(void);                                           /* a little work while nothing else is to do; 1 = there is more */
} CViewer;
int c_viewer_main(const CViewer *v, int argc, char **argv);
void c_viewer_redraw(void);                                      /* (from work) the picture has changed */
void c_viewer_give_text(const char *text, size_t n);             /* the answer to C_VIEW_COPY */
/* A viewer whose page is a text view (text, documents, archives): open makes *view and fills info; zooming,
   finding and copying come with it. Its main is: return c_textview_viewer(open, &view, argc, argv); */
int c_textview_viewer(int (*open)(const char *path, int w, int h, CViewInfo *info), CTextView **view, int argc, char **argv);

/* --- Network (IPv4 over cable). Addresses: a.b.c.d = a<<24 | b<<16 | c<<8 | d --- */
int c_net_info(CNetInfo *out);
int c_tcp_listen(int port);             /* others may connect to this PC: a handle (only the SSH service, or with sudo) */
int c_tcp_accept(int listener, unsigned *ip, int *port);      /* who did: a connection handle, -C_EAGAIN = nobody now */
void c_tcp_unlisten(int listener);
int c_ssh(int what, CSsh *info);        /* signing in from another computer: C_SSH_... (info only for C_SSH_INFO) */
int c_ssh_check_code(const char *code); /* only the SSH service */
int c_ssh_me(char *out, int max);        /* how others reach this PC with ssh: "anna@192.168.1.20"; 0 = no network now ("anna@ADDRESS") */
/* the computers one signs in to with ssh, by name (/documents/.ssh/config, the usual format) */
#define C_SSH_HOSTS_FILE "/documents/.ssh/config"
typedef struct { char name[48], user[48], host[128]; int port; } CSshHost;
int c_ssh_hosts(CSshHost *list, int max);                        /* -> how many */
int c_ssh_host_save(const char *old, const CSshHost *h);         /* old: the name it had until now, or 0 */
int c_ssh_host_delete(const char *name);
int c_ssh_name_ok(const char *name);                             /* letters, digits, - _ . */
int c_ssh_forget(const char *key);      /* this computer may no longer sign in (key: "AAAA..." from C_SSH_LIST_FILE) */
/* The connection test (Settings → Network, the command "nettest"): pings the router and the internet
   count times each, then looks up a name. Start it, then call c_net_test_step until it gives 0 (one
   ping per call, at most a second each), and show what it found as you like. */
enum { C_NETTEST_RUNNING = 1, C_NETTEST_DONE, C_NETTEST_NO_NETWORK };
typedef struct {
    int state, count;                   /* C_NETTEST_...; pings to each */
    unsigned target[2];                 /* 0 = the router, 1 = the internet (1.1.1.1) */
    int sent[2], got[2], total_ms[2], least[2], most[2];
    int dns_ms;                         /* how long finding a name took; -1 = not found, 0 = not tried yet */
} CNetTest;
void c_net_test_start(CNetTest *t, int count);
int c_net_test_step(CNetTest *t);                       /* one more ping; 0 = finished */
int c_net_test_average(const CNetTest *t, int which);   /* ms, -1 = no answer */
int c_net_test_lost(const CNetTest *t, int which);      /* percent */
const char *c_net_test_verdict(const CNetTest *t);      /* in plain words (pass it through c_tr) */
int c_dns_lookup(const char *name, unsigned *ip, int timeout_ms);   /* 0 = ok; also takes "1.2.3.4" */
int c_tcp_connect(unsigned ip, int port, int timeout_ms);            /* handle >= 0, or < 0 */
int c_tcp_send(int h, const void *buf, int len);                     /* sends all of it; < 0 = error */
int c_tcp_send_some(int h, const void *buf, int len);                /* sends what goes right now: bytes taken, 0 = try later, < 0 error */
int c_tcp_recv(int h, void *buf, int max, int timeout_ms);           /* > 0 bytes, 0 = nothing in time, -1 = closed, < -1 error */
void c_tcp_close(int h);
int c_cores(CCoreInfo *info);                                        /* the cores: how busy, who runs where (returns how many) */
int c_runtime_version(const char *id, char *out, int max);   /* installed runtime ("java") -> "21.0.13"; -1 = not installed */
/* Runtimes by kind and version (sdk/lib/runtime.c): several side by side (java-8, java-17, java-21 ...).
   A need is "java" (any), "java 8" (that one) or "java>=21" (that or newer) -- also a line of an app's needs.txt.
       char id[64], java[200];
       if (c_runtime_need("java 8", id, sizeof(id)))           missing: the person is asked to download it
           snprintf(java, sizeof(java), "/system/runtimes/%s/bin/java", id); */
int c_runtime_find(const char *need, const char *skip, char *id, int max);   /* installed and fits (the newest); 1 = found */
int c_runtime_need(const char *need, char *id, int max);     /* find, else offer the download (Installer); waits; 1 = there */
int c_runtime_fits(const char *id, const char *need);        /* does the installed runtime id give that? */
int c_runtime_family(const char *id, char *out, int max);    /* "java-21" -> "java" */
int c_runtime_offer(const char *need, char *id, int max, char *version, int vmax, long long *bytes);   /* what to download */
int c_runtime_source(char *url, int max);                    /* where runtimes are downloaded from */
void c_runtime_need_text(const char *need, char *out, int max);   /* "java>=21" -> "Java 21 or newer" */
int c_version_compare(const char *a, const char *b);         /* number by number; > 0: a is newer */
int c_cores_request(int n);                                          /* n cores to myself (0 = give back); returns how many I got */
int c_cores_enable(int on);                                          /* sudo: several cores on/off from the next start */
int c_ping(unsigned ip, int timeout_ms);                             /* round trip in ms, < 0 = no answer */
int c_ping_ex(unsigned ip, int timeout_ms, int ttl, CPingResult *r); /* only ttl routers far (traceroute): who answered */
const char *c_ip_text(unsigned ip);                                  /* "192.168.1.2" (shared buffer) */
int c_window_glass_top(CWindow *win, int pixels);         /* panel: no glass in its top strip */

/* --- A growing byte buffer (always ends with a NUL that is not counted) ------ */
typedef struct { char *data; size_t len, cap; } CBuf;          /* start with CBuf b = {0}; */
void c_buf_add(CBuf *b, const void *p, size_t n);
void c_buf_addc(CBuf *b, char c);
void c_buf_adds(CBuf *b, const char *s);
void c_buf_free(CBuf *b);

/* --- Web addresses (URLs) ----------------------------------------------------- */
typedef struct {
    char scheme[12];        /* http, https, file, about, data */
    char host[256];
    int port;               /* 80 / 443 when not given */
    char path[2048];        /* path + query, starts with '/' (file: the full path) */
    char fragment[256];     /* after '#' */
} CUrl;
int c_url_parse(const char *s, CUrl *u);                           /* 0 = ok */
void c_url_format(const CUrl *u, char *out, int max);
void c_url_resolve(const char *base, const char *ref, char *out, int max);   /* ref relative to base (a full URL) */
void c_url_encode_component(const char *s, CBuf *out);             /* for ?a=...: "a b&c" -> "a+b%26c" */

/* --- Downloads: HTTP and HTTPS (sdk/lib/fetch.c) --------------------------------
   A fetch goes step by step, so your window stays usable while it loads:
       CFetch *f = c_fetch_start("https://example.com/list.json");
       ... each time round your event loop (c_event with a short wait): c_fetch_pump(f);
       if (c_fetch_done(f)) { if (c_fetch_ok(f) && c_fetch_status(f) == 200) use c_fetch_body(f, &len); c_fetch_free(f); }
   Redirects are followed, chunked and gzip answers unpacked, connections to the same
   server used again. HTTPS checks the certificate for real against the roots in
   /system/certs/roots.pem (no "continue anyway"). The answer is kept in memory (at most 48 MB).
   c_fetch_error says what went wrong in plain words, c_fetch_detail the facts behind it. */
typedef struct CFetch CFetch;
CFetch *c_fetch_start(const char *url);                                         /* GET */
CFetch *c_fetch_post(const char *url, const char *body, size_t len, const char *type);   /* type 0: a form */
/* any method, extra headers ("Name: value\r\n..."), body may be 0; the answer's headers: c_fetch_headers */
CFetch *c_fetch_request(const char *method, const char *url, const char *headers, const char *body, size_t len, const char *type);
int c_fetch_pump(CFetch *f);                    /* does what can be done now; 1 = finished (ok or error) */
int c_fetch_done(const CFetch *f);
int c_fetch_ok(const CFetch *f);                /* finished without an error (look at the status too) */
long long c_fetch_progress(const CFetch *f, long long *total);   /* body bytes so far; total -1 = unknown */
void c_fetch_allow(CFetch *f, long long bytes);  /* allow a bigger body than 48 MB (it is kept in memory) */
int c_fetch_status(const CFetch *f);            /* HTTP status: 200, 404 ... */
const char *c_fetch_error(const CFetch *f);
const char *c_fetch_detail(const CFetch *f);    /* step, server, time, network, clock */
const char *c_fetch_url(const CFetch *f);       /* after redirects */
const char *c_fetch_type(const CFetch *f);      /* Content-Type */
const char *c_fetch_host(const CFetch *f);
int c_fetch_connecting(const CFetch *f);        /* still looking up the name / connecting */
char *c_fetch_body(CFetch *f, size_t *len);     /* stays the fetch's */
char *c_fetch_take_body(CFetch *f, size_t *len);   /* yours (free it) */
const char *c_fetch_headers(const CFetch *f);   /* only for c_fetch_request: "name: value\r\n..." (small letters) */
void c_fetch_no_cookies(CFetch *f);             /* send and keep no cookies for this one */
void c_fetch_free(CFetch *f);
void c_fetch_close_idle(void);                  /* close the connections kept for later */
/* how the program introduces itself (0 = keep): User-Agent, Accept, Accept-Language */
void c_fetch_identity(const char *user_agent, const char *accept, const char *accept_language);
/* cookies live while the program runs: for scripts (document.cookie) without the http-only ones */
void c_fetch_cookies_for(const char *url, char *out, int max);
void c_fetch_cookie_set(const char *url, const char *line);

/* --- JSON (sdk/lib/json.c): glTF models, settings, answers of web services ---------------
   The whole text becomes a tree; asking for what is not there gives an empty node (C_JSON_NONE),
   never 0, so questions can be chained:
       char why[120];
       CJson *root = c_json_parse(text, len, why, sizeof(why));       0 = broken (why says where)
       const char *url = c_json_text(c_json_path(root, "downloads.client.url"));   "" when not there
       const CJson *list = c_json_get(root, "versions");
       for (int i = 0; i < c_json_count(list); i++) printf("%s\n", c_json_text(c_json_get(c_json_at(list, i), "id")));
       c_json_free(root);                                              everything at once
   true and false read as the numbers 1 and 0 with c_json_num. Writing: put it together in a CBuf,
   texts with c_json_add_text (quotes and escapes). */
enum { C_JSON_NONE, C_JSON_NULL, C_JSON_FALSE, C_JSON_TRUE, C_JSON_NUMBER, C_JSON_TEXT, C_JSON_LIST, C_JSON_OBJECT };
typedef struct CJson { int type, n; double num; const char *text; struct CJson *items; const char **keys; struct CJsonDoc *doc; } CJson;
CJson *c_json_parse(const char *text, size_t n, char *why, int max);
void c_json_free(CJson *root);
const CJson *c_json_get(const CJson *object, const char *key);
const CJson *c_json_at(const CJson *list, int i);                /* also the i-th member of an object */
const CJson *c_json_path(const CJson *o, const char *path);      /* "a.b.3.c": names and positions */
int c_json_count(const CJson *list_or_object);
const char *c_json_key(const CJson *object, int i);              /* the i-th member's name ("" = none) */
double c_json_num(const CJson *o, double otherwise);
const char *c_json_text(const CJson *o);                         /* "" when it is no text */
void c_json_add_text(CBuf *out, const char *s);                  /* writing: "s" with quotes and escapes */

/* --- Checksums (sdk/lib/hash.c) ----------------------------------------------------- */
void c_md5(const void *data, size_t len, unsigned char out[16]);    /* old: names and version 3 UUIDs, never for security */
void c_sha1(const void *data, size_t len, unsigned char out[20]);
void c_sha256(const void *data, size_t len, unsigned char out[32]);
void c_sha512(const void *data, size_t len, unsigned char out[64]);
void c_hex(const void *bytes, size_t n, char *out);    /* out: 2 * n + 1 bytes, small letters */
int c_hash_matches(const void *data, size_t len, const char *hex);   /* 1 = the same (SHA-1/-256/-512 by length) */

/* --- TLS on a connection of your own (c_tcp_connect), as c_fetch uses it ------ */
typedef struct CTls CTls;
CTls *c_tls_new(int sock, const char *host);   /* host: the name the certificate must be made out to */
int c_tls_handshake(CTls *t);                   /* 1 = done, 0 = not yet (ask again), < 0 = failed */
int c_tls_send(CTls *t, const void *buf, int len);   /* 0 = sent, < 0 = error */
int c_tls_recv(CTls *t, void *buf, int max);    /* > 0 bytes, 0 = nothing yet, -1 = closed, < -1 = error */
const char *c_tls_error(CTls *t);
void c_tls_free(CTls *t);                       /* (the socket stays yours) */

/* --- Drag and drop between programs ---------------------------------------
   Start it while the left button is down in your window (after the mouse
   moved a few points): the system then carries it above everything, under
   the mouse, with your picture. The window below hears EV_DRAG_OVER and,
   where it is let go, EV_DROP: it reads what it got (c_drag_get), does the
   work itself (moves the files, keeps the app ...) and answers with
   c_drag_accept. You hear the answer as EV_DRAG_END (x = 1: taken). Esc
   while carrying: not taken. Your own windows hear it too (dropping on
   yourself is your own business: c_drag_accept(0) if you did it already). */
#define C_DRAG_FILES  1               /* text: full paths, one per line */
#define C_DRAG_APP    2               /* text: an app's name, as in /apps */
#define C_DRAG_DISTANCE 5             /* the mouse moves this many points with the button down: a drag starts */
int c_drag_start(int kind, const char *text, CWindow *picture);   /* picture: from c_canvas, at most C_DRAG_PICTURE square; or 0 */
int c_drag_get(int *kind, char *out, int max);   /* in EV_DRAG_OVER / EV_DROP: what it is -> its length (< 0: nothing for you) */
int c_drag_accept(int taken);                    /* the answer to EV_DROP */
/* For windows that only want the NAMES of dropped files, like a terminal: on EV_DROP the paths, each one in
   "quotes" if it has spaces, a space after each -> the length (0: it was no file). It answers the drop itself
   (the files stay where they are). */
int c_drop_names(const CEvent *e, char *out, int max);
/* For apps that open a document dropped on them: on EV_DROP the first file's path -> 1 (0: it was none).
   It answers the drop itself: the file stays where it is, it is only opened. */
int c_drop_file(const CEvent *e, char *path, int max);

/* The mouse pointer: hide it (0) while your window is the top window or you
   cover the whole screen with a panel (a film, a game, a show). It comes back
   by itself when that window closes or another one comes to the front.
   -> 0, or < 0 if you may not hide it now. */
int c_cursor_show(int visible);
/* The window's own mouse pointer over its content: w x h points (at most 64 x 64, ARGB, see-through allowed),
   the tip at hx, hy. px 0: Colibri's arrow again. Elsewhere (title bar, other windows) the usual pointer. */
int c_cursor_image(CWindow *win, const uint32_t *px, int w, int h, int hx, int hy);
int c_cursor_shape(CWindow *win, int shape);    /* one of Colibri's pointers over the window: C_POINTER_TEXT ... (0 = the arrow) */
/* The window shows another program's work (a window system for Linux programs draws their windows):
   the dock and the window list count it as that program's app (pid 0: your own again) */
int c_window_for(CWindow *win, int pid);
/* Unpredictable bytes from the kernel's random source (the processor's RDRAND, mixed with the
   time counter): for keys, TLS, salts. 0 = ok */
int c_random_bytes(void *buf, size_t n);
/* Game mode: every core but one for the game, no glass, no power saving,
   notifications wait. what = C_GAME_... (abi.h): switch it, or ask about it */
int c_game_mode(int what);
/* Is a program with this name running? -> its pid, 0 = no */
int c_program_pid(const char *name);

/* The PC's numbers in one look (the game menu, overlays, Birdwatcher's cards) */
typedef struct {
    int cpu;                        /* the whole processor, percent (average of the working cores) */
    int cores, active;              /* cores there, cores working now */
    int core_load[64];              /* each core, percent */
    unsigned long long mem_used, mem_total;   /* bytes */
    int temp;                       /* processor, 1/10 degrees Celsius; 0 = not measured */
    int game_pid, fps;              /* game mode: the game and its pictures a second (0 = off) */
} CStats;
int c_stats(CStats *s);             /* 0 = ok */

/* Game overlays: little boxes over the game. PlayBird (the game menu) chooses
   and pins them, /system/core/overlays draws them. Settings (PlayBird's own, so only
   it may change them): "playbird.overlay.<n>" 0 off, 1 small, 2 big; ".x" / ".y"
   where (-1 = stacked at the top left). */
enum { C_OV_FPS, C_OV_CPU, C_OV_MEMORY, C_OV_TEMP, C_OV_CLOCK, C_OV_COUNT };
#define C_OV_SMALL_H 30
#define C_OV_BIG_W 220
#define C_OV_BIG_H 86
extern const char *const c_overlay_names[C_OV_COUNT];
int c_overlay_get(int n, int *x, int *y);               /* -> 0 off, 1 small, 2 big */
void c_overlay_set(int n, int size, int x, int y);
/* A picture in memory (no window) to draw on with all c_ functions; transparent at first */
int c_canvas(CWindow *c, int w, int h);
void c_canvas_free(CWindow *c);
int c_power_later(int mode, int seconds);    /* sudo: 1 = off, 2 = restart after seconds; 0 = cancel; -1 = seconds left */
int c_notify(const char *text);              /* a notification at the top right (like on the Mac); text goes through c_tr */
int c_wifi(int what, char *text, int max);  /* WiFi as text: 0 status, 1 scan, 2 networks, 3 connect (text in: "name\npassword"), 4 disconnect */
int c_wifi_status(CWifiStatus *st);                     /* WiFi for menus: card, state, network, saved network */
int c_wifi_networks(CWifiNet *list, int max);           /* networks found, strongest first -> how many */
int c_wifi_join(const char *name, const char *password);/* starts joining (password "" = open network); 0 = started */
void c_wifi_off(void);                                  /* leave the network (and do not join by itself) */
void c_wifi_forget(void);                               /* forget the saved network */
/* Joining a network and seeing it through (Settings, the menu bar): start it, then each time the status is read
       c_wifi_join_check(&j, &status)     1 = still joining; 0 = over: j.message says why not, when it did not work */
typedef struct { char name[33]; uint64_t since; char message[160]; } CWifiJoin;
int c_wifi_join_start(CWifiJoin *j, const char *name, const char *password);   /* 0 = started */
int c_wifi_join_check(CWifiJoin *j, const CWifiStatus *status);
/* Keyboards and mice the user checked (setup: "type this code", "click the dot").
   0 = text: first line the check level (0 off, 1 usual, 2 strict), then "vvvv:pppp Name" per device;
   1 / 2 = remember the keyboard that typed last / the mouse that clicked last (its name back);
   3 / 4 / 5 = check level off / usual / strict; 6 = forget all. 1-6 need sudo (or the setup). */
int c_devices(int what, char *text, int max);
int c_hardware(CHwDevice *list, int max);   /* the device manager: every device and its driver */
int c_sensors(CHwSensor *list, int max);
void c_battery_retry(void);                /* C_BATTERY_FAILED: try again at the next start */
int c_battery(CBattery *b);                /* charge, plug, time left -> 0; b->state C_BATTERY_NONE = this PC has none */
void c_battery_text(const CBattery *b, char *out, int max);   /* "3 h 12 min left", "Charging, full in 40 min" ... */
/* a battery lying on its side, as full as it is; on = the colour of the outline; red when low, a flash when plugged in */
void c_draw_battery(CWindow *win, int x, int y, int w, int h, const CBattery *b, CColor on);
/* Sound (sdk/lib/audio.c, kernel/sound.c): every program's sound is mixed; one volume for all */
int c_audio_open(int rate, int channels);   /* a stream (4000..192000 a second, 1 or 2 channels) -> handle, < 0 = no sound */
int c_audio_write(int h, const short *samples, int frames, int channels);   /* waits while full -> frames, -1 */
int c_audio_room(int h);                    /* frames that fit now without waiting */
int c_audio_waiting(int h);                 /* frames written but not heard yet */
int c_audio_pause(int h, int pause);
int c_audio_stop(int h);                    /* throw away what is not played yet */
void c_audio_close(int h);                  /* plays what is left, then frees it */
int c_audio_info(CSoundInfo *info);         /* the sound card, its output, the volume */
int c_audio_outputs(char *text, int max);   /* every speaker, jack and HDMI: a line each, '*' = plays now; how many */
int c_audio_pick(const char *name);         /* that one plays from now on; 0 or "" = Colibri picks by itself */
int c_audio_picked(char *name, int max);    /* the picked one ("" = by itself) */
int c_audio_volume(void);                   /* 0..100, the same for every program */
void c_audio_set_volume(int percent);
int c_audio_muted(void);
void c_audio_mute(int on);
int c_audio_notes(const int *notes, int count);   /* pairs (Hz, ms), 0 Hz = pause; returns when queued */
int c_audio_tone(int hz, int ms);
int c_audio_test(void);                     /* the test sound (Settings, "sound test") */
int c_spawn_ex(const CSpawn *s);           /* start a command: arguments, its 0/1/2, sudo, confined (see CSpawn) -> pid */
/* A program that writes to a pipe nobody reads any more is ended (good for commands: "yes | head").
   Who talks to programs it started calls this once: then write only says -1 (errno EPIPE) */
void c_keep_on_broken_pipe(void);
/* Memory that two programs see: make it (n bytes, zero at first, taken only when touched) -> a file handle;
   give that to a program you start (CSpawn.fd_in / out / err); both map it. Close the handle when it is mapped. */
int c_shared_make(size_t n);                /* < 0 = no */
void *c_shared_map(int fd, size_t n);       /* 0 = no */
void c_shared_unmap(void *p, size_t n);
int c_sudo_ticket(const char *password);    /* only for /system/bin/sudo: 0 = yes, -C_EPERM wrong/no, -C_EAGAIN wait, -C_EACCES locked */
/* Users (several people on one PC). Changing them needs sudo; the list does not. */
int c_users(CUser *list, int max);                          /* -> how many there are */
int c_user_add(const char *name, const char *password, unsigned rights);   /* rights: C_RIGHT_SUDO | C_RIGHT_LOGIN */
int c_user_delete(const char *name, int files_too);
int c_user_rights(const char *name, unsigned rights);
int c_user_password(const char *name, const char *password);   /* 0 / "" = no password */
int c_whoami(char *name, int max);                          /* the signed-in user, 0 = ok */
int c_reset_pc(void);                       /* needs sudo: erase everything of the user, restart (returns only on error) */    /* the device manager: temperatures, battery, fans */
int c_gpu(int what, char *text, int max);   /* graphics cards as text: 0 = list, 1 = Nvidia driver test (sudo) */
int c_disks(int what, int drive, unsigned long long block, char *text, int max);   /* drives as text: 0 = all + parts, 1 = one, 2 = block as hex (sudo), 3 = how saving to the stick goes */
/* Putting Colibri on an SSD (the setup; else sudo). what: 0 = the choices as lines
   "nr<TAB>kind<TAB>drive<TAB>MB<TAB>drive name<TAB>parts" (first line "start<TAB>stick|drive"),
   1 = make the part (choice, size in MB for "free"/"empty"), 2 = format it, 3 = copy Colibri,
   4 = note for the boot menu, 5 = what went wrong. -> text length, 0/files copied, or < 0 */
int c_install(int what, int choice, unsigned long long size_mb, char *text, int max);
/* Is there a newer Colibri on a USB stick? 0 = u is filled in (u->state: C_UPDATE_...), < 0 = not now */
int c_update_look(CUpdate *u);
/* Install it (needs sudo). Restarts the PC; returns only when it did not work (u->error says why) */
int c_update_run(CUpdate *u);
/* The wallpaper (/system/wallpaper.raw) filling w x h real pixels. 1 = loaded */
int c_load_wallpaper(uint32_t *out, int w, int h);
int c_is_picture(const char *path);         /* can it be shown as a picture? (looks at the inside, not the name; the last answer is kept) */
/* The wallpapers to choose from (/system/wallpapers) as small pictures with their names, per_row in a row,
   w points wide in all, at x, y (Settings and the first setup use it). The chosen one (SET_WALLPAPER) has a
   ring; a click chooses another, everyone sees it at once. keys = 1: the arrows left/right choose too.
   Returns the height it took (0 = there are none); win = 0: draws nothing, only says how tall. */
int c_wallpaper_picker(CWindow *win, CUi *ui, int x, int y, int w, int per_row, int keys);

/* --- Layout: the same building blocks in every app ------------------------------
   Every window is built the same way:
       +-----------+----------------------------------+
       | sidebar   | toolbar: title          [buttons] |
       |  item     |-----------------------------------|
       |  item     | content (groups of rows, lists)   |
       +-----------+-----------------------------------+
   All sizes follow an 8-pixel grid, so apps line up with each other. */
#define C_SPACE      8      /* the basic step: gaps are 8, 16 or 24 */
#define C_SIDEBAR_W  200
#define C_TOOLBAR_H  52
#define C_ROW_H      44     /* one row in a group */
#define C_BUTTON_H   30

/* The system's symbols (sdk/lib/symbols.c): smooth, sharp at every size. c_draw_symbol: on a coloured tile
   (sidebars), c_draw_glyph: the drawing alone in a colour of your choice */
enum { C_SYM_NONE, C_SYM_INFO, C_SYM_APPEARANCE, C_SYM_APPS, C_SYM_KEYBOARD, C_SYM_FOLDER,
       C_SYM_DESKTOP, C_SYM_DOCUMENTS, C_SYM_SYSTEM, C_SYM_COMPUTER, C_SYM_FONTS, C_SYM_DOWNLOADS, C_SYM_NETWORK, C_SYM_USERS, C_SYM_GLOBE,
       C_SYM_GEAR, C_SYM_BATTERY, C_SYM_REMOTE, C_SYM_LOCK, C_SYM_SHIELD,
       C_SYM_SOUND,                                     /* a speaker with three waves (loud) */
       C_SYM_SOUND_0, C_SYM_SOUND_1, C_SYM_SOUND_2,     /* ... with no, one, two waves (how loud it is: c_sound_symbol) */
       C_SYM_SOUND_OFF };                               /* ... crossed out: muted */
int c_sound_symbol(int volume, int muted);             /* the speaker for this volume (0..100) */
/* The WiFi fan (like on the Mac) in a box of s x s points: level 0..3 = how
   many arcs are bright (the point at the bottom is always bright), the rest
   in "off". level < 0 = everything in "off" (not connected). */
void c_draw_wifi(CWindow *win, int x, int y, int s, int level, CColor on, CColor off);
void c_draw_symbol(CWindow *win, int x, int y, int size, int symbol, CColor color);   /* on a tile of that colour */
void c_draw_glyph(CWindow *win, int x, int y, int size, int symbol, CColor color);    /* only the drawing, in that colour (c_theme.text: follows light and dark) */
enum { C_ICON_TILE = 1,     /* white on a tile of the colour (= c_draw_symbol) */
       C_ICON_CIRCLE,       /* white on a circle of the colour */
       C_ICON_TINT,         /* in the colour, on a tile lightly tinted with it (fits light and dark) */
       C_ICON_DUO,          /* lines in the colour, surfaces in a lighter shade of it */
       C_ICON_PLAIN };      /* only the drawing, in the colour (= c_draw_glyph) */
void c_draw_icon(CWindow *win, int x, int y, int size, int symbol, int style, CColor color);
/* A rectangle with round corners and smooth edges, from top to bottom colour; edge: thin line around (0 = none) */
void c_smooth_rect(CWindow *win, int x, int y, int w, int h, float radius, CColor top, CColor bottom, CColor edge);
void c_chevron(CWindow *win, int x, int y, int size, int dir, CColor color);     /* an arrow head: dir -1 left, 1 right */

typedef struct { const char *label; int symbol; CColor color; } CSidebarItem;
/* Sidebar on the left (full height). Returns the index of a clicked item, else -1.
   An item without symbol and colour, {"NETWORK", 0, 0}, is a heading over the items after it (not
   clickable); with headings the rows are a little closer, so that more fit, and each symbol sits on a
   tile of its colour (Settings). Taller than the window: it scrolls with the wheel over it. */
int c_sidebar(CWindow *win, CUi *ui, const char *heading, const CSidebarItem *items, int count, int selected);
/* Toolbar from x to the right edge: title on the left. Returns the y where content starts. */
int c_toolbar(CWindow *win, int x, const char *title);
int c_toolbar_back(CWindow *win, CUi *ui, int x);       /* "back": a round arrow button in the toolbar at x (30 wide). 1 = clicked */
/* Toolbar buttons, placed from the right edge to the left: *right starts at win->w; width 0 = as wide as its label */
int c_toolbar_button(CWindow *win, CUi *ui, int *right, int width, const char *label, int primary);
/* A group of rows on a card, like in Settings. c_group draws the heading and the card
   and returns the y of the first row; rows are C_ROW_H high. */
int c_group(CWindow *win, int x, int y, int w, const char *heading, int rows);
/* One row: label on the left, value on the right (value may be 0: place a control there) */
void c_group_row(CWindow *win, int x, int y, int w, int index, const char *label, const char *value);
/* The background of a group's row one can click (h high: C_ROW_H or taller): the chosen one in the accent
   colour, the one under the pointer lit. Draw it first, the row's content on it. 1 = the pointer is on it */
int c_group_row_lit(CWindow *win, CUi *ui, int x, int y, int w, int h, int chosen);
/* Background colour of sidebars (glass-aware) */
CColor c_sidebar_color(void);

/* --- A terminal screen ------------------------------------------------------------
   What programs draw with control codes (like xterm), with colours and the lines that
   scrolled away. Two ways:
   - c_term_start runs a program in it (it sees a terminal as its 0, 1, 2). Then in your loop:
     c_term_event for every event, c_term_run often (0 = it has ended), c_term_draw.
   - you have the bytes yourself: c_term_feed; keys and answers come out of c_term_take.
   Ctrl+Shift+C / V copy and paste, Shift+Page Up and the wheel go back in the history. */
typedef struct CTerm CTerm;
CTerm *c_term_new(int cols, int rows);                  /* 0 = no memory */
void c_term_free(CTerm *t);
void c_term_resize(CTerm *t, int cols, int rows);
void c_term_cell(int *w, int *h);                       /* one character, in points */
void c_term_draw(CTerm *t, CWindow *win, int x, int y, CColor text, CColor ground, int active);   /* ground: already filled by you */
int c_term_event(CTerm *t, const CEvent *e, int x, int y);   /* x, y: where it is drawn. 1 = it was for the screen */
void c_term_scroll(CTerm *t, int lines);                /* > 0: back in the history */
int c_term_marked(CTerm *t);                            /* is text marked? */
void c_term_copy(CTerm *t);
void c_term_paste(CTerm *t);
void c_term_feed(CTerm *t, const char *bytes, int n);
int c_term_take(CTerm *t, char *out, int max);          /* what the program should get; -> bytes */
void c_term_sent(CTerm *t, int n);
int c_term_lines(CTerm *t);                             /* lines of text so far (leaves nano's screen) ... */
int c_term_line(CTerm *t, int line, char *out, int max);   /* ... and one of them */
int c_term_start(CTerm *t, const char *path, const char *const *argv, int argc);   /* -> pid, < 0 = no */
int c_term_run(CTerm *t, int *changed);                 /* 1 = it runs; changed: draw again */
int c_term_code(CTerm *t);                              /* how it ended (0 = fine) */
void c_term_stop(CTerm *t);
int c_term_raw(int fd);                                 /* does the program behind this terminal want every key at once? */

/* One line being typed, byte by byte as a terminal sends it (arrows, Home, End, Delete,
   Ctrl+A/E/U, up/down = the lines before). show gets what the screen must print; visible = 0
   for passwords: nothing is shown and the line is not kept. */
#define C_LINE_PAST 24
typedef struct {
    char line[1024];
    int n, at, done, esc, num;
    char past[C_LINE_PAST][200];
    int past_n, past_at;
} CLineEdit;
enum { C_LINE_MORE, C_LINE_READY, C_LINE_STOP, C_LINE_END };   /* READY: line, n bytes with its "\n"; STOP: Ctrl+C; END: Ctrl+D */
int c_line_type(CLineEdit *e, int byte, int visible, void (*show)(void *who, const char *t, int n), void *who);

/* --- Files: icons and opening (shared by Files, Desktop, Taskbar) ------------- */
void c_draw_folder_icon(CWindow *win, int x, int y, int size);
void c_draw_file_icon(CWindow *win, int x, int y, int size, const char *name);
/* App icon (app_dir/icon.rgba, C_ICON_SIZE square) for size x size POINTS: has (size*scale)^2 real
   pixels, ready for c_image; malloc'd, 0 if none */
uint32_t *c_load_app_icon(const char *app_dir, int size);
uint32_t *c_icon_scaled(const uint32_t *icon_rgba, int size);   /* a raw C_ICON_SIZE icon at any size (malloc'd) */
/* --- sudo: things that need the password ------------------------------------
   c_sudo(password, 0): 0 = allowed for 5 minutes, 1 = no password set yet,
   negative = wrong (C_EPERM) or too fast after a wrong one (C_EAGAIN).
   c_sudo(0, new) sets the first password (or a new one while allowed). */
int c_sudo(const char *password, const char *new_password);
const char *c_sudo_text(int r);             /* why c_sudo / c_sudo_ticket said no, in words of the system language ("" = it said yes) */

/* --- Settings store --------------------------------------------------------
   Remembered across restarts (saved in /system/settings.db with a checksum
   and a safety copy). A key without a dot belongs to your program:
   c_pref_set_int("font_size", C_PREF_INT, 14) in the text editor is stored
   as "texteditor.font_size". Keys with a dot ("system.dark") can be read by
   everyone; writing someone else's keys needs sudo. Keys starting with "now."
   are not saved: they last until the next start (how far some work is ...). */
long long c_pref_int(const char *key, long long fallback);   /* bool, int, colour */
int c_pref_text(const char *key, char *out, int size);       /* 0 = found */
int c_pref_set_int(const char *key, int type, long long value);   /* type C_PREF_BOOL/INT/COLOR */
int c_pref_set_text(const char *key, const char *text);
int c_pref_delete(const char *key);
int c_pref_list(int index, char key[48]);                    /* -> type, <0 = no more */
int c_power_off(void);              /* needs sudo */
int c_crash_system(void);           /* = c_crash_test(C_CRASH_KERNEL): a real kernel crash (needs sudo) */
/* needs sudo: the fault simulator, to test Colibri's crash protection */
enum { C_CRASH_KERNEL, C_CRASH_HANG, C_CRASH_MCE, C_CRASH_RAM, C_CRASH_GPU, C_CRASH_CORRECTED, C_CRASH_NMI };
int c_crash_test(int kind);
int c_disk_info(CDiskInfo *info);   /* the stick Colibri saves to: size, free space */

/* 1, or 2 on Retina screens (1 point = 2 x 2 pixels) */
int c_scale(void);
void c_draw_app_letter_icon(CWindow *win, int x, int y, int size, const char *name);
int c_is_text_file(const char *name);        /* by its ending: can the Text Editor show it? */
/* Save a document safely: makes the folders, writes "<path>.tmp", then puts it in place of
   the file in one step. A crash or a full stick never loses the old file. 0 = saved, < 0 = not.
   For programs that write piece by piece (fprintf ...): c_save_begin opens "<path>.tmp"
   (0 = could not), c_save_end closes it and puts it in place (0 = saved). */
int c_save_file(const char *path, const void *data, size_t n);
struct CFile *c_save_begin(const char *path);    /* (a FILE *) */
int c_save_end(struct CFile *f, const char *path);
/* --- Which app opens a file? (sdk/lib/opens.c) -------------------------------------------
   An app lists its file endings in apps/<name>/opens.txt, e.g. "pbird"; "*" = everything nobody else
   names; after "also:" what it can open when one asks for it; "type:code" = a whole group.
   First comes what the person chose (Settings, Default Apps), then the app that names the ending. */
int c_app_for_file(const char *name, char *path, int max);          /* path gets the program; 1 = found */
int c_app_folder_for_file(const char *name, char *app, int max);    /* ... its folder name in /apps */
int c_apps_for_file(const char *name, char apps[][64], int max);    /* all that can, the usual one first -> how many */
/* The card "Open with" with all these apps and "Always open .xyz files with it". Draw it last, every
   frame while it is open. 0 = nothing yet, else it is done (it has started the app by itself) */
int c_ask_open_with(CWindow *win, CUi *ui, const char *path);
/* The person's choice for an ending ("png") or a group ("type:image"). Only the app Settings may set it;
   every other app asks: Settings shows a question, and the person decides */
int c_default_app(const char *what, char *app, int max);            /* 1 = there is a choice (the app may be gone by now) */
int c_default_app_ask(const char *what, const char *app, const char *path);   /* path: a file to open with it after the answer, may be 0 */
int c_default_app_set(const char *what, const char *app);           /* app 0 = back to Colibri's choice. 0 = ok, < 0 = not allowed */
int c_remove_all(const char *path);     /* a file, or a folder with everything in it */
/* Move a file or folder into a folder (keeps its name): 1 = moved, 0 = it is there already,
   < 0 = not (a folder into itself, the name is taken there ...: it says why with c_notify) */
int c_move_into(const char *path, const char *folder);
/* Copying files and folders (with everything inside) */
int c_copy_tree(const char *from, const char *to);  /* to must not be there yet; 0 = ok */
/* a copy of path in folder, under a free name ("a 2.txt" when a.txt is there) -> 1; the new path into made (may be 0) */
int c_copy_into(const char *path, const char *folder, char *made, int max);
int c_copy_files(const char *paths);               /* to the clipboard (one path per line): Copy in Files and on the desktop */
int c_paste_files(const char *folder);             /* copies what c_copy_files put there into folder -> how many */
/* Moving or copying into a folder of the system (or out of one) needs the sudo password: c_move_into and
   c_copy_into then keep the job and return -C_EPERM. Draw c_file_job_ask every frame (last): it asks for
   the password and does the job -> 1 done (read the folder again), 3 cancelled, 0 nothing / still asking.
   A picture moved or copied into /system/wallpapers is packed the way the wallpapers are (and shown). */
int c_file_job_ask(CWindow *win, CUi *ui);
int c_file_job_waiting(void);                       /* the card is up: keys belong to it */
int c_is_app_dir(const char *path);        /* folder that contains a program (Name.app) */
int c_is_app_file(const char *name);       /* ends in ".app": a program */
const char *c_path_name(const char *path);              /* "/documents/a.page" -> "a.page" */
void c_path_folder(const char *path, char *out, int max);       /* ... -> "/documents" */
void c_name_free(char *path, int max);            /* taken? then "a 2.txt", "a 3.txt" ... in its place: a name that is free */
int c_make_folders(const char *path);           /* the folders before its last part, where they are missing. 0 = there */
int c_ends_with(const char *s, const char *end);        /* 1 = s ends with end (big or small letters alike) */
/* The program in an app folder, e.g. "/apps/powerbird" -> "/apps/powerbird/PowerBird.app"
   (older apps: ".../program"). 1 = found */
int c_app_program(const char *folder, char *out, int max);
/* Privacy: programs without network. The kernel keeps to the list: they get no connection, no name, no ping.
   One program or folder a line ("/apps/browser", "/system/runtimes/python"); changing it needs sudo. */
#define C_NO_NETWORK_FILE "/system/privacy/no-network.txt"
int c_net_blocked_list(char list[][128], int max);      /* -> how many */
int c_net_blocked(const char *path);                    /* 1 = that program gets no network */
int c_net_block(const char *path, int block);           /* 0 = done, -C_EPERM = sudo first */
int c_program_place(const char *name, char *out, int max);   /* "browser" -> "/apps/browser", "python" -> "/system/runtimes/python"; 1 = found */
/* Packages (.colibri): signed by Colibri? content gets how many bytes are the package itself (without the signature) */
enum { C_SIGNED_CHANGED = -1,   /* signed, but changed since: never install it */
       C_SIGNED_NONE = 0,       /* not signed: from someone else, or built by hand */
       C_SIGNED_COLIBRI = 1 };  /* signed with Colibri's key */
int c_package_signed(const void *data, size_t n, size_t *content);
const char *c_package_key(void);                /* Colibri's public key for packages, as hex (Settings > Security) */
int c_find_command(const char *name, char *path, int max);   /* "python3" -> its program: /system/bin, the runtimes (also their second names, aliases.txt), then installed apps' commands (/apps/<x>/bin). 1 = found */
int c_app_version(const char *app, char *out, int max);     /* "powerbird" -> "2.7" (as installed); 0 = part of Colibri, no version of its own */
long long c_folder_size(const char *path);                  /* bytes in it, with everything inside */
/* the accent colours to choose from (Settings, "accent"); the colour itself: c_setting(SET_ACCENT) */
typedef struct { const char *name; unsigned rgb; } CAccent;
int c_accent_count(void);
const CAccent *c_accent(int i);                             /* "teal" 0x2EC4B6 ...; 0 = no such */
/* Start an app by its folder name in /apps, e.g. c_spawn_app("texteditor", file); file may be 0 */
int c_spawn_app(const char *app, const char *file);
/* Open like a double click: folder -> Files, app folder -> start it,
   text file -> Text Editor. Returns < 0 if there is no program for it. */
int c_open_path(const char *path);
/* A shortcut to an app: a small file "Settings.shortcut" (its text: the app's folder name in
   /apps). The desktop and Files show it with the app's icon, c_open_path starts the app.
   c_shortcut_make: into this folder, name gets the file's name; 0 = there it is (also when it was already).
   c_shortcut_app: is this file a shortcut? 1 = yes, app gets the app's folder name (it may be gone by now) */
#define C_SHORTCUT ".shortcut"
int c_shortcut_make(const char *app, const char *folder, char *name, int max);
int c_shortcut_app(const char *path, char *app, int max);
int c_is_system_path(const char *path);                    /* (whole path) part of the system: changing it needs sudo */
void c_shown_name(const char *file, char *out, int max);    /* a file's name as people see it: "Settings.shortcut" -> "Settings" */
void c_app_subtitle(const char *app, char *out, int max);   /* what it is, under its name: apps/<x>/subtitle.txt, translated ("" = none) */
void c_app_title(const char *app, char *out, int max);  /* the name an app shows: "texteditor" -> "Text Editor" (in the system language: "Texteditor") */

/* --- Office apps: the same layout for PowerBird, PageBird, CountBird --------------
   One look for all office apps (PowerBird is the model). The window is built like this:
     [File] Home  Insert  Design ...                      [undo][redo][save] [> Present]   tabs row
     [big ] [small]  |  [Inter      v][24 v][A+][A-]  |  ...                                 ribbon
     [btn ] [small]  |  [B][U][A v]                   |
        Slides       |           Font                 |                                    group labels
     +--------+--------------------------------------------------------------------------+
     | pages  |  your document                                                           |
     +--------+--------------------------------------------------------------------------+
     Page 1 of 3      Design: Ocean     Saved                                       70 %   status bar
   Immediate mode like all controls: draw everything again every frame. Labels, tab and menu names go
   through c_tr by themselves (like the SDK's controls). Example:
       static COffice of;                                  once: c_office_init(&of, &win, &ui, C_RGB(229, 84, 44));
       draw():
           c_office_input(&of, popup_open ? &no_clicks : &ui);
           if (c_office_tabs(&of, tab_names, 3, &tab)) c_office_popup_open(&of, MY_FILE_MENU, 12, 36);
           if (c_office_primary(&of, 104, "Present", C_OFFICE_ICON_PLAY_WHITE)) ...   (from the right)
           if (c_office_quick(&of, C_OFFICE_ICON_SAVE, 0)) save();
           x = C_OFFICE_LEFT;                              ribbon: x moves to the right
           if (c_office_button(&of, x, C_OFFICE_ROW1, 54, C_OFFICE_BIG_H, "Paste", C_OFFICE_ICON_PASTE, 0)) paste();
           if (c_office_button(&of, x + 58, C_OFFICE_ROW1, 74, C_OFFICE_SMALL_H, "Cut", C_OFFICE_ICON_CUT, 0)) cut();
           if (c_office_button(&of, x + 58, C_OFFICE_ROW2, 74, C_OFFICE_SMALL_H, "Copy", C_OFFICE_ICON_COPY, 0)) copy();
           x = c_office_group(&of, x, x + 136, "Clipboard");   label + line; returns where the next group starts
           ... your document, c_office_pages(...), c_office_status(...)
           popups last: switch (c_office_popup(&of, &ui)) { case MY_FILE_MENU:
                            c_office_popup_frame(&of, 230, 3 * 34 + 12);
                            if (c_office_menu_item(&of, 0, 34, "New", "Ctrl+N", 0)) ...
                        } c_office_popup_end(&of, &ui);
   Buttons: state 0 = normal, 1 = on (highlighted), -1 = off (greyed, not clickable).
   Sizes are points; all functions return 1 (or an index) when clicked. */
#define C_OFFICE_TABS_H     38
#define C_OFFICE_RIBBON_H   64      /* kept flat: the document needs the room */
#define C_OFFICE_TOP        (C_OFFICE_TABS_H + C_OFFICE_RIBBON_H)   /* where the document area starts */
#define C_OFFICE_STATUS_H   28
#define C_OFFICE_PANEL_W    196     /* the pages on the left */
#define C_OFFICE_LEFT       10      /* first ribbon control */
#define C_OFFICE_ROW1       (C_OFFICE_TABS_H + 5)    /* ribbon: upper row (and big buttons) */
#define C_OFFICE_ROW2       (C_OFFICE_ROW1 + 28)     /* ribbon: lower row */
#define C_OFFICE_BIG_H      54      /* big button: symbol above, label below (both rows) */
#define C_OFFICE_SMALL_H    26      /* small button: symbol left, label right */
#define C_OFFICE_TILE_W     216     /* start screen pictures (real pixels: times win->scale) */
#define C_OFFICE_TILE_H     122
#define C_OFFICE_COLOR_NONE 0x00000000u   /* colour buttons and palette: "no colour" */
#define C_OFFICE_COLOR_AUTO 0x00FFFFFEu   /* ... and "automatic" */

/* Symbols for buttons. Numbers from C_OFFICE_ICON_APP on are drawn by the app (COffice.app_icon). */
enum { C_OFFICE_ICON_NONE, C_OFFICE_ICON_DELETE, C_OFFICE_ICON_PASTE, C_OFFICE_ICON_CUT, C_OFFICE_ICON_COPY,
       C_OFFICE_ICON_BOLD, C_OFFICE_ICON_ITALIC, C_OFFICE_ICON_UNDERLINE, C_OFFICE_ICON_STRIKE,
       C_OFFICE_ICON_LEFT, C_OFFICE_ICON_CENTER, C_OFFICE_ICON_RIGHT, C_OFFICE_ICON_JUSTIFY, C_OFFICE_ICON_BULLETS,
       C_OFFICE_ICON_VTOP, C_OFFICE_ICON_VMID, C_OFFICE_ICON_VBOT, C_OFFICE_ICON_FILL, C_OFFICE_ICON_OUTLINE,
       C_OFFICE_ICON_FRONT, C_OFFICE_ICON_BACK, C_OFFICE_ICON_TEXTBOX, C_OFFICE_ICON_PICTURE,
       C_OFFICE_ICON_PLAY, C_OFFICE_ICON_PLAY_HERE, C_OFFICE_ICON_PREVIEW, C_OFFICE_ICON_UNDO, C_OFFICE_ICON_REDO,
       C_OFFICE_ICON_SAVE, C_OFFICE_ICON_GROW, C_OFFICE_ICON_SHRINK, C_OFFICE_ICON_TEXTCOLOR, C_OFFICE_ICON_ALIGN,
       C_OFFICE_ICON_STAR, C_OFFICE_ICON_DUPLICATE, C_OFFICE_ICON_COUNT, C_OFFICE_ICON_APP = 1000 };

typedef struct {
    CWindow *win;
    CUi *ui;                    /* the input the controls look at (see c_office_input) */
    CColor app_color;           /* colour of the File button: the app's own colour */
    int font_small, font_small_bold, font_tiny;     /* Inter 13, Inter SemiBold 13, Inter 11 */
    int right;                  /* tabs row: the next quick button ends here (moves left) */
    void (*app_icon)(CWindow *win, int icon, int x, int y, int size, CColor color);   /* own symbols, may be 0 */
    int popup, popup_x, popup_y, popup_w, popup_h, popup_fresh;   /* the open popup (0 = none) */
} COffice;

void c_office_init(COffice *of, CWindow *win, CUi *ui, CColor app_color);
/* The input for the next controls: the real CUi, or one without clicks while a popup or dialog is open */
void c_office_input(COffice *of, CUi *ui);
int c_office_hover(COffice *of, int x, int y, int w, int h);
int c_office_clicked(COffice *of, int x, int y, int w, int h);  /* pressed and released inside */
CColor c_office_hover_color(void);              /* the light background under the mouse */
CColor c_office_tint(int alpha);                /* the accent colour, see-through (0..255) */
void c_office_icon(COffice *of, int icon, int x, int y, int size, CColor color);
/* Filled shape with smooth edges, corners in REAL pixels (x, y pairs). Several contours: counts[i]
   corners each; even_odd = 1 makes holes (for outlines). */
void c_office_polygon(CWindow *win, const float *xy, const int *counts, int contours, CColor color, int even_odd);

/* Tabs row: File button (app colour), the tabs, the line below. 1 = File was clicked. */
int c_office_tabs(COffice *of, const char *const *names, int count, int *tab);
/* Buttons at the right end of the tabs row, from right to left (call after c_office_tabs) */
int c_office_primary(COffice *of, int w, const char *label, int icon);    /* accent button, e.g. Present */
int c_office_quick(COffice *of, int icon, int state);                     /* small symbol button */

/* Ribbon */
int c_office_button(COffice *of, int x, int y, int w, int h, const char *label, int icon, int state);
int c_office_dropdown(COffice *of, int x, int y, int w, int h, const char *text);    /* field with an arrow */
/* Button with a colour bar under the symbol (C_OFFICE_COLOR_AUTO / _NONE allowed) and an arrow;
   open your palette popup at (x, y + C_OFFICE_SMALL_H + 2) when it returns 1 */
int c_office_color_button(COffice *of, int x, int y, int w, const char *label, int icon, CColor shown);
/* Ends a group: label below it, a line after it. Returns the x where the next group starts. */
int c_office_group(COffice *of, int x0, int x1, const char *label);

/* Popups (menus, palettes, pickers) under a button. Draw them LAST, with the real input. */
void c_office_popup_open(COffice *of, int id, int x, int y);
int c_office_popup(COffice *of, CUi *ui);       /* the open popup's id (0 = none); the opening click does not count */
void c_office_popup_frame(COffice *of, int w, int h);       /* the card; keeps it inside the window */
int c_office_menu_item(COffice *of, int row, int row_h, const char *label, const char *hint, int checked);
void c_office_menu_line(COffice *of, int row, int row_h);   /* a thin line above this row */
void c_office_popup_close(COffice *of);
void c_office_popup_end(COffice *of, CUi *ui);  /* a click outside closes it */
/* Colour palette: first your own row (e.g. the colours of the design; shown[] = how they look, may be 0),
   then the standard colours. Returns the y below it; *chosen = 1 and *out set on a click. */
int c_office_palette(COffice *of, int x, int y, const char *row_label, const CColor *row, const CColor *shown,
                     int count, int *chosen, CColor *out);

/* A question in the middle of the window (dark behind it):
   1 = first button (accent, right), 2 = second, 3 = Cancel (left), 0 = nothing yet */
int c_office_ask(COffice *of, const char *title, const char *text, const char *yes, const char *no);

/* Status bar at the bottom: left part, middle part, a short message (accent), right part. Any may be 0. */
void c_office_status(COffice *of, const char *left, const char *middle, const char *message, const char *right);

/* Pages on the left (slides, pages, sheets): small pictures with numbers */
typedef struct {
    uint32_t **pictures;        /* count of them, (thumb_w * scale) x (thumb_h * scale) real pixels; 0 = grey */
    int count, current;
    int thumb_w, thumb_h;       /* 0: 148 x 83 (16:9) */
    int focused;                /* the panel has the keyboard: the current one is filled */
    int drop;                   /* while dragging: line before this page, else -1 */
    const unsigned char *marks; /* 1 = small star beside the number (e.g. "has a transition"), may be 0 */
} COfficePages;
void c_office_pages(COffice *of, const COfficePages *p, int *scroll);
int c_office_page_at(const COfficePages *p, int y, int scroll);    /* page under y (count = after the last) */

/* Start screen: choose a template (or open a file) before the editor opens.
   pictures: C_OFFICE_TILE_W x C_OFFICE_TILE_H points each (times scale real pixels), 0 = still grey.
   Returns the template's index, C_OFFICE_START_OPEN, C_OFFICE_START_RECENT + n, or -1. */
#define C_OFFICE_START_OPEN   -2
#define C_OFFICE_START_RECENT 1000
typedef struct {
    const char *app_name, *subtitle;            /* "PowerBird", "Choose a design for your new presentation" */
    const char *const *names;
    uint32_t *const *pictures;
    int count;
    const char *const *recent;                  /* full paths, newest first */
    int recent_count;
} COfficeStart;
int c_office_start(COffice *of, const COfficeStart *s);
/* The documents opened or saved last (in the app's own settings: recent0, recent1 ...), newest first.
   _load fills list with the ones that are still there, without skip (e.g. the open one; 0 = none),
   and returns how many (at most max). */
#define C_OFFICE_RECENT 6
void c_office_recent_remember(const char *path);
int c_office_recent_load(char list[][256], int max, const char *skip);
/* The window title: "Untitled" or the file's name, with " \u2022" (a dot) when it has unsaved changes */
void c_office_title(COffice *of, const char *path, int modified);
/* Undo and Redo by whole copies of the document (PageBird, PowerBird): the app says how to take a copy, put one
   back (it gets the copy and frees it) and throw one away. Steps of the same kind in a row (typing letters)
   count as one. 64 steps back at most. */
#define C_UNDO_MAX 64
typedef struct {
    void *(*take)(void);
    void (*restore)(void *copy);
    void (*drop)(void *copy);
    void *undo[C_UNDO_MAX], *redo[C_UNDO_MAX];
    int nundo, nredo, last_kind, joins;
} CUndo;
void c_undo_push(CUndo *u, int kind);       /* before a change; kind 0: a step of its own */
void c_undo_break(CUndo *u);                /* the next change is a new step, even of the same kind */
int c_undo(CUndo *u);                       /* 1 = done */
int c_redo(CUndo *u);
void c_undo_reset(CUndo *u);                /* a new document: nothing to undo */
/* The coloured band of the start screen, for other pages too (a welcome page, an about box ...):
   app colour, greeting and date, title, subtitle, a hummingbird, sparkles and a white button
   (button 0 = none). 1 = the button was clicked. The start screen uses x 0, y 0, the full width, h 136. */
int c_office_banner(COffice *of, int x, int y, int w, int h, const char *title, const char *subtitle, const char *button);

/* Drawing helpers for every app (also in sdk/lib/office.c) */
CColor c_shade(CColor c, int percent);          /* lighter (+percent) or darker (-percent) */
/* part of the way from colour a to colour b: t = 0 (a) .. 255 (b), all four channels.
   (Not c_mix below: that lays a see-through colour over a pixel.) */
static inline uint32_t c_color_mix(uint32_t a, uint32_t b, uint32_t t) {
    uint32_t rb = (a & 0xFF00FF) * (255 - t) + (b & 0xFF00FF) * t;          /* two channels at once */
    uint32_t ag = ((a >> 8) & 0xFF00FF) * (255 - t) + ((b >> 8) & 0xFF00FF) * t;
    rb = ((rb + 0x800080 + (((rb + 0x800080) >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;   /* / 255, rounded */
    ag = ((ag + 0x800080 + (((ag + 0x800080) >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
    return (ag << 8) | rb;
}
/* colour c with extra opacity a (0..255) over pixel d; for loops over real pixels */
static inline uint32_t c_mix(uint32_t d, uint32_t c, uint32_t a) {
    uint32_t da = d >> 24, na, r, g, b;
    a = a * (c >> 24) / 255;
    if (a == 0) return d;
    if (a >= 255 || da == 0) return (a << 24) | (c & 0xFFFFFF);
    if (da == 255) {
        uint32_t rb = (c & 0xFF00FF) * a + (d & 0xFF00FF) * (255 - a);
        uint32_t gg = (c & 0xFF00) * a + (d & 0xFF00) * (255 - a);
        rb = ((rb + 0x800080 + ((rb >> 8) & 0xFF00FF)) >> 8) & 0xFF00FF;
        gg = ((gg + 0x8000 + ((gg >> 8) & 0xFF00)) >> 8) & 0xFF00;
        return 0xFF000000u | rb | gg;
    }
    na = a + da * (255 - a) / 255;
    r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * da * (255 - a) / 255) / na;
    g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * da * (255 - a) / 255) / na;
    b = ((c & 255) * a + (d & 255) * da * (255 - a) / 255) / na;
    if (r > 255) r = 255;               /* rounding can go one over */
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (na << 24) | (r << 16) | (g << 8) | b;
}
/* a picture (pw x ph pixels) smoothly into a rectangle in points; cover = 1: fill it, cut off the rest */
void c_image_scaled(CWindow *win, int x, int y, int w, int h, const uint32_t *px, int pw, int ph, int cover);
void c_downscale(const uint32_t *src, int sw, int sh, int stride, uint32_t *dst, int dw, int dh);   /* average */
void c_thick_line(CWindow *win, float x0, float y0, float x1, float y1, float width, CColor color, int arrow);  /* points */

/* UTF-8: read the next character / append one */
int c_utf8_decode(const char **s);
int c_char_lower(int c);                /* a letter (Unicode) as a small one: Latin, Greek, Cyrillic; anything else stays */
const char *c_text_find(const char *text, const char *what);   /* where what is in text, big and small letters alike; 0 = not there */
int c_utf8_encode(char *dst, int ch);   /* returns bytes written */
/* UTF-8 cursor steps in a text of n bytes (n < 0: up to its 0): where the next / previous
   character starts (byte positions), and how many characters there are */
int c_utf8_next(const char *s, int n, int i);
int c_utf8_prev(const char *s, int i);
int c_utf8_count(const char *s, int n);

#ifdef __cplusplus
}
#endif
