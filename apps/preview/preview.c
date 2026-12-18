/* Preview -- shows almost every file, without the program it belongs to.

   This is only the window: the toolbar, going through the files of a folder,
   search, "Open with" and what is known about the file. What is inside the
   file is shown by c_view (SDK), which has a viewer program for each kind of
   file. A new kind of file needs nothing here: docs/PREVIEW.md.
   Text and code can be changed: they are shown by the SDK's text area
   (c_textview with C_TEXT_EDIT), like in the Text Editor. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <colibri.h>

#define INFO_W 260

static CWindow win;
static CUi ui;
static CView *view;                     /* the file is shown by a viewer ... */
static CTextView *edit;                 /* ... or lies here, to be changed. One of the two */
static CViewInfo edit_info;
static const CFileType *type;           /* what the file is, 0 = it cannot be read */
static int editable;                    /* view: there is text in it that one could change ("Edit") */
static int locked;                      /* edit: a file of the system, until "Unlock" */
static char path[512];                  /* the file shown, "" = none */
static char folder[512];
static char (*files)[256];              /* all files of its folder, sorted */
static int count, at;
static int info_on;                     /* the panel on the right */
static CMenu menu;                      /* "Open with" */
static int want_open, want_close;       /* after drawing */
static CFindBar finder;
static char unpack_note[200], unpack_for[512];  /* why an archive that was opened could not be unpacked (the strip says it) */
static int unpack_first(const char *path);
#define SUDO_TITLE "Change a file of the system?"
#define MOST_EDIT (32u << 20)

/* What waits until a question is answered (unsaved changes, the password) */
enum { NOTHING, GO_FILE, GO_OPEN, GO_CLOSE };
static int next;
static char next_path[800], next_viewer[16];
static int asking;                      /* save the changes? */
static int choosing;                    /* the card "Open with" is open */
static int sudo_for;                    /* 1 = to unlock, 2 = to save */

static const CViewInfo *info(void) { return edit ? &edit_info : c_view_info(view); }
#define SHOWN (view || edit)
#define ALLOWED(what) (SHOWN && (info()->can & (what)))
static void act(int what, int number, const char *text) {       /* C_VIEW_..., to whoever shows the file */
    if (edit) c_textview_do(edit, what, number, text);
    else if (view) c_view_do(view, what, number, text);
}

/* --- The files of the folder --------------------------------------------------- */
static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

static void read_folder(void) {
    DIR *d;
    struct dirent *e;
    int cap = 0;
    c_path_folder(path, folder, sizeof(folder));
    count = at = 0;
    if (!(d = opendir(folder))) return;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || e->d_type == DT_DIR || c_is_app_file(e->d_name) || c_ends_with(e->d_name, C_SHORTCUT)) continue;
        if (count == cap) {
            char (*p)[256] = realloc(files, (size_t)(cap = cap * 2 + 64) * 256);
            if (!p) break;
            files = p;
        }
        snprintf(files[count++], 256, "%s", e->d_name);
    }
    closedir(d);
    if (count) qsort(files, (size_t)count, 256, by_name);
    for (int i = 0; i < count; i++) if (!strcmp(files[i], c_path_name(path))) at = i;
}

static int text_inside(const char *p) {
    char d[4096];
    FILE *f = fopen(p, "r");
    size_t n = f ? fread(d, 1, sizeof(d), f) : 0;
    if (f) fclose(f);
    return n && c_is_text(d, n);
}

static int start_edit(void) {           /* 1 = the file is in the editor now */
    const CFileType *t = type;
    CTextView *e;
    if (!t || !(e = c_textview_new(C_TEXT_EDIT | (t->group == C_TYPE_TEXT || t->group == C_TYPE_MARKDOWN ? C_TEXT_WRAP : C_TEXT_NUMBERS)))) return 0;
    if (c_textview_load(e, path, MOST_EDIT, 0) != 0) { c_textview_free(e); return 0; }     /* the viewer says why */
    edit = e;
    locked = c_is_system_path(path) && c_sudo(0, 0) != 0;
    memset(&edit_info, 0, sizeof(edit_info));
    edit_info.state = C_VIEW_READY;
    edit_info.can = C_VIEW_CAN_ZOOM | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY | C_VIEW_CAN_ARROWS;
    c_textview_facts(edit, t->name, &edit_info);
    return 1;
}

