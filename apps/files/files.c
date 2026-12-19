/* Files -- browse, open, create, copy and delete folders and files.
   Double-click opens: folders, apps (folders containing a Name.app) and
   text files (in the text editor). Start with a folder: files /documents */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <colibri.h>

#define SIDEBAR_W C_SIDEBAR_W   /* shared layout sizes from the SDK */
#define TOOLBAR C_TOOLBAR_H
#define HEADER 30               /* column headers */
#define ROW 34
#define ICON 22

static CWindow win;
static CUi ui;

typedef struct {
    char name[256];
    int folder, program, shortcut;    /* program: an app's folder; shortcut: a file that starts an app (C_SHORTCUT) */
    long size;
    uint32_t *icon;             /* ICON x ICON, only for apps with an icon */
} Entry;

static Entry *list;
static int count, cap;
static char cwd[256] = "/documents";
static char back_list[16][256];
static int back_n;
static int selected = -1, scroll;
static int last_click = -1;
static unsigned long long last_click_time, next_read;

/* Dialog: 0 none, 1 new folder, 2 new text file, 3 delete?, 4 open with */
static int dialog;
static CMenu menu;                  /* right-click menu */
static int menu_on = -1;            /* -1 = on empty space, else the entry */
static char dialog_text[128];
static int look = -1;               /* quick look at this entry, after drawing */
static char with[300];              /* the card "Open with" is open for this file */

static const struct { const char *name, *path; } places[] = {
    {"Desktop", "/desktop"},
    {"Documents", "/documents"},
    {"Downloads", "/downloads"},
    {"Apps", "/apps"},
    {"System", "/system"},
    {"Whole PC", "/"},
};
static const CSidebarItem place_items[] = {
    {"Desktop", C_SYM_DESKTOP, C_RGB(10, 132, 255)},
    {"Documents", C_SYM_DOCUMENTS, C_RGB(52, 170, 220)},
    {"Downloads", C_SYM_DOWNLOADS, C_RGB(48, 176, 120)},
    {"Apps", C_SYM_APPS, C_RGB(255, 149, 0)},
    {"System", C_SYM_SYSTEM, C_RGB(142, 146, 160)},
    {"Whole PC", C_SYM_COMPUTER, C_RGB(88, 92, 104)},
};
#define PLACES (int)(sizeof(places) / sizeof(places[0]))

static void show_message(const char *t) { c_notify(t); }   /* top right, like on the Mac */

static void join(char *z, int max, const char *folder, const char *name) {
    if (!strcmp(folder, "/")) snprintf(z, max, "/%s", name);
    else snprintf(z, max, "%s/%s", folder, name);
}

/* what the "Kind" column says (in the language now) */
static const char *kind_of(const Entry *e) {
    if (e->program || c_is_app_file(e->name)) return c_tr("App");
    return c_tr(e->folder ? "Folder" : e->shortcut ? "Shortcut" : c_file_type_name(e->name)->name);
}

/* a button as wide as its word in the language now (c_button writes it bold), at least min */
static int button_w(const char *label, int min) {
    int w = c_text_width(c_tr(label), C_FONT_BOLD) + 28;
    return w > min ? w : min;
}

/* --- Load an app's icon at ICON x ICON (shared code in the SDK) ----------- */
static uint32_t *load_icon(const char *folder) { return c_load_app_icon(folder, ICON); }

/* --- Read a folder ------------------------------------------------------- */
static int compare(const void *a, const void *b) {
    const Entry *x = a, *y = b;
    if (x->folder != y->folder) return y->folder - x->folder;
    return strcasecmp(x->name, y->name);
}

