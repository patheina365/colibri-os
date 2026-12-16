/* My App -- a template for your own Colibri program.
   Copy this folder to apps/, rename it (folder, .c file, name.txt) and
   run "python3 build.py". It shows the usual Colibri building blocks:

     - a window that can be resized, but not too small (c_window_min_size)
     - the Colibri layout: sidebar, toolbar, groups of rows (like Settings)
     - menus in the bar at the top (c_menu_set, EV_MENU)
     - the system Open and Save windows (c_open_dialog, c_save_dialog), safe saving (c_save_file)
     - a setting that is remembered after a restart (c_pref_...)
     - a notification at the top right (c_notify)

   Every program works the same way:
     1. open a window
     2. loop: get an event -> give it to the controls -> draw everything -> present
     3. on EV_CLOSE: return 0 */
#include <stdio.h>
#include <string.h>
#include <colibri.h>

static CWindow win;
static CUi ui;
static int section;                     /* which sidebar item is chosen */
static char note[256];                  /* the text field */
static int big_text;                    /* a switch, remembered in the settings store */
static int want_open, want_save;        /* the dialogs open after drawing (see main) */

enum { S_NOTE, S_ABOUT, SECTIONS };
static const CSidebarItem sections[SECTIONS] = {
    {"Note", C_SYM_DOCUMENTS, C_RGB(10, 132, 255)},
    {"About", C_SYM_INFO, C_RGB(142, 146, 160)},
};

/* the menu bar at the top: menu, item, keys shown, number (arrives as EV_MENU) */
enum { M_OPEN = 1, M_SAVE, M_ABOUT };
static const CMenuItem menu_items[] = {
    {"File", "Open...", "Ctrl+O", M_OPEN},
    {"File", "Save...", "Ctrl+S", M_SAVE},
    {"Help", "About My App", "", M_ABOUT},
};

/* --- Files ------------------------------------------------------------------ */
static void load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { c_notify("Could not open the file."); return; }
    size_t n = fread(note, 1, sizeof(note) - 1, f);
    note[n] = 0;
    fclose(f);
}
static void save(const char *path) {      /* safely: a crash never loses the old file */
    if (c_save_file(path, note, strlen(note)) < 0) { c_notify("Could not save the file."); return; }
    c_notify("Saved.");
}

/* --- Drawing ------------------------------------------------------------------- */
static void draw_note(int x, int y, int w) {
    int rows = 2, sy = c_group(&win, x, y, w, "YOUR NOTE", rows);
    c_textfield(&win, &ui, 1, x + 16, sy + 7, w - 32, note, sizeof(note), "Type something ...");
    c_group_row(&win, x, sy + C_ROW_H, w, 1, "Big text", 0);
    if (c_switch(&win, &ui, x + w - 64, sy + C_ROW_H + (C_ROW_H - 28) / 2, &big_text))
        c_pref_set_int("big_text", C_PREF_BOOL, big_text);         /* stored as "myapp.big_text" */
    y = sy + rows * C_ROW_H + 24;
    c_text_wrap(&win, x, y, w, note[0] ? note : "(empty)", big_text ? C_FONT_LARGE : C_FONT_NORMAL, c_theme.text);
}

static void draw_about(int x, int y, int w) {
    int sy = c_group(&win, x, y, w, "THIS APP", 2);
    c_group_row(&win, x, sy, w, 0, "Name", "My App");
    c_group_row(&win, x, sy + C_ROW_H, w, 1, "Made with", "the Colibri SDK");
}

static void draw(void) {
    int clicked, y, right = win.w;
    int x = C_SIDEBAR_W + 24, w = win.w - C_SIDEBAR_W - 48;
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);       /* a new picture */
    clicked = c_sidebar(&win, &ui, 0, sections, SECTIONS, section);
    if (clicked >= 0) section = clicked;
    y = c_toolbar(&win, C_SIDEBAR_W, sections[section].label) + 20;
    if (c_toolbar_button(&win, &ui, &right, 80, "Save", 1)) want_save = 1;
    if (c_toolbar_button(&win, &ui, &right, 80, "Open", 0)) want_open = 1;
    if (section == S_NOTE) draw_note(x, y, w);
    else draw_about(x, y, w);
}

int main(int argc, char **argv) {
    CEvent e;
    if (c_window_open(&win, 720, 480, "My App", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 520, 320);                  /* never smaller than this */
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    big_text = (int)c_pref_int("big_text", 0);
    if (argc > 1 && argv[1][0]) load(argv[1]);          /* opened with a file (double click) */
    draw();
    c_present(&win);
    for (;;) {
        if (c_event(&e, 500)) {                         /* 500 ms: the text cursor blinks */
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            if (e.type == EV_MENU) {
                if (e.x == M_OPEN) want_open = 1;
                if (e.x == M_SAVE) want_save = 1;
                if (e.x == M_ABOUT) section = S_ABOUT;
            }
            if (e.type == EV_KEY && (e.mods & MOD_CTRL) && (e.key == 'o' || e.key == 's')) {
                if (e.key == 'o') want_open = 1; else want_save = 1;
            } else c_ui_event(&ui, &e);
        }
        draw();
        c_ui_end(&ui);
        c_present(&win);
        /* the dialogs wait until the user is done -- open them outside draw() */
        if (want_open || want_save) {
            char path[256];
            if (want_open && c_open_dialog(&win, "Open", "txt", path, sizeof(path))) load(path);
            if (want_save && c_save_dialog(&win, "Save", "Note.txt", path, sizeof(path))) save(path);
            want_open = want_save = 0;
            draw();
            c_present(&win);
        }
    }
}
