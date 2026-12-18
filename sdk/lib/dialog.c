/* Colibri SDK -- the system's Open and Save windows (like on the Mac).

   Every app calls the same two functions and gets the same window:
       char path[256];
       if (c_open_dialog(&win, "Open", "txt md", path, sizeof(path))) ... open path
       if (c_save_dialog(&win, "Save", "Notes.txt", path, sizeof(path))) ... write path
   The dialog is a second window of the same program. While it is open, the
   app's own window gets no clicks or keys (other events wait for later). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include "colibri.h"
#include "dialog.h"

/* events for the app's own window that arrive while the dialog is open */
#define KEEP_MAX 32
static CEvent kept[KEEP_MAX];
static int kept_n, dialog_open;
int c_dialog_kept_event(CEvent *e) {       /* (used by c_event) */
    if (!kept_n || dialog_open) return 0;  /* the dialog itself only reads new events */
    *e = kept[0];
    memmove(kept, kept + 1, (size_t)(kept_n - 1) * sizeof(CEvent));
    kept_n--;
    return 1;
}
void c_dialog_begin(void) { dialog_open = 1; }
void c_dialog_end(void) { dialog_open = 0; }
int c_dialog_open(void) { return dialog_open; }
int c_dialog_event(CWindow *w, CEvent *e, int timeout_ms) {
    while (c_event(e, timeout_ms)) {
        if (e->window == w->id) return 1;
        if (e->type == EV_KEY || e->type == EV_MOUSE_DOWN || e->type == EV_MOUSE_UP ||
            e->type == EV_MOUSE_MOVE || e->type == EV_WHEEL || e->type == EV_MENU) continue;   /* the dialog is in charge */
        if (kept_n < KEEP_MAX) kept[kept_n++] = *e;
    }
    return 0;
}

typedef struct { char name[128]; int dir, ok; long size; } Entry;
static Entry *ents;
static int ent_n, ent_cap;

static const struct { const char *name, *path; int sym; CColor col; } places[] = {
    {"Desktop", "/desktop", C_SYM_DESKTOP, C_RGB(10, 132, 255)},
    {"Documents", "/documents", C_SYM_DOCUMENTS, C_RGB(52, 170, 220)},
    {"Downloads", "/downloads", C_SYM_DOWNLOADS, C_RGB(48, 176, 120)},
    {"Whole PC", "/", C_SYM_COMPUTER, C_RGB(88, 92, 104)},
};
#define PLACES 4