static void read_folder(void) {
    DIR *d;
    struct dirent *e;
    char old[256] = "";
    if (selected >= 0 && selected < count) strcpy(old, list[selected].name);
    for (int i = 0; i < count; i++) free(list[i].icon);
    count = 0;
    d = opendir(cwd);
    if (!d) { show_message("Folder does not exist"); return; }
    while ((e = readdir(d))) {
        char p[300], app[64];
        struct stat s;
        Entry *n;
        if (e->d_name[0] == '.') continue;          /* hidden (e.g. the desktop's .layout), like on the Mac */
        if (count == cap) { cap = cap * 2 + 64; list = realloc(list, cap * sizeof(Entry)); }
        n = &list[count++];
        memset(n, 0, sizeof(*n));
        snprintf(n->name, sizeof(n->name), "%s", e->d_name);
        join(p, sizeof(p), cwd, e->d_name);
        n->folder = e->d_type == DT_DIR;
        if (stat(p, &s) == 0) { n->size = s.st_size; n->folder = S_ISDIR(s.st_mode); }
        if (n->folder && c_is_app_dir(p)) { n->program = 1; n->icon = load_icon(p); }
        else if (!n->folder && c_shortcut_app(p, app, sizeof(app))) {        /* an app's shortcut: the app's icon */
            snprintf(p, sizeof(p), "/apps/%s", app);
            n->shortcut = 1;
            n->icon = load_icon(p);
        }
    }
    closedir(d);
    qsort(list, count, sizeof(Entry), compare);
    selected = -1;
    for (int i = 0; i < count; i++) if (old[0] && !strcmp(list[i].name, old)) selected = i;
    next_read = c_millis() + 2000;
}

static void go_to(const char *p, int remember) {
    if (remember && strcmp(p, cwd)) {
        if (back_n == 16) { memmove(back_list[0], back_list[1], 15 * 256); back_n--; }
        strcpy(back_list[back_n++], cwd);
    }
    snprintf(cwd, sizeof(cwd), "%s", p);
    selected = -1;
    scroll = 0;
    read_folder();
    {
        char t[64];
        const char *n = strrchr(cwd, '/');
        snprintf(t, sizeof(t), "%s", n && n[1] ? n + 1 : "Whole PC");   /* (c_window_title translates it) */
        c_window_title(&win, t);
    }
}

static void go_up(void) {
    char p[256];
    char *s;
    if (!strcmp(cwd, "/")) return;
    strcpy(p, cwd);
    s = strrchr(p, '/');
    if (s == p) p[1] = 0; else *s = 0;
    go_to(p, 1);
}

static void open_entry(int i) {
    char p[300];
    if (i < 0 || i >= count) return;
    join(p, sizeof(p), cwd, list[i].name);
    if (list[i].program) {
        char q[320];
        if (!c_app_program(p, q, sizeof(q)) || c_spawn(q) < 0) show_message("Could not start the app");
    } else if (list[i].folder) {
        go_to(p, 1);
    } else if (c_open_path(p) < 0) {               /* the same rules as on the desktop */
        show_message("No app can open this kind of file yet");
    }
}

/* The space key: look at the file without opening a program (up and down go on to the next one) */
static void quick_look(int i) {
    const char **paths = malloc(sizeof(char *) * (size_t)(count + 1));
    int *which = malloc(sizeof(int) * (size_t)(count + 1)), n = 0, at = 0;
    if (paths && which && i >= 0 && i < count && !list[i].folder && !list[i].shortcut) {
        for (int k = 0; k < count; k++) {
            char p[512];
            if (list[k].folder || list[k].shortcut) continue;
            join(p, sizeof(p), cwd, list[k].name);
            if (k == i) at = n;
            which[n] = k;
            if (!(paths[n] = strdup(p))) break;
            n++;
        }
        c_quick_look(&win, paths, n, &at);
        if (at < n) selected = which[at];
        while (n) free((char *)paths[--n]);
    } else if (i >= 0 && i < count) open_entry(i);
    free(paths);
    free(which);
}

