/* Text editor for Colibri OS.
   Start with a file: texteditor /documents/note.txt (argv[1]).
   The text itself -- cursor, undo, colours, the file's encoding -- is the SDK's
   text area (c_textview with C_TEXT_EDIT); here are the window and the files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <colibri.h>

#define STATUS 28
#define MOST (32u << 20)

static CWindow win;
static CUi ui;
static CTextView *text;
static char path[256];
static const char *only_read = "";      /* why the file cannot be changed here, "" = it can */
static char message[128];
static uint64_t message_until;
static CFindBar finder;

/* What waits: a question first (unsaved changes, the password), then this */
enum { NOTHING, NEW, OPEN, LOAD, CLOSE };
static int next;
static char next_path[256];
static int asking, sudo_for_save;
static int want_open, want_save_as, again;     /* the system's windows open after drawing */

static void show_message(const char *t) {
    snprintf(message, sizeof(message), "%s", t);
    message_until = c_millis() + 2500;
}

/* a button as wide as its word in the language now (c_button writes it bold), at least min */
static int button_w(const char *label, int min) {
    int w = c_text_width(c_tr(label), C_FONT_BOLD) + 28;
    return w > min ? w : min;
}

static void update_title(void) { c_window_document(&win, path, 0, c_textview_modified(text)); }

static void fresh(void) {
    c_textview_free(text);
    text = c_textview_new(C_TEXT_NUMBERS | C_TEXT_EDIT);
    if (!text) exit(1);
    c_textview_text(text, "", 0, 0);
    only_read = "";
    path[0] = 0;
}

static void load(const char *p) {
    const char *why;
    CTextView *t = c_textview_new(C_TEXT_NUMBERS | C_TEXT_EDIT);
    if (!t) return;
    if (c_textview_load(t, p, MOST, &why) < 0) { c_textview_free(t); show_message(why); return; }
    c_textview_free(text);
    text = t;
    only_read = why;
    snprintf(path, sizeof(path), "%s", p);
}

static void go_on(void) {               /* what waited for the question */
    int n = next;
    next = NOTHING;
    if (n == CLOSE) exit(0);
    if (n == NEW) fresh();
    if (n == OPEN) want_open = 1;
    if (n == LOAD) load(next_path);
}
static void ask_first(int what) {
    next = what;
    if (c_textview_modified(text)) asking = 1; else go_on();
}

static void save(void) {                /* to path */
    if (!path[0]) { want_save_as = 1; return; }
    if (c_is_system_path(path) && c_sudo(0, 0) != 0) { sudo_for_save = 1; return; }
    if (c_textview_save(text, path) < 0) { show_message(c_tr("Could not save (the old file is unchanged)")); next = NOTHING; return; }
    show_message(c_tr("Saved"));
    if (next) go_on();
}


static void draw(void) {
    int bottom = STATUS + (finder.on ? C_FINDBAR_H : 0), line, column, n, at;
    char t[300];
    int w_new = button_w("New", 64), w_open = button_w("Open", 76), w_save = button_w("Save", 88), bx = 12;
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    c_toolbar(&win, 0, 0);
    if (c_button(&win, &ui, bx, (C_TOOLBAR_H - C_BUTTON_H) / 2, w_new, C_BUTTON_H, "New", 0)) ask_first(NEW);
    bx += w_new + 8;
    if (c_button(&win, &ui, bx, (C_TOOLBAR_H - C_BUTTON_H) / 2, w_open, C_BUTTON_H, "Open", 0)) ask_first(OPEN);
    bx += w_open + 8;
    if (c_button(&win, &ui, bx, (C_TOOLBAR_H - C_BUTTON_H) / 2, w_save, C_BUTTON_H, "Save", 1) && !only_read[0]) save();
    bx += w_save + 14;
    snprintf(t, sizeof(t), "%s", path[0] ? path : c_tr("Untitled"));
    c_clip(&win, bx, 0, win.w - bx - 16, C_TOOLBAR_H);
    c_text_right(&win, win.w - 16, 17, t, C_FONT_NORMAL, c_theme.text_dim);
    c_clip(&win, 0, 0, 0, 0);

    c_textview_draw(text, &win, &ui, 0, C_TOOLBAR_H, win.w, win.h - C_TOOLBAR_H - bottom);

    c_textview_found(text, &n, &at);
    if ((n = c_find_bar(&win, &ui, &finder, 0, win.h - STATUS - C_FINDBAR_H, win.w, n, at))) {
        c_textview_find_bar(text, &finder, n);
        again = 1;                                      /* (to show what was found) */
    }

    /* Status bar */
    if (c_millis() < message_until) c_text(&win, 14, win.h - STATUS + 6, message, C_FONT_NORMAL, c_theme.accent);
    else {
        if (only_read[0]) snprintf(t, sizeof(t), "%s", only_read);
        else { int n = c_textview_count(text); snprintf(t, sizeof(t), c_tr(n == 1 ? "%d line" : "%d lines"), n); }
        c_text(&win, 14, win.h - STATUS + 6, t, C_FONT_NORMAL, c_theme.text_dim);
    }
    c_textview_cursor(text, &line, &column);
    snprintf(t, sizeof(t), c_tr("Line %d, Column %d"), line, column);
    c_text_right(&win, win.w - 14, win.h - STATUS + 6, t, C_FONT_NORMAL, c_theme.text_dim);

    if (sudo_for_save) {
        int a = c_ask_sudo(&win, &ui, "Save in a system folder?", "This file is part of Colibri.");
        if (a) sudo_for_save = 0;
        if (a == 1) save();
        if (a == 3) next = NOTHING;
    } else if (asking) {
        int a = c_ask_save(&win, &ui, 0);
        if (a) asking = 0;
        if (a == 1) save();
        if (a == 2) go_on();
        if (a == 3) next = NOTHING;
    }
}

