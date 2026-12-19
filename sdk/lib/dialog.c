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
        if (e->type == EV_MOUSE_DOWN) c_window_action(w->id, WA_ACTIVATE);   /* a click on the app's other window: this one comes back to the front */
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

/* what the dialog knows while it is open */
typedef struct {
    CWindow w;
    CUi ui;
    int save;                           /* the Save dialog, else Open */
    const char *types;
    char *out;
    int max;
    char dir[256], name[128], folder_name[64], msg[160], ext[24];
    int sel, scroll, result, confirm, new_folder, last_click_row;
    int fresh;                          /* save: the name part is "selected", typing replaces it (like on the Mac) */
    unsigned long long last_click;
} Dialog;

/* start where this app saved or opened last, else Documents (or the suggested folder) */
static void start_folder(Dialog *g, const char *suggested) {
    char last[256];
    if (c_pref_text("dialog_folder", last, sizeof(last)) == 0 && exists(last)) snprintf(g->dir, sizeof(g->dir), "%s", last);
    if (suggested && *suggested) {
        const char *slash = strrchr(suggested, '/');
        if (slash) {
            int n = (int)(slash - suggested);
            if (n == 0) snprintf(g->dir, sizeof(g->dir), "/");
            else if (n < (int)sizeof(g->dir)) { memcpy(g->dir, suggested, (size_t)n); g->dir[n] = 0; }
            snprintf(g->name, sizeof(g->name), "%s", slash + 1);
        } else snprintf(g->name, sizeof(g->name), "%s", suggested);
    }
    if (!exists(g->dir)) snprintf(g->dir, sizeof(g->dir), "/documents");
}

/* the places on the left, the folder's name and its buttons on top. -> where the list starts; *place: a place clicked */
static int dialog_top(Dialog *g, int lx, int *place) {
    CSidebarItem items[PLACES];
    int active = -1, top, right;
    for (int i = 0; i < PLACES; i++) {
        items[i].label = places[i].name; items[i].symbol = places[i].sym; items[i].color = places[i].col;
        if (!strcmp(g->dir, places[i].path)) active = i;
    }
    *place = (g->confirm || g->new_folder) ? -1 : c_sidebar(&g->w, &g->ui, "PLACES", items, PLACES, active);
    {
        const char *t = strrchr(g->dir, '/');
        top = c_toolbar(&g->w, lx, !strcmp(g->dir, "/") ? "Whole PC" : (t ? t + 1 : g->dir));
    }
    right = g->w.w;
    if (g->save && !g->confirm && !g->new_folder && c_toolbar_button(&g->w, &g->ui, &right, 110, "New Folder", 0)) {
        g->new_folder = 1; g->folder_name[0] = 0; g->ui.focus = 2;
    }
    if (!g->confirm && !g->new_folder && strcmp(g->dir, "/") && c_toolbar_button(&g->w, &g->ui, &right, 44, "\xe2\x86\x91", 0)) {
        char *s = strrchr(g->dir, '/');
        if (s == g->dir) g->dir[1] = 0; else if (s) *s = 0;
        read_dir(g->dir, g->save ? 0 : g->types); g->sel = -1; g->scroll = 0;
    }
    return top;
}

/* the files of the folder. -> the row clicked, -1 = none */
static int dialog_list(Dialog *g, int lx, int list_top, int list_h) {
    CWindow *w = &g->w;
    int chosen_row = -1;
    c_clip(w, lx, list_top, w->w - lx, list_h);
    if (!ent_n) c_text(w, lx + (w->w - lx - c_text_width(c_tr("This folder is empty"), C_FONT_NORMAL)) / 2,
                       list_top + 40, c_tr("This folder is empty"), C_FONT_NORMAL, c_theme.text_dim);
    for (int i = 0; i < ent_n; i++) {
        int ry = list_top + i * ROW - g->scroll, hover;
        CColor tc = ents[i].ok ? c_theme.text : c_theme.text_dim;
        if (ry + ROW < list_top || ry > list_top + list_h) continue;
        hover = !g->confirm && !g->new_folder && ents[i].ok && c_ui_hover(&g->ui, lx + 8, ry, w->w - lx - 16, ROW - 2) &&
                g->ui.my >= list_top && g->ui.my < list_top + list_h;
        if (i == g->sel) { c_round_rect(w, lx + 8, ry, w->w - lx - 16, ROW - 2, 7, c_theme.accent); tc = c_theme.accent_text; }
        else if (hover) c_round_rect(w, lx + 8, ry, w->w - lx - 16, ROW - 2, 7, c_theme.surface);
        if (ents[i].dir) c_draw_folder_icon(w, lx + 18, ry + 4, 20);
        else c_draw_file_icon(w, lx + 18, ry + 4, 20, ents[i].name);
        c_text(w, lx + 48, ry + (ROW - 2 - c_font_height(C_FONT_NORMAL)) / 2, ents[i].name, C_FONT_NORMAL, tc);
        if (!ents[i].dir) {
            char sz[32];
            if (ents[i].size >= 1048576) snprintf(sz, sizeof(sz), "%.1f MB", ents[i].size / 1048576.0);
            else snprintf(sz, sizeof(sz), "%ld KB", (ents[i].size + 1023) / 1024);
            c_text(w, w->w - 24 - c_text_width(sz, C_FONT_NORMAL), ry + (ROW - 2 - c_font_height(C_FONT_NORMAL)) / 2,
                   sz, C_FONT_NORMAL, i == g->sel ? c_theme.accent_text : c_theme.text_dim);
        }
        if (hover && g->ui.clicked) chosen_row = i;
    }
    c_clip(w, 0, 0, 0, 0);
    return chosen_row;
}