static int delete_recursive(const char *p) {
    struct stat s;
    if (stat(p, &s) < 0) return -1;
    if (S_ISDIR(s.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *e;
        char names[64][256];
        int n = 0;
        if (!d) return -1;
        /* collect the names first, then delete (otherwise reading gets out of step) */
        while ((e = readdir(d)) && n < 64) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            strcpy(names[n++], e->d_name);
        }
        closedir(d);
        for (int i = 0; i < n; i++) {
            char q[300];
            join(q, sizeof(q), p, names[i]);
            if (delete_recursive(q) < 0 && errno == EBUSY) return -1;   /* a program in it is open */
        }
        if (n == 64) delete_recursive(p);           /* more inside: go again */
        return rmdir(p);
    }
    return unlink(p);
}

/* --- Draw icons (shared drawings from the SDK) -------------------------- */
static void icon_folder(int x, int y, int s) { c_draw_folder_icon(&win, x, y, s); }
static void icon_file(int x, int y, int s, const char *name) { c_draw_file_icon(&win, x, y, s, name); }
static void icon_app(Entry *e, int x, int y, int s) {
    if (e->icon) c_image(&win, x, y, s, s, e->icon);
    else c_draw_app_letter_icon(&win, x, y, s, e->name);
}

/* --- Draw the window ----------------------------------------------------- */
static int list_h(void) { return win.h - TOOLBAR - HEADER; }

/* --- Dragging to and from other programs -----------------------------------
   A row pulled away is carried by the system (c_drag_start): to the desktop,
   onto a folder, an app from /apps into the dock. What is let go here moves
   into the folder row under the mouse, else into the folder shown. */
#define DRAG_ICON 40
static struct {
    int row;                    /* pressed on this row (-1: none) */
    int px, py;
    int target;                 /* a folder row lit up under something carried, else -1 */
} pull = {-1, 0, 0, -1};

static int row_at(int x, int y) {
    int i;
    if (x < SIDEBAR_W || y < TOOLBAR + HEADER || y >= win.h) return -1;
    i = (y - TOOLBAR - HEADER - 4 + scroll) / ROW;
    return i >= 0 && i < count ? i : -1;
}

static void pull_start(void) {
    Entry *e = &list[pull.row];
    char path[300];
    CWindow pic;
    join(path, sizeof(path), cwd, e->name);
    if (c_canvas(&pic, DRAG_ICON, DRAG_ICON) < 0) return;
    if (e->program || e->shortcut) {
        char app[64], dir[80];
        uint32_t *big;
        if (!e->shortcut || !c_shortcut_app(path, app, sizeof(app))) app[0] = 0;
        snprintf(dir, sizeof(dir), "/apps/%s", app);
        big = c_load_app_icon(e->shortcut ? dir : path, DRAG_ICON);
        if (big) c_image(&pic, 0, 0, DRAG_ICON, DRAG_ICON, big);
        else c_draw_app_letter_icon(&pic, 0, 0, DRAG_ICON, e->name);
        free(big);
    } else if (e->folder) c_draw_folder_icon(&pic, 0, 0, DRAG_ICON);
    else c_draw_file_icon(&pic, 4, 0, DRAG_ICON - 8, e->name);
    c_drag_start(C_DRAG_FILES, path, &pic);
    c_canvas_free(&pic);
}

static int drop_here(char *text, int row) {             /* 1 = something moved */
    char dest[300];
    int done = 0;
    if (row >= 0) join(dest, sizeof(dest), cwd, list[row].name); else snprintf(dest, sizeof(dest), "%s", cwd);
    for (char *line = text, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (c_move_into(line, dest) > 0) done = 1;
    }
    if (done) read_folder();
    return done;
}