/* viewer: 0 = what fits (text and code: the editor), "edit" = the editor, else a viewer's name */
static void show(const char *p, const char *viewer) {
    const CFileType *t;
    if (p != path) snprintf(path, sizeof(path), "%s", p);
    c_view_close(view);
    c_textview_free(edit);
    view = 0;
    edit = 0;
    c_find_bar_close(&finder, &ui);
    finder.text[0] = 0;
    t = type = c_file_type(path);
    if (t && (viewer ? !strcmp(viewer, "edit") : t->group == C_TYPE_TEXT || t->group == C_TYPE_CODE) && start_edit()) return;
    view = c_view_open(path, viewer && strcmp(viewer, "edit") ? viewer : 0);
    if (!view) c_notify("There is not enough memory for this file");
    editable = t && t->group != C_TYPE_TEXT && t->group != C_TYPE_CODE && t->group != C_TYPE_MODEL && t->group != C_TYPE_COLIBRI && text_inside(path);     /* (models: only to look at; PageBird ... files: in their own app) */
}

static void title(void) { c_window_document(&win, path, "Preview", edit && c_textview_modified(edit)); }

static void go_on(void) {               /* what waited */
    int n = next;
    next = NOTHING;
    if (n == GO_OPEN) want_open = 1;
    if (n == GO_CLOSE) want_close = 1;
    if (n == GO_FILE) { show(next_path, next_viewer[0] ? next_viewer : 0); read_folder(); }
}
static void leave(int where, const char *p, const char *viewer) {       /* ask first when something is not saved */
    next = where;
    if (p) snprintf(next_path, sizeof(next_path), "%s", p);
    snprintf(next_viewer, sizeof(next_viewer), "%s", viewer ? viewer : "");
    if (edit && c_textview_modified(edit)) asking = 1; else go_on();
}

static void save(void) {
    if (!edit || locked) return;
    if (c_is_system_path(path) && c_sudo(0, 0) != 0) { sudo_for = 2; return; }
    if (c_textview_save(edit, path) < 0) { c_notify("Could not save (the old file is unchanged)"); next = NOTHING; return; }
    c_textview_facts(edit, type->name, &edit_info);
    if (next) go_on();
}

static void turn_over(int by) {         /* the file before or after this one */
    char p[800];
    if (count < 2) return;
    by = (at + by + count) % count;
    snprintf(p, sizeof(p), "%s/%s", strcmp(folder, "/") ? folder : "", files[by]);
    leave(GO_FILE, p, 0);
}

static void find(int what) {             /* what the search strip said (c_find_bar, c_find_step) */
    if (!what) return;
    if (what == C_FINDBAR_DONE) act(C_VIEW_FIND, 0, "");                  /* nothing is lit up any more */
    else if (what == C_FINDBAR_NEW || !info()->found) act(C_VIEW_FIND, 0, finder.text);     /* (or the text changed meanwhile) */
    else act(C_VIEW_FIND_NEXT, what == C_FINDBAR_BEFORE ? -1 : 1, 0);
}
static void find_close(void) { c_find_bar_close(&finder, &ui); find(C_FINDBAR_DONE); }

/* --- Open with ------------------------------------------------------------------- */
static void open_with(void) {
    char apps[8][64], title[8][64];
    const char *items[14];
    int n = c_apps_for_file(path, apps, 8), k = 0, kinds = 0, c;
    for (int i = 0; i < n; i++)
        if (strcmp(apps[i], "preview")) {
            if (i != kinds) snprintf(apps[kinds], 64, "%s", apps[i]);
            kinds++;
        }
    for (; k < kinds; k++) { c_app_title(apps[k], title[k], 64); items[k] = title[k]; }
    items[k++] = "Choose the Usual App ...";
    items[k++] = "-";
    items[k++] = "Show as Text";
    items[k++] = "Show the Bytes";
    items[k++] = "Show in Files";
    c = c_menu(&win, &ui, &menu, items, k);
    if (c < 0) return;
    if (c < kinds) { if (c_spawn_app(apps[c], path) < 0) c_notify("The app could not be started"); }
    else if (c == kinds) choosing = 1;
    else if (c == k - 3) leave(GO_FILE, path, "text");
    else if (c == k - 2) leave(GO_FILE, path, "bytes");
    else if (c == k - 1) c_spawn_app("files", folder);
}

