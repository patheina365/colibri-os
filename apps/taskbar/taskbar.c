/* Taskbar -- the top bar, the dock and the start panel.
   A normal program with WINDOW_PANEL windows (no frame, always on top).
   The system draws the glass under transparent panels; we draw only the content.
   If it crashes, the system shows its own simple bar and starts it again.

   Top bar:     Colibri button (a small menu: lock, restart, shut down), the
                front app's menus (like on the Mac: File, Edit, ...), clock
   Dock:        the apps the user keeps there (dragged in from the start
                panel, saved per user), then the other open apps behind a
                thin line; a dot shows which ones are open; click = open,
                bring to front or minimize; right click = a small menu
                (Remove from Dock / Keep in Dock, Quit)
   Start panel: all apps as a grid; Lock, Restart, Shut down. A new app shows
                up here only; drag it to the dock to keep it there. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dirent.h>
#include <math.h>
#include <colibri.h>

#define TOP_H 32
static int dock_icon = 52;      /* Settings > Appearance > Dock size (SET_DOCK_SIZE) */
#define DOCK_ICON dock_icon
#define DOCK_H (dock_icon + 22)
#define DOCK_GAP (dock_icon * 12 / 52)
#define START_W 620
#define START_H 470
#define MAX_APPS 48
#define MAX_WINDOWS 64

#define JUMP 22                 /* free room above the dock: icons jump into it while their app starts */
#define LABEL 34                /* above that: the name of the app under the mouse */
#define ROOM (JUMP + LABEL)

#define MENU_W 210
#define MENU_ROW 34
#define MENU_H (8 + 3 * MENU_ROW + 8)

static CWindow top, dock, start, menu, drop;
static int start_open, menu_open;
static int sw, sh;
static CUi ui_top, ui_dock, ui_start, ui_menu, ui_drop;

typedef struct {
    char dir[32];               /* folder name, e.g. "calculator" */
    char name[48];              /* shown name */
    char sub[96];               /* what it is (subtitle.txt): shown in the start panel when the mouse is on it */
    uint32_t *icon, *icon_big;  /* DOCK_ICON and 64 px */
} App;
static App apps[MAX_APPS];
static int app_count;

static CWindowInfo wins[MAX_WINDOWS];
static int win_count;

/* apps that were started and have no window yet: their icon jumps */
#define MAX_LAUNCH 6
static struct { char dir[32]; unsigned long long since, end; } launching[MAX_LAUNCH];   /* end: last jump lands then */

/* smooth movement: every icon eases towards where it should be */
static float lift[MAX_APPS + 1];
static int animating;

/* --- Data ----------------------------------------------------------------- */
static int app_compare(const void *a, const void *b) { return strcasecmp(((const App *)a)->name, ((const App *)b)->name); }

static void load_apps(void) {
    DIR *d = opendir("/apps");
    struct dirent *e;
    for (int i = 0; i < app_count; i++) { free(apps[i].icon); free(apps[i].icon_big); }
    app_count = 0;
    if (!d) return;
    while ((e = readdir(d)) && app_count < MAX_APPS) {
        char p[300], n[64];
        FILE *f;
        App *a = &apps[app_count];
        if (e->d_name[0] == '.' || e->d_type != DT_DIR) continue;
        snprintf(p, sizeof(p), "/apps/%s", e->d_name);
        if (!c_is_app_dir(p)) continue;
        snprintf(n, sizeof(n), "/apps/%s/hidden", e->d_name);
        if ((f = fopen(n, "r"))) { fclose(f); continue; }       /* shell parts like this taskbar */
        memset(a, 0, sizeof(*a));
        snprintf(a->dir, sizeof(a->dir), "%s", e->d_name);
        c_app_title(a->dir, a->name, sizeof(a->name));
        c_app_subtitle(a->dir, a->sub, sizeof(a->sub));
        a->icon = c_load_app_icon(p, DOCK_ICON);
        a->icon_big = c_load_app_icon(p, 64);
        app_count++;
    }
    closedir(d);
    qsort(apps, app_count, sizeof(App), app_compare);
}

static int app_index(const char *dir) {
    for (int i = 0; i < app_count; i++) if (!strcmp(apps[i].dir, dir)) return i;
    return -1;
}

/* --- The apps kept in the dock ---------------------------------------------
   Their folder names in order, saved per user in the settings store:
   "taskbar.dock_<user>_0", "_1" ... (a setting holds at most 200 letters)
   and "taskbar.dock_<user>_n" = how many parts. Nothing saved yet (the first
   start with this dock, or a new user): every app there is now is kept, so
   nobody loses the dock they had. A new app is not added by itself. */
#define PIN_PART 190
#define PIN_PARTS 10
static char pins[MAX_APPS][32];
static int pin_count, pins_loaded;
static char pin_user[25];

static int pin_index(const char *dir) {
    for (int i = 0; i < pin_count; i++) if (!strcmp(pins[i], dir)) return i;
    return -1;
}

static void pin_key(char *out, int max, int part) {         /* part -1: the count */
    if (part < 0) snprintf(out, max, "dock_%s_n", pin_user);
    else snprintf(out, max, "dock_%s_%d", pin_user, part);
}

static void pins_save(void) {
    char key[48], part[PIN_PART + 1];
    int parts = 0, len = 0;
    for (int i = 0; i < pin_count; i++) {
        int l = (int)strlen(pins[i]);
        if (len && len + 1 + l > PIN_PART) { pin_key(key, sizeof(key), parts++); c_pref_set_text(key, part); len = 0; }
        len += snprintf(part + len, sizeof(part) - len, "%s%s", len ? "," : "", pins[i]);
    }
    if (len && parts < PIN_PARTS) { pin_key(key, sizeof(key), parts++); c_pref_set_text(key, part); }
    for (int i = parts; i < PIN_PARTS; i++) { pin_key(key, sizeof(key), i); c_pref_delete(key); }   /* old leftovers */
    pin_key(key, sizeof(key), -1);
    c_pref_set_int(key, C_PREF_INT, parts);
}