static void order(int id) {             /* from the menu bar or with Ctrl: 'n', 'o' ... ('S' = save as) */
    switch (id) {
    case 'n': ask_first(NEW); break;
    case 'o': ask_first(OPEN); break;
    case 's': if (!only_read[0]) save(); break;
    case 'S': if (!only_read[0]) want_save_as = 1; break;        /* (else it may be only a part of the file) */
    case 'f': c_find_bar_open(&finder, &ui); break;
    default: c_textview_command(text, id);
    }
}

static const CMenuItem menu_items[] = {
    {"File", "New", "Ctrl+N", 'n'}, {"File", "Open...", "Ctrl+O", 'o'}, {"File", "-", "", 0},
    {"File", "Save", "Ctrl+S", 's'}, {"File", "Save As...", "Ctrl+Shift+S", 'S'},
    {"Edit", "Undo", "Ctrl+Z", 'z'}, {"Edit", "Redo", "Ctrl+Y", 'y'}, {"Edit", "-", "", 0},
    {"Edit", "Cut", "Ctrl+X", 'x'}, {"Edit", "Copy", "Ctrl+C", 'c'}, {"Edit", "Paste", "Ctrl+V", 'v'},
    {"Edit", "-", "", 0}, {"Edit", "Select All", "Ctrl+A", 'a'}, {"Edit", "Find", "Ctrl+F", 'f'},
};

static void event(CEvent *e) {
    int busy = asking || sudo_for_save;
    switch (e->type) {
    case EV_CLOSE: ask_first(CLOSE); break;
    case EV_RESIZE: c_window_resize(&win, e->x, e->y); break;
    case EV_MENU: if (!busy) order(e->x); break;
    case EV_DROP: {                                             /* a file let go here: open it (not while asking: */
        char p[sizeof(next_path)];                              /*  the file the question is about stays the one) */
        if (c_drop_file(e, p, sizeof(p)) && !busy) { snprintf(next_path, sizeof(next_path), "%s", p); ask_first(LOAD); }
        break;
    }
    case EV_KEY:
        if (busy) break;
        if (e->mods & MOD_CTRL) {
            int k = e->key < 128 ? tolower(e->key) : e->key;
            if (k == 'n' || k == 'o' || k == 's' || k == 'f') { order(k == 's' && (e->mods & MOD_SHIFT) ? 'S' : k); e->key = 0; return; }
        }
        if (e->key == K_F3) { c_textview_find_bar(text, &finder, c_find_step(&finder, e->mods & MOD_SHIFT ? -1 : 1)); e->key = 0; }
        else if (!ui.focus && c_textview_event(text, e)) e->key = 0;
        break;
    case EV_MOUSE_DOWN: case EV_MOUSE_MOVE: case EV_MOUSE_UP: case EV_WHEEL:
        if (!busy) c_textview_event(text, e);
        break;
    }
    c_ui_event(&ui, e);
}

int main(int argc, char **argv) {
    CEvent e;
    if (c_window_open(&win, 720, 520, "Text Editor", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 460, 260);
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    fresh();
    if (argc > 1 && argv[1][0]) {
        load(argv[1]);
        if (!path[0] && !c_file_type(argv[1])) { snprintf(path, sizeof(path), "%s", argv[1]); c_textview_named(text, path); }   /* a new file with this name */
    }
    for (;;) {
        int clicked = ui.clicked;
        update_title();
        draw();
        c_ui_end(&ui);
        if (clicked || again) { again = 0; update_title(); draw(); }    /* show at once what the click did */
        c_present_changes(&win);
        if (want_open || want_save_as) {                /* the system's Open / Save window */
            char p[256];
            int open_ = want_open;
            want_open = want_save_as = 0;
            if (open_) { if (c_open_dialog(&win, "Open", 0, p, sizeof(p))) load(p); }
            else if (c_save_dialog(&win, "Save", path[0] ? path : c_tr("Untitled.txt"), p, sizeof(p))) {
                snprintf(path, sizeof(path), "%s", p);
                c_textview_named(text, path);
                save();
            } else next = NOTHING;
            continue;
        }
        if (c_event(&e, 530)) { event(&e); while (!ui.clicked && !ui.key && c_event(&e, 0)) event(&e); }
    }
}