/* 1 = the event was about dragging (not for the rest of the window) */
static int pull_event(const CEvent *e) {
    if (e->type == EV_MOUSE_DOWN) {
        pull.row = dialog || menu.open ? -1 : row_at(e->x, e->y);
        pull.px = e->x;
        pull.py = e->y;
        return 0;
    }
    if (e->type == EV_MOUSE_MOVE && pull.row >= 0 && (e->buttons & 1) && e->x != C_MOUSE_GONE &&
        (abs(e->x - pull.px) > C_DRAG_DISTANCE || abs(e->y - pull.py) > C_DRAG_DISTANCE)) {
        selected = pull.row;
        last_click = -1;
        pull_start();
        pull.row = -1;
        return 0;
    }
    if (e->type == EV_MOUSE_UP) pull.row = -1;
    if (e->type == EV_DRAG_OVER || e->type == EV_DROP) {
        char text[C_DRAG_TEXT];
        int kind = 0, r = -1;
        if (e->x != C_MOUSE_GONE && !dialog && c_drag_get(&kind, text, sizeof(text)) >= 0 && kind == C_DRAG_FILES) {
            r = row_at(e->x, e->y);
            if (r >= 0 && (!list[r].folder || list[r].program)) r = -1;
            if (r >= 0) {                                   /* not onto itself */
                char p[300];
                join(p, sizeof(p), cwd, list[r].name);
                if (!strcmp(p, text)) r = -1;
            }
            if (e->type == EV_DROP) { c_drag_accept(drop_here(text, r)); r = -1; }
        } else if (e->type == EV_DROP) c_drag_accept(0);
        pull.target = r;
        return 1;
    }
    if (e->type == EV_DRAG_END) {                           /* ours: maybe it went somewhere else */
        if (e->x) read_folder();
        return 0;
    }
    return 0;
}

/* --- Copy, paste, duplicate (the shared copying in the SDK: c_copy_files ...) --- */
static void select_name(const char *name) {
    for (int i = 0; i < count; i++) if (!strcmp(list[i].name, name)) selected = i;
}
static void copy_selected(void) {
    char p[300];
    if (selected < 0 || selected >= count) { show_message("Select something first"); return; }
    join(p, sizeof(p), cwd, list[selected].name);
    if (c_copy_files(p) == 0) show_message("Copied -- Paste puts a copy in another folder");
}
static void paste_here(void) {
    if (c_paste_files(cwd) > 0) read_folder();
}
static void duplicate_selected(void) {
    char p[300], made[600];
    if (selected < 0 || selected >= count) { show_message("Select something first"); return; }
    join(p, sizeof(p), cwd, list[selected].name);
    if (c_copy_into(p, cwd, made, sizeof(made)) > 0) { read_folder(); select_name(c_path_name(made)); }
}

/* Toolbar: back, up, folder name -- actions on the right */
static void draw_toolbar(int lx) {
    int i, right = win.w;
    c_toolbar(&win, lx, 0);
    if (c_button(&win, &ui, lx + 12, (TOOLBAR - C_BUTTON_H) / 2, 34, C_BUTTON_H, "←", 0) && !dialog && back_n) {
        back_n--;
        go_to(back_list[back_n], 0);
    }
    if (c_button(&win, &ui, lx + 50, (TOOLBAR - C_BUTTON_H) / 2, 34, C_BUTTON_H, "↑", 0) && !dialog) go_up();
    if (c_toolbar_button(&win, &ui, &right, button_w("Delete", 80), "Delete", 0) && !dialog) {
        if (selected >= 0) dialog = 3; else show_message("Select something first");
    }
    if (c_toolbar_button(&win, &ui, &right, button_w("+ Text", 88), "+ Text", 0) && !dialog) { dialog = 2; snprintf(dialog_text, sizeof(dialog_text), "%s", c_tr("Note.txt")); ui.focus = 1; ui.clicked = 0; }   /* (that click is not "outside the field") */
    if (c_toolbar_button(&win, &ui, &right, button_w("+ Folder", 96), "+ Folder", 0) && !dialog) { dialog = 1; snprintf(dialog_text, sizeof(dialog_text), "%s", c_tr("New Folder")); ui.focus = 1; ui.clicked = 0; }
    {
        const char *name = strrchr(cwd, '/');
        name = !strcmp(cwd, "/") ? c_tr("Whole PC") : name ? name + 1 : cwd;
        for (i = 0; i < PLACES; i++) if (!strcmp(cwd, places[i].path)) name = c_tr(places[i].name);
        c_clip(&win, lx + 96, 0, right - lx - 100, TOOLBAR);
        c_text(&win, lx + 96, (TOOLBAR - c_font_height(C_FONT_LARGE)) / 2, name, C_FONT_LARGE, c_theme.text);
        c_clip(&win, 0, 0, 0, 0);
    }
}