static int type_ok(const char *name, const char *types) {
    const char *dot = strrchr(name, '.'), *t = types;
    size_t n;
    if (!types || !*types) return 1;
    if (!dot || !dot[1]) return 0;
    dot++;
    n = strlen(dot);
    while (*t) {
        while (*t == ' ' || *t == ',' || *t == '.') t++;
        size_t k = 0;
        while (t[k] && t[k] != ' ' && t[k] != ',') k++;
        if (k == n && !strncasecmp(t, dot, n)) return 1;
        t += k;
    }
    return 0;
}
static int ent_cmp(const void *a, const void *b) {
    const Entry *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    return strcasecmp(x->name, y->name);
}
static void read_dir(const char *dir, const char *types) {
    DIR *d = opendir(dir);
    struct dirent *de;
    ent_n = 0;
    if (!d) return;
    while ((de = readdir(d))) {
        char p[400];
        struct stat st;
        Entry *e;
        if (de->d_name[0] == '.') continue;
        if (ent_n == ent_cap) { ent_cap = ent_cap * 2 + 64; ents = realloc(ents, (size_t)ent_cap * sizeof(Entry)); }
        e = &ents[ent_n];
        snprintf(e->name, sizeof(e->name), "%s", de->d_name);
        snprintf(p, sizeof(p), "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name);
        e->dir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
        e->size = e->dir ? 0 : (long)st.st_size;
        e->ok = e->dir || type_ok(e->name, types);
        ent_n++;
    }
    closedir(d);
    qsort(ents, (size_t)ent_n, sizeof(Entry), ent_cmp);
}
static void join(char *out, int max, const char *dir, const char *name) {
    snprintf(out, (size_t)max, "%s/%s", strcmp(dir, "/") ? dir : "", name);
}
static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

#define ROW 30
#define BOTTOM 64

static int run_dialog(CWindow *parent, int save, const char *title, const char *types,
                      const char *suggested, char *out, int max) {
    CWindow w;
    CUi ui;
    CEvent e;
    char dir[256] = "/documents", name[128] = "", folder_name[64] = "", msg[160] = "";
    char ext[24] = "";
    int sel = -1, scroll = 0, result = -1, confirm = 0, new_folder = 0, last_click_row = -1;
    int fresh = 0;                      /* save: the name part is "selected", typing replaces it (like on the Mac) */
    unsigned long long last_click = 0;
    int was_transparent = parent ? (parent->flags & WINDOW_TRANSPARENT) : 0;
    (void)was_transparent;

    /* start where this app saved or opened last, else Documents (or the suggested folder) */
    {
        char last[256];
        if (c_pref_text("dialog_folder", last, sizeof(last)) == 0 && exists(last)) snprintf(dir, sizeof(dir), "%s", last);
    }
    if (suggested && *suggested) {
        const char *slash = strrchr(suggested, '/');
        if (slash) {
            int n = (int)(slash - suggested);
            if (n == 0) snprintf(dir, sizeof(dir), "/");
            else if (n < (int)sizeof(dir)) { memcpy(dir, suggested, (size_t)n); dir[n] = 0; }
            snprintf(name, sizeof(name), "%s", slash + 1);
        } else snprintf(name, sizeof(name), "%s", suggested);
    }
    if (!exists(dir)) snprintf(dir, sizeof(dir), "/documents");
    memset(&ui, 0, sizeof(ui));
    if (c_dialog_open()) return 0;
    if (c_window_open(&w, 680, 440, title ? title : (save ? "Save" : "Open"), WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 0;
    if (save) { ui.focus = 1; fresh = name[0] != 0; }
    c_dialog_begin();
    read_dir(dir, save ? 0 : types);

    while (result < 0) {
        int lx = C_SIDEBAR_W, top, list_top, list_h, i, right, ok_clicked = 0, place;
        int chosen_row = -1;
        CSidebarItem items[PLACES];
        int active = -1;

        /* --- draw --- */
        c_fill(&w, 0, 0, w.w, w.h, c_theme.background);
        for (i = 0; i < PLACES; i++) {
            items[i].label = places[i].name; items[i].symbol = places[i].sym; items[i].color = places[i].col;
            if (!strcmp(dir, places[i].path)) active = i;
        }
        place = (confirm || new_folder) ? -1 : c_sidebar(&w, &ui, "PLACES", items, PLACES, active);
        {
            const char *t = strrchr(dir, '/');
            top = c_toolbar(&w, lx, !strcmp(dir, "/") ? "Whole PC" : (t ? t + 1 : dir));
        }
        right = w.w;
        if (save && !confirm && !new_folder && c_toolbar_button(&w, &ui, &right, 110, "New Folder", 0)) {
            new_folder = 1; folder_name[0] = 0; ui.focus = 2;
        }
        if (!confirm && !new_folder && strcmp(dir, "/") && c_toolbar_button(&w, &ui, &right, 44, "\xe2\x86\x91", 0)) {
            char *s = strrchr(dir, '/');
            if (s == dir) dir[1] = 0; else if (s) *s = 0;
            read_dir(dir, save ? 0 : types); sel = -1; scroll = 0;
        }

        /* the list */
        list_top = top + 4;
        list_h = w.h - BOTTOM - list_top;
        c_clip(&w, lx, list_top, w.w - lx, list_h);
        if (!ent_n) c_text(&w, lx + (w.w - lx - c_text_width(c_tr("This folder is empty"), C_FONT_NORMAL)) / 2,
                           list_top + 40, c_tr("This folder is empty"), C_FONT_NORMAL, c_theme.text_dim);
        for (i = 0; i < ent_n; i++) {
            int ry = list_top + i * ROW - scroll, hover;
            CColor tc = ents[i].ok ? c_theme.text : c_theme.text_dim;
            if (ry + ROW < list_top || ry > list_top + list_h) continue;
            hover = !confirm && !new_folder && ents[i].ok && c_ui_hover(&ui, lx + 8, ry, w.w - lx - 16, ROW - 2) &&
                    ui.my >= list_top && ui.my < list_top + list_h;
            if (i == sel) { c_round_rect(&w, lx + 8, ry, w.w - lx - 16, ROW - 2, 7, c_theme.accent); tc = c_theme.accent_text; }
            else if (hover) c_round_rect(&w, lx + 8, ry, w.w - lx - 16, ROW - 2, 7, c_theme.surface);
            if (ents[i].dir) c_draw_folder_icon(&w, lx + 18, ry + 4, 20);
            else c_draw_file_icon(&w, lx + 18, ry + 4, 20, ents[i].name);
            c_text(&w, lx + 48, ry + (ROW - 2 - c_font_height(C_FONT_NORMAL)) / 2, ents[i].name, C_FONT_NORMAL, tc);
            if (!ents[i].dir) {
                char sz[32];
                if (ents[i].size >= 1048576) snprintf(sz, sizeof(sz), "%.1f MB", ents[i].size / 1048576.0);
                else snprintf(sz, sizeof(sz), "%ld KB", (ents[i].size + 1023) / 1024);
                c_text(&w, w.w - 24 - c_text_width(sz, C_FONT_NORMAL), ry + (ROW - 2 - c_font_height(C_FONT_NORMAL)) / 2,
                       sz, C_FONT_NORMAL, i == sel ? c_theme.accent_text : c_theme.text_dim);
            }
            if (hover && ui.clicked) chosen_row = i;
        }
        c_clip(&w, 0, 0, 0, 0);
        c_fill(&w, lx, w.h - BOTTOM, w.w - lx, 1, c_theme.line);

        /* bottom bar */
        {
            int by = w.h - BOTTOM + (BOTTOM - C_BUTTON_H) / 2, bx = w.w - 16;
            const char *ok_label = save ? "Save" : "Open";
            if (confirm) {
                snprintf(msg, sizeof(msg), c_tr("\xe2\x80\x9c%s\xe2\x80\x9d already exists. Replace it?"), name);
                c_text(&w, lx + 16, by + 6, msg, C_FONT_BOLD, c_theme.text);
                bx -= 96;
                if (c_button(&w, &ui, bx, by, 96, C_BUTTON_H, "Replace", 1) || ui.key == K_ENTER) { result = 1; ui.key = 0; }
                bx -= 96 + 8;
                if (c_button(&w, &ui, bx, by, 96, C_BUTTON_H, "Cancel", 0) || ui.key == K_ESC) { confirm = 0; ui.key = 0; }
            } else if (new_folder) {
                int fx = lx + 26 + c_text(&w, lx + 16, by + 6, c_tr("New folder:"), C_FONT_NORMAL, c_theme.text_dim);
                if (c_textfield(&w, &ui, 2, fx, by, w.w - fx - 16 - 2 * 104, folder_name, sizeof(folder_name), "Name") ||
                    c_button(&w, &ui, w.w - 16 - 96, by, 96, C_BUTTON_H, "Create", 1)) {
                    if (folder_name[0] && !strchr(folder_name, '/')) {
                        char p[400];
                        join(p, sizeof(p), dir, folder_name);
                        if (mkdir(p, 0755) == 0 || exists(p)) { snprintf(dir, sizeof(dir), "%s", p); read_dir(dir, 0); sel = -1; scroll = 0; }
                        else c_notify("Could not create the folder");
                    }
                    new_folder = 0; ui.focus = 1;
                }
                if (c_button(&w, &ui, w.w - 16 - 96 - 8 - 96, by, 96, C_BUTTON_H, "Cancel", 0) || ui.key == K_ESC) { new_folder = 0; ui.focus = 1; ui.key = 0; }
            } else {
                int can = save ? name[0] != 0 : (sel >= 0 && !ents[sel].dir);
                bx -= 96;
                if (c_button(&w, &ui, bx, by, 96, C_BUTTON_H, ok_label, can ? 1 : 0) && can) ok_clicked = 1;
                bx -= 96 + 8;
                if (c_button(&w, &ui, bx, by, 96, C_BUTTON_H, "Cancel", 0)) result = 0;
                if (save) {
                    int fx = lx + 26 + c_text(&w, lx + 16, by + 6, c_tr("Save as:"), C_FONT_NORMAL, c_theme.text_dim);
                    if (fresh && ui.focus == 1 && ui.key && ui.key != K_ENTER && ui.key != K_ESC) {
                        const char *dot = strrchr(name, '.');           /* first key: replace the name, keep the ending */
                        if (dot && dot != name) snprintf(ext, sizeof(ext), "%s", dot);
                        name[0] = 0;
                        fresh = 0;
                        if (ui.key == K_BACKSPACE) ui.key = 0;
                    }
                    if (ui.clicked && ui.focus == 1) fresh = 0;
                    if (c_textfield(&w, &ui, 1, fx, by, bx - 16 - fx, name, sizeof(name), "Name")) ok_clicked = 1;
                    if (fresh && ui.focus == 1) {                       /* show the name part as selected */
                        const char *dot = strrchr(name, '.');
                        char stem[128];
                        int n = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
                        memcpy(stem, name, (size_t)n); stem[n] = 0;
                        c_round_rect(&w, fx + 10, by + 7, c_text_width(stem, C_FONT_NORMAL) + 4, C_BUTTON_H - 8, 4,
                                     (c_theme.accent & 0xFFFFFF) | 0x50000000u);
                    }
                } else if (types && *types) {
                    char t[96];
                    snprintf(t, sizeof(t), c_tr("Files: %s"), types);
                    c_text(&w, lx + 16, by + 6, t, C_FONT_NORMAL, c_theme.text_dim);
                }
                if (ui.key == K_ESC) { result = 0; ui.key = 0; }
                if (ui.key == K_ENTER && !save && sel >= 0) {
                    if (ents[sel].dir) chosen_row = sel, last_click_row = sel, last_click = c_millis();
                    else ok_clicked = 1;
                    ui.key = 0;
                }
            }
        }

        /* --- what happened --- */
        if (place >= 0) { snprintf(dir, sizeof(dir), "%s", places[place].path); mkdir(dir, 0755); read_dir(dir, save ? 0 : types); sel = -1; scroll = 0; }
        if (chosen_row >= 0) {
            unsigned long long now = c_millis();
            int twice = chosen_row == last_click_row && now - last_click < C_DOUBLE_CLICK;
            last_click = now; last_click_row = chosen_row;
            sel = chosen_row;
            if (ents[sel].dir) {
                if (twice || ui.key == K_ENTER) {
                    char p[256];
                    join(p, sizeof(p), dir, ents[sel].name);
                    snprintf(dir, sizeof(dir), "%s", p);
                    read_dir(dir, save ? 0 : types); sel = -1; scroll = 0; last_click_row = -1;
                }
            } else {
                if (save) { snprintf(name, sizeof(name), "%s", ents[sel].name); fresh = 0; ext[0] = 0; }
                else if (twice) ok_clicked = 1;
            }
        }
        if (ok_clicked && result < 0) {
            char p[400];
            if (save) {
                if (strchr(name, '/')) { c_notify("A name cannot contain \"/\""); ok_clicked = 0; }
                else {
                    if (ext[0] && !strchr(name, '.') && strlen(name) + strlen(ext) < sizeof(name)) strcat(name, ext);
                    join(p, sizeof(p), dir, name);
                    if ((int)strlen(p) >= max) c_notify("That name is too long");
                    else { snprintf(out, (size_t)max, "%s", p); if (exists(p)) confirm = 1; else result = 1; }
                }
            } else if (sel >= 0) {
                join(p, sizeof(p), dir, ents[sel].name);
                if ((int)strlen(p) >= max) c_notify("That path is too long");
                else { snprintf(out, (size_t)max, "%s", p); result = 1; }
            }
        }
        c_ui_end(&ui);
        c_present(&w);
        if (result >= 0) break;

        /* --- wait for the next event --- */
        for (;;) {
            if (!c_dialog_event(&w, &e, (ui.focus && !confirm) ? 530 : -1)) break;      /* (cursor blinks) */
            if (e.type == EV_CLOSE) { result = 0; break; }
            if (e.type == EV_RESIZE) c_window_resize(&w, e.x, e.y);
            if (e.type == EV_WHEEL) {
                int list_h2 = w.h - BOTTOM - (C_TOOLBAR_H + 4), maxs = ent_n * ROW - list_h2 + 8;
                scroll -= e.wheel * ROW * 2;
                if (scroll > maxs) scroll = maxs;
                if (scroll < 0) scroll = 0;
            }
            if (e.type == EV_KEY && !confirm && !new_folder && !(save && ui.focus == 1 && e.key != K_UP && e.key != K_DOWN)) {
                if (e.key == K_UP || e.key == K_DOWN) {
                    int d = e.key == K_UP ? -1 : 1, n = sel;
                    do n += d; while (n >= 0 && n < ent_n && !ents[n].ok);
                    if (n >= 0 && n < ent_n) {
                        sel = n;
                        if (save && !ents[sel].dir) snprintf(name, sizeof(name), "%s", ents[sel].name);
                        if (sel * ROW < scroll) scroll = sel * ROW;
                        if ((sel + 1) * ROW > scroll + w.h - BOTTOM - C_TOOLBAR_H - 8) scroll = (sel + 1) * ROW - (w.h - BOTTOM - C_TOOLBAR_H - 8);
                    }
                    e.key = 0;
                }
            }
            c_ui_event(&ui, &e);
            break;
        }
    }
    c_window_close(&w);
    c_dialog_end();
    c_theme_load();
    if (result == 1) {
        char d[256];
        const char *s = strrchr(out, '/');
        int n = s ? (int)(s - out) : 0;
        if (n > 0 && n < (int)sizeof(d)) { memcpy(d, out, (size_t)n); d[n] = 0; c_pref_set_text("dialog_folder", d); }
    }
    if (parent) c_present(parent);
    return result == 1;
}

int c_open_dialog(CWindow *parent, const char *title, const char *types, char *out, int max) {
    return run_dialog(parent, 0, title, types, 0, out, max);
}
int c_save_dialog(CWindow *parent, const char *title, const char *suggested, char *out, int max) {
    return run_dialog(parent, 1, title, 0, suggested, out, max);
}
