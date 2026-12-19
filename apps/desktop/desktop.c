/* Desktop -- draws the wallpaper and the files in /desktop.
   It is a normal program with one special window (WINDOW_BACKGROUND):
   full screen, always at the bottom, no frame. If it crashes, the system
   shows its own plain background and starts it again.

   Icons: each has its own place (drag it somewhere else; dropped on a
   folder it goes into it). An app dragged here from the dock or the start
   panel becomes a shortcut (the app itself stays). Right click: New Folder, New Text File, ...;
   on an icon: Open, Rename, Delete.

   Wallpaper: /system/wallpaper.raw (the system unpacks the one chosen in
   Settings into it), otherwise a soft colour gradient drawn here. When the
   choice changes, everyone gets EV_REDRAW: then it is loaded again. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <colibri.h>

#define DESKTOP_DIR "/desktop"
#define LAYOUT DESKTOP_DIR "/.layout"
#define TOP_BAR 32
#define CELL_W 104
#define CELL_H 100
#define ICON 56
#define MAX_ITEMS 256

static CWindow win;
static uint32_t *wallpaper;
static int wallpaper_nr;           /* which one is loaded (SET_WALLPAPER) */

typedef struct {
    char name[128];
    int is_dir, is_app;         /* is_app: an app folder, or a shortcut to an app */
    int shortcut;
    uint32_t *icon;             /* app icon, ICON x ICON */
    int col, row;               /* its place on the grid */
} Item;
static Item items[MAX_ITEMS];
static int count, selected = -1;
static int last_click = -1;
static uint64_t last_click_time, next_scan;

/* --- Wallpaper ------------------------------------------------------------ */
static uint32_t mix(uint32_t a, uint32_t b, int t) {           /* t 0..255 towards b */
    uint32_t r = 0;
    for (int k = 0; k < 24; k += 8) {
        int x = (a >> k) & 255, y = (b >> k) & 255;
        r |= (uint32_t)(x + (y - x) * t / 255) << k;
    }
    return 0xFF000000u | r;
}

static void wallpaper_default(void) {
    static const struct { int x, y, r; uint32_t c; } blobs[] = {   /* in 1/1000 of the screen */
        {150, 250, 520, 0x2EC4B6}, {850, 150, 480, 0x6A4CE0}, {780, 820, 560, 0xE0607E},
        {200, 900, 450, 0x2563EB}, {520, 520, 380, 0x9B5DE5},
    };
    int w = win.pw, h = win.ph;          /* real pixels (Retina: 2x) */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            wallpaper[y * w + x] = mix(0xFF0F1A3A, 0xFF2A1450, (x + y) * 255 / (w + h));
    for (unsigned b = 0; b < sizeof(blobs) / sizeof(blobs[0]); b++) {
        int cx = blobs[b].x * w / 1000, cy = blobs[b].y * h / 1000, r = blobs[b].r * w / 1000;
        int y0 = cy - r < 0 ? 0 : cy - r, y1 = cy + r > h ? h : cy + r;
        int x0 = cx - r < 0 ? 0 : cx - r, x1 = cx + r > w ? w : cx + r;
        long rr = (long)r * r;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                long d = (long)(x - cx) * (x - cx) + (long)(y - cy) * (y - cy);
                if (d >= rr) continue;
                int t = (int)(255 - d * 255 / rr);
                wallpaper[y * w + x] = mix(wallpaper[y * w + x], 0xFF000000u | blobs[b].c, t * t / 255 * 3 / 4);
            }
    }
}

static void wallpaper_load(void) {
    wallpaper_nr = c_setting(SET_WALLPAPER);
    if (!c_load_wallpaper(wallpaper, win.pw, win.ph)) wallpaper_default();   /* shared in the SDK */
}

/* --- Files on the desktop -------------------------------------------------
   Every icon has its own place on a grid (column, row), kept in the hidden
   file /desktop/.layout ("column row name" per line). A new file takes the
   first free place, top to bottom, then the next column. */
static int compare(const void *a, const void *b) {
    const Item *x = a, *y = b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    return strcasecmp(x->name, y->name);
}

/* a fingerprint of the folder's names: only when it changes is there
   something new to show (drawing the whole desktop again is expensive:
   every glass window above it then has to be blurred anew) */