/* One row of the list: icon, name, kind and size */
static void draw_row(Entry *e, int i, int lx, int lw, int ry) {
    char t[300];
    CColor tc = i == selected ? C_RGB(255, 255, 255) : c_theme.text;
    CColor dc = i == selected ? C_RGBA(255, 255, 255, 210) : c_theme.text_dim;
    int sx = lx + 20, sy = ry + (ROW - 2 - ICON) / 2;
    if (e->program || e->shortcut) icon_app(e, sx, sy, ICON);
    else if (e->folder) icon_folder(sx, sy, ICON);
    else icon_file(sx, sy, ICON, e->name);
    c_clip(&win, lx, TOOLBAR + HEADER, (lw > 460 ? win.w - 240 : win.w - 110) - lx, list_h());
    c_shown_name(e->name, t, sizeof(t));
    c_text(&win, lx + 52, ry + 8, t, C_FONT_NORMAL, tc);
    c_clip(&win, lx, TOOLBAR + HEADER, lw, list_h());
    if (lw > 460) {                                 /* (a long kind stops before the size) */
        c_clip(&win, win.w - 230, TOOLBAR + HEADER, 122, list_h());
        c_text(&win, win.w - 230, ry + 8, kind_of(e), C_FONT_NORMAL, dc);
        c_clip(&win, lx, TOOLBAR + HEADER, lw, list_h());
    }
    if (e->folder) strcpy(t, "–"); else c_size_text(t, sizeof(t), (unsigned long long)e->size);
    c_text(&win, win.w - 100, ry + 8, t, C_FONT_NORMAL, dc);
}

/* Column headers and the list of files; 1 = an entry was opened (stop drawing) */
static int draw_list(int lx, int lw) {
    int i, y = TOOLBAR;
    c_fill(&win, lx, y + HEADER - 1, lw, 1, c_theme.line);
    c_text(&win, lx + 52, y + 6, c_tr("Name"), C_FONT_NORMAL, c_theme.text_dim);
    if (lw > 460) c_text(&win, win.w - 230, y + 6, c_tr("Kind"), C_FONT_NORMAL, c_theme.text_dim);
    c_text(&win, win.w - 100, y + 6, c_tr("Size"), C_FONT_NORMAL, c_theme.text_dim);

    {
        int max_scroll = count * ROW - list_h() + 8;
        if (scroll > max_scroll) scroll = max_scroll;
        if (scroll < 0) scroll = 0;
    }
    c_clip(&win, lx, TOOLBAR + HEADER, lw, list_h());
    for (i = 0; i < count; i++) {
        Entry *e = &list[i];
        int ry = TOOLBAR + HEADER + 4 + i * ROW - scroll;
        int hover;
        if (ry + ROW < TOOLBAR + HEADER || ry > win.h) continue;
        hover = c_ui_hover(&ui, lx + 8, ry, lw - 16, ROW - 2) && ui.my >= TOOLBAR + HEADER;
        if (i == selected || i == pull.target) c_round_rect(&win, lx + 8, ry, lw - 16, ROW - 2, 8, c_theme.accent);
        else if (hover && !dialog) c_round_rect(&win, lx + 8, ry, lw - 16, ROW - 2, 8, c_theme.surface);
        draw_row(e, i, lx, lw, ry);
        if (ui.right_clicked && hover && !dialog) {
            selected = menu_on = i;
            c_menu_open(&menu, &ui);
        }
        if (ui.clicked && hover && !dialog) {
            unsigned long long now = c_millis();
            if (last_click == i && now - last_click_time < C_DOUBLE_CLICK) { open_entry(i); last_click = -1; c_clip(&win, 0, 0, 0, 0); return 1; }
            selected = i;
            last_click = i;
            last_click_time = now;
        }
    }
    if (count == 0) {
        const char *empty = c_tr("This folder is empty");
        c_text(&win, lx + (lw - c_text_width(empty, C_FONT_NORMAL)) / 2, TOOLBAR + HEADER + 60, empty, C_FONT_NORMAL, c_theme.text_dim);
    }
    c_clip(&win, 0, 0, 0, 0);
    /* Click on empty space: clear the selection */
    if (ui.clicked && !dialog && c_ui_hover(&ui, lx, TOOLBAR + HEADER, lw, list_h()) &&
        (ui.my - TOOLBAR - HEADER - 4 + scroll) / ROW >= count) selected = -1;
    if (ui.right_clicked && !dialog && c_ui_hover(&ui, lx, TOOLBAR + HEADER, lw, list_h())) {
        selected = menu_on = -1;
        c_menu_open(&menu, &ui);
    }
    return 0;
}