/* --- Drawing ----------------------------------------------------------------------- */
static void draw_info(int x) {
    const CViewInfo *v = info();
    const char *p = v->facts;
    char t[300];
    int y = C_TOOLBAR_H + 18;
    c_fill(&win, x, C_TOOLBAR_H, INFO_W, win.h - C_TOOLBAR_H, c_sidebar_color());
    c_fill(&win, x, C_TOOLBAR_H, 1, win.h - C_TOOLBAR_H, c_theme.line);
    c_clip(&win, x, C_TOOLBAR_H, INFO_W, win.h - C_TOOLBAR_H);
    c_draw_file_icon(&win, x + (INFO_W - 64) / 2, y, 64, path);
    y += 80;
    y += c_text_wrap(&win, x + 16, y, INFO_W - 32, c_path_name(path), C_FONT_BOLD, c_theme.text) + 4;
    y += c_text_wrap(&win, x + 16, y, INFO_W - 32, v->kind, C_FONT_NORMAL, c_theme.text_dim) + 10;
    while (*p) {                                        /* name<TAB>value */
        int l = (int)strcspn(p, "\n"), tab = (int)strcspn(p, "\t\n");
        snprintf(t, sizeof(t), "%.*s", tab, p);
        c_text(&win, x + 16, y, t, C_FONT_NORMAL, c_theme.text_dim);
        snprintf(t, sizeof(t), "%.*s", l > tab ? l - tab - 1 : 0, p + tab + (l > tab));
        y += 19;
        y += c_text_wrap(&win, x + 16, y, INFO_W - 32, t, C_FONT_NORMAL, c_theme.text) + 8;
        p += l;
        if (*p) p++;
    }
    c_text(&win, x + 16, y, "Folder", C_FONT_NORMAL, c_theme.text_dim);
    c_text_wrap(&win, x + 16, y + 19, INFO_W - 32, folder, C_FONT_NORMAL, c_theme.text);
    c_clip(&win, 0, 0, 0, 0);
}

static void draw_empty(void) {
    const char *a = "Preview shows almost every file", *b = "Open one here, double click it in Files, or drop it on this window.";
    int y = win.h / 2 - 70;
    c_text(&win, (win.w - c_text_width(a, C_FONT_LARGE)) / 2, y, a, C_FONT_LARGE, c_theme.text);
    c_text(&win, (win.w - c_text_width(b, C_FONT_NORMAL)) / 2, y + 40, b, C_FONT_NORMAL, c_theme.text_dim);
    if (c_button(&win, &ui, win.w / 2 - 70, y + 80, 140, 34, "Open ...", 1)) want_open = 1;
}