/* the bottom bar while asking "already exists. Replace it?" */
static void bar_confirm(Dialog *g, int lx, int bx, int by) {
    snprintf(g->msg, sizeof(g->msg), c_tr("\xe2\x80\x9c%s\xe2\x80\x9d already exists. Replace it?"), g->name);
    c_text(&g->w, lx + 16, by + 6, g->msg, C_FONT_BOLD, c_theme.text);
    bx -= 96;
    if (c_button(&g->w, &g->ui, bx, by, 96, C_BUTTON_H, "Replace", 1) || g->ui.key == K_ENTER) { g->result = 1; g->ui.key = 0; }
    bx -= 96 + 8;
    if (c_button(&g->w, &g->ui, bx, by, 96, C_BUTTON_H, "Cancel", 0) || g->ui.key == K_ESC) { g->confirm = 0; g->ui.key = 0; }
}

/* the bottom bar while a new folder gets its name */
static void bar_new_folder(Dialog *g, int lx, int by) {
    CWindow *w = &g->w;
    int fx = lx + 26 + c_text(w, lx + 16, by + 6, c_tr("New folder:"), C_FONT_NORMAL, c_theme.text_dim);
    if (c_textfield(w, &g->ui, 2, fx, by, w->w - fx - 16 - 2 * 104, g->folder_name, sizeof(g->folder_name), "Name") ||
        c_button(w, &g->ui, w->w - 16 - 96, by, 96, C_BUTTON_H, "Create", 1)) {
        if (g->folder_name[0] && !strchr(g->folder_name, '/')) {
            char p[400];
            join(p, sizeof(p), g->dir, g->folder_name);
            if (mkdir(p, 0755) == 0 || exists(p)) { snprintf(g->dir, sizeof(g->dir), "%s", p); read_dir(g->dir, 0); g->sel = -1; g->scroll = 0; }
            else c_notify("Could not create the folder");
        }
        g->new_folder = 0; g->ui.focus = 1;
    }
    if (c_button(w, &g->ui, w->w - 16 - 96 - 8 - 96, by, 96, C_BUTTON_H, "Cancel", 0) || g->ui.key == K_ESC) { g->new_folder = 0; g->ui.focus = 1; g->ui.key = 0; }
}

/* Save: the name field ("Save as:"). -> 1 = Enter in it */
static int name_field(Dialog *g, int lx, int bx, int by) {
    int fx = lx + 26 + c_text(&g->w, lx + 16, by + 6, c_tr("Save as:"), C_FONT_NORMAL, c_theme.text_dim), entered = 0;
    if (g->fresh && g->ui.focus == 1 && g->ui.key && g->ui.key != K_ENTER && g->ui.key != K_ESC) {
        const char *dot = strrchr(g->name, '.');           /* first key: replace the name, keep the ending */
        if (dot && dot != g->name) snprintf(g->ext, sizeof(g->ext), "%s", dot);
        g->name[0] = 0;
        g->fresh = 0;
        if (g->ui.key == K_BACKSPACE) g->ui.key = 0;
    }
    if (g->ui.clicked && g->ui.focus == 1) g->fresh = 0;
    if (c_textfield(&g->w, &g->ui, 1, fx, by, bx - 16 - fx, g->name, sizeof(g->name), "Name")) entered = 1;
    if (g->fresh && g->ui.focus == 1) {                       /* show the name part as selected */
        const char *dot = strrchr(g->name, '.');
        char stem[128];
        int n = dot && dot != g->name ? (int)(dot - g->name) : (int)strlen(g->name);
        memcpy(stem, g->name, (size_t)n); stem[n] = 0;
        c_round_rect(&g->w, fx + 10, by + 7, c_text_width(stem, C_FONT_NORMAL) + 4, C_BUTTON_H - 8, 4,
                     (c_theme.accent & 0xFFFFFF) | 0x50000000u);
    }
    return entered;
}