/* The card "Delete ...?" (5: with the sudo password, c_ask_sudo) */
static void draw_delete_dialog(void) {
    char t[300], del_path[300];
    int sys, a, go = 0;
    join(del_path, sizeof(del_path), cwd, list[selected].name);
    sys = c_is_system_path(del_path);
    snprintf(t, sizeof(t), c_tr("Delete \xE2\x80\x9C%s\xE2\x80\x9D?"), list[selected].name);
    if (dialog == 3) {
        a = c_ask(&win, &ui, t, sys ? (!strncmp(del_path, "/apps/", 6) ? "This is a Colibri app -- are you really sure?"
                                                                     : "This is part of Colibri -- are you really sure?")
                                    : list[selected].folder ? "Deletes the folder and everything in it." : "This cannot be undone.", "Delete", 0);
        if (a == 3) dialog = 0;
        if (a == 1) { if (sys) dialog = 5; else go = 1; }
    } else {
        a = c_ask_sudo(&win, &ui, t, "Deleting it needs the sudo password.");
        if (a == 3) dialog = 0;
        if (a == 1) go = 2;
    }
    if (go) {
        if (delete_recursive(del_path) < 0) {
            if (go == 1 && (errno == EBUSY || errno == EPERM || errno == EACCES)) {   /* ask for the password */
                show_message(errno == EBUSY ? "It is open -- close it, or type the password to close and delete it" : "Not allowed -- the password is needed");
                dialog = 5;
            } else { show_message("Could not delete"); dialog = 0; }
        } else {
            show_message("Deleted");
            dialog = 0;
        }
        if (!dialog) { selected = -1; read_folder(); }
    }
}

/* The card that asks for the name of a new folder (1) or text file (2) */
static void draw_name_dialog(void) {
    int i, rx, ry, rw, a, ok;
    a = c_ask_room(&win, &ui, dialog == 1 ? "New Folder" : "New Text File", 0, "Create", 0, 44, &rx, &ry, &rw);
    ok = c_textfield(&win, &ui, 1, rx, ry, rw, dialog_text, sizeof(dialog_text), "Name") || a == 1;
    if (a == 3) dialog = 0;
    else if (ok && dialog_text[0]) {
        char p[300];
        join(p, sizeof(p), cwd, dialog_text);
        if (strchr(dialog_text, '/')) show_message("No / in the name, please");
        else if (dialog == 1) {
            if (mkdir(p, 0755) < 0) show_message("Already exists or not allowed here");
            dialog = 0;
        } else {
            struct stat s;
            FILE *d;
            if (stat(p, &s) == 0) show_message("Already exists");
            else if ((d = fopen(p, "w"))) { fclose(d); c_open_path(p); }
            else show_message("Not allowed here");
            dialog = 0;
        }
        read_folder();
        for (i = 0; i < count; i++) if (!strcmp(list[i].name, dialog_text)) selected = i;
    }
}