static void user_now(char *out) {                           /* the signed-in user, fit for a setting's name */
    char name[48];
    int n = 0;
    if (c_whoami(name, sizeof(name)) != 0 || !name[0]) snprintf(name, sizeof(name), "all");
    for (const char *s = name; *s && n < 24; s++)
        out[n++] = (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') ? *s : '_';
    out[n] = 0;
}

static void pins_load(void) {
    char key[48], part[PIN_PART + 8];
    long long parts;
    pin_count = 0;
    pin_key(key, sizeof(key), -1);
    parts = c_pref_int(key, -1);
    if (parts < 0) {                                        /* the first time: the dock stays as it was */
        if (!app_count) return;                             /* (no apps to see yet: try again later) */
        for (int i = 0; i < app_count; i++) snprintf(pins[pin_count++], sizeof(pins[0]), "%s", apps[i].dir);
        pins_save();
    } else for (int p = 0; p < parts && p < PIN_PARTS; p++) {
        char *s = part;
        pin_key(key, sizeof(key), p);
        if (c_pref_text(key, part, sizeof(part)) != 0) continue;
        while (*s && pin_count < MAX_APPS) {
            char *end = strchr(s, ',');
            if (end) *end = 0;
            if (*s && pin_index(s) < 0) snprintf(pins[pin_count++], sizeof(pins[0]), "%s", s);
            if (!end) break;
            s = end + 1;
        }
    }
    pins_loaded = 1;
}

/* after the app list changed (or someone else signed in) */
static void pins_refresh(void) {
    char user[25];
    int gone = 0;
    user_now(user);
    if (!pins_loaded || strcmp(user, pin_user)) {
        snprintf(pin_user, sizeof(pin_user), "%s", user);
        pins_load();
        return;
    }
    if (!app_count) return;
    for (int i = 0; i < pin_count; i++)                     /* removed from the PC: out of the dock too */
        if (app_index(pins[i]) < 0) { memmove(pins[i], pins[i + 1], (size_t)(pin_count - i - 1) * sizeof(pins[0])); pin_count--; i--; gone = 1; }
    if (gone) pins_save();
}

static void load_windows(void) { win_count = c_windows(wins, MAX_WINDOWS); if (win_count < 0) win_count = 0; }

static const CWindowInfo *focused(void) {
    for (int i = 0; i < win_count; i++) if (wins[i].focused && !wins[i].minimized) return &wins[i];
    return 0;
}

static int is_launching(const char *dir) {
    for (int i = 0; i < MAX_LAUNCH; i++) if (launching[i].since && !strcmp(launching[i].dir, dir)) return i;
    return -1;
}

static void launch(const App *a) {
    int k = 0;
    if (is_launching(a->dir) >= 0) return;                  /* already on its way */
    if (c_spawn_app(a->dir, 0) < 0) return;
    for (int i = 0; i < MAX_LAUNCH; i++) if (!launching[i].since) { k = i; break; }
    snprintf(launching[k].dir, sizeof(launching[k].dir), "%s", a->dir);
    launching[k].since = c_millis();
    launching[k].end = 0;
}

/* Dock click: not open -> start; open but not in front -> bring to front;
   already in front -> minimize */
static void app_clicked(const App *a) {
    const CWindowInfo *f = focused(), *first = 0;
    for (int i = 0; i < win_count; i++) if (!strcmp(wins[i].app, a->dir)) { first = &wins[i]; break; }
    if (!first) { launch(a); return; }
    if (f && !strcmp(f->app, a->dir)) { c_window_action(f->id, WA_MINIMIZE); return; }
    for (int i = 0; i < win_count; i++) if (!strcmp(wins[i].app, a->dir)) c_window_action(wins[i].id, WA_ACTIVATE);
}

static int app_running(const App *a) {
    for (int i = 0; i < win_count; i++) if (!strcmp(wins[i].app, a->dir)) return 1;
    return 0;
}

/* --- Start panel ---------------------------------------------------------- */
static void menu_toggle(void);

static void start_toggle(void) {
    if (start_open) { c_window_close(&start); start_open = 0; return; }
    if (menu_open) menu_toggle();
    if (c_window_open(&start, START_W, START_H, "Start", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return;
    c_window_move(&start, (sw - START_W) / 2, sh - DOCK_H - 22 - START_H);
    memset(&ui_start, 0, sizeof(ui_start));
    ui_start.mx = ui_start.my = -1;
    start_open = 1;
}

#define START_COLS 6
#define CELL_W ((START_W - 40) / START_COLS)
#define CELL_H 104

static int start_app_at(int x, int y) {                     /* which app is at this point of the start panel */
    for (int i = 0; i < app_count; i++) {
        int cx = 20 + (i % START_COLS) * CELL_W, cy = 64 + (i / START_COLS) * CELL_H;
        if (x >= cx + 4 && x < cx + CELL_W - 4 && y >= cy && y < cy + CELL_H - 8) return i;
    }
    return -1;
}

/* a button as wide as its word in the language now (c_button writes it bold), at least min */
static int button_w(const char *label, int min) {
    int w = c_text_width(c_tr(label), C_FONT_BOLD) + 28;
    return w > min ? w : min;
}

static void draw_start(void) {
    const int cols = START_COLS, cell_w = CELL_W, cell_h = CELL_H;
    const char *hint = c_tr("Drag an app to the dock to keep it there");
    char about[160];
    int pointed = start_app_at(ui_start.mx, ui_start.my);
    c_fill(&start, 0, 0, start.w, start.h, C_RGBA(0, 0, 0, 0));      /* the system draws the glass below */
    c_text(&start, 24, 20, c_tr("Apps"), C_FONT_LARGE, c_theme.text);
    if (pointed >= 0 && apps[pointed].sub[0]) {                 /* the app under the mouse says what it is (its cell is too small) */
        snprintf(about, sizeof(about), "%s \xE2\x80\x94 %s", apps[pointed].name, apps[pointed].sub);
        hint = about;
    }
    c_text(&start, START_W - 24 - c_text_width(hint, C_FONT_NORMAL), 30, hint, C_FONT_NORMAL, c_theme.text_dim);
    for (int i = 0; i < app_count; i++) {
        int x = 20 + (i % cols) * cell_w, y = 64 + (i / cols) * cell_h;
        int ix = x + (cell_w - 64) / 2, tw;
        char name[48];
        int hover = c_ui_hover(&ui_start, x + 4, y, cell_w - 8, cell_h - 8);
        if (hover) c_round_rect(&start, x + 4, y, cell_w - 8, cell_h - 8, 12, c_theme.surface);
        if (apps[i].icon_big) c_image(&start, ix, y + 8, 64, 64, apps[i].icon_big);
        else c_draw_app_letter_icon(&start, ix, y + 8, 64, apps[i].name);
        snprintf(name, sizeof(name), "%s", apps[i].name);
        while ((tw = c_text_width(name, C_FONT_NORMAL)) > cell_w - 8 && strlen(name) > 3) {
            size_t n = strlen(name) - 1;
            while (n > 0 && ((unsigned char)name[n] & 0xC0) == 0x80) n--;      /* a whole UTF-8 letter (Ü ...) */
            name[n] = 0;
        }
        c_text(&start, x + (cell_w - tw) / 2, y + 78, name, C_FONT_NORMAL, c_theme.text);
        if (hover && ui_start.clicked) { launch(&apps[i]); start_toggle(); return; }
    }
    if (!app_count) c_text(&start, 24, 70, c_tr("No apps yet (folder \\COLIBRI\\APPS on the stick)."), C_FONT_NORMAL, c_theme.text_dim);
    c_fill(&start, 20, START_H - 58, START_W - 40, 1, c_theme.line);
    {                                                       /* the buttons as wide as their words (German is longer) */
        int w_off = button_w("Shut down", 100), w_re = button_w("Restart", 100), w_lock = button_w("Lock", 100);
        int x_off = START_W - 24 - w_off, x_re = x_off - 12 - w_re, x_lock = x_re - 12 - w_lock;
        c_clip(&start, 0, 0, x_lock - 12, START_H);
        c_text(&start, 24, START_H - 40, c_tr("Ctrl+Alt+L locks the screen"), C_FONT_NORMAL, c_theme.text_dim);
        c_clip(&start, 0, 0, 0, 0);
        if (c_button(&start, &ui_start, x_lock, START_H - 46, w_lock, 32, "Lock", 0)) { start_toggle(); c_lock(); return; }
        if (c_button(&start, &ui_start, x_re, START_H - 46, w_re, 32, "Restart", 0)) c_reboot();
        if (c_button(&start, &ui_start, x_off, START_H - 46, w_off, 32, "Shut down", 1)) c_power_off();
    }
}

/* --- The Colibri menu (top left) ------------------------------------------- */
static void menu_toggle(void) {
    if (menu_open) { c_window_close(&menu); menu_open = 0; return; }
    if (start_open) start_toggle();
    if (c_window_open(&menu, MENU_W, MENU_H, "Colibri menu", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return;
    c_window_move(&menu, 6, TOP_H + 4);
    memset(&ui_menu, 0, sizeof(ui_menu));
    ui_menu.mx = ui_menu.my = -1;
    menu_open = 1;
}

static void draw_menu(void) {
    static const char *items[3] = { "Lock screen", "Restart", "Shut down" };
    c_fill(&menu, 0, 0, menu.w, menu.h, C_RGBA(0, 0, 0, 0));        /* the system draws the glass below */
    for (int i = 0; i < 3; i++) {
        int y = 8 + i * MENU_ROW;
        int hover = c_ui_hover(&ui_menu, 6, y, MENU_W - 12, MENU_ROW);
        if (hover) c_round_rect(&menu, 6, y, MENU_W - 12, MENU_ROW, 8, c_theme.accent);
        c_text(&menu, 18, y + 8, c_tr(items[i]), C_FONT_NORMAL, hover ? C_RGB(255, 255, 255) : c_theme.text);
        if (hover && ui_menu.clicked) {
            menu_toggle();
            if (i == 0) c_lock();
            else if (i == 1) c_reboot();
            else c_power_off();
            return;
        }
    }
}

/* --- The menu bar: the front app's menus (like on the Mac) ----------------
   The app lists them with c_menu_set; a chosen item goes back to it as
   EV_MENU. The first menu is the app itself (minimize, quit). */
#define MAX_MENUS 8
#define MAX_ITEMS 24
#define ITEM_H 30
#define SEP_H 11
typedef struct { char item[48], keys[24]; int id; } MItem;
typedef struct { char title[32]; int x, w, n; MItem items[MAX_ITEMS]; } Menu;
#define CAP_MENU MAX_MENUS              /* the menu of the red sign (somebody sees the screen) */
static Menu menus[MAX_MENUS + 1];
static int cap_handle;                  /* ... and whose it is */
static int menu_count, menus_for = -2, drop_open = -1;
static char menu_raw[4096];

static Menu *menu_named(const char *title) {
    for (int i = 0; i < menu_count; i++) if (!strcmp(menus[i].title, title)) return &menus[i];
    if (menu_count == MAX_MENUS) return 0;
    memset(&menus[menu_count], 0, sizeof(Menu));
    snprintf(menus[menu_count].title, sizeof(menus[0].title), "%s", title);
    return &menus[menu_count++];
}

static void menu_add(Menu *m, const char *item, const char *keys, int id) {
    if (!m || m->n == MAX_ITEMS) return;
    snprintf(m->items[m->n].item, sizeof(m->items[0].item), "%s", item);
    snprintf(m->items[m->n].keys, sizeof(m->items[0].keys), "%s", keys);
    m->items[m->n++].id = id;
}

static const char *app_name_of(const CWindowInfo *f) {
    for (int i = 0; i < app_count; i++) if (!strcmp(apps[i].dir, f->app)) return apps[i].name;
    return f->title;
}

static void drop_close(void) {
    if (drop_open >= 0) c_window_close(&drop);
    drop_open = -1;
}

/* the front app's menus; again when they changed: another app in front, the app sent new ones
   (it does so when the language changes), or the language itself (the first menu is ours) */
static char menu_seen[4096];
static int menus_lang = -1;
static void load_menus(void) {
    const CWindowInfo *f = focused();
    char quit[64];
    int id = f ? f->id : -1, got = f ? c_menu_get(f->id, menu_raw, sizeof(menu_raw)) : 0;
    if (got <= 0) menu_raw[0] = 0;
    if (id == menus_for && menus_lang == c_language() && !strcmp(menu_raw, menu_seen)) return;
    menus_for = id;
    menus_lang = c_language();
    memcpy(menu_seen, menu_raw, sizeof(menu_seen));
    drop_close();
    menu_count = 0;
    if (!f) return;
    {
        Menu *m = menu_named(app_name_of(f));
        snprintf(quit, sizeof(quit), c_tr("Quit %s"), app_name_of(f));
        menu_add(m, c_tr("Minimize"), "", -1);
        menu_add(m, "-", "", 0);
        menu_add(m, quit, "Alt+F4", -2);
    }
    if (got > 0) {
        for (char *line = menu_raw, *next; line && *line; line = next) {
            char *f1, *f2, *f3;
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            f1 = strchr(line, '\t'); if (!f1) continue; *f1++ = 0;
            f2 = strchr(f1, '\t'); if (!f2) continue; *f2++ = 0;
            f3 = strchr(f2, '\t'); if (!f3) continue; *f3++ = 0;
            menu_add(menu_named(line), f1, f2, atoi(f3));
        }
    }
}

static int menu_height(const Menu *m) {
    int h = 12;
    for (int i = 0; i < m->n; i++) h += strcmp(m->items[i].item, "-") ? ITEM_H : SEP_H;
    return h;
}

static void drop_show(int k) {
    Menu *m = &menus[k];
    int w = 180;
    drop_close();
    if (menu_open) { c_window_close(&menu); menu_open = 0; }
    if (start_open) { c_window_close(&start); start_open = 0; }
    for (int i = 0; i < m->n; i++) {
        int need = c_text_width(m->items[i].item, C_FONT_NORMAL) + 44 + (m->items[i].keys[0] ? c_text_width(m->items[i].keys, C_FONT_NORMAL) + 28 : 0);
        if (need > w) w = need;
    }
    if (c_window_open(&drop, w, menu_height(m), "Menu", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return;
    c_window_move(&drop, m->x - 6 + w > top.w - 6 ? top.w - 6 - w : m->x - 6, TOP_H + 2);    /* (the red sign stands far right) */
    memset(&ui_drop, 0, sizeof(ui_drop));
    ui_drop.mx = ui_drop.my = -1;
    drop_open = k;
}

/* A menu in its own panel window (the menu bar's and the dock's): the chosen item, -1 = none */
static int draw_menu_panel(CWindow *w, CUi *ui, const Menu *m) {
    int y = 6;
    c_fill(w, 0, 0, w->w, w->h, C_RGBA(0, 0, 0, 0));                 /* the system draws the glass below */
    for (int i = 0; i < m->n; i++) {
        const MItem *it = &m->items[i];
        int hover;
        if (!strcmp(it->item, "-")) {
            c_fill(w, 12, y + SEP_H / 2, w->w - 24, 1, c_theme.line);
            y += SEP_H;
            continue;
        }
        hover = c_ui_hover(ui, 6, y, w->w - 12, ITEM_H);
        if (hover) c_round_rect(w, 6, y, w->w - 12, ITEM_H, 7, c_theme.accent);
        c_text(w, 18, y + 6, it->item, C_FONT_NORMAL, hover ? C_RGB(255, 255, 255) : c_theme.text);
        if (it->keys[0])
            c_text_right(w, w->w - 18, y + 6, it->keys, C_FONT_NORMAL, hover ? C_RGB(255, 255, 255) : c_theme.text_dim);
        if (hover && ui->clicked) return i;
        y += ITEM_H;
    }
    return -1;
}

static void draw_drop(void) {
    int i = draw_menu_panel(&drop, &ui_drop, &menus[drop_open]);
    if (i >= 0 && drop_open == CAP_MENU) {
        int id = menus[CAP_MENU].items[i].id;
        drop_close();
        if (id == 1) c_spawn_with("/system/core/capture/Capture.app", "show");    /* frames what it sees */
        if (id == 2) c_syscall(SYS_CAPTURE, C_CAP_STOP, cap_handle, 0, 0, 0);
    } else if (i >= 0) {
        int id = menus[drop_open].items[i].id, win = menus_for;
        drop_close();
        if (id == -1) c_window_action(win, WA_MINIMIZE);
        else if (id == -2) c_window_action(win, WA_CLOSE);
        else c_menu_pick(win, id);
    }
}

/* --- WiFi menu (top right, like on the Mac) -------------------------------------
   The fan in the bar shows the signal; a click opens the list of networks.
   A network with a lock asks for its password in a small window. */
#define WIFI_W 320
#define WIFI_ROW 34
#define WIFI_MAX 10
static CWindow wifi, ask;
static CUi ui_wifi, ui_ask;
static int wifi_open, ask_open;
static CWifiStatus wst;
static CNetInfo wnet;
static CWifiNet wnets[WIFI_MAX];
static int wnet_count;
static unsigned long long wifi_polled;
static char ask_name[33], ask_pw[64], wifi_msg[160];
static unsigned long long join_since;
static char join_name[33];
static int wifi_icon_x = -1;

static unsigned long long now_ms(void) { CSysInfo i; c_sysinfo(&i); return i.uptime_ms; }
static int wifi_level(int signal) { return signal >= 66 ? 3 : signal >= 40 ? 2 : 1; }

static int wifi_poll(void) {                    /* 1 = something to show changed */
    CWifiStatus old = wst;
    CNetInfo oldn = wnet;
    int oldc = wnet_count;
    if (c_wifi_status(&wst) < 0) memset(&wst, 0, sizeof(wst));
    c_net_info(&wnet);
    wnet_count = wifi_open ? c_wifi_networks(wnets, WIFI_MAX) : wnet_count;
    wifi_polled = now_ms();
    if (join_name[0]) {                         /* joining: did it work? */
        if (wst.state == 4 && !strcmp(wst.ssid, join_name)) { join_name[0] = 0; wifi_msg[0] = 0; }
        else if (now_ms() - join_since > 25000) {
            snprintf(wifi_msg, sizeof(wifi_msg), c_tr("Could not join \"%s\". Wrong password?"), join_name);
            join_name[0] = 0;
        }
    }
    return memcmp(&old, &wst, sizeof(wst)) || oldn.state != wnet.state || oldn.ip != wnet.ip || oldc != wnet_count || wifi_open;
}

static int wifi_height(void) {
    int h = 12 + 40;                                        /* "Wi-Fi" + switch */
    if (wnet.state && !wnet.wifi) h += WIFI_ROW + 8;        /* the cable */
    if (wst.card == 2 && !wst.off) h += 28 + (wnet_count ? wnet_count : 1) * WIFI_ROW;
    else h += 44;
    if (wifi_msg[0]) h += 26;
    return h + 12 + 1 + WIFI_ROW + 8;
}

static void wifi_close(void) {
    if (wifi_open) c_window_close(&wifi);
    wifi_open = 0;
}

/* The small windows under the bar's right side (Wi-Fi, Sound; the caller closes the other one): the menus
   close. 0 = it opened */
static void sound_close(void);
static int panel_show(CWindow *win, CUi *ui, int w, int h, const char *title) {
    drop_close();
    if (menu_open) { c_window_close(&menu); menu_open = 0; }
    if (start_open) { c_window_close(&start); start_open = 0; }
    if (c_window_open(win, w, h, title, WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return -1;
    c_window_move(win, sw - w - 8, TOP_H + 4);
    memset(ui, 0, sizeof(*ui));
    ui->mx = ui->my = -1;
    return 0;
}
/* their last row: a line, then "... Settings ..." that opens that page of Settings. Returns 1 when clicked. */
static int panel_settings_row(CWindow *win, CUi *ui, int y, const char *label) {
    int hover;
    c_fill(win, 14, y, win->w - 28, 1, c_theme.line);
    y += 7;
    hover = c_ui_hover(ui, 6, y, win->w - 12, WIFI_ROW);
    if (hover) c_round_rect(win, 6, y, win->w - 12, WIFI_ROW, 7, c_theme.accent);
    c_text(win, 18, y + 8, c_tr(label), C_FONT_NORMAL, hover ? C_RGB(255, 255, 255) : c_theme.text);
    return hover && ui->clicked;
}

static void wifi_toggle(void) {
    if (wifi_open) { wifi_close(); return; }
    sound_close();
    wifi_open = 1;                                          /* (wifi_poll reads the list only while open) */
    wifi_poll();
    if (panel_show(&wifi, &ui_wifi, WIFI_W, wifi_height(), "Wi-Fi") < 0) wifi_open = 0;
}

static void wifi_join(const char *name, const char *pw) {
    snprintf(join_name, sizeof(join_name), "%s", name);
    join_since = now_ms();
    wifi_msg[0] = 0;
    if (c_wifi_join(name, pw) < 0) { snprintf(wifi_msg, sizeof(wifi_msg), c_tr("Could not start joining \"%s\"."), name); join_name[0] = 0; }
}

static void ask_close(void) {
    if (ask_open) c_window_close(&ask);
    ask_open = 0;
    memset(ask_pw, 0, sizeof(ask_pw));
}

static void ask_show(const char *name) {
    ask_close();
    snprintf(ask_name, sizeof(ask_name), "%s", name);
    if (c_window_open(&ask, 400, 200, "Wi-Fi password", WINDOW_TRANSPARENT) < 0) return;
    c_window_move(&ask, (sw - 400) / 2, sh / 3);
    memset(&ui_ask, 0, sizeof(ui_ask));
    ui_ask.mx = ui_ask.my = -1;
    ui_ask.focus = 1;                                       /* type right away */
    ask_open = 1;
}

static void draw_ask(void) {
    char t[96];
    int enter, join;
    c_fill(&ask, 0, 0, ask.w, ask.h, c_theme.background);
    c_draw_wifi(&ask, 24, 24, 40, 3, c_theme.accent, c_theme.accent);
    snprintf(t, sizeof(t), c_tr("\"%s\" needs a password."), ask_name);
    c_text(&ask, 80, 26, t, C_FONT_BOLD, c_theme.text);
    c_text(&ask, 80, 50, c_tr("Colibri remembers it for the next start."), C_FONT_NORMAL, c_theme.text_dim);
    enter = c_password_field(&ask, &ui_ask, 1, 80, 88, ask.w - 104, ask_pw, sizeof(ask_pw), "Password");
    {
        int wj = button_w("Join", 90), wc = button_w("Cancel", 90);
        if (c_button(&ask, &ui_ask, ask.w - 24 - wj - 12 - wc, ask.h - 52, wc, 32, "Cancel", 0) || ui_ask.key == K_ESC) { ask_close(); return; }
        join = c_button(&ask, &ui_ask, ask.w - 24 - wj, ask.h - 52, wj, 32, "Join", 1);
    }
    if ((enter || join) && strlen(ask_pw) >= 8) {
        wifi_join(ask_name, ask_pw);
        ask_close();
        return;
    }
    if ((enter || join) && ask_pw[0]) c_text(&ask, 80, 126, c_tr("A Wi-Fi password has at least 8 characters."), C_FONT_NORMAL, C_RGB(255, 69, 58));
}

static void wifi_row(int y, const CWifiNet *n, int current) {
    int hover = c_ui_hover(&ui_wifi, 6, y, wifi.w - 12, WIFI_ROW), joining = join_name[0] && !strcmp(join_name, n->ssid);
    CColor fg = hover ? C_RGB(255, 255, 255) : c_theme.text, dim = hover ? C_RGBA(255, 255, 255, 110) : c_theme.dark ? C_RGBA(255, 255, 255, 60) : C_RGBA(0, 0, 0, 45);
    int x = 14;
    if (hover) c_round_rect(&wifi, 6, y, wifi.w - 12, WIFI_ROW, 7, c_theme.accent);
    if (current) {                                          /* the network it is in: blue round plate, like on the Mac */
        c_circle(&wifi, x + 13, y + WIFI_ROW / 2, 13, hover ? C_RGBA(255, 255, 255, 60) : c_theme.accent);
        c_draw_wifi(&wifi, x + 4, y + WIFI_ROW / 2 - 9, 18, wifi_level(n->signal), C_RGB(255, 255, 255), C_RGBA(255, 255, 255, 90));
    } else {
        c_circle(&wifi, x + 13, y + WIFI_ROW / 2, 13, hover ? C_RGBA(255, 255, 255, 40) : c_theme.surface);
        c_draw_wifi(&wifi, x + 4, y + WIFI_ROW / 2 - 9, 18, wifi_level(n->signal), fg, dim);
    }
    c_text(&wifi, x + 36, y + 8, n->ssid, current ? C_FONT_BOLD : C_FONT_NORMAL, fg);
    if (joining) c_text(&wifi, wifi.w - 18 - c_text_width(c_tr("Joining ..."), C_FONT_NORMAL), y + 8, c_tr("Joining ..."), C_FONT_NORMAL, hover ? fg : c_theme.text_dim);
    else if (n->secure) {                                   /* a small lock */
        int lx = wifi.w - 28, ly = y + WIFI_ROW / 2 - 6;
        CColor lc = hover ? fg : c_theme.text_dim;
        c_round_outline(&wifi, lx + 2, ly - 4, 8, 10, 4, lc);
        c_round_rect(&wifi, lx, ly + 2, 12, 9, 2, lc);
    }
    if (hover && ui_wifi.clicked && !current && !joining) {
        if (n->secure == 2) snprintf(wifi_msg, sizeof(wifi_msg), c_tr("\"%s\" uses WPA3 only: not possible yet."), n->ssid);
        else if (n->secure) { char name[33]; snprintf(name, sizeof(name), "%s", n->ssid); wifi_close(); ask_show(name); }
        else wifi_join(n->ssid, "");
    }
}

static void draw_wifi(void) {
    int y = 12, on = wst.card == 2 && !wst.off, value = on, h = wifi_height();
    if (h != wifi.h) { c_window_resize(&wifi, WIFI_W, h); }
    c_fill(&wifi, 0, 0, wifi.w, wifi.h, C_RGBA(0, 0, 0, 0));    /* the system draws the glass below */
    c_text(&wifi, 18, y + 8, c_tr(wst.card ? "Wi-Fi" : "Network"), C_FONT_BOLD, c_theme.text);
    if (wst.card && wst.card != 3 && c_switch(&wifi, &ui_wifi, wifi.w - 18 - 52, y + 4, &value)) {
        char t[256];
        if (value) {                                        /* switch on: starts the card and looks (takes a moment) */
            c_text(&wifi, 18, y + 44, c_tr("Switching on ..."), C_FONT_NORMAL, c_theme.text_dim);
            c_present(&wifi);
            c_wifi(1, t, sizeof(t));
        } else c_wifi_off();
        wifi_poll();
        return;
    }
    y += 40;
    if (wnet.state && !wnet.wifi) {                         /* the cable */
        CColor dot = wnet.state == 3 ? C_RGB(52, 199, 89) : wnet.state == 2 ? C_RGB(255, 159, 10) : C_RGB(142, 142, 147);
        c_circle(&wifi, 22, y + WIFI_ROW / 2, 5, dot);
        c_text(&wifi, 36, y + 8, c_tr("Ethernet (cable)"), C_FONT_NORMAL, c_theme.text);
        c_text(&wifi, wifi.w - 18 - c_text_width(c_tr(wnet.state == 3 ? "Connected" : wnet.state == 2 ? "Starting ..." : "No cable"), C_FONT_NORMAL), y + 8,
               c_tr(wnet.state == 3 ? "Connected" : wnet.state == 2 ? "Starting ..." : "No cable"), C_FONT_NORMAL, c_theme.text_dim);
        y += WIFI_ROW + 8;
    }
    if (!wst.card) { c_text(&wifi, 18, y + 12, c_tr("No Wi-Fi card in this PC."), C_FONT_NORMAL, c_theme.text_dim); y += 44; }
    else if (wst.card == 3) { c_text(&wifi, 18, y + 12, c_tr("The Wi-Fi card did not start."), C_FONT_NORMAL, C_RGB(255, 69, 58)); y += 44; }
    else if (!on) { c_text(&wifi, 18, y + 12, c_tr(wst.card == 1 ? "Wi-Fi is off." : "Wi-Fi is off."), C_FONT_NORMAL, c_theme.text_dim); y += 44; }
    else {
        int shown = 0;
        c_text(&wifi, 18, y + 4, c_tr("Networks"), C_FONT_BOLD, c_theme.text_dim);
        y += 28;
        for (int i = 0; i < wnet_count; i++) {
            int current = wst.state == 4 && !strcmp(wnets[i].ssid, wst.ssid);
            if (!wnets[i].ssid[0]) continue;
            wifi_row(y, &wnets[i], current);
            if (!wifi_open) return;                         /* a row opened the password window */
            y += WIFI_ROW;
            shown++;
        }
        if (!shown) { c_text(&wifi, 18, y + 8, c_tr(wst.state == 2 ? "Looking for networks ..." : "No networks found."), C_FONT_NORMAL, c_theme.text_dim); y += WIFI_ROW; }
    }
    if (wifi_msg[0]) { c_text(&wifi, 18, y + 4, wifi_msg, C_FONT_NORMAL, C_RGB(255, 69, 58)); y += 26; }
    if (panel_settings_row(&wifi, &ui_wifi, y + 6, "Network Settings ...")) { wifi_close(); c_spawn_app("settings", "network"); }
}

/* the fan in the bar (or a dimmed one: not connected) */
static void draw_wifi_icon(int x) {
    CColor dim = c_theme.dark ? C_RGBA(255, 255, 255, 70) : C_RGBA(0, 0, 0, 55);
    int hover = c_ui_hover(&ui_top, x - 6, 0, 32, TOP_H);
    wifi_icon_x = x;
    if (hover || wifi_open) c_round_rect(&top, x - 6, 4, 32, TOP_H - 8, 8, c_theme.surface);
    if (wnet.state == 3 && !wnet.wifi) {                    /* on the cable: < ... > like on the Mac */
        int S = top.scale, n = 6, cy = TOP_H / 2;
        float l[12] = {(x + 6.f) * S, (cy - 6.f) * S, (x + 8.f) * S, (cy - 4.5f) * S, (x + 4.f) * S, (float)cy * S,
                       (x + 8.f) * S, (cy + 4.5f) * S, (x + 6.f) * S, (cy + 6.f) * S, (x + 0.5f) * S, (float)cy * S};
        float r[12];
        for (int i = 0; i < 6; i++) { r[2 * i] = (2 * x + 20.f) * S - l[2 * i]; r[2 * i + 1] = l[2 * i + 1]; }
        c_office_polygon(&top, l, &n, 1, c_theme.text, 0);
        c_office_polygon(&top, r, &n, 1, c_theme.text, 0);
        for (int i = 0; i < 3; i++) c_circle(&top, x + 6 + i * 4, cy, 1, c_theme.text);
    } else if (wst.card == 2 && wst.state == 4) c_draw_wifi(&top, x + 1, 7, 18, wifi_level(wst.signal), c_theme.text, dim);
    else c_draw_wifi(&top, x + 1, 7, 18, -1, c_theme.text, dim);
    if (hover && ui_top.clicked) wifi_toggle();
}

/* --- Sound (top right, like on the Mac) --------------------------------------------
   The speaker shows how loud it is; a click opens the volume (the same for every
   program, kernel/sound.c) and "mute" (a click on the speaker there). */
#define SOUND_W 300
#define SOUND_H 142
static CWindow snd;
static CUi ui_snd;
static int snd_open;
static CSoundInfo sinfo;
static int sound_poll(void) {                               /* 1 = something to show changed */
    CSoundInfo old = sinfo;
    if (c_audio_info(&sinfo) < 0) memset(&sinfo, 0, sizeof(sinfo));
    return old.state != sinfo.state || old.volume != sinfo.volume || old.muted != sinfo.muted || strcmp(old.output, sinfo.output);
}
static void sound_close(void) {
    if (snd_open) c_window_close(&snd);
    snd_open = 0;
}
static void sound_toggle(void) {
    if (snd_open) { sound_close(); return; }
    wifi_close();
    sound_poll();
    if (panel_show(&snd, &ui_snd, SOUND_W, SOUND_H, "Sound") == 0) snd_open = 1;
}
static void draw_sound(void) {
    int y = 12, vol = sinfo.volume, muted = sinfo.muted;
    c_fill(&snd, 0, 0, snd.w, snd.h, C_RGBA(0, 0, 0, 0));      /* the system draws the glass below */
    c_text(&snd, 18, y + 8, c_tr("Sound"), C_FONT_BOLD, c_theme.text);
    if (sinfo.state == C_SOUND_WORKS) c_text_right(&snd, snd.w - 18, y + 8, c_tr(sinfo.output), C_FONT_NORMAL, c_theme.text_dim);
    y += 40;
    if (sinfo.state == C_SOUND_WORKS) {
        int hover = c_ui_hover(&ui_snd, 10, y, 34, 34);
        if (hover) c_round_rect(&snd, 10, y + 2, 34, 30, 8, c_theme.surface);
        c_draw_glyph(&snd, 15, y + 6, 24, c_sound_symbol(vol, muted), c_theme.text);
        if (hover && ui_snd.clicked) { c_audio_mute(!muted); sound_poll(); }
        else if (c_slider(&snd, &ui_snd, 56, y + 3, snd.w - 56 - 22, &vol, 0, 100)) {
            c_audio_set_volume(vol);
            if (muted) c_audio_mute(0);
            sound_poll();
        }
    } else c_text(&snd, 18, y + 8, c_tr(sinfo.state == C_SOUND_WAIT ? "Starting ..." : "No sound"), C_FONT_NORMAL, c_theme.text_dim);
    if (panel_settings_row(&snd, &ui_snd, y + 46, "Sound Settings ...")) { sound_close(); c_spawn_app("settings", "sound"); }
}
/* the speaker in the bar; a click: the volume */
static void draw_sound_icon(int x) {
    int hover = c_ui_hover(&ui_top, x - 6, 0, 34, TOP_H);
    if (hover || snd_open) c_round_rect(&top, x - 6, 4, 34, TOP_H - 8, 8, c_theme.surface);
    c_draw_glyph(&top, x, 5, 22, sinfo.state == C_SOUND_WORKS ? c_sound_symbol(sinfo.volume, sinfo.muted) : C_SYM_SOUND_OFF,
                 sinfo.state == C_SOUND_WORKS ? c_theme.text : c_theme.text_dim);
    if (hover && ui_top.clicked) sound_toggle();
}

/* --- Battery (only on PCs that have one) ------------------------------------- */
#define BAT_W 27                                            /* the picture */
static CBattery bat;
static int battery_poll(void) {                             /* 1 = something to show changed */
    CBattery old = bat;
    if (c_battery(&bat) < 0) memset(&bat, 0, sizeof(bat));
    return old.state != bat.state || old.percent != bat.percent || old.mains != bat.mains;
}
/* picture and percent; its right edge at x. Returns the left edge. A click: Settings > Battery & Power */
static int draw_battery(int x) {
    char t[8];
    int w, hover;
    if (bat.percent < 0 || bat.state == C_BATTERY_NONE) return x;
    snprintf(t, sizeof(t), "%d%%", bat.percent);
    w = c_text_width(t, C_FONT_NORMAL) + 6 + BAT_W;
    x -= w;
    hover = c_ui_hover(&ui_top, x - 7, 0, w + 14, TOP_H);
    if (hover) c_round_rect(&top, x - 7, 4, w + 14, TOP_H - 8, 8, c_theme.surface);
    c_text(&top, x, 7, t, C_FONT_NORMAL, c_theme.text);
    c_draw_battery(&top, x + w - BAT_W, (TOP_H - 13) / 2, BAT_W, 13, &bat, c_theme.text);
    if (hover && ui_top.clicked) c_spawn_app("settings", "power");
    return x - 12;
}

/* --- Top bar -------------------------------------------------------------- */
/* someone sees the screen (a film is made, it is streamed): a red sign and for how long; a click opens
   its menu: what it is for, show what it sees, stop it */
static int seen;                                        /* (then the clock there has to move: main) */
static int draw_captures(int right) {
    CCaptureUse u[C_CAPTURES];
    char t[80];
    int n = c_captures(u);
    seen = 0;
    for (int i = 0; i < n; i++) {
        int w, hover;
        if (u[i].state != C_CAPTURE_ON) continue;
        seen = 1;
        snprintf(t, sizeof(t), "%s  %d:%02d", strcmp(u[i].program, "capture") ? u[i].program : "Recording", u[i].seconds / 60, u[i].seconds % 60);
        w = c_text_width(t, C_FONT_BOLD) + 40;
        hover = c_ui_hover(&ui_top, right - w, 0, w, TOP_H);
        c_round_rect(&top, right - w, 4, w, TOP_H - 8, (TOP_H - 8) / 2, hover ? C_RGB(200, 40, 32) : C_COLOR_BAD);
        c_circle(&top, right - w + 14, TOP_H / 2, 5, C_RGB(255, 255, 255));
        c_text(&top, right - w + 27, 7, t, C_FONT_BOLD, C_RGB(255, 255, 255));
        if (hover && ui_top.clicked) {
            Menu *m = &menus[CAP_MENU];
            if (drop_open == CAP_MENU && cap_handle == u[i].handle) { drop_close(); continue; }
            memset(m, 0, sizeof(*m));
            m->x = right - w;
            cap_handle = u[i].handle;
            menu_add(m, u[i].what[0] ? u[i].what : "Sees the screen", "", 0);
            menu_add(m, "-", "", 0);
            menu_add(m, "Show What It Sees", "", 1);
            menu_add(m, "Stop", "", 2);
            drop_show(CAP_MENU);
        }
        right -= w + 8;
    }
    return right;
}

/* the clock: "Fri Dec 18   14:05", in German "Fr. 18. Dez.   14:05" (the order is in the translation) */
static void clock_text(char *out, int max, const struct tm *tm) {
    static const char *const days[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const char *f = c_tr("{weekday} {month} {day}   {time}");
    int n = 0;
    out[0] = 0;
    if (!tm) return;
    while (*f && n < max - 1) {
        char part[16];
        const char *add = 0;
        if (!strncmp(f, "{weekday}", 9)) { add = c_tr(days[tm->tm_wday % 7]); f += 9; }
        else if (!strncmp(f, "{month}", 7)) { add = c_tr(months[tm->tm_mon % 12]); f += 7; }
        else if (!strncmp(f, "{day}", 5)) { snprintf(part, sizeof(part), "%d", tm->tm_mday); add = part; f += 5; }
        else if (!strncmp(f, "{time}", 6)) { snprintf(part, sizeof(part), "%02d:%02d", tm->tm_hour, tm->tm_min); add = part; f += 6; }
        if (add) n += snprintf(out + n, max - n, "%s", add);
        else out[n++] = *f++;
        if (n >= max) n = max - 1;
    }
    out[n] = 0;
}

static void draw_top(void) {
    char t[64];
    time_t now = time(0);
    int hover_logo = c_ui_hover(&ui_top, 6, 0, 100, TOP_H), x = 118, right;
    c_fill(&top, 0, 0, top.w, top.h, C_RGBA(0, 0, 0, 0));      /* the system draws the glass below */
    if (hover_logo || menu_open) c_round_rect(&top, 6, 4, 100, TOP_H - 8, 8, c_theme.surface);
    c_circle(&top, 22, TOP_H / 2, 8, c_theme.accent);
    c_circle(&top, 22, TOP_H / 2, 3, C_RGB(255, 255, 255));
    c_text(&top, 38, 7, "Colibri", C_FONT_BOLD, c_theme.text);
    for (int k = 0; k < menu_count; k++) {
        int font = k == 0 ? C_FONT_BOLD : C_FONT_NORMAL, tw = c_text_width(menus[k].title, font);
        int hover = c_ui_hover(&ui_top, x, 0, tw + 20, TOP_H);
        menus[k].x = x;
        menus[k].w = tw + 20;
        if (drop_open == k || (hover && drop_open < 0)) c_round_rect(&top, x, 4, tw + 20, TOP_H - 8, 8, c_theme.surface);
        c_text(&top, x + 10, 7, menus[k].title, font, c_theme.text);
        if (hover && drop_open >= 0 && drop_open != k) drop_show(k);          /* open: moving over switches */
        else if (hover && ui_top.clicked) { if (drop_open == k) drop_close(); else drop_show(k); }
        x += tw + 20;
    }
    clock_text(t, sizeof(t), localtime(&now));
    c_text(&top, top.w - 16 - c_text_width(t, C_FONT_BOLD), 7, t, C_FONT_BOLD, c_theme.text);
    right = draw_battery(top.w - 16 - c_text_width(t, C_FONT_BOLD) - 18);
    if (wst.card || wnet.state) { draw_wifi_icon(right - 22); right -= 40; }
    if (sinfo.state != C_SOUND_NONE) { draw_sound_icon(right - 24); right -= 42; }
    draw_captures(right);
    if (hover_logo && ui_top.clicked) { drop_close(); menu_toggle(); }
}

/* --- Dock ----------------------------------------------------------------- */
#define SLOT (DOCK_ICON + DOCK_GAP)
#define DIVIDER 13                  /* the thin line before the open apps that are not kept */
#define ICON_Y (ROOM + (DOCK_H - DOCK_ICON) / 2 - 3)

typedef struct { int app, x; } DockItem;    /* app: index in apps, -1 = the gap for a dragged app, -2 = the line */
static DockItem items[MAX_APPS + 4];
static int item_count, dock_x = -1, dock_y = -1;
static float slide[MAX_APPS], slide_line;   /* where each icon and the line are drawn (screen x): they glide to their place */
static float dock_w;                        /* the dock's width now: it glides along, at the same pace */
static int dock_to;                         /* where its left edge will be */
#define NOWHERE (-100000.0f)                /* slide of something that is not shown: it starts right at its place */

/* Everything in the dock moves by the clock, not by the picture: while the mouse moves,
   pictures come with every mouse event, many in one moment. glide_k: how much of the
   way is done in this picture (half of it every 55 ms). */
static float glide_k;
static void glide_clock(void) {
    static unsigned long long last;
    unsigned long long now = c_millis(), d = now - last;
    last = now;
    if (!animating) d = 16;                                 /* after a rest: like one picture */
    else if (d > 100) d = 100;                              /* a slow PC: bigger steps, the same pace */
    glide_k = 1.0f - powf(0.5f, (float)d / 55.0f);
}
static void glide(float *cur, float to, float near) {
    if (*cur <= NOWHERE) *cur = to;
    *cur += (to - *cur) * glide_k;
    if (fabsf(*cur - to) > near) animating = 1; else *cur = to;
}
static int rounded(float v) { return (int)(v + (v < 0 ? -0.5f : 0.5f)); }

/* dragging an app to the dock: from the start panel, the dock itself or another
   program (Files, the desktop). The system carries it (c_drag_start); the dock
   hears where it is (EV_DRAG_OVER) and keeps it where it is let go (EV_DROP). */
static struct {
    int state;                  /* 0 nothing, 1 pressed on an app, 2 dragging it */
    int from;                   /* 1 the start panel, 2 the dock, 3 another program */
    int app;                    /* index in apps */
    int px, py, mx, my;         /* where the button went down, where the mouse is (screen) */
    int over, slot;             /* over the dock: it lands before the slot-th kept app */
} drag;

static int start_x(void) { return (sw - START_W) / 2; }
static int start_y(void) { return sh - DOCK_H - 22 - START_H; }

static int in_hand(int a) { return drag.state == 2 && a == drag.app && (drag.from == 2 || drag.over); }

/* the dock's icons from left to right; gap >= 0: room for the dragged app there.
   Returns the dock's width. */
static int dock_build(int gap) {
    int n = 0, x = 16 + SLOT, k = 0, line = 0;
    for (int i = 0; i < pin_count; i++) {
        int a = app_index(pins[i]);
        if (a < 0 || in_hand(a)) continue;
        if (k++ == gap) { items[n].app = -1; items[n++].x = x; x += SLOT; }
        items[n].app = a; items[n++].x = x; x += SLOT;
    }
    if (gap >= k) { items[n].app = -1; items[n++].x = x; x += SLOT; }
    for (int a = 0; a < app_count; a++) {                   /* open, but not kept: behind a line */
        if (pin_index(apps[a].dir) >= 0 || in_hand(a)) continue;
        if (!app_running(&apps[a]) && is_launching(apps[a].dir) < 0) continue;
        if (!line) { items[n].app = -2; items[n++].x = x; x += DIVIDER; line = 1; }
        items[n].app = a; items[n++].x = x; x += SLOT;
    }
    item_count = n;
    return x - DOCK_GAP + 16;
}

static int dock_app_at(int x, int y) {                      /* which app is at this point of the dock */
    if (y < ICON_Y || y >= ICON_Y + DOCK_ICON) return -1;
    for (int i = 0; i < item_count; i++)
        if (items[i].app >= 0) {
            int left = rounded(slide[items[i].app]) - dock_x;         /* where it is drawn right now */
            if (x >= left && x < left + DOCK_ICON) return items[i].app;
        }
    return -1;
}

static void place_dock(int to) {                            /* to: how wide it should be */
    int w, x, y = sh - DOCK_H - 10 - ROOM;
    dock_to = (sw - to) / 2;
    if (!dock_w) dock_w = (float)to;
    glide(&dock_w, (float)to, 1.0f);
    w = (rounded(dock_w) - to) / 2 * 2 + to;                /* (in steps of two: both edges move alike) */
    x = (sw - w) / 2;
    if (w != dock.w || dock.h != DOCK_H + ROOM) { c_window_resize(&dock, w, DOCK_H + ROOM); c_window_glass_top(&dock, ROOM); }
    if (x != dock_x || y != dock_y) c_window_move(&dock, x, y);
    dock_x = x;
    dock_y = y;
}

/* while dragging: over the dock? before which kept app? (measured on the dock with the gap open) */
static void drag_where(void) {
    int w, n = 0, base;
    drag.over = 1;                                          /* (so the dragged app is out of the count) */
    w = dock_build(0);
    for (int i = 0; i < item_count; i++) if (items[i].app >= 0 && pin_index(apps[items[i].app].dir) >= 0) n++;
    base = (sw - w) / 2 + 16 + SLOT;
    drag.slot = drag.mx < base ? 0 : (drag.mx - base) / SLOT;
    if (drag.slot > n) drag.slot = n;
    drag.over = drag.my >= sh - DOCK_H - 10 - 40 && drag.mx >= (sw - w) / 2 - 40 && drag.mx < (sw + w) / 2 + 40;
}

static int drag_lift(void) {                                /* the system carries the app from here on */
    const App *a = &apps[drag.app];
    CWindow pic;
    int r;
    if (c_canvas(&pic, DOCK_ICON, DOCK_ICON) < 0) return -1;
    if (a->icon) c_image(&pic, 0, 0, DOCK_ICON, DOCK_ICON, a->icon);
    else c_draw_app_letter_icon(&pic, 0, 0, DOCK_ICON, a->name);
    r = c_drag_start(C_DRAG_APP, a->dir, &pic);
    c_canvas_free(&pic);
    return r;
}

static int dropped_app(void) {                              /* what another program carries: an app of this PC? */
    char t[C_DRAG_TEXT];
    int kind = 0, n;
    if (c_drag_get(&kind, t, sizeof(t)) < 0) return -1;
    if (kind == C_DRAG_FILES && c_shortcut_app(t, t, sizeof(t))) ;      /* an app's shortcut (the desktop) */
    else if (kind == C_DRAG_FILES) {                        /* a folder in /apps (Files) */
        if (strncasecmp(t, "/apps/", 6) || strchr(t, '\n')) return -1;
        memmove(t, t + 6, strlen(t + 6) + 1);
        n = (int)strlen(t);
        if (n && t[n - 1] == '/') t[n - 1] = 0;
    } else if (kind != C_DRAG_APP) return -1;
    for (int i = 0; i < app_count; i++) if (!strcasecmp(apps[i].dir, t)) return i;
    return -1;
}

/* the button came up: over the dock = it is kept there, in that place */
static void drag_end(void) {
    if (drag.state == 2) {
        if (drag.over) {
            char dir[32];
            int p = pin_index(apps[drag.app].dir), at, k = 0;
            snprintf(dir, sizeof(dir), "%s", apps[drag.app].dir);
            if (p >= 0) { memmove(pins[p], pins[p + 1], (size_t)(pin_count - p - 1) * sizeof(pins[0])); pin_count--; }
            at = pin_count;
            for (int i = 0; i < pin_count; i++)
                if (app_index(pins[i]) >= 0) { if (k == drag.slot) { at = i; break; } k++; }
            memmove(pins[at + 1], pins[at], (size_t)(pin_count - at) * sizeof(pins[0]));
            snprintf(pins[at], sizeof(pins[0]), "%s", dir);
            pin_count++;
            pins_save();
        }
        slide[drag.app] = (float)(drag.mx - DOCK_ICON / 2);    /* it glides from the hand to its place */
    }
    drag.state = 0;
    drag.over = 0;
}

/* --- The dock's small menu (right click on an icon) ------------------------- */
#define CTX_W 200
static CWindow ctx;
static CUi ui_ctx;
static int ctx_app = -1;
static Menu ctx_menu;
enum { CTX_KEEP = 1, CTX_REMOVE, CTX_QUIT };

static void ctx_close(void) {
    if (ctx_app >= 0) c_window_close(&ctx);
    ctx_app = -1;
}

static void ctx_show(int a, int icon_x) {
    int x, h, w = CTX_W;
    ctx_close();
    drop_close();
    if (menu_open) { c_window_close(&menu); menu_open = 0; }
    if (start_open) { c_window_close(&start); start_open = 0; }
    ctx_menu.n = 0;
    if (pin_index(apps[a].dir) >= 0) menu_add(&ctx_menu, c_tr("Remove from Dock"), "", CTX_REMOVE);
    else menu_add(&ctx_menu, c_tr("Keep in Dock"), "", CTX_KEEP);
    if (app_running(&apps[a])) { menu_add(&ctx_menu, "-", "", 0); menu_add(&ctx_menu, c_tr("Quit"), "", CTX_QUIT); }
    h = menu_height(&ctx_menu);
    for (int i = 0; i < ctx_menu.n; i++) {                  /* as wide as its longest item (German is longer) */
        int need = c_text_width(ctx_menu.items[i].item, C_FONT_NORMAL) + 44;
        if (need > w) w = need;
    }
    if (c_window_open(&ctx, w, h, "Dock menu", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return;
    x = dock_x + icon_x + DOCK_ICON / 2 - w / 2;
    if (x < 6) x = 6;
    if (x + w > sw - 6) x = sw - 6 - w;
    c_window_move(&ctx, x, dock_y + ROOM - 8 - h);
    memset(&ui_ctx, 0, sizeof(ui_ctx));
    ui_ctx.mx = ui_ctx.my = -1;
    ctx_app = a;
}

static void draw_ctx(void) {
    int i = draw_menu_panel(&ctx, &ui_ctx, &ctx_menu);
    if (i >= 0) {
        int what = ctx_menu.items[i].id;
        const App *a = &apps[ctx_app];
        ctx_close();
        if (what == CTX_QUIT) {
            for (int k = 0; k < win_count; k++) if (!strcmp(wins[k].app, a->dir)) c_window_action(wins[k].id, WA_CLOSE);
        } else if (what == CTX_KEEP) {
            if (pin_count < MAX_APPS) { snprintf(pins[pin_count++], sizeof(pins[0]), "%s", a->dir); pins_save(); }
        } else if (what == CTX_REMOVE) {                    /* only out of the dock: the app stays, and keeps running */
            int p = pin_index(a->dir);
            if (p >= 0) { memmove(pins[p], pins[p + 1], (size_t)(pin_count - p - 1) * sizeof(pins[0])); pin_count--; pins_save(); }
        }
    }
}

/* how high a starting app's icon is right now: bounces of 0.6 s */
static float jump_height(unsigned long long since) {
    float p = (float)((c_millis() - since) % 600) / 600.0f;
    return 4.0f * p * (1.0f - p) * (JUMP - 2);
}

static void draw_dock(void) {
    int x = 16, y = ICON_Y, label_x = -1, line = 0, dragging = drag.state == 2, shown[MAX_APPS] = {0};
    const char *label = 0;
    unsigned long long now = c_millis();
    glide_clock();
    animating = 0;
    place_dock(dock_build(dragging && drag.over ? drag.slot : -1));
    c_fill(&dock, 0, 0, dock.w, dock.h, C_RGBA(0, 0, 0, 0));      /* the system draws the glass below */
    /* start button: 3 x 3 dots */
    {
        int hover = !dragging && c_ui_hover(&ui_dock, x, y, DOCK_ICON, DOCK_ICON);
        /* same size as the plates of the app icons (they leave 1/16 free around them) */
        int in = DOCK_ICON / 16, bs = DOCK_ICON - 2 * in, c = DOCK_ICON / 2;
        c_round_rect(&dock, x + in, y + in, bs, bs, bs * 27 / 100, hover || start_open ? c_theme.surface2 : c_theme.surface);
        for (int j = -1; j <= 1; j++)
            for (int i = -1; i <= 1; i++) c_circle(&dock, x + c + i * 11, y + c + j * 11, 3, c_theme.text);
        if (hover && ui_dock.clicked) { drop_close(); ctx_close(); start_toggle(); }
        if (hover && !start_open) { label = c_tr("All Apps"); label_x = x + DOCK_ICON / 2; }
    }
    for (int n = 0; n < item_count; n++) {
        int a = items[n].app, hover, l, running, up;
        float *cur;
        if (a == -2) { glide(&slide_line, (float)(dock_to + items[n].x), 0.5f); line = 1; c_fill(&dock, rounded(slide_line) - dock_x, y + 8, 1, DOCK_ICON - 16, c_theme.dark ? C_RGBA(255, 255, 255, 70) : C_RGBA(0, 0, 0, 60)); continue; }
        if (a < 0) continue;                                /* the gap: the dragged app lands here */
        shown[a] = 1;
        glide(&slide[a], (float)(dock_to + items[n].x), 0.5f);          /* sideways to its place (a gap opened or closed) */
        x = rounded(slide[a]) - dock_x;
        hover = !dragging && ctx_app < 0 && c_ui_hover(&ui_dock, x, y, DOCK_ICON, DOCK_ICON);
        l = is_launching(apps[a].dir);
        running = app_running(&apps[a]);
        cur = &lift[a];
        if (l >= 0 && running && !launching[l].end)            /* there: finish the jump it is in, then stop */
            launching[l].end = launching[l].since + ((now - launching[l].since) / 600 + 1) * 600;
        if (l >= 0 && ((launching[l].end && now >= launching[l].end) || now - launching[l].since > 8000)) {
            launching[l].since = 0; l = -1;
            *cur = 0;
        }
        if (l >= 0) { *cur = jump_height(launching[l].since); animating = 1; }
        else glide(cur, hover ? 5.0f : 0.0f, 0.3f);
        up = (int)(*cur + 0.5f);
        if (apps[a].icon) c_image(&dock, x, y - up, DOCK_ICON, DOCK_ICON, apps[a].icon);
        else c_draw_app_letter_icon(&dock, x, y - up, DOCK_ICON, apps[a].name);
        if (running || l >= 0) c_circle(&dock, x + DOCK_ICON / 2, dock.h - 7, 2, c_theme.text);
        if (hover && ui_dock.clicked) { drop_close(); app_clicked(&apps[a]); load_windows(); }
        if (hover) { label = apps[a].name; label_x = x + DOCK_ICON / 2; }
        if (ui_dock.right_clicked && !dragging && ui_dock.right_x >= x && ui_dock.right_x < x + DOCK_ICON
            && ui_dock.right_y >= y && ui_dock.right_y < y + DOCK_ICON) { ui_dock.right_clicked = 0; label = 0; ctx_show(a, x); }
    }
    for (int a = 0; a < app_count; a++) if (!shown[a] && !in_hand(a) && (drag.state != 2 || a != drag.app)) slide[a] = NOWHERE;
    if (!line) slide_line = NOWHERE;
    if (label && !ui_dock.down) {                       /* the name above the icon, like on the Mac */
        int tw = c_text_width(label, C_FONT_NORMAL), pw = tw + 24, ph = 28, px = label_x - pw / 2;
        if (px < 2) px = 2;
        if (px + pw > dock.w - 2) px = dock.w - 2 - pw;
        c_round_rect(&dock, px, 2, pw, ph, 8, c_theme.dark ? C_RGBA(40, 42, 50, 235) : C_RGBA(246, 246, 248, 240));
        c_round_outline(&dock, px, 2, pw, ph, 8, c_theme.dark ? C_RGBA(255, 255, 255, 40) : C_RGBA(0, 0, 0, 40));
        c_text(&dock, px + 12, 2 + (ph - c_font_height(C_FONT_NORMAL)) / 2, label, C_FONT_NORMAL, c_theme.text);
    }
}

/* mouse events of the start panel and the dock: picking an app up, carrying it, letting it go.
   Returns 1 when the event ended a drag (then it is no click). */
static int drag_event(const CEvent *e) {
    int from = e->window == dock.id ? 2 : start_open && e->window == start.id ? 1 : 0;
    int ox = from == 2 ? dock_x : start_x(), oy = from == 2 ? dock_y : start_y();
    if (e->type == EV_DRAG_END) {                           /* ours, let go somewhere: in the dock it is done already */
        if (drag.state == 2) { drag.over = 0; drag_end(); animating = 1; }
        return 1;
    }
    if (e->type == EV_DRAG_OVER || e->type == EV_DROP) {
        if (from != 2 || e->x == C_MOUSE_GONE) {                  /* not over the dock (any more) */
            if (e->type == EV_DROP) c_drag_accept(0);
            if (drag.state == 2) { drag.over = 0; animating = 1; if (drag.from == 3) drag.state = 0; }
            return 1;
        }
        if (drag.state != 2) {                              /* from another program: only apps stay in the dock */
            int a = dropped_app();
            if (a < 0) { if (e->type == EV_DROP) c_drag_accept(0); return 1; }
            drag.state = 2;
            drag.from = 3;
            drag.app = a;
        }
        drag.mx = e->x + dock_x;
        drag.my = e->y + dock_y;
        drag_where();
        animating = 1;
        if (e->type == EV_DROP) {
            int taken = drag.over;
            drag_end();
            c_drag_accept(taken);
        }
        return 1;
    }
    if (!from) return 0;
    if (e->type == EV_MOUSE_DOWN) {
        int a = from == 2 ? dock_app_at(e->x, e->y) : start_app_at(e->x, e->y);
        if (drag.state == 2) drag_end();
        drag.state = a >= 0;
        drag.from = from;
        drag.app = a;
        drag.px = drag.mx = e->x + ox;
        drag.py = drag.my = e->y + oy;
        drag.over = 0;
        return 0;
    }
    if (!drag.state || from != drag.from) return 0;
    if (e->type == EV_MOUSE_MOVE && e->x != C_MOUSE_GONE) {   /* ("the mouse left you", not a place) */
        drag.mx = e->x + ox;
        drag.my = e->y + oy;
        if (!(e->buttons & 1)) { int was = drag.state; drag_end(); return was == 2; }   /* missed the release */
        if (drag.state == 1 && (abs(drag.mx - drag.px) > C_DRAG_DISTANCE || abs(drag.my - drag.py) > C_DRAG_DISTANCE)) {
            drag.state = 2;
            ctx_close();
            if (drag_lift() < 0) { drag.state = 0; return 0; }
            drag.over = 0;
        }
        if (drag.state == 2) { ui_dock.mx = ui_start.mx = -1; animating = 1; }
        return 0;
    }
    if (e->type == EV_MOUSE_UP) {
        int was = drag.state;
        drag.mx = e->x + ox;
        drag.my = e->y + oy;
        if (was == 2) drag_where();
        drag_end();
        return was == 2;
    }
    return 0;
}

/* the apps on the PC changed (installed, removed) or the look: read everything again */
static void dock_size_read(void) {                          /* Settings > Appearance: how big the dock is */
    int s = c_setting(SET_DOCK_SIZE);
    dock_icon = s >= 36 && s <= 72 ? s : 52;
}

static void apps_reload(void) {
    drag.over = 0;                                          /* (an app in the hand goes back) */
    if (drag.state == 2) drag_end();
    drag.state = 0;
    ctx_close();
    load_apps();
    pins_refresh();
    for (int i = 0; i < MAX_APPS; i++) slide[i] = NOWHERE;
}

/* --- Main loop ------------------------------------------------------------ */
static void redraw_all(void) {
    int ctx_was = ctx_app >= 0;
    draw_top(); c_ui_end(&ui_top); c_present(&top);
    if (ctx_was) { draw_ctx(); c_ui_end(&ui_ctx); if (ctx_app >= 0) c_present(&ctx); }   /* (before the dock: it shows the choice at once) */
    draw_dock(); c_ui_end(&ui_dock); c_present(&dock);
    if (!ctx_was && ctx_app >= 0) { draw_ctx(); c_ui_end(&ui_ctx); c_present(&ctx); }    /* just opened by a right click */
    if (start_open) { draw_start(); c_ui_end(&ui_start); if (start_open) c_present(&start); }
    if (menu_open) { draw_menu(); c_ui_end(&ui_menu); if (menu_open) c_present(&menu); }
    if (wifi_open) { draw_wifi(); c_ui_end(&ui_wifi); if (wifi_open) c_present(&wifi); else { draw_top(); c_present(&top); } }
    if (snd_open) { draw_sound(); c_ui_end(&ui_snd); if (snd_open) c_present(&snd); else { draw_top(); c_present(&top); } }
    if (ask_open) { draw_ask(); c_ui_end(&ui_ask); if (ask_open) c_present(&ask); }
    if (drop_open >= 0) {
        draw_drop();
        c_ui_end(&ui_drop);
        if (drop_open >= 0) c_present(&drop);
        else { draw_top(); c_present(&top); }          /* an item was chosen: the bar without the open menu */
    }
}

int main(void) {
    CSysInfo info;
    CEvent e;
    int last_minute = -1;
    c_sysinfo(&info);
    sw = info.screen_w;
    sh = info.screen_h;
    dock_size_read();
    apps_reload();
    load_windows();
    if (c_window_open(&top, sw, TOP_H, "Top bar", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return 1;
    c_window_move(&top, 0, 0);
    if (c_window_open(&dock, dock_build(-1), DOCK_H + ROOM, "Dock", WINDOW_PANEL | WINDOW_TRANSPARENT) < 0) return 1;
    c_window_glass_top(&dock, ROOM);
    place_dock(dock.w);
    ui_top.mx = ui_dock.mx = -1;
    load_menus();
    wifi_poll();
    battery_poll();
    sound_poll();
    redraw_all();
    for (;;) {
        int got = c_event(&e, animating ? 16 : 1000), wifi_new = 0, dropped = 0;
        time_t now = time(0);
        struct tm *tm = localtime(&now);
        if (got) {
            CUi *ui = e.window == top.id ? &ui_top : e.window == dock.id ? &ui_dock : menu_open && e.window == menu.id ? &ui_menu
                    : drop_open >= 0 && e.window == drop.id ? &ui_drop : wifi_open && e.window == wifi.id ? &ui_wifi
                    : snd_open && e.window == snd.id ? &ui_snd
                    : ask_open && e.window == ask.id ? &ui_ask : ctx_app >= 0 && e.window == ctx.id ? &ui_ctx : &ui_start;
            dropped = drag_event(&e);
            if (e.type == EV_WINDOWS) { load_windows(); load_menus(); pins_refresh(); }
            else if (e.type == EV_KEY && e.key == K_ESC && ctx_app >= 0) ctx_close();
            else if (e.type == EV_FOCUS && !e.x && ctx_app >= 0 && e.window == ctx.id) ctx_close();    /* click outside */
            else if (e.type == EV_KEY && e.key == 0x120) { drop_close(); start_toggle(); }    /* Windows key (sent by the system) */
            else if (e.type == EV_KEY && e.key == K_ESC && drop_open >= 0) drop_close();
            else if (e.type == EV_KEY && e.key == K_ESC && start_open) start_toggle();
            else if (e.type == EV_KEY && e.key == K_ESC && menu_open) menu_toggle();
            else if (e.type == EV_FOCUS && !e.x && drop_open >= 0 && e.window == drop.id) drop_close();   /* click outside */
            else if (e.type == EV_FOCUS && !e.x && menu_open && e.window == menu.id) menu_toggle();   /* click outside */
            else if (e.type == EV_FOCUS && !e.x && wifi_open && e.window == wifi.id) wifi_close();    /* click outside */
            else if (e.type == EV_FOCUS && !e.x && snd_open && e.window == snd.id) sound_close();
            else if (e.type == EV_CLOSE && ask_open && e.window == ask.id) { ask_close(); continue; }
            else if (e.type == EV_KEY && e.key == K_ESC && wifi_open) wifi_close();
            else if (e.type == EV_KEY && e.key == K_ESC && snd_open) sound_close();
            else if (e.type == EV_FOCUS && !e.x && start_open && e.window == start.id) start_toggle();  /* click outside */
            else if (e.type == EV_CLOSE) return 0;
            else if (e.type == EV_MOUSE_MOVE && e.window != top.id) ui_top.mx = -1;
            c_ui_event(ui, &e);
            if (e.type == EV_MOUSE_MOVE) {          /* hover only in the window under the mouse */
                if (ui != &ui_top) ui_top.mx = -1;
                if (ui != &ui_dock) ui_dock.mx = -1;
                if (ui != &ui_start) ui_start.mx = -1;
                if (ui != &ui_menu) ui_menu.mx = -1;
                if (ui != &ui_drop) ui_drop.mx = -1;
                if (ui != &ui_wifi) ui_wifi.mx = -1;
                if (ui != &ui_snd) ui_snd.mx = -1;
                if (ui != &ui_ctx) ui_ctx.mx = -1;
            }
            if (drag.state == 2) ui_dock.mx = ui_start.mx = -1;   /* carrying an app: nothing lights up */
            if (dropped) ui->clicked = 0;                   /* letting an app go is no click */
            if (e.type == EV_REDRAW) { dock_size_read(); apps_reload(); load_menus(); }   /* (the language may have changed: the names, the menus) */
        }
        if (now_ms() - wifi_polled >= (wifi_open || join_name[0] ? 1000u : 3000u)) wifi_new = wifi_poll() | battery_poll() | sound_poll();
        if (!got && !wifi_new && tm->tm_min == last_minute && !animating && !seen) continue;   /* nothing new: no redraw */
        last_minute = tm->tm_min;
        redraw_all();
    }
}