/* the bottom bar as usual: Open or Save, Cancel, the name or the kinds of files. -> 1 = Open / Save asked for */
static int bar_normal(Dialog *g, int lx, int bx, int by, int *chosen_row) {
    int ok_clicked = 0, can = g->save ? g->name[0] != 0 : (g->sel >= 0 && !ents[g->sel].dir);
    bx -= 96;
    if (c_button(&g->w, &g->ui, bx, by, 96, C_BUTTON_H, g->save ? "Save" : "Open", can ? 1 : 0) && can) ok_clicked = 1;
    bx -= 96 + 8;
    if (c_button(&g->w, &g->ui, bx, by, 96, C_BUTTON_H, "Cancel", 0)) g->result = 0;
    if (g->save) { if (name_field(g, lx, bx, by)) ok_clicked = 1; }
    else if (g->types && *g->types) {
        char t[96];
        snprintf(t, sizeof(t), c_tr("Files: %s"), g->types);
        c_text(&g->w, lx + 16, by + 6, t, C_FONT_NORMAL, c_theme.text_dim);
    }
    if (g->ui.key == K_ESC) { g->result = 0; g->ui.key = 0; }
    if (g->ui.key == K_ENTER && !g->save && g->sel >= 0) {
        if (ents[g->sel].dir) *chosen_row = g->sel, g->last_click_row = g->sel, g->last_click = c_millis();
        else ok_clicked = 1;
        g->ui.key = 0;
    }
    return ok_clicked;
}

/* a row was clicked: chosen; twice: into the folder, or (Open) the file is taken */
static int row_clicked(Dialog *g, int chosen_row) {
    unsigned long long now = c_millis();
    int twice = chosen_row == g->last_click_row && now - g->last_click < C_DOUBLE_CLICK;
    g->last_click = now; g->last_click_row = chosen_row;
    g->sel = chosen_row;
    if (ents[g->sel].dir) {
        if (twice || g->ui.key == K_ENTER) {
            char p[256];
            join(p, sizeof(p), g->dir, ents[g->sel].name);
            snprintf(g->dir, sizeof(g->dir), "%s", p);
            read_dir(g->dir, g->save ? 0 : g->types); g->sel = -1; g->scroll = 0; g->last_click_row = -1;
        }
    } else {
        if (g->save) { snprintf(g->name, sizeof(g->name), "%s", ents[g->sel].name); g->fresh = 0; g->ext[0] = 0; }
        else if (twice) return 1;
    }
    return 0;
}

/* Open or Save asked for: the path into out (Save: asks first when the file is there) */
static void take(Dialog *g) {
    char p[400];
    if (g->save) {
        if (strchr(g->name, '/')) c_notify("A name cannot contain \"/\"");
        else {
            if (g->ext[0] && !strchr(g->name, '.') && strlen(g->name) + strlen(g->ext) < sizeof(g->name)) strcat(g->name, g->ext);
            join(p, sizeof(p), g->dir, g->name);
            if ((int)strlen(p) >= g->max) c_notify("That name is too long");
            else { snprintf(g->out, (size_t)g->max, "%s", p); if (exists(p)) g->confirm = 1; else g->result = 1; }
        }
    } else if (g->sel >= 0) {
        join(p, sizeof(p), g->dir, ents[g->sel].name);
        if ((int)strlen(p) >= g->max) c_notify("That path is too long");
        else { snprintf(g->out, (size_t)g->max, "%s", p); g->result = 1; }
    }
}