/* Right-click menu: on an entry or on empty space */
static void draw_menu(void) {
    if (menu_on >= count) { menu.open = 0; menu_on = -1; }
    if (!menu.open) ;
    else if (menu_on >= 0) {
        Entry *e = &list[menu_on];
        int none = e->folder || e->program || e->shortcut;
        char p[300];
        int pic;
        join(p, sizeof(p), cwd, e->name);
        pic = !none && c_is_picture(p);
        const char *items[] = {"Open", none ? "!Quick Look" : "Quick Look", none ? "!Open With ..." : "Open With ...", "-",
                               "Copy", "Duplicate", pic ? "Set as Wallpaper" : "!Set as Wallpaper", "-", "Delete"};
        switch (c_menu(&win, &ui, &menu, items, 9)) {
        case 0: open_entry(menu_on); break;
        case 1: look = menu_on; break;
        case 2: join(with, sizeof(with), cwd, e->name); dialog = 4; break;
        case 4: selected = menu_on; copy_selected(); break;
        case 5: selected = menu_on; duplicate_selected(); break;
        case 6: if (c_copy_into(p, "/system/wallpapers", 0, 0) > 0) read_folder(); break;   /* (with the password) */
        case 8: selected = menu_on; dialog = 3; break;
        }
    } else {
        const char *items[] = {"New Folder", "New Text File", "-", "Paste"};
        switch (c_menu(&win, &ui, &menu, items, 4)) {
        case 0: dialog = 1; snprintf(dialog_text, sizeof(dialog_text), "%s", c_tr("New Folder")); ui.focus = 1; break;
        case 1: dialog = 2; snprintf(dialog_text, sizeof(dialog_text), "%s", c_tr("Note.txt")); ui.focus = 1; break;
        case 3: paste_here(); break;
        }
    }
}

static void draw(void) {
    int i, lx = SIDEBAR_W, lw = win.w - SIDEBAR_W, active = -1;

    c_menu_hide_input(&ui, &menu);
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);

    /* Sidebar (shared SDK building block) */
    for (i = 0; i < PLACES; i++) if (!strcmp(cwd, places[i].path)) active = i;
    i = c_sidebar(&win, &ui, "PLACES", place_items, PLACES, active);
    if (i >= 0 && !dialog) { mkdir(places[i].path, 0755); go_to(places[i].path, 1); }

    draw_toolbar(lx);
    if (draw_list(lx, lw)) return;

    /* Dialogs (the SDK's question card) */
    if (dialog == 3 && selected < 0) dialog = 0;
    if (dialog == 5 && selected < 0) dialog = 0;
    if (dialog == 3 || dialog == 5) draw_delete_dialog();
    else if (dialog == 4) {
        if (c_ask_open_with(&win, &ui, with)) dialog = 0;
    } else if (dialog) draw_name_dialog();

    draw_menu();
    if (!dialog && c_file_job_ask(&win, &ui) == 1) read_folder();      /* into a system folder: the password first */
}

static void key(int t, int mods) {
    if (dialog) {
        if (t == K_ESC) dialog = 0;
        return;
    }
    if (mods & MOD_CTRL) {                          /* Ctrl+C, Ctrl+V, Ctrl+D (like Cmd on the Mac) */
        if (t == 'c' || t == 'C') copy_selected();
        if (t == 'v' || t == 'V') paste_here();
        if (t == 'd' || t == 'D') duplicate_selected();
        return;
    }
    switch (t) {
    case K_DOWN: if (selected < count - 1) selected++; break;
    case K_UP: if (selected > 0) selected--; else if (count) selected = 0; break;
    case K_ENTER: open_entry(selected); return;
    case ' ': look = selected; return;
    case K_BACKSPACE: go_up(); return;
    case K_DELETE: if (selected >= 0) dialog = 3; return;
    default: return;
    }
    /* keep the selection visible */
    if (selected >= 0) {
        int ry = selected * ROW;
        if (ry < scroll) scroll = ry;
        if (ry + ROW > scroll + list_h() - 8) scroll = ry + ROW - list_h() + 8;
    }
}