static unsigned long listing_print(void) {
    DIR *d = opendir(DESKTOP_DIR);
    struct dirent *e;
    unsigned long sum = 0, n = 0;
    if (!d) return 0;
    while ((e = readdir(d))) {
        unsigned long h = 1469598103934665603ul;
        if (e->d_name[0] == '.') continue;
        for (const char *c = e->d_name; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ul;
        sum += h; n++;
    }
    closedir(d);
    return sum ^ (n * 0x9E3779B97F4A7C15ul);
}
static unsigned long shown_print;

static int rows(void) { int r = (win.h - TOP_BAR - 110) / CELL_H; return r < 1 ? 1 : r; }
static int cols(void) { int c = (win.w - 40) / CELL_W; return c < 1 ? 1 : c; }
static void cell_xy(int col, int row, int *x, int *y) {
    *x = 20 + col * CELL_W;
    *y = TOP_BAR + 18 + row * CELL_H;
}
static void cell_pos(int i, int *x, int *y) { cell_xy(items[i].col, items[i].row, x, y); }

static int taken(int col, int row, int except) {
    for (int i = 0; i < count; i++) if (i != except && items[i].col == col && items[i].row == row) return 1;
    return 0;
}

/* the free place nearest to (col, row) */
static void nearest_free(int *col, int *row, int except) {
    int best = -1, bc = 0, br = 0;
    if (*col < 0) *col = 0;
    if (*row < 0) *row = 0;
    if (*col >= cols()) *col = cols() - 1;
    if (*row >= rows()) *row = rows() - 1;
    for (int c = 0; c < cols(); c++)
        for (int r = 0; r < rows(); r++) {
            int d = (c - *col) * (c - *col) * 4 + (r - *row) * (r - *row) * 4 + c;   /* (a little to the left wins a tie) */
            if (taken(c, r, except)) continue;
            if (best < 0 || d < best) { best = d; bc = c; br = r; }
        }
    if (best >= 0) { *col = bc; *row = br; }
}

static void layout_save(void) {
    FILE *f = fopen(LAYOUT, "w");
    if (!f) return;
    for (int i = 0; i < count; i++) fprintf(f, "%d %d %s\n", items[i].col, items[i].row, items[i].name);
    fclose(f);
}

static void scan(void) {
    DIR *d;
    struct dirent *e;
    FILE *f;
    char keep[128] = "";
    int unplaced = 0;
    if (selected >= 0 && selected < count) strcpy(keep, items[selected].name);
    for (int i = 0; i < count; i++) free(items[i].icon);
    count = 0;
    selected = -1;
    d = opendir(DESKTOP_DIR);
    if (d) {
        while ((e = readdir(d)) && count < MAX_ITEMS) {
            char p[300], app[64];
            struct stat st;
            Item *it = &items[count];
            if (e->d_name[0] == '.') continue;
            memset(it, 0, sizeof(*it));
            snprintf(it->name, sizeof(it->name), "%s", e->d_name);
            snprintf(p, sizeof(p), DESKTOP_DIR "/%s", e->d_name);
            it->is_dir = stat(p, &st) == 0 ? S_ISDIR(st.st_mode) : e->d_type == DT_DIR;
            if (it->is_dir && c_is_app_dir(p)) { it->is_app = 1; it->icon = c_load_app_icon(p, ICON); }
            else if (!it->is_dir && c_shortcut_app(p, app, sizeof(app))) {
                it->is_app = it->shortcut = 1;
                snprintf(p, sizeof(p), "/apps/%s", app);
                it->icon = c_load_app_icon(p, ICON);
            }
            it->col = it->row = -1;
            count++;
        }
        closedir(d);
    }
    qsort(items, count, sizeof(Item), compare);
    if ((f = fopen(LAYOUT, "r"))) {                        /* the places they had */
        char line[200];
        while (fgets(line, sizeof(line), f)) {
            char *s = line, *end;
            int c, r;
            line[strcspn(line, "\r\n")] = 0;
            c = (int)strtol(s, &end, 10); if (end == s || *end != ' ') continue; s = end + 1;
            r = (int)strtol(s, &end, 10); if (end == s || *end != ' ') continue; s = end + 1;
            for (int i = 0; i < count; i++)
                if (items[i].col < 0 && !strcmp(items[i].name, s) && c >= 0 && r >= 0 && c < cols() && r < rows() && !taken(c, r, i)) {
                    items[i].col = c; items[i].row = r;
                }
        }
        fclose(f);
    }
    for (int i = 0; i < count; i++) {                       /* new ones: the first free place */
        if (items[i].col >= 0) continue;
        for (int k = 0; k < cols() * rows(); k++)
            if (!taken(k / rows(), k % rows(), i)) { items[i].col = k / rows(); items[i].row = k % rows(); break; }
        if (items[i].col < 0) { items[i].col = cols() - 1; items[i].row = rows() - 1; }   /* full: on top of the last */
        unplaced = 1;
    }
    if (unplaced) layout_save();
    for (int i = 0; i < count; i++) if (keep[0] && !strcmp(items[i].name, keep)) selected = i;
    shown_print = listing_print();
    next_scan = c_millis() + 2000;
}

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

static int find_item(const char *name) {
    for (int i = 0; i < count; i++) if (!strcmp(items[i].name, name)) return i;
    return -1;
}

static int item_at(int mx, int my) {
    for (int i = 0; i < count; i++) {
        int x, y;
        cell_pos(i, &x, &y);
        if (mx >= x && mx < x + CELL_W && my >= y && my < y + CELL_H) return i;
    }
    return -1;
}

/* name under the icon: shortened with … if too wide */
static void label(int cx, int y, const char *name, int sel) {
    char t[140];
    int w;
    snprintf(t, sizeof(t), "%s", name);
    while ((w = c_text_width(t, C_FONT_NORMAL)) > CELL_W - 8 && strlen(t) > 4) {
        int n = (int)strlen(t);
        if (n >= 3 && !strcmp(t + n - 3, "…")) n -= 3;                   /* the "…" from last time off */
        if (n > 0) n--;                                                  /* one character less ... */
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;       /* (a whole UTF-8 character) */
        strcpy(t + n, "…");                                              /* ... and "…" on again */
    }
    if (sel) c_round_rect(&win, cx - w / 2 - 6, y - 2, w + 12, 21, 6, c_theme.accent);
    else c_text(&win, cx - w / 2 + 1, y + 1, t, C_FONT_NORMAL, C_RGBA(0, 0, 0, 160));   /* shadow */
    c_text(&win, cx - w / 2, y, t, C_FONT_NORMAL, C_RGB(255, 255, 255));
}

static void draw_icon(CWindow *w, int i, int ix, int iy) {
    if (items[i].is_app) {
        if (items[i].icon) c_image(w, ix, iy, ICON, ICON, items[i].icon);
        else c_draw_app_letter_icon(w, ix, iy, ICON, items[i].name);
    } else if (items[i].is_dir) c_draw_folder_icon(w, ix, iy, ICON);
    else c_draw_file_icon(w, ix + 4, iy, ICON - 8, items[i].name);
}

/* --- Picking an icon up and putting it down --------------------------------
   The system carries it (c_drag_start), so it can also go to Files or the
   dock. Whatever is let go on the desktop -- its own icons or files from
   Files -- arrives as EV_DROP: on a folder it goes into that folder,
   elsewhere onto the desktop, at the free place nearest to the mouse. */
static struct {
    int state;                  /* 0 nothing, 1 pressed on an icon, 2 carried by the system */
    int item;
    int px, py;                 /* where the button went down */
    int target;                 /* a folder under something carried (it lights up), else -1 */
} drag = {0, -1, 0, 0, -1};

static int folder_at(int x, int y, int except) {
    int i = item_at(x, y);
    return i >= 0 && i != except && items[i].is_dir && !items[i].is_app ? i : -1;
}

static int drag_lift(void) {                                /* the button is down and the mouse moved */
    char path[300];
    CWindow pic;
    int r;
    snprintf(path, sizeof(path), DESKTOP_DIR "/%s", items[drag.item].name);
    if (c_canvas(&pic, ICON, ICON) < 0) return -1;
    draw_icon(&pic, drag.item, 0, 0);
    r = c_drag_start(C_DRAG_FILES, path, &pic);
    c_canvas_free(&pic);
    return r;
}

static const char *base_name(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }
static int on_desktop(const char *p) {                      /* "/desktop/name" (not deeper) */
    size_t n = strlen(DESKTOP_DIR);
    return !strncasecmp(p, DESKTOP_DIR "/", n + 1) && !strchr(p + n + 1, '/');
}

static void place_at(const char *name, int x, int y) {      /* something new goes where it was let go */
    int col = (x - 20) / CELL_W, row = (y - TOP_BAR - 18) / CELL_H, i = find_item(name);
    if (i < 0) return;
    nearest_free(&col, &row, i);
    items[i].col = col;
    items[i].row = row;
    layout_save();
}

/* something carried is let go at (x, y): do the work; 1 = taken */
static int drop_files(char *text, int x, int y) {
    char *line, *next;
    int done = 0, col = (x - 20) / CELL_W, row = (y - TOP_BAR - 18) / CELL_H;
    for (line = text; line && *line; line = next) {
        char folder[300];
        const char *name;
        int me, t;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        name = base_name(line);
        if (!*name) continue;
        me = on_desktop(line) ? find_item(name) : -1;
        t = folder_at(x, y, me);
        if (t < 0 && me >= 0) {                             /* one of ours: a new place */
            nearest_free(&col, &row, me);
            items[me].col = col;
            items[me].row = row;
            layout_save();
            done = 1;
            continue;
        }
        if (t >= 0) snprintf(folder, sizeof(folder), DESKTOP_DIR "/%s", items[t].name);
        else snprintf(folder, sizeof(folder), DESKTOP_DIR);
        if (c_move_into(line, folder) <= 0) continue;
        done = 1;
        scan();
        if (t < 0) place_at(name, x, y);                    /* came from elsewhere */
    }
    return done;
}

/* an app from the dock or the start panel: a shortcut to it, here or in the folder below; 1 = taken */
static int drop_app(const char *app, int x, int y) {
    char folder[300], name[128];
    int t = folder_at(x, y, -1);
    if (t >= 0) snprintf(folder, sizeof(folder), DESKTOP_DIR "/%s", items[t].name);
    else snprintf(folder, sizeof(folder), DESKTOP_DIR);
    if (c_shortcut_make(app, folder, name, sizeof(name)) < 0) { c_notify("Could not make a shortcut here"); return 0; }
    scan();
    if (t < 0) place_at(name, x, y);
    return 1;
}

/* --- Right click, new things, renaming, deleting --------------------------- */
static CUi ui;
static CMenu menu;
static char with[300];              /* the card "Open with" is open for this file */
static int menu_on = -1;            /* the icon the menu is for, -1 = the desktop itself */
static int menu_col, menu_row;      /* (the free place where it was opened: new things go there) */
static int renaming = -1;           /* the icon whose name is being typed */
static char rename_text[128];
static int rename_fresh;            /* nothing typed yet: the first key replaces the whole name */
static int deleting = -1;           /* asking "Delete ...?" for this icon */

static void rename_start(int i) {
    renaming = i;
    selected = i;
    c_shown_name(items[i].name, rename_text, sizeof(rename_text));
    rename_fresh = 1;
    ui.focus = 1;
}

static void rename_end(int keep) {
    char from[300], to[300], name[128];
    int i = renaming;
    renaming = -1;
    ui.focus = 0;
    if (!keep || i < 0 || i >= count || !rename_text[0]) return;
    snprintf(name, sizeof(name), "%.110s%s", rename_text, items[i].shortcut ? C_SHORTCUT : "");
    if (!strcmp(name, items[i].name)) return;
    if (strchr(rename_text, '/') || rename_text[0] == '.') { c_notify("A name cannot have / in it or start with a dot"); return; }
    snprintf(from, sizeof(from), DESKTOP_DIR "/%s", items[i].name);
    snprintf(to, sizeof(to), DESKTOP_DIR "/%s", name);
    if (exists(to)) { c_notify("There is one with this name already"); return; }
    if (rename(from, to) < 0) { c_notify("Could not rename it"); return; }
    snprintf(items[i].name, sizeof(items[i].name), "%s", name);
    layout_save();                                          /* (it keeps its place under the new name) */
    scan();
    selected = find_item(name);
}

/* a name that is not taken yet: "New Folder", "New Folder 2" ... (c_name_free) */
static void free_name(char *out, int max, const char *base, const char *ext) {
    char p[300];
    snprintf(p, sizeof(p), DESKTOP_DIR "/%s%s", base, ext);
    c_name_free(p, sizeof(p));
    snprintf(out, (size_t)max, "%s", c_path_name(p));
}

static void create(int folder) {
    char name[128], p[300];
    FILE *f;
    int i;
    free_name(name, sizeof(name), c_tr(folder ? "New Folder" : "New Text File"), folder ? "" : ".txt");   /* (in the language now, like on the Mac) */
    snprintf(p, sizeof(p), DESKTOP_DIR "/%s", name);
    if (folder ? mkdir(p, 0755) < 0 : !(f = fopen(p, "w"))) { c_notify("Could not make it here"); return; }
    if (!folder) fclose(f);
    scan();
    if ((i = find_item(name)) < 0) return;
    if (!taken(menu_col, menu_row, i)) { items[i].col = menu_col; items[i].row = menu_row; layout_save(); }   /* where you right-clicked */
    rename_start(i);                                        /* type its name right away (like on the Mac) */
}

static void open_item(int i) {
    char p[300];
    snprintf(p, sizeof(p), DESKTOP_DIR "/%s", items[i].name);
    if (c_open_path(p) < 0) c_notify(items[i].shortcut ? "This app is not on the PC any more" : "There is no app for this kind of file yet");
}

/* Copy, paste, duplicate: the shared copying in the SDK (c_copy_files ...), as in Files */
static void copy_item(int i) {
    char p[300];
    snprintf(p, sizeof(p), DESKTOP_DIR "/%s", items[i].name);
    c_copy_files(p);
}
static void duplicate_item(int i) {
    char p[300], made[600];
    snprintf(p, sizeof(p), DESKTOP_DIR "/%s", items[i].name);
    if (c_copy_into(p, DESKTOP_DIR, made, sizeof(made)) <= 0) return;
    scan();                                                 /* (it gets the next free place) */
    selected = find_item(c_path_name(made));
}
static void paste_items(void) { if (c_paste_files(DESKTOP_DIR) > 0) scan(); }

static int draw_menu(void) {                         /* 1 = something was chosen */
    int k;
    if (!menu.open) return 0;
    if (menu_on >= count) { menu.open = 0; return 1; }
    if (menu_on >= 0) {
        struct stat st;
        char p[300], app[64];
        snprintf(p, sizeof(p), DESKTOP_DIR "/%s", items[menu_on].name);
        int file = stat(p, &st) == 0 && S_ISREG(st.st_mode) && !c_is_app_file(p) && !c_shortcut_app(p, app, sizeof(app));
        int pic = file && c_is_picture(p);
        const char *it[] = {"Open", file ? "Open With ..." : "!Open With ...", "Rename", "-", "Copy", "Duplicate",
                            pic ? "Set as Wallpaper" : "!Set as Wallpaper", "-", items[menu_on].shortcut ? "Remove from Desktop" : "Delete"};
        switch ((k = c_menu(&win, &ui, &menu, it, 9))) {
        case 0: open_item(menu_on); break;
        case 1: snprintf(with, sizeof(with), "%s", p); break;
        case 2: rename_start(menu_on); break;
        case 4: copy_item(menu_on); break;
        case 5: duplicate_item(menu_on); break;
        case 6: c_copy_into(p, "/system/wallpapers", 0, 0); break;   /* (with the password) */
        case 8:
            if (items[menu_on].shortcut) {               /* only the shortcut: the app stays, nothing to ask */
                if (c_remove_all(p) < 0) c_notify("Could not remove it");
                selected = -1;
                scan();
            } else deleting = menu_on;
            break;
        }
    } else {
        const char *it[] = {"New Folder", "New Text File", "Paste", "-", "Open Desktop in Files", "Change Wallpaper ..."};
        switch ((k = c_menu(&win, &ui, &menu, it, 6))) {
        case 0: create(1); break;
        case 1: create(0); break;
        case 2: paste_items(); break;
        case 4: c_spawn_app("files", DESKTOP_DIR); break;
        case 5: c_spawn_app("settings", "appearance"); break;
        }
    }
    return k >= 0;
}

static int draw_delete(void) {                       /* 1 = answered: the card goes */
    char t[200], shown[128];
    int a;
    if (deleting < 0 || deleting >= count) { deleting = -1; return 1; }
    c_shown_name(items[deleting].name, shown, sizeof(shown));
    snprintf(t, sizeof(t), c_tr("Delete “%s”?"), shown);
    a = c_ask(&win, &ui, t, items[deleting].shortcut ? "Only the shortcut goes, the app stays." : items[deleting].is_dir ? "Deletes the folder and everything in it." : "This cannot be undone.", "Delete", 0);
    if (a == 3) { deleting = -1; return 1; }
    if (a == 1 || ui.key == K_ENTER) {
        char p[300];
        snprintf(p, sizeof(p), DESKTOP_DIR "/%s", items[deleting].name);
        deleting = -1;
        if (c_remove_all(p) < 0) c_notify("Could not delete it (is it open?)");
        selected = -1;
        scan();
        return 1;
    }
    return 0;
}

static void draw(void) {
    int busy = menu.open || deleting >= 0 || with[0];
    memcpy(win.pixels, wallpaper, (size_t)win.pw * win.ph * 4);
    c_menu_hide_input(&ui, &menu);
    for (int i = 0; i < count; i++) {
        char shown[128];
        int x, y, ix, iy;
        cell_pos(i, &x, &y);
        ix = x + (CELL_W - ICON) / 2;
        iy = y + 6;
        if (i == selected || i == drag.target)
            c_round_rect(&win, ix - 8, iy - 6, ICON + 16, ICON + 12, 10, C_RGBA(255, 255, 255, i == drag.target ? 90 : 50));
        draw_icon(&win, i, ix, iy);
        if (i == renaming && !busy) {
            if (c_textfield(&win, &ui, 1, x + 2, iy + ICON + 2, CELL_W - 4, rename_text, sizeof(rename_text), "Name")) rename_end(1);
            else if (ui.key == K_ESC || ui.focus != 1) rename_end(ui.focus == 1 ? 0 : 1);   /* Esc: as it was; clicked away: keep it */
            if (renaming < 0) { draw(); return; }
        } else { c_shown_name(items[i].name, shown, sizeof(shown)); label(x + CELL_W / 2, iy + ICON + 8, shown, i == selected); }
    }
    if (deleting >= 0 && draw_delete()) { c_ui_end(&ui); draw(); return; }   /* answered: the picture without it */
    if (with[0] && c_ask_open_with(&win, &ui, with)) { with[0] = 0; c_ui_end(&ui); draw(); return; }
    if (draw_menu()) { c_ui_end(&ui); draw(); return; }     /* chosen: the picture with its result */
    if (c_file_job_waiting() && c_file_job_ask(&win, &ui)) { scan(); c_ui_end(&ui); draw(); }   /* into a system folder: the password */
}

int main(void) {
    CSysInfo info;
    CEvent e;
    c_sysinfo(&info);
    if (c_window_open(&win, info.screen_w, info.screen_h, "Desktop", WINDOW_BACKGROUND) < 0) return 1;
    wallpaper = malloc((size_t)win.pw * win.ph * 4);
    if (!wallpaper) return 1;
    wallpaper_load();
    mkdir(DESKTOP_DIR, 0755);
    ui.mx = ui.my = -1;
    scan();
    draw();
    c_ui_end(&ui);
    c_present(&win);
    for (;;) {
        uint64_t now = c_millis();
        int timeout = now < next_scan ? (int)(next_scan - now) : 1;
        int changed = 0;
        if ((renaming >= 0 || c_file_job_waiting()) && timeout > 530) timeout = 530;  /* the cursor blinks */
        if (c_event(&e, timeout)) {
            int modal = menu.open || deleting >= 0 || renaming >= 0 || with[0] || c_file_job_waiting();
            if (e.type == EV_CLOSE) return 0;
            if (e.type == EV_KEY && renaming >= 0 && rename_fresh && e.key != K_ENTER && e.key != K_ESC) {
                rename_fresh = 0;                           /* typing replaces the old name (like on the Mac) */
                if ((e.key >= 32 && e.key < 0x100) || e.key == K_BACKSPACE || (e.key >= 0x2000 && e.key < 0xFFFF)) rename_text[0] = 0;
            }
            c_ui_event(&ui, &e);
            if (e.type == EV_MOUSE_DOWN && !modal) {
                int i = item_at(e.x, e.y);
                if (i >= 0 && i == last_click && c_millis() - last_click_time < C_DOUBLE_CLICK) { open_item(i); last_click = -1; }
                else { last_click = i; last_click_time = c_millis(); }
                selected = i;
                drag.state = i >= 0;
                drag.item = i;
                drag.px = e.x;
                drag.py = e.y;
                changed = 1;
            } else if (e.type == EV_MOUSE_MOVE && drag.state == 1 && (e.buttons & 1) && e.x != C_MOUSE_GONE) {
                if (abs(e.x - drag.px) > C_DRAG_DISTANCE || abs(e.y - drag.py) > C_DRAG_DISTANCE) {
                    drag.state = drag_lift() < 0 ? 0 : 2;
                    last_click = -1;
                }
            } else if (e.type == EV_MOUSE_UP) {
                drag.state = 0;
            } else if (e.type == EV_DRAG_OVER || e.type == EV_DROP) {   /* something carried (ours or from Files) */
                char text[C_DRAG_TEXT];
                int kind = 0, t = -1, me = -1;
                if (e.x != C_MOUSE_GONE && c_drag_get(&kind, text, sizeof(text)) >= 0 && (kind == C_DRAG_FILES || kind == C_DRAG_APP)) {
                    if (kind == C_DRAG_FILES && !strchr(text, '\n') && on_desktop(text)) me = find_item(base_name(text));
                    t = folder_at(e.x, e.y, me);
                    if (e.type == EV_DROP) {
                        c_drag_accept(kind == C_DRAG_APP ? drop_app(text, e.x, e.y) : drop_files(text, e.x, e.y));
                        t = -1;
                        changed = 1;
                    }
                } else if (e.type == EV_DROP) c_drag_accept(0);
                if (t != drag.target) { drag.target = t; changed = 1; }
            } else if (e.type == EV_DRAG_END) {             /* ours, let go somewhere */
                drag.state = 0;
                drag.target = -1;
                if (e.x) { scan(); changed = 1; }           /* (maybe moved away into Files) */
            } else if (e.type == EV_RIGHT_CLICK && deleting < 0 && !with[0]) {
                int i = item_at(e.x, e.y);
                if (renaming >= 0) rename_end(1);
                menu_on = i;
                if (i >= 0) selected = i;
                menu_col = (e.x - 20) / CELL_W;
                menu_row = (e.y - TOP_BAR - 18) / CELL_H;
                nearest_free(&menu_col, &menu_row, -1);
                c_menu_open(&menu, &ui);
                changed = 1;
            } else if (e.type == EV_KEY && !modal) {
                if ((e.mods & MOD_CTRL) && (e.key == 'c' || e.key == 'C') && selected >= 0) copy_item(selected);
                else if ((e.mods & MOD_CTRL) && (e.key == 'd' || e.key == 'D') && selected >= 0) duplicate_item(selected);
                else if ((e.mods & MOD_CTRL) && (e.key == 'v' || e.key == 'V')) paste_items();
                else if (e.key == K_ENTER && selected >= 0) open_item(selected);
                else if (e.key == K_F2 && selected >= 0) rename_start(selected);
                else if ((e.key == K_DELETE || e.key == K_BACKSPACE) && selected >= 0) deleting = selected;
                ui.key = 0;
                changed = 1;
            } else if (e.type == EV_REDRAW) {
                if (c_setting(SET_WALLPAPER) != wallpaper_nr) wallpaper_load();   /* a new one chosen */
                changed = 1;
            }
            if (modal || menu.open || deleting >= 0 || renaming >= 0 || with[0] || c_file_job_waiting()) changed = 1;
        } else {
            if (renaming >= 0) changed = 1;                 /* (the cursor) */
            if (c_millis() >= next_scan && drag.state != 2 && renaming < 0) {   /* see changes from other apps */
                if (listing_print() != shown_print) { scan(); changed = 1; }
                else next_scan = c_millis() + 2000;
            }
        }
        if (changed) {
            draw();
            c_ui_end(&ui);
            c_present(&win);
        }
    }
}