/* wait for the next event and take it in */
static void dialog_wait(Dialog *g) {
    CEvent e;
    for (;;) {
        if (!c_dialog_event(&g->w, &e, (g->ui.focus && !g->confirm) ? 530 : -1)) break;      /* (cursor blinks) */
        if (e.type == EV_CLOSE) { g->result = 0; break; }
        if (e.type == EV_RESIZE) c_window_resize(&g->w, e.x, e.y);
        if (e.type == EV_WHEEL) {
            int list_h2 = g->w.h - BOTTOM - (C_TOOLBAR_H + 4), maxs = ent_n * ROW - list_h2 + 8;
            g->scroll -= e.wheel * ROW * 2;
            if (g->scroll > maxs) g->scroll = maxs;
            if (g->scroll < 0) g->scroll = 0;
        }
        if (e.type == EV_KEY && !g->confirm && !g->new_folder && !(g->save && g->ui.focus == 1 && e.key != K_UP && e.key != K_DOWN)) {
            if (e.key == K_UP || e.key == K_DOWN) {
                int d = e.key == K_UP ? -1 : 1, n = g->sel;
                do n += d; while (n >= 0 && n < ent_n && !ents[n].ok);
                if (n >= 0 && n < ent_n) {
                    g->sel = n;
                    if (g->save && !ents[g->sel].dir) snprintf(g->name, sizeof(g->name), "%s", ents[g->sel].name);
                    if (g->sel * ROW < g->scroll) g->scroll = g->sel * ROW;
                    if ((g->sel + 1) * ROW > g->scroll + g->w.h - BOTTOM - C_TOOLBAR_H - 8) g->scroll = (g->sel + 1) * ROW - (g->w.h - BOTTOM - C_TOOLBAR_H - 8);
                }
                e.key = 0;
            }
        }
        c_ui_event(&g->ui, &e);
        break;
    }
}

/* one frame: drawn, then what happened */
static void dialog_frame(Dialog *g) {
    int lx = C_SIDEBAR_W, top, list_top, ok_clicked = 0, place, chosen_row;
    c_fill(&g->w, 0, 0, g->w.w, g->w.h, c_theme.background);
    top = dialog_top(g, lx, &place);
    list_top = top + 4;
    chosen_row = dialog_list(g, lx, list_top, g->w.h - BOTTOM - list_top);
    c_fill(&g->w, lx, g->w.h - BOTTOM, g->w.w - lx, 1, c_theme.line);
    {
        int by = g->w.h - BOTTOM + (BOTTOM - C_BUTTON_H) / 2, bx = g->w.w - 16;
        if (g->confirm) bar_confirm(g, lx, bx, by);
        else if (g->new_folder) bar_new_folder(g, lx, by);
        else ok_clicked = bar_normal(g, lx, bx, by, &chosen_row);
    }
    if (place >= 0) { snprintf(g->dir, sizeof(g->dir), "%s", places[place].path); mkdir(g->dir, 0755); read_dir(g->dir, g->save ? 0 : g->types); g->sel = -1; g->scroll = 0; }
    if (chosen_row >= 0 && row_clicked(g, chosen_row)) ok_clicked = 1;
    if (ok_clicked && g->result < 0) take(g);
}