/* the menu bar at the top */
static const CMenuItem menu_items[] = {
    {"File", "New Folder", "", 1}, {"File", "New Text File", "", 2}, {"File", "-", "", 0},
    {"File", "Open", "Enter", 3}, {"File", "Quick Look", "Space", 6}, {"File", "-", "", 0},
    {"File", "Copy", "Ctrl+C", 7}, {"File", "Paste", "Ctrl+V", 8}, {"File", "Duplicate", "Ctrl+D", 9}, {"File", "-", "", 0},
    {"File", "Delete", "Del", 4},
    {"Go", "Up one folder", "Backspace", 5}, {"Go", "-", "", 0},
    {"Go", "Desktop", "", 10}, {"Go", "Documents", "", 11}, {"Go", "Downloads", "", 12}, {"Go", "Apps", "", 13},
    {"Go", "System", "", 14}, {"Go", "Whole PC", "", 15},
};

static void menu_chosen(int id) {
    if (dialog) return;
    switch (id) {
    case 1: dialog = 1; snprintf(dialog_text, sizeof(dialog_text), "%s", c_tr("New Folder")); ui.focus = 1; break;
    case 2: dialog = 2; snprintf(dialog_text, sizeof(dialog_text), "%s", c_tr("Note.txt")); ui.focus = 1; break;
    case 3: if (selected >= 0) open_entry(selected); else show_message("Select something first"); break;
    case 4: if (selected >= 0) dialog = 3; else show_message("Select something first"); break;
    case 5: go_up(); break;
    case 6: look = selected; break;
    case 7: copy_selected(); break;
    case 8: paste_here(); break;
    case 9: duplicate_selected(); break;
    default:
        if (id >= 10 && id < 10 + PLACES) { mkdir(places[id - 10].path, 0755); go_to(places[id - 10].path, 1); }
    }
}

int main(int argc, char **argv) {
    CEvent e;
    if (c_window_open(&win, 780, 500, "Documents", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 520, 300);
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    mkdir("/desktop", 0755);
    go_to(argc > 1 ? argv[1] : "/documents", 0);
    draw();
    c_present(&win);
    for (;;) {
        unsigned long long now = c_millis();
        int wait = now < next_read ? (int)(next_read - now) : 1;
        if (dialog || c_file_job_waiting()) wait = 530; /* cursor blinks */
        if (c_event(&e, wait)) {
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            if (e.type == EV_WHEEL && !dialog) scroll -= e.wheel * ROW * 2;
            if (e.type == EV_MENU) menu_chosen(e.x);
            if (e.type == EV_KEY && !dialog && !menu.open && !c_file_job_waiting()) { key(e.key, e.mods); e.key = 0; }
            else if (e.type == EV_KEY && e.key == K_ESC && dialog && dialog != 4) { dialog = 0; e.key = 0; }
            if (pull_event(&e)) ui.mx = ui.my = -1;     /* (something carried over us: no hover) */
            c_ui_event(&ui, &e);
        } else if (c_millis() >= next_read && !dialog) {
            read_folder();                              /* pick up changes from other programs */
        }
        draw();
        c_ui_end(&ui);
        c_present(&win);
        if (look >= 0 && !dialog) {                     /* (a window of its own: only now, not while drawing) */
            int i = look;
            look = -1;
            quick_look(i);
            draw();
            c_present(&win);
        }
    }
}