static void draw(void) {
    const CViewInfo *v = SHOWN ? info() : 0;
    int right = win.w, left = 12, side = info_on && SHOWN ? INFO_W : 0, bottom = 0;
    char t[200];
    c_menu_hide_input(&ui, &menu);
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    c_toolbar(&win, 0, 0);
    if (!SHOWN) { draw_empty(); return; }
    if (edit) {
        edit_info.zoom = c_textview_font_size(edit) * 100 / 14;
        c_textview_found(edit, &edit_info.found, &edit_info.found_at);
    }
    if (count > 1) {
        if (c_button(&win, &ui, left, (C_TOOLBAR_H - C_BUTTON_H) / 2, 34, C_BUTTON_H, "\xE2\x80\xB9", 0)) { turn_over(-1); return; }
        if (c_button(&win, &ui, left + 38, (C_TOOLBAR_H - C_BUTTON_H) / 2, 34, C_BUTTON_H, "\xE2\x80\xBA", 0)) { turn_over(1); return; }
        left += 84;
    }
    if (edit && locked) { if (c_toolbar_button(&win, &ui, &right, 66, "Unlock", 0)) sudo_for = 1; }
    else if (edit) { if (c_toolbar_button(&win, &ui, &right, 54, "Save", c_textview_modified(edit))) save(); }
    else if (view && v->state != C_VIEW_LOADING && editable && c_toolbar_button(&win, &ui, &right, 46, "Edit", 0)) { leave(GO_FILE, path, "edit"); return; }
    if (view && type && type->group == C_TYPE_ARCHIVE && c_toolbar_button(&win, &ui, &right, 76, "Unpack", 0)) { unpack_first(path); ui.clicked = 0; }
    if (c_toolbar_button(&win, &ui, &right, 92, "Open with", 0)) { c_menu_open(&menu, &ui); menu.x = right; menu.y = C_TOOLBAR_H - 6; }
    if (c_toolbar_button(&win, &ui, &right, 50, "Info", info_on)) { info_on = !info_on; c_pref_set_int("info", C_PREF_BOOL, info_on); }
    if (v->can & C_VIEW_CAN_TURN && win.w > 620 && c_toolbar_button(&win, &ui, &right, 52, "Turn", 0)) act(C_VIEW_TURN, 0, 0);
    if (v->can & C_VIEW_CAN_FIND && c_toolbar_button(&win, &ui, &right, 50, "Find", finder.on)) { if (finder.on) find_close(); else c_find_bar_open(&finder, &ui); ui.clicked = 0; }
    if (v->can & C_VIEW_CAN_ZOOM && win.w > 560) {
        if (c_toolbar_button(&win, &ui, &right, 32, "+", 0)) act(C_VIEW_ZOOM_IN, 0, 0);
        right -= 50;
        if (v->zoom) {
            snprintf(t, sizeof(t), "%d %%", v->zoom);
            c_text(&win, right + (50 - c_text_width(t, C_FONT_NORMAL)) / 2 + 1, (C_TOOLBAR_H - c_font_height(C_FONT_NORMAL)) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
            if (ui.clicked && c_ui_hover(&ui, right, 0, 50, C_TOOLBAR_H)) act(C_VIEW_ZOOM_FIT, 0, 0);
        }
        if (c_toolbar_button(&win, &ui, &right, 32, "\xE2\x88\x92", 0)) act(C_VIEW_ZOOM_OUT, 0, 0);
    }
    if (v->pages > 1) {
        snprintf(t, sizeof(t), "%d / %d", v->page, v->pages);
        right -= c_text_width(t, C_FONT_NORMAL) + 12;
        c_text(&win, right, (C_TOOLBAR_H - c_font_height(C_FONT_NORMAL)) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
    }
    c_clip(&win, left, 0, right - left - 8, C_TOOLBAR_H);
    c_text(&win, left, 8, c_path_name(path), C_FONT_BOLD, c_theme.text);
    if (edit && !locked) {
        int line, column;
        c_textview_cursor(edit, &line, &column);
        snprintf(t, sizeof(t), "%s \xC2\xB7 Line %d, Column %d", type->name, line, column);
    } else snprintf(t, sizeof(t), "%s", v->kind);
    c_text(&win, left, 27, t, C_FONT_NORMAL, c_theme.text_dim);
    c_clip(&win, 0, 0, 0, 0);

    if (finder.on) {                                    /* the search strip */
        bottom = C_FINDBAR_H;
        find(c_find_bar(&win, &ui, &finder, 0, win.h - C_FINDBAR_H, win.w - side, v->found, v->found_at));
    } else if (v->state == C_VIEW_READY && (v->why[0] || (unpack_note[0] && !strcmp(unpack_for, path)))) {  /* something about it could not be shown */
        bottom = 30;
        c_text(&win, 12, win.h - 24, unpack_note[0] && !strcmp(unpack_for, path) ? unpack_note : v->why, C_FONT_NORMAL, c_theme.text_dim);
    }
    if (edit) c_textview_draw(edit, &win, &ui, 0, C_TOOLBAR_H, win.w - side, win.h - C_TOOLBAR_H - bottom);
    else c_view_draw(view, &win, 0, C_TOOLBAR_H, win.w - side, win.h - C_TOOLBAR_H - bottom);
    if (side) draw_info(win.w - side);
    if (v->state == C_VIEW_FAILED) {                    /* another way to look at it */
        int x = (win.w - side) / 2, y = win.h - bottom - 70;
        if (c_button(&win, &ui, x - 150, y, 140, 32, "Show the Bytes", 1)) { show(path, "bytes"); return; }
        if (c_button(&win, &ui, x + 10, y, 140, 32, "Show as Text", 0)) { show(path, "text"); return; }
    }
    if (menu.open) open_with();
    if (sudo_for) {
        int a = c_ask_sudo(&win, &ui, SUDO_TITLE, "It is part of Colibri. A mistake in it can break something."), what = sudo_for;
        if (a) sudo_for = 0;
        if (a == 1 && what == 1) locked = 0;
        if (a == 1 && what == 2) save();
        if (a == 3) next = NOTHING;
    } else if (choosing) {
        if (c_ask_open_with(&win, &ui, path)) choosing = 0;
    } else if (asking) {
        int a = c_ask_save(&win, &ui, 0);
        if (a) asking = 0;
        if (a == 1) save();
        if (a == 2) { if (next == GO_OPEN) show(path, 0); else { c_textview_free(edit); edit = 0; } go_on(); }
        if (a == 3) next = NOTHING;
    }
}

/* --- Keys and menus -------------------------------------------------------------------- */
enum { M_OPEN = 1, M_FILES, M_CLOSE, M_SAVE, M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_ALL, M_FIND, M_NEXT, M_BEFORE, M_IN, M_OUT, M_FIT, M_REAL, M_TURN, M_INFO, M_FILE_NEXT, M_FILE_BEFORE };
static const CMenuItem menu_items[] = {
    {"File", "Open...", "Ctrl+O", M_OPEN}, {"File", "Save", "Ctrl+S", M_SAVE}, {"File", "Show in Files", "", M_FILES}, {"File", "-", "", 0}, {"File", "Close", "Ctrl+W", M_CLOSE},
    {"Edit", "Undo", "Ctrl+Z", M_UNDO}, {"Edit", "Redo", "Ctrl+Y", M_REDO}, {"Edit", "-", "", 0},
    {"Edit", "Cut", "Ctrl+X", M_CUT}, {"Edit", "Copy", "Ctrl+C", M_COPY}, {"Edit", "Paste", "Ctrl+V", M_PASTE}, {"Edit", "Select All", "Ctrl+A", M_ALL}, {"Edit", "-", "", 0},
    {"Edit", "Find", "Ctrl+F", M_FIND}, {"Edit", "Find Next", "F3", M_NEXT}, {"Edit", "Find Previous", "Shift+F3", M_BEFORE},
    {"View", "Zoom In", "Ctrl++", M_IN}, {"View", "Zoom Out", "Ctrl+-", M_OUT}, {"View", "Fit", "Ctrl+0", M_FIT}, {"View", "Real Size", "Ctrl+1", M_REAL},
    {"View", "-", "", 0}, {"View", "Turn", "Ctrl+R", M_TURN}, {"View", "Info", "Ctrl+I", M_INFO},
    {"Go", "Next File", "Alt+Right", M_FILE_NEXT}, {"Go", "Previous File", "Alt+Left", M_FILE_BEFORE},
};

static void order(int id) {
    if (asking || sudo_for || choosing) return;
    if (id == M_OPEN) { leave(GO_OPEN, 0, 0); return; }
    if (id == M_CLOSE) { leave(GO_CLOSE, 0, 0); return; }
    if (!SHOWN) return;
    switch (id) {
    case M_FILES: c_spawn_app("files", folder); break;
    case M_SAVE: save(); break;
    case M_UNDO: if (edit && !locked) c_textview_command(edit, 'z'); break;
    case M_REDO: if (edit && !locked) c_textview_command(edit, 'y'); break;
    case M_CUT: if (edit && !locked) c_textview_command(edit, 'x'); break;
    case M_PASTE: if (edit && !locked) c_textview_command(edit, 'v'); break;
    case M_COPY: act(C_VIEW_COPY, 0, 0); break;
    case M_ALL: act(C_VIEW_SELECT_ALL, 0, 0); break;
    case M_FIND: if (ALLOWED(C_VIEW_CAN_FIND)) c_find_bar_open(&finder, &ui); break;
    case M_NEXT: find(c_find_step(&finder, 1)); break;
    case M_BEFORE: find(c_find_step(&finder, -1)); break;
    case M_IN: act(C_VIEW_ZOOM_IN, 0, 0); break;
    case M_OUT: act(C_VIEW_ZOOM_OUT, 0, 0); break;
    case M_FIT: act(C_VIEW_ZOOM_FIT, 0, 0); break;
    case M_REAL: act(C_VIEW_ZOOM_REAL, 0, 0); break;
    case M_TURN: if (ALLOWED(C_VIEW_CAN_TURN)) act(C_VIEW_TURN, 0, 0); break;
    case M_INFO: info_on = !info_on; c_pref_set_int("info", C_PREF_BOOL, info_on); break;
    case M_FILE_NEXT: turn_over(1); break;
    case M_FILE_BEFORE: turn_over(-1); break;
    }
}

static int key(const CEvent *e) {       /* 1 = it was for the window, not for the view */
    if (e->mods & MOD_CTRL) {
        static const struct { int key, id; } keys[] = {{'o', M_OPEN}, {'w', M_CLOSE}, {'f', M_FIND}, {'i', M_INFO}, {'r', M_TURN}, {'1', M_REAL}, {'s', M_SAVE},
                                                          {'+', M_IN}, {'=', M_IN}, {'-', M_OUT}, {'0', M_FIT}};
        for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) if ((e->key < 128 ? tolower(e->key) : e->key) == keys[i].key) { order(keys[i].id); return 1; }
        return 0;
    }
    if ((e->mods & MOD_ALT) && (e->key == K_LEFT || e->key == K_RIGHT)) { turn_over(e->key == K_LEFT ? -1 : 1); return 1; }
    if (e->key == K_F3) { order(e->mods & MOD_SHIFT ? M_BEFORE : M_NEXT); return 1; }
    if (ui.focus) {
        if (e->key == K_ESC) { find_close(); return 1; }
        return 0;
    }
    if ((e->key == K_LEFT || e->key == K_RIGHT) && !ALLOWED(C_VIEW_CAN_ARROWS)) { turn_over(e->key == K_LEFT ? -1 : 1); return 1; }
    return 0;
}

/* a key that would change the text (while it is locked: only moving, marking, copying) */
static int changes(const CEvent *e) {
    if (e->key >= K_LEFT && e->key <= K_DOWN) return 0;
    if (e->key == K_HOME || e->key == K_END || e->key == K_PAGE_UP || e->key == K_PAGE_DOWN) return 0;
    return !((e->mods & MOD_CTRL) && e->key < 128 && (tolower(e->key) == 'c' || tolower(e->key) == 'a'));
}

static void drop(const CEvent *e) {
    char text[C_DRAG_TEXT];
    int kind = 0;
    if (e->type != EV_DROP) return;
    if (c_drag_get(&kind, text, sizeof(text)) < 0 || kind != C_DRAG_FILES) { c_drag_accept(0); return; }
    c_drag_accept(0);                   /* the file stays where it is, it is only looked at */
    text[strcspn(text, "\n")] = 0;
    if (!asking && !sudo_for && !choosing) leave(GO_FILE, text, 0);
}

/* --- An archive that is opened: unpacked, like the Mac's Archive Utility --------------------------------- */
typedef struct { CWindow w; CUi ui; const char *name; int stop; } Unpacking;
static int unpack_step(void *ctx, uint64_t done, uint64_t all) {
    Unpacking *u = ctx;
    CEvent e;
    char t[300];
    int rx, ry, rw;
    while (c_event(&e, 0)) { if (e.type == EV_CLOSE) u->stop = 1; c_ui_event(&u->ui, &e); }
    c_fill(&u->w, 0, 0, u->w.w, u->w.h, c_theme.background);
    snprintf(t, sizeof(t), "Unpacking \xE2\x80\x9C%.80s\xE2\x80\x9D", u->name);
    if (c_ask_room(&u->w, &u->ui, t, 0, 0, 0, 24, &rx, &ry, &rw) == 3) u->stop = 1;
    c_round_rect(&u->w, rx, ry + 6, rw, 8, 4, c_theme.surface2);
    if (all) c_round_rect(&u->w, rx, ry + 6, (int)(rw * (double)done / (double)all) < 8 ? 8 : (int)(rw * (double)done / (double)all), 8, 4, c_theme.accent);
    c_ui_end(&u->ui);
    c_present(&u->w);
    return !u->stop;
}
static int unpack_first(const char *path) {        /* 1 = done: Files shows it, Preview is not needed */
    static Unpacking u;
    char made[600], why[200], folder[600];
    int r;
    memset(&u, 0, sizeof(u));
    u.name = c_path_name(path);
    if (c_window_open(&u.w, 440, 170, "Archive", WINDOW_TRANSPARENT) < 0) return 0;
    unpack_step(&u, 0, 0);
    r = c_unpack(path, made, sizeof(made), why, sizeof(why), unpack_step, &u);
    c_window_close(&u.w);
    if (r < 0) {                                    /* it could not: Preview shows what is in it, and why */
        if (!u.stop) { snprintf(unpack_note, sizeof(unpack_note), "%s", why); snprintf(unpack_for, sizeof(unpack_for), "%s", path); }
        return u.stop;
    }
    if (why[0]) c_notify(why);
    {
        struct stat st;
        c_path_folder(made, folder, sizeof(folder));
        c_spawn_app("files", stat(made, &st) == 0 && S_ISDIR(st.st_mode) ? made : folder);     /* the new folder (a single file: its folder) */
    }
    return 1;
}

int main(int argc, char **argv) {
    CEvent e;
    if (argc > 1 && argv[1][0]) {
        const CFileType *t = c_file_type(argv[1]);
        if (t && t->group == C_TYPE_ARCHIVE && unpack_first(argv[1])) return 0;
    }
    if (c_window_open(&win, 940, 590, "Preview", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 480, 320);
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    info_on = (int)c_pref_int("info", 0);
    if (argc > 1 && argv[1][0]) leave(GO_FILE, argv[1], 0);
    for (;;) {
        int got;
        if (view) c_view_run(view);
        title();
        got = ui.clicked;
        draw();
        c_ui_end(&ui);
        if (got) draw();                /* a button was pressed while drawing: show what it did */
        c_present_changes(&win);
        if (want_close) break;
        if (want_open) {
            char p[512];
            want_open = 0;
            if (c_open_dialog(&win, "Open", 0, p, sizeof(p))) leave(GO_FILE, p, 0);
            continue;
        }
        got = c_event(&e, view ? c_view_wait(view, ui.focus ? 530 : -1) : edit ? 530 : -1);        /* (the cursor blinks) */
        while (got) {                   /* all that has come, then one picture */
            int busy = asking || sudo_for || choosing || menu.open;
            if (e.type == EV_CLOSE) { if (!asking && !sudo_for && !choosing) leave(GO_CLOSE, 0, 0); }
            else if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            else if (e.type == EV_MENU) order(e.x);
            else if (e.type == EV_DRAG_OVER || e.type == EV_DROP) drop(&e);
            else if (e.type == EV_KEY && !busy && key(&e)) e.type = 0;
            else if (!busy && !(e.type == EV_KEY && ui.focus)) {
                if (view) c_view_event(view, &e);
                else if (edit && (!locked || e.type != EV_KEY || !changes(&e)) && c_textview_event(edit, &e) && e.type == EV_KEY) e.type = 0;
            }
            c_ui_event(&ui, &e);
            if (e.type == EV_MOUSE_UP || e.type == EV_MOUSE_DOWN || e.type == EV_KEY || want_close) break;    /* the buttons look once a frame */
            got = c_event(&e, 0);
        }
    }
    c_view_close(view);
    c_textview_free(edit);
    return 0;
}