static int run_dialog(CWindow *parent, int save, const char *title, const char *types,
                      const char *suggested, char *out, int max) {
    Dialog g;
    int was_transparent = parent ? (parent->flags & WINDOW_TRANSPARENT) : 0;
    (void)was_transparent;
    memset(&g, 0, sizeof(g));
    g.save = save; g.types = types; g.out = out; g.max = max;
    snprintf(g.dir, sizeof(g.dir), "/documents");
    g.sel = -1; g.result = -1; g.last_click_row = -1;
    start_folder(&g, suggested);
    if (c_dialog_open()) return 0;
    if (c_window_open(&g.w, 680, 440, title ? title : (save ? "Save" : "Open"), WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 0;
    if (save) { g.ui.focus = 1; g.fresh = g.name[0] != 0; }
    c_dialog_begin();
    read_dir(g.dir, save ? 0 : types);
    while (g.result < 0) {
        dialog_frame(&g);
        c_ui_end(&g.ui);
        c_present(&g.w);
        if (g.result >= 0) break;
        dialog_wait(&g);
    }
    c_window_close(&g.w);
    c_dialog_end();
    c_theme_load();
    if (g.result == 1) {
        char d[256];
        const char *s = strrchr(out, '/');
        int n = s ? (int)(s - out) : 0;
        if (n > 0 && n < (int)sizeof(d)) { memcpy(d, out, (size_t)n); d[n] = 0; c_pref_set_text("dialog_folder", d); }
    }
    if (parent) c_present(parent);
    return g.result == 1;
}

int c_open_dialog(CWindow *parent, const char *title, const char *types, char *out, int max) {
    return run_dialog(parent, 0, title, types, 0, out, max);
}
int c_save_dialog(CWindow *parent, const char *title, const char *suggested, char *out, int max) {
    return run_dialog(parent, 1, title, 0, suggested, out, max);
}

/* --- The password window -------------------------------------------------------------------------
   Every "only with the sudo password" of every app comes here: one small window of its own, in front, a lock,
   the question, the field, Cancel and OK. Like the Open window it runs until it is answered, and the app's
   own window waits meanwhile. 1 = may (the password was right, or none is needed now), 3 = cancelled. */
int c_sudo_window(const char *title, const char *text) {
    static char pw[130];
    char note[120] = "";
    CWindow w;
    CUi ui;
    CEvent e;
    int a = 0, first = c_sudo(0, 0) == 1, H = text ? 248 : 220;
    if (c_sudo(0, 0) == 0) return 1;                    /* allowed for a while already */
    if (c_window_open(&w, 460, H, c_tr("Password"), WINDOW_TRANSPARENT) < 0) return 3;
    c_window_action(w.id, WA_ACTIVATE);
    memset(&ui, 0, sizeof(ui));
    memset(pw, 0, sizeof(pw));
    c_dialog_begin();
    while (!a) {
        int y = 24, ok;
        c_fill(&w, 0, 0, w.w, w.h, c_theme.background);
        c_draw_icon(&w, 24, y, 44, C_SYM_LOCK, C_ICON_TILE, C_RGB(88, 86, 214));
        c_clip(&w, 84, 0, w.w - 104, w.h);
        c_text(&w, 84, y + 2, c_tr(title), C_FONT_BOLD, c_theme.text);
        if (text) c_text_wrap(&w, 84, y + 26, w.w - 108, c_tr(text), C_FONT_NORMAL, c_theme.text_dim);
        c_clip(&w, 0, 0, 0, 0);
        y = text ? 100 : 76;
        c_text(&w, 24, y, c_tr(first ? "Choose a sudo password (at least 4 characters):" : "The sudo password:"), C_FONT_NORMAL, c_theme.text_dim);
        ui.focus = C_ASK_SUDO_FIELD;
        ok = c_password_field(&w, &ui, C_ASK_SUDO_FIELD, 24, y + 24, w.w - 48, pw, sizeof(pw), "Password");
        if (note[0]) c_text(&w, 24, y + 66, note, C_FONT_NORMAL, C_COLOR_BAD);
        if (c_button(&w, &ui, w.w - 124, H - 52, 100, 32, "OK", 1)) ok = 1;
        if (c_button(&w, &ui, w.w - 236, H - 52, 100, 32, "Cancel", 0) || ui.key == K_ESC) a = 3;
        if (ok && !a) {
            int r = !first ? c_sudo(pw, 0) : strlen(pw) >= 4 ? c_sudo(0, pw) : -2;
            if (r == 0) a = 1;
            else snprintf(note, sizeof(note), "%s", r == -2 ? c_tr("At least 4 characters, please.") : c_sudo_text(r));
            memset(pw, 0, sizeof(pw));
        }
        c_ui_end(&ui);
        c_present(&w);
        if (a) break;
        if (!c_dialog_event(&w, &e, -1)) continue;
        if (e.type == EV_CLOSE) { a = 3; break; }
        c_ui_event(&ui, &e);
    }
    memset(pw, 0, sizeof(pw));
    c_dialog_end();
    c_window_close(&w);
    return a;
}

/* A question in a small window of its own, in front: for apps whose window lies under the others (the desktop,
   the bars -- c_ask picks this by itself). 1 = yes, 2 = no, 3 = cancelled */
int c_ask_window(const char *title, const char *text, const char *yes, const char *no) {
    CWindow w;
    CUi ui;
    CEvent e;
    int a = 0, H = text ? 168 : 140;
    if (c_window_open(&w, 460, H, c_tr(title), WINDOW_TRANSPARENT) < 0) return 3;
    c_window_action(w.id, WA_ACTIVATE);
    memset(&ui, 0, sizeof(ui));
    c_dialog_begin();
    while (!a) {
        c_fill(&w, 0, 0, w.w, w.h, c_theme.background);
        c_clip(&w, 24, 0, w.w - 48, w.h);
        c_text(&w, 24, 24, c_tr(title), C_FONT_BOLD, c_theme.text);
        if (text) c_text_wrap(&w, 24, 50, w.w - 48, c_tr(text), C_FONT_NORMAL, c_theme.text_dim);
        c_clip(&w, 0, 0, 0, 0);
        if (yes && (c_button(&w, &ui, w.w - 124, H - 52, 100, 32, yes, 1) || ui.key == K_ENTER)) a = 1;
        else if (no && c_button(&w, &ui, w.w - 236, H - 52, 106, 32, no, 0)) a = 2;
        else if (c_button(&w, &ui, 24, H - 52, 100, 32, "Cancel", 0) || ui.key == K_ESC) a = 3;
        c_ui_end(&ui);
        c_present(&w);
        if (a) break;
        if (!c_dialog_event(&w, &e, -1)) continue;
        if (e.type == EV_CLOSE) { a = 3; break; }
        c_ui_event(&ui, &e);
    }
    c_dialog_end();
    c_window_close(&w);
    return a;
}
