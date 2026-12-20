/* Onyx -- Minecraft launcher for Colibri: the window.

   Play      the chosen instance in a large dark card with its stone, the Play button, the
             account; below it every instance (a click chooses it), and "New Instance"
   Mods      the instance's mods (on/off, newer versions, remove) and Modrinth's (search, install)
   Accounts  Microsoft (a code typed at microsoft.com/link) and offline names
   Settings  the instance's memory, Microsoft's app ID, where everything lives
   Log       what the game writes while it runs

   Everything that waits for the network goes step by step or draws the window meanwhile
   (while_waiting), so Onyx never freezes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include "onyx.h"

#define CUBE_FILE "/apps/onyx/data/cube.png"

static CWindow win;
static CUi ui;
static CMenu menu;
static int page, chosen, waiting;      /* chosen: the instance (index in instances[]) */
static char status[300], problem[300];
static uint64_t status_at;

enum { P_PLAY, P_MODS, P_ACCOUNTS, P_SETTINGS, P_LOG, PAGES };
static const CSidebarItem pages[PAGES] = {
    {"Play", C_SYM_APPS, C_RGB(94, 92, 230)},
    {"Mods", C_SYM_DOWNLOADS, C_RGB(48, 176, 120)},
    {"Accounts", C_SYM_USERS, C_RGB(10, 132, 255)},
    {"Settings", C_SYM_GEAR, C_RGB(142, 146, 160)},
    {"Log", C_SYM_DOCUMENTS, C_RGB(99, 99, 110)},
};

/* the menu bar at the top */
enum { M_NEW = 1, M_PLAY, M_GO_PLAY, M_GO_MODS, M_GO_ACCOUNTS, M_GO_SETTINGS, M_GO_LOG, M_FOLDER };
static const CMenuItem menu_items[] = {
    {"File", "New Instance ...", "Ctrl+N", M_NEW},
    {"File", "Show in Files", "", M_FOLDER},
    {"Game", "Play", "Ctrl+P", M_PLAY},
    {"Go", "Play", "Ctrl+1", M_GO_PLAY},
    {"Go", "Mods", "Ctrl+2", M_GO_MODS},
    {"Go", "Accounts", "Ctrl+3", M_GO_ACCOUNTS},
    {"Go", "Settings", "Ctrl+4", M_GO_SETTINGS},
    {"Go", "Log", "Ctrl+5", M_GO_LOG},
};

/* --- What is going on --------------------------------------------------------------------- */
enum { IDLE, DOWNLOADING, RUNNING };
static int state;
static CTerm *term;
static int term_pid = -1;

static void say(const char *fmt, const char *arg) {
    snprintf(status, sizeof(status), fmt, arg ? arg : "");
    status_at = c_millis();
    problem[0] = 0;
}
static void fail(const char *text) {
    snprintf(problem, sizeof(problem), "%s", text);
    status[0] = 0;
}

static Instance *current(void) { return chosen >= 0 && chosen < instance_count ? &instances[chosen] : 0; }

/* --- Pictures ----------------------------------------------------------------------------------- */
static uint32_t *cube_px;                  /* the stone (drawn smaller with c_image_scaled) */
static int cube_w, cube_h, cube_tried;

static void draw_cube(int x, int y, int size) {
    if (!cube_tried) { cube_tried = 1; cube_px = c_image_load(CUBE_FILE, &cube_w, &cube_h); }
    if (cube_px) c_image_scaled(&win, x, y, size, size, cube_px, cube_w, cube_h, 0);
}

/* mod icons from Modrinth, loaded beside everything else */
typedef struct { char url[300]; CFetch *f; uint32_t *px; int w, h, failed; } Icon;
static Icon icons[40];

static Icon *icon_for(const char *url) {
    Icon *free_slot = 0;
    if (!url[0]) return 0;
    for (int i = 0; i < 40; i++) {
        if (!strcmp(icons[i].url, url)) return icons[i].px ? &icons[i] : 0;
        if (!icons[i].url[0] && !free_slot) free_slot = &icons[i];
    }
    if (free_slot) {
        snprintf(free_slot->url, sizeof(free_slot->url), "%s", url);
        free_slot->f = c_fetch_start(url);
    }
    return 0;
}

static int icons_pump(void) {
    int busy = 0, changed = 0;
    for (int i = 0; i < 40; i++) {
        Icon *c = &icons[i];
        if (!c->f) continue;
        busy = 1;
        if (!c_fetch_pump(c->f)) continue;
        if (c_fetch_ok(c->f) && c_fetch_status(c->f) == 200) {
            size_t n;
            int alpha;
            char *data = c_fetch_body(c->f, &n);
            c->px = c_image_decode((const unsigned char *)data, n, &c->w, &c->h, &alpha);   /* (WebP: none, a letter instead) */
        }
        if (!c->px) c->failed = 1;
        c_fetch_free(c->f);
        c->f = 0;
        changed = 1;
    }
    return busy || changed;
}

static void icons_forget(void) {
    for (int i = 0; i < 40; i++) {
        if (icons[i].f) c_fetch_free(icons[i].f);
        free(icons[i].px);
        memset(&icons[i], 0, sizeof(Icon));
    }
}

/* --- Small drawing helpers ------------------------------------------------------------------------- */
static void short_number(long long n, char *out, int max) {
    if (n >= 1000000) snprintf(out, max, "%.1fM", n / 1e6);
    else if (n >= 1000) snprintf(out, max, "%.1fk", n / 1e3);
    else snprintf(out, max, "%lld", n);
}

/* a text cut to w points with "..." */
static void text_fit(int x, int y, int w, const char *s, int font, CColor col) {
    char t[300];
    snprintf(t, sizeof(t), "%s", s);
    if (c_text_width(t, font) > w) {
        size_t n = strlen(t);
        while (n > 1 && c_text_width(t, font) + c_text_width("\xE2\x80\xA6", font) > w) {
            n--;
            while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
            t[n] = 0;
        }
        snprintf(t + strlen(t), sizeof(t) - strlen(t), "\xE2\x80\xA6");
    }
    c_text(&win, x, y, t, font, col);
}

static void letter_tile(int x, int y, int s, const char *name, CColor col) {
    char l[8] = "?";
    if (name[0]) { int n = 1; while (((unsigned char)name[n] & 0xC0) == 0x80) n++; snprintf(l, sizeof(l), "%.*s", n, name); }
    c_round_rect(&win, x, y, s, s, s / 4, col);
    c_text(&win, x + (s - c_text_width(l, C_FONT_BOLD)) / 2, y + (s - c_font_height(C_FONT_BOLD)) / 2, l, C_FONT_BOLD, C_RGB(255, 255, 255));
}

static void instance_line(const Instance *in, char *out, int max) {
    if (in->fabric) snprintf(out, max, c_tr("Minecraft %s  \xC2\xB7  Fabric"), in->version);
    else snprintf(out, max, c_tr("Minecraft %s"), in->version);
}

/* --- Starting the game ------------------------------------------------------------------------------ */
static void start_game(void);

static char java_bin[200];                     /* the Java this game runs on (/system/runtimes/java-17/bin/java) */

static void play(void) {
    Instance *in = current();
    char err[300] = "";
    if (!in || state != IDLE) return;
    if (!account_count) { page = P_ACCOUNTS; fail(c_tr("Choose who plays first: sign in, or add an offline name.")); return; }
    waiting = 1;
    say(c_tr("Getting Minecraft %s ready ..."), in->version);
    if (!game_java(in, 1, java_bin, sizeof(java_bin), err, sizeof(err))) { waiting = 0; fail(err); return; }   /* missing: offered */
    if (game_prepare(in, err, sizeof(err)) < 0) { waiting = 0; fail(err[0] ? err : c_tr("Minecraft could not be made ready")); return; }
    waiting = 0;
    state = DOWNLOADING;
    say("%s", c_tr("Loading the game's files ..."));
}

static void start_game(void) {
    Instance *in = current();
    Account *a = account_count ? &accounts[account_chosen] : 0;
    char err[300] = "", args[400], at[420];
    const char *argv[2];
    if (!in || !a) { state = IDLE; return; }
    waiting = 1;
    if (a->microsoft && ms_refresh(a, err, sizeof(err)) < 0) { waiting = 0; state = IDLE; fail(err); return; }
    if (game_write_args(in, a->name, a->uuid, a->token, a->microsoft, args, sizeof(args), err, sizeof(err)) < 0) {
        waiting = 0; state = IDLE; fail(err); return;
    }
    waiting = 0;
    if (term) c_term_free(term);
    if (!(term = c_term_new(100, 30))) { state = IDLE; fail(c_tr("Out of memory")); return; }
    snprintf(at, sizeof(at), "@%s", args);                  /* everything else is in the file (Java reads it itself) */
    argv[0] = "java";
    argv[1] = at;
    term_pid = c_term_start(term, java_bin, argv, 2);
    if (term_pid < 0) { state = IDLE; fail(c_tr("Java could not be started")); return; }
    in->played = now_seconds();
    store_save_instance(in);
    state = RUNNING;
    say(c_tr("Minecraft %s is starting (its messages: Log)"), in->version);
}

/* --- New instance --------------------------------------------------------------------------------- */
static int creating, show_snapshots, new_fabric = 1, version_pick = -1;
static char new_name[48];
static long version_scroll;

static int listed(int i) { return !strcmp(mc_versions[i].type, "release") || (show_snapshots && !strcmp(mc_versions[i].type, "snapshot")); }

static void open_creating(void) {
    char err[200] = "";
    creating = 1;
    new_name[0] = 0;
    version_pick = -1;
    version_scroll = 0;
    if (!mc_version_count) {
        waiting = 1;
        if (game_load_versions(err, sizeof(err)) < 0) fail(err);
        waiting = 0;
    }
    for (int i = 0; i < mc_version_count; i++) if (listed(i)) { version_pick = i; break; }      /* the newest release */
    ui.focus = 1;
}

static void create(void) {
    Instance in;
    if (version_pick < 0) return;
    memset(&in, 0, sizeof(in));
    snprintf(in.version, sizeof(in.version), "%s", mc_versions[version_pick].id);
    if (new_name[0]) snprintf(in.name, sizeof(in.name), "%s", new_name);
    else snprintf(in.name, sizeof(in.name), "%s%s", in.version, new_fabric ? " Fabric" : "");
    in.fabric = new_fabric;
    in.memory_mb = 2048;
    in.played = now_seconds();                             /* the new one comes first */
    if (store_new_instance(&in) < 0) { fail(c_tr("The instance could not be made")); return; }
    store_load_instances();
    chosen = 0;
    creating = 0;
    say(c_tr("%s is ready to play"), in.name);
}

static void draw_creating(int x, int y, int w) {
    int sy, list_h = win.h - y - 76 - 2 * C_ROW_H - 70, rows = 0, fh = c_font_height(C_FONT_NORMAL), shown = 0;
    if (list_h < 3 * C_ROW_H) list_h = 3 * C_ROW_H;
    if ((ui.key == K_UP || ui.key == K_DOWN) && version_pick >= 0) {      /* arrows: the next version up or down */
        int step = ui.key == K_DOWN ? 1 : -1, r = 0;
        for (int i = version_pick + step; i >= 0 && i < mc_version_count; i += step) if (listed(i)) { version_pick = i; break; }
        for (int i = 0; i < version_pick; i++) if (listed(i)) r++;
        if (r * C_ROW_H < version_scroll) version_scroll = r * C_ROW_H;
        if ((r + 1) * C_ROW_H > version_scroll + list_h) version_scroll = (r + 1) * C_ROW_H - list_h;
        ui.key = 0;
    }
    sy = c_group(&win, x, y, w, "INSTANCE", 2);
    c_group_row(&win, x, sy, w, 0, "Name", 0);
    if (c_textfield(&win, &ui, 1, x + 140, sy + 7, w - 156, new_name, sizeof(new_name),
                    version_pick >= 0 ? mc_versions[version_pick].id : "My World") && !waiting) { create(); return; }
    c_group_row(&win, x, sy + C_ROW_H, w, 1, "With mods (Fabric)", 0);
    c_switch(&win, &ui, x + w - 64, sy + C_ROW_H + (C_ROW_H - 28) / 2, &new_fabric);
    y = sy + 2 * C_ROW_H + 24;
    c_text(&win, x + 4, y, c_tr("VERSION"), C_FONT_BOLD, c_theme.text_dim);
    c_text_right(&win, x + w - 64 - 12, y, c_tr("Snapshots"), C_FONT_NORMAL, c_theme.text_dim);
    if (c_switch(&win, &ui, x + w - 64, y - 6, &show_snapshots)) version_scroll = 0;
    y += 26;
    c_round_rect(&win, x, y, w, list_h, 12, c_theme.surface);
    for (int i = 0; i < mc_version_count; i++) if (listed(i)) rows++;
    if (c_ui_hover(&ui, x, y, w, list_h) && ui.wheel) {
        version_scroll += ui.wheel * C_ROW_H;
        ui.wheel = 0;
    }
    if (version_scroll > (long)rows * C_ROW_H - list_h) version_scroll = (long)rows * C_ROW_H - list_h;
    if (version_scroll < 0) version_scroll = 0;
    c_clip(&win, x, y, w, list_h);
    for (int i = 0, r = 0; i < mc_version_count; i++) {
        int ry;
        if (!listed(i)) continue;
        ry = y + r * C_ROW_H - (int)version_scroll;
        r++;
        if (ry + C_ROW_H < y || ry > y + list_h) continue;
        shown++;
        if (c_group_row_lit(&win, &ui, x, ry, w, C_ROW_H, i == version_pick) && ui.clicked && ui.my >= y && ui.my < y + list_h) version_pick = i;
        c_text(&win, x + 16, ry + (C_ROW_H - fh) / 2, mc_versions[i].id, i == version_pick ? C_FONT_BOLD : C_FONT_NORMAL,
               i == version_pick ? c_theme.accent_text : c_theme.text);
        c_text_right(&win, x + w - 24, ry + (C_ROW_H - fh) / 2,
                     strcmp(mc_versions[i].type, "release") ? c_tr("snapshot") : mc_versions[i].time, C_FONT_NORMAL,
                     i == version_pick ? c_theme.accent_text : c_theme.text_dim);
    }
    c_clip(&win, C_SIDEBAR_W, C_TOOLBAR_H, win.w - C_SIDEBAR_W, win.h - C_TOOLBAR_H);
    c_scrollbar(&win, &ui, x + w - 14, y + 4, 10, list_h - 8, (long)rows * C_ROW_H, list_h, &version_scroll);
    if (!mc_version_count) c_text(&win, x + 16, y + 14, c_tr("Mojang's list of versions could not be loaded."), C_FONT_NORMAL, c_theme.text_dim);
    y += list_h + 20;
    if (c_button(&win, &ui, x + w - 150, y, 150, 34, "Make Instance", 1) && !waiting) create();
    if (c_button(&win, &ui, x + w - 150 - 12 - 110, y, 110, 34, "Cancel", 0)) creating = 0;
    (void)shown;
}

/* --- Play --------------------------------------------------------------------------------------- */
static void draw_progress(int x, int y, int w, CColor text, CColor dim) {
    char t[200], a[32], b[32];
    long long total = dl_bytes_total(), done = dl_bytes_done();
    int pct = total ? (int)(done * 100 / total) : dl_total() ? dl_done() * 100 / dl_total() : 0;
    c_round_rect(&win, x, y, w, 8, 4, C_RGBA(255, 255, 255, 40));
    c_round_rect(&win, x, y, 8 + (w - 8) * pct / 100, 8, 4, C_RGB(140, 130, 255));
    c_size_text(a, sizeof(a), (unsigned long long)done);
    c_size_text(b, sizeof(b), (unsigned long long)total);
    snprintf(t, sizeof(t), c_tr("%d of %d files  \xC2\xB7  %s of %s"), dl_done(), dl_total(), a, b);
    c_text(&win, x, y + 16, t, C_FONT_NORMAL, dim);
    (void)text;
}

static void draw_hero(int x, int y, int w, int h) {
    Instance *in = current();
    CTheme keep = c_theme;
    int big = c_font_height(C_FONT_TITLE), cs = h - 24, tx = x + 32, tw = w - cs - 64;
    char line[200];
    c_smooth_rect(&win, x, y, w, h, 18, C_RGB(26, 26, 36), C_RGB(10, 10, 15), C_RGBA(255, 255, 255, 24));
    draw_cube(x + w - cs - 18, y + 12, cs);
    c_theme_make(&c_theme, 1, 0);                           /* the card is always dark: its controls too */
    c_theme.accent = keep.accent;
    c_theme.accent_text = keep.accent_text;
    c_text(&win, tx, y + 26, c_tr("ONYX  \xC2\xB7  MINECRAFT LAUNCHER FOR COLIBRI"), C_FONT_BOLD, C_RGBA(255, 255, 255, 120));
    if (in) {
        text_fit(tx, y + 50, tw, in->name, C_FONT_TITLE, C_RGB(255, 255, 255));
        instance_line(in, line, sizeof(line));
        c_text(&win, tx, y + 54 + big, line, C_FONT_NORMAL, C_RGBA(255, 255, 255, 170));
    } else {
        c_text(&win, tx, y + 50, c_tr("Welcome"), C_FONT_TITLE, C_RGB(255, 255, 255));
        c_text(&win, tx, y + 54 + big, c_tr("Make an instance to begin: a Minecraft version, with mods or without."), C_FONT_NORMAL, C_RGBA(255, 255, 255, 170));
    }
    {
        int by = y + h - 64;
        if (state == DOWNLOADING) draw_progress(tx, by + 4, tw, C_RGB(255, 255, 255), C_RGBA(255, 255, 255, 160));
        else if (in) {
            const char *label = state == RUNNING ? "Playing" : "Play";
            Account *a = account_count ? &accounts[account_chosen] : 0;
            if (c_button(&win, &ui, tx, by, 160, 44, label, 1) && state == IDLE && !waiting) play();
            if (a) snprintf(line, sizeof(line), c_tr("as %s  \xC2\xB7  %s"), a->name, a->microsoft ? "Microsoft" : c_tr("offline"));
            else snprintf(line, sizeof(line), "%s", c_tr("nobody signed in yet"));
            c_text(&win, tx + 176, by + (44 - c_font_height(C_FONT_NORMAL)) / 2, line, C_FONT_NORMAL, C_RGBA(255, 255, 255, 150));
        } else if (c_button(&win, &ui, tx, by, 190, 44, "New Instance", 1) && !waiting) open_creating();
    }
    c_theme = keep;
}

static void draw_message(int x, int y, int w) {
    if (problem[0]) {
        c_round_rect(&win, x, y, w, 40, 10, C_RGBA(255, 69, 58, 36));
        text_fit(x + 14, y + (40 - c_font_height(C_FONT_NORMAL)) / 2, w - 28, problem, C_FONT_NORMAL, c_theme.text);
    } else if (status[0]) {
        c_round_rect(&win, x, y, w, 40, 10, c_theme.surface);
        text_fit(x + 14, y + (40 - c_font_height(C_FONT_NORMAL)) / 2, w - 28, status, C_FONT_NORMAL, c_theme.text_dim);
    }
}

static int instance_menu = -1;

static void draw_play(int x, int y, int w) {
    int hero_h = 260, cols, cw, ch = 86, gap = 14;
    if (creating) { draw_creating(x, y, w); return; }
    draw_hero(x, y, w, hero_h);
    y += hero_h + 14;
    if (problem[0] || status[0]) { draw_message(x, y, w); y += 54; }
    c_text(&win, x + 4, y, c_tr("INSTANCES"), C_FONT_BOLD, c_theme.text_dim);
    y += 26;
    cols = w >= 760 ? 3 : 2;
    cw = (w - (cols - 1) * gap) / cols;
    for (int i = 0; i <= instance_count; i++) {
        int cx = x + (i % cols) * (cw + gap), cy = y + (i / cols) * (ch + gap);
        int hover = c_ui_hover(&ui, cx, cy, cw, ch), mine = i == chosen;
        char line[120];
        if (i == instance_count) {                          /* the last card: a new one */
            c_round_rect(&win, cx, cy, cw, ch, 14, hover ? c_theme.surface2 : c_theme.surface);
            c_text(&win, cx + (cw - c_text_width(c_tr("+  New Instance"), C_FONT_BOLD)) / 2, cy + (ch - c_font_height(C_FONT_BOLD)) / 2,
                   c_tr("+  New Instance"), C_FONT_BOLD, c_theme.accent);
            if (hover && ui.clicked && !waiting) open_creating();
            break;
        }
        c_round_rect(&win, cx, cy, cw, ch, 14, mine ? c_theme.accent : hover ? c_theme.surface2 : c_theme.surface);
        letter_tile(cx + 16, cy + 21, 44, instances[i].name, mine ? C_RGBA(255, 255, 255, 60) : C_RGB(46, 46, 60));
        text_fit(cx + 74, cy + 22, cw - 90, instances[i].name, C_FONT_BOLD, mine ? c_theme.accent_text : c_theme.text);
        instance_line(&instances[i], line, sizeof(line));
        text_fit(cx + 74, cy + 46, cw - 90, line, C_FONT_NORMAL, mine ? c_theme.accent_text : c_theme.text_dim);
        if (hover && ui.clicked && state == IDLE) { chosen = i; problem[0] = 0; }
        if (hover && ui.right_clicked) { instance_menu = i; c_menu_open(&menu, &ui); }
    }
}

/* --- Mods ------------------------------------------------------------------------------------------- */
static ModFile mods[256];
static int mod_n = -1, mods_of = -1, updates_known;
static ModHit hits[20];
static int hit_n = -1;
static char query[80];
static long mods_scroll;

static void mods_reload(void) {
    Instance *in = current();
    mod_n = in ? mods_list(in, mods, 256) : 0;
    mods_of = chosen;
    updates_known = 0;
}

static void search(void) {
    char err[200] = "";
    Instance *in = current();
    if (!in) return;
    waiting = 1;
    hit_n = mods_search(in, query, hits, 20, err, sizeof(err));
    waiting = 0;
    if (hit_n < 0) fail(err);
}

static int is_installed(const char *project) {
    for (int i = 0; i < mod_n; i++) if (!strcmp(mods[i].project, project)) return 1;
    return 0;
}

static void draw_mods(int x, int y, int w) {
    Instance *in = current();
    int fh = c_font_height(C_FONT_NORMAL), sy, top = y;
    char t[200], dir[300];
    if (!in) { c_text(&win, x, y, c_tr("Make an instance first (Play)."), C_FONT_NORMAL, c_theme.text_dim); return; }
    if (mods_of != chosen || mod_n < 0) { mods_reload(); hit_n = -1; }
    if (c_ui_hover(&ui, x, y, w, win.h - y) && ui.wheel) { mods_scroll += ui.wheel * 40; ui.wheel = 0; }
    if (mods_scroll < 0) mods_scroll = 0;
    y -= (int)mods_scroll;
    snprintf(t, sizeof(t), c_tr("Mods of %s"), in->name);
    c_text(&win, x, y, t, C_FONT_LARGE, c_theme.text);
    y += 44;
    if (!in->fabric) {
        c_text_wrap(&win, x, y, w, c_tr("This instance plays Minecraft without mods. For mods, make an instance with Fabric (New Instance)."),
                    C_FONT_NORMAL, c_theme.text_dim);
        return;
    }
    if (problem[0] || status[0]) { draw_message(x, y, w); y += 54; }
    /* installed */
    snprintf(t, sizeof(t), c_tr("INSTALLED (%d)"), mod_n);
    sy = c_group(&win, x, y, w, t, mod_n ? mod_n : 1);
    for (int i = 0; i < mod_n; i++) {
        int ry = sy + i * C_ROW_H;
        if (i) c_fill(&win, x + 16, ry, w - 32, 1, c_theme.line);
        if (c_switch(&win, &ui, x + 16, ry + (C_ROW_H - 28) / 2, &mods[i].enabled) && !waiting) {
            mods[i].enabled = !mods[i].enabled;             /* (the switch flipped it: mods_toggle flips the file) */
            if (mods_toggle(in, &mods[i]) < 0) fail(c_tr("The mod could not be switched"));
        }
        text_fit(x + 84, ry + (C_ROW_H - fh) / 2, w - 330, mods[i].title, C_FONT_NORMAL, mods[i].enabled ? c_theme.text : c_theme.text_dim);
        if (mods[i].update) c_text_right(&win, x + w - 110, ry + (C_ROW_H - fh) / 2, c_tr("newer version"), C_FONT_BOLD, c_theme.accent);
        else c_text_right(&win, x + w - 110, ry + (C_ROW_H - fh) / 2, mods[i].version, C_FONT_NORMAL, c_theme.text_dim);
        if (c_button(&win, &ui, x + w - 96, ry + (C_ROW_H - C_BUTTON_H) / 2, 80, C_BUTTON_H, "Remove", 0) && !waiting) {
            if (mods_remove(in, &mods[i]) == 0) { say(c_tr("%s removed"), mods[i].title); mods_reload(); }
            break;
        }
    }
    if (!mod_n) c_group_row(&win, x, sy, w, 0, "No mods yet: find some below", 0);
    y = sy + (mod_n ? mod_n : 1) * C_ROW_H + 12;
    {
        int bx = x;
        if (c_button(&win, &ui, bx, y, 170, 32, "Check for Updates", 0) && !waiting) {
            char err[200] = "";
            int n;
            waiting = 1;
            n = mods_check_updates(in, mods, mod_n, err, sizeof(err));
            waiting = 0;
            if (n < 0) fail(err);
            else { updates_known = 1; if (n) { snprintf(t, sizeof(t), c_tr("%d mods have a newer version"), n); say("%s", t); } else say("%s", c_tr("Every mod is up to date")); }
        }
        bx += 182;
        if (updates_known && c_button(&win, &ui, bx, y, 130, 32, "Update All", 1) && !waiting) {
            char err[200] = "";
            int n;
            waiting = 1;
            n = mods_update_all(in, err, sizeof(err));
            waiting = 0;
            mods_reload();
            if (n < 0) fail(err); else { snprintf(t, sizeof(t), c_tr("%d mods updated"), n); say("%s", t); }
        }
        if (c_button(&win, &ui, x + w - 150, y, 150, 32, "Show in Files", 0)) { instance_mods_dir(in, dir, sizeof(dir)); c_spawn_app("files", dir); }
    }
    y += 56;
    /* Modrinth */
    c_text(&win, x + 4, y, c_tr("FIND MODS ON MODRINTH"), C_FONT_BOLD, c_theme.text_dim);
    y += 26;
    if (c_textfield(&win, &ui, 2, x, y, w - 132, query, sizeof(query), "Search mods (e.g. Sodium, minimap)") && !waiting) search();
    if (c_button(&win, &ui, x + w - 120, y - 1, 120, 34, "Search", 1) && !waiting) search();
    y += 48;
    if (hit_n < 0 && !waiting) search();                    /* the first time: the most loved mods for this version */
    for (int i = 0; i < hit_n; i++) {
        ModHit *h = &hits[i];
        int ry = y + i * 86, installed = is_installed(h->id);
        Icon *ic = icon_for(h->icon_url);
        char d[32];
        if (ry > win.h || ry + 80 < top) continue;
        c_round_rect(&win, x, ry, w, 76, 14, c_theme.surface);
        if (ic) c_image_scaled(&win, x + 16, ry + 18, 40, 40, ic->px, ic->w, ic->h, 1); else letter_tile(x + 16, ry + 18, 40, h->title, C_RGB(48, 176, 120));
        text_fit(x + 72, ry + 14, w - 250, h->title, C_FONT_BOLD, c_theme.text);
        short_number(h->downloads, d, sizeof(d));
        snprintf(t, sizeof(t), c_tr("by %s  \xC2\xB7  %s downloads"), h->author, d);
        c_text_right(&win, x + w - 130, ry + 14, t, C_FONT_NORMAL, c_theme.text_dim);
        text_fit(x + 72, ry + 40, w - 220, h->description, C_FONT_NORMAL, c_theme.text_dim);
        if (installed) c_text_right(&win, x + w - 24, ry + 40, c_tr("Installed"), C_FONT_BOLD, C_COLOR_GOOD);
        else if (c_button(&win, &ui, x + w - 110, ry + 34, 94, C_BUTTON_H, "Install", 1) && !waiting) {
            char err[300] = "";
            waiting = 1;
            say(c_tr("Installing %s ..."), h->title);
            if (mods_install(in, h->id, err, sizeof(err)) < 0) fail(err);
            else say(c_tr("%s installed (with what it needs)"), h->title);
            waiting = 0;
            mods_reload();
        }
    }
    if (hit_n == 0) c_text(&win, x, y, c_tr("Nothing found for this version."), C_FONT_NORMAL, c_theme.text_dim);
}

/* --- Accounts ----------------------------------------------------------------------------------------- */
static DeviceCode code;
static int code_on;
static uint64_t code_next;
static char offline_name[24];

static void draw_accounts(int x, int y, int w) {
    int fh = c_font_height(C_FONT_NORMAL), sy;
    c_text(&win, x, y, c_tr("Who Plays"), C_FONT_LARGE, c_theme.text);
    y += 44;
    if (problem[0] || status[0]) { draw_message(x, y, w); y += 54; }
    sy = c_group(&win, x, y, w, "ACCOUNTS", account_count ? account_count : 1);
    for (int i = 0; i < account_count; i++) {
        int ry = sy + i * C_ROW_H, hover = c_group_row_lit(&win, &ui, x, ry, w - 110, C_ROW_H, i == account_chosen);
        CColor tc = i == account_chosen ? c_theme.accent_text : c_theme.text;
        letter_tile(x + 14, ry + 8, 28, accounts[i].name, accounts[i].microsoft ? C_RGB(16, 124, 16) : C_RGB(120, 120, 135));
        c_text(&win, x + 54, ry + (C_ROW_H - fh) / 2, accounts[i].name, C_FONT_BOLD, tc);
        c_text(&win, x + 60 + c_text_width(accounts[i].name, C_FONT_BOLD), ry + (C_ROW_H - fh) / 2,
               accounts[i].microsoft ? "Microsoft" : c_tr("offline (only alone)"), C_FONT_NORMAL, i == account_chosen ? c_theme.accent_text : c_theme.text_dim);
        if (hover && ui.clicked) { account_chosen = i; accounts_save(); }
        if (c_button(&win, &ui, x + w - 96, ry + (C_ROW_H - C_BUTTON_H) / 2, 80, C_BUTTON_H, "Remove", 0)) { account_remove(i); break; }
    }
    if (!account_count) c_group_row(&win, x, sy, w, 0, "Nobody yet", 0);
    y = sy + (account_count ? account_count : 1) * C_ROW_H + 24;

    /* Microsoft */
    sy = c_group(&win, x, y, w, "MICROSOFT", 1);
    if (!code_on) {
        c_text_wrap(&win, x + 16, sy + 12, w - 250, c_tr("Sign in with your Microsoft account that owns Minecraft: Java Edition. You type a code at microsoft.com -- Onyx never sees your password."),
                    C_FONT_NORMAL, c_theme.text_dim);
        if (c_button(&win, &ui, x + w - 210, sy + 7, 194, C_BUTTON_H, "Sign in with Microsoft", 1) && !waiting) {
            char err[300] = "";
            waiting = 1;
            if (ms_start(&code, err, sizeof(err)) == 0) { code_on = 1; code_next = c_millis() + code.interval * 1000; problem[0] = 0; }
            else fail(err);
            waiting = 0;
        }
        y = sy + C_ROW_H + 40;
    } else {
        int cy = sy;
        c_fill(&win, x, cy, w, 170, c_theme.surface);
        c_text(&win, x + 20, cy + 16, c_tr("1. Open this address on your phone or here:"), C_FONT_NORMAL, c_theme.text_dim);
        c_text(&win, x + 20, cy + 40, code.verify_url, C_FONT_BOLD, c_theme.text);
        c_text(&win, x + 20, cy + 72, c_tr("2. Type this code and sign in there:"), C_FONT_NORMAL, c_theme.text_dim);
        c_text(&win, x + 20, cy + 96, code.user_code, C_FONT_TITLE, c_theme.accent);
        if (c_button(&win, &ui, x + w - 180, cy + 30, 160, C_BUTTON_H, "Open in Browser", 0)) c_spawn_app("browser", code.verify_url);
        if (c_button(&win, &ui, x + w - 180, cy + 120, 160, C_BUTTON_H, "Cancel", 0)) code_on = 0;
        c_text_right(&win, x + w - 200, cy + 136, c_tr("waiting for you ..."), C_FONT_NORMAL, c_theme.text_dim);
        y = cy + 194;
    }

    /* offline */
    sy = c_group(&win, x, y, w, "OFFLINE NAME (PLAYING ALONE, TESTING)", 1);
    if (c_textfield(&win, &ui, 3, x + 16, sy + 7, w - 160, offline_name, sizeof(offline_name), "Name (3-16 letters, digits, _)") ||
        (c_button(&win, &ui, x + w - 130, sy + 7, 114, C_BUTTON_H, "Add", 0) && offline_name[0])) {
        if (account_add_offline(offline_name) == 0) { say(c_tr("%s added"), offline_name); offline_name[0] = 0; }
        else fail(c_tr("A name has 3 to 16 letters, digits or _ (no spaces)"));
    }
}

static void poll_code(void) {
    char err[300] = "";
    int r;
    if (!code_on || waiting || c_millis() < code_next) return;
    waiting = 1;
    r = ms_poll(&code, err, sizeof(err));
    waiting = 0;
    code_next = c_millis() + code.interval * 1000;
    if (r > 0) { code_on = 0; say(c_tr("Signed in as %s"), accounts[account_chosen].name); }
    else if (r < 0) { code_on = 0; fail(err); }
}

/* --- Settings ---------------------------------------------------------------------------------------- */
static char client_id[80];
static int client_loaded, ask_delete;

/* the Java versions installed side by side: "8, 17, 21" (each game takes the one Mojang names) */
static void java_versions(char *out, int max) {
    DIR *d = opendir("/system/runtimes");
    struct dirent *e;
    int have[8], n = 0;
    while (d && n < 8 && (e = readdir(d))) {
        char family[40], version[40];
        if (e->d_name[0] == '.' || c_runtime_family(e->d_name, family, sizeof(family)) < 0 || strcmp(family, "java") ||
            c_runtime_version(e->d_name, version, sizeof(version)) < 0) continue;
        int v = atoi(version), at = n++;
        while (at > 0 && have[at - 1] > v) { have[at] = have[at - 1]; at--; }
        have[at] = v;
    }
    if (d) closedir(d);
    out[0] = 0;
    for (int i = 0; i < n; i++) { size_t l = strlen(out); snprintf(out + l, max - l, "%s%d", i ? ", " : "", have[i]); }
    if (!n) snprintf(out, max, "%s", c_tr("not installed (Onyx asks for it when a game needs it)"));
}

static void draw_settings(int x, int y, int w) {
    Instance *in = current();
    int sy, fh = c_font_height(C_FONT_NORMAL);
    char t[200], java[80];
    if (!client_loaded) { if (c_pref_text("client_id", client_id, sizeof(client_id)) != 0) client_id[0] = 0; client_loaded = 1; }
    if (in) {
        int mem = in->memory_mb / 256;
        snprintf(t, sizeof(t), c_tr("INSTANCE %s"), in->name);
        sy = c_group(&win, x, y, w, t, 3);
        c_group_row(&win, x, sy, w, 0, "Memory for the game", 0);
        if (c_slider(&win, &ui, x + 220, sy + (C_ROW_H - 20) / 2, w - 340, &mem, 4, 32)) { in->memory_mb = mem * 256; store_save_instance(in); }
        snprintf(t, sizeof(t), "%.1f GB", in->memory_mb / 1024.0);
        c_text_right(&win, x + w - 16, sy + (C_ROW_H - fh) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
        c_group_row(&win, x, sy + C_ROW_H, w, 1, "Its folder", 0);
        if (c_button(&win, &ui, x + w - 270, sy + C_ROW_H + 7, 120, C_BUTTON_H, "Show in Files", 0)) { instance_dir(in, t, sizeof(t)); c_spawn_app("files", t); }
        if (c_button(&win, &ui, x + w - 140, sy + C_ROW_H + 7, 124, C_BUTTON_H, "Delete ...", 0)) ask_delete = 1;
        c_group_row(&win, x, sy + 2 * C_ROW_H, w, 2, "Java arguments", 0);
        if (c_textfield(&win, &ui, 5, x + 220, sy + 2 * C_ROW_H + 7, w - 236, in->java_args, sizeof(in->java_args), "e.g. -XX:+UseSerialGC") ||
            (ui.focus != 5 && ui.clicked)) store_save_instance(in);
        y = sy + 3 * C_ROW_H + 24;
    }
    sy = c_group(&win, x, y, w, "MICROSOFT SIGN-IN", 1);
    c_group_row(&win, x, sy, w, 0, "App ID", 0);
    if (c_textfield(&win, &ui, 4, x + 120, sy + 7, w - 230, client_id, sizeof(client_id), "the client ID of your app at Microsoft") ||
        c_button(&win, &ui, x + w - 100, sy + 7, 84, C_BUTTON_H, "Save", 0)) {
        if (client_id[0]) c_pref_set_text("client_id", client_id); else c_pref_delete("client_id");
        say("%s", c_tr("Saved"));
    }
    y = sy + C_ROW_H + 8;
    y += c_text_wrap(&win, x + 4, y, w - 8, c_tr("Microsoft only lets registered apps sign people in: register one (free) at portal.azure.com as a public client, "
                                                  "and Mojang has to allow it for Minecraft. Until then, offline names work for playing alone."),
                     C_FONT_NORMAL, c_theme.text_dim) + 24;
    sy = c_group(&win, x, y, w, "ONYX", 3);
    c_group_row(&win, x, sy, w, 0, "Everything lives in", ONYX_DIR);
    java_versions(java, sizeof(java));
    c_group_row(&win, x, sy + C_ROW_H, w, 1, "Java", java);
    c_group_row(&win, x, sy + 2 * C_ROW_H, w, 2, "Version", "1.0");
}

/* --- Log ------------------------------------------------------------------------------------------------ */
static void draw_log(int x, int y, int w) {
    int h = win.h - y - 20, cw, ch;
    if (!term) {
        c_text_wrap(&win, x, y, w, c_tr("When the game runs, its messages show here."), C_FONT_NORMAL, c_theme.text_dim);
        return;
    }
    c_round_rect(&win, x, y, w, h, 12, C_RGB(14, 14, 20));
    c_term_cell(&cw, &ch);
    c_term_resize(term, (w - 24) / cw, (h - 24) / ch);
    c_term_draw(term, &win, x + 12, y + 12, C_RGB(220, 222, 235), C_RGB(14, 14, 20), 0);
}

/* --- The window --------------------------------------------------------------------------------------- */
static void draw(void) {
    int clicked, y, right = win.w, x = C_SIDEBAR_W + 28, w = win.w - C_SIDEBAR_W - 56;
    static const char *const inst_items[] = {"Show in Files", "-", "Delete ..."};
    c_menu_hide_input(&ui, &menu);
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    clicked = c_sidebar(&win, &ui, "Onyx", pages, PAGES, page);
    if (clicked >= 0) { if (clicked != page) problem[0] = status[0] = 0; page = clicked; creating = 0; }
    y = c_toolbar(&win, C_SIDEBAR_W, creating && page == P_PLAY ? "New Instance" : pages[page].label) + 20;
    if (page == P_PLAY && !creating && c_toolbar_button(&win, &ui, &right, 140, "New Instance", 0) && !waiting) open_creating();
    if (page == P_LOG && state == RUNNING && c_toolbar_button(&win, &ui, &right, 120, "Stop Game", 0)) c_term_stop(term);
    c_clip(&win, C_SIDEBAR_W, C_TOOLBAR_H, win.w - C_SIDEBAR_W, win.h - C_TOOLBAR_H);
    switch (page) {
    case P_PLAY: draw_play(x, y, w); break;
    case P_MODS: draw_mods(x, y, w); break;
    case P_ACCOUNTS: draw_accounts(x, y, w); break;
    case P_SETTINGS: draw_settings(x, y, w); break;
    case P_LOG: draw_log(x, y, w); break;
    }
    c_clip(&win, 0, 0, 0, 0);
    if (ask_delete && current()) {
        char t[200];
        int r;
        snprintf(t, sizeof(t), c_tr("Delete %s?"), current()->name);
        r = c_ask(&win, &ui, t, c_tr("Its worlds, mods and settings go too. The game's own files stay for other instances."), "Delete", 0);
        if (r == 1) { store_delete_instance(chosen); chosen = 0; mods_of = -1; ask_delete = 0; }
        else if (r == 3) ask_delete = 0;
    }
    {
        int i = c_menu(&win, &ui, &menu, inst_items, 3);
        if (i >= 0 && instance_menu >= 0 && instance_menu < instance_count) {
            char t[300];
            if (i == 0) { instance_dir(&instances[instance_menu], t, sizeof(t)); c_spawn_app("files", t); }
            if (i == 2) { chosen = instance_menu; ask_delete = 1; }
        }
    }
}

static void frame(void) {
    draw();
    c_ui_end(&ui);
    c_present(&win);
}

/* while a list or an answer comes: keep the window alive (no new actions: "waiting") */
static void keep_alive(void) {
    CEvent e;
    static uint64_t last;
    while (c_event(&e, 0)) {
        if (e.type == EV_CLOSE) exit(0);
        if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
        c_ui_event(&ui, &e);
    }
    if (c_millis() - last < 33) { c_event(&e, 5); return; }   /* ~30 pictures a second is plenty */
    last = c_millis();
    frame();
}

static void open_creating(void);
static void play(void);
static int menu_do(int m) {
    char t[300];
    if (m >= M_GO_PLAY && m <= M_GO_LOG) {
        if (page != m - M_GO_PLAY) problem[0] = status[0] = 0;   /* a message belongs to the page it came on */
        page = m - M_GO_PLAY;
        creating = 0;
        if (page == P_ACCOUNTS && !account_count) ui.focus = 3;        /* typing a name can start at once */
        if (page == P_MODS) ui.focus = 2;
        return 1;
    }
    if (m == M_NEW && !waiting) { page = P_PLAY; open_creating(); return 1; }
    if (m == M_PLAY && !waiting) { page = P_PLAY; creating = 0; play(); return 1; }
    if (m == M_FOLDER) {
        if (current()) instance_dir(current(), t, sizeof(t)); else snprintf(t, sizeof(t), ONYX_DIR);
        c_spawn_app("files", t);
        return 1;
    }
    return 0;
}

/* Ctrl+N, Ctrl+P, Ctrl+1 ... */
static int shortcut(const CEvent *e) {
    if (e->type == EV_MENU) return menu_do(e->x);
    if (e->type != EV_KEY || !(e->mods & MOD_CTRL)) return 0;
    if (e->key == 'n') return menu_do(M_NEW);
    if (e->key == 'p') return menu_do(M_PLAY);
    if (e->key >= '1' && e->key <= '5') return menu_do(M_GO_PLAY + e->key - '1');
    return 0;
}

int main(void) {
    CEvent e;
    c_fetch_identity(ONYX_AGENT, "application/json, */*", 0);
    if (c_window_open(&win, 1080, 720, "Onyx", WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 880, 600);
    c_menu_set(&win, menu_items, (int)(sizeof(menu_items) / sizeof(menu_items[0])));
    while_waiting = keep_alive;
    store_init();
    accounts_load();
    frame();
    for (;;) {
        int changed = 0, wait = 500;
        if (state == DOWNLOADING) {
            if (dl_pump()) {
                if (dl_error()[0]) { state = IDLE; fail(dl_error()); }
                else start_game();
            }
            wait = 16;
        }
        if (state == RUNNING && term) {
            if (!c_term_run(term, &changed)) {
                char t[200];
                state = IDLE;
                snprintf(t, sizeof(t), c_tr("The game ended (code %d). Its messages: Log"), c_term_code(term));
                if (c_term_code(term)) fail(t); else say("%s", t);
            }
            wait = 30;
        }
        if (icons_pump()) wait = 30;
        poll_code();
        if (code_on) wait = 250;
        if (c_event(&e, wait)) {
            if (e.type == EV_CLOSE) break;
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            if (!shortcut(&e) && !(page == P_LOG && term && c_term_event(term, &e, C_SIDEBAR_W + 40, C_TOOLBAR_H + 32))) c_ui_event(&ui, &e);
            while (c_event(&e, 0)) {                       /* everything waiting, then one picture */
                if (e.type == EV_CLOSE) goto out;
                if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
                if (!shortcut(&e)) c_ui_event(&ui, &e);
            }
        }
        frame();
    }
out:
    if (state == RUNNING && term) c_term_stop(term);       /* the game does not outlive its launcher's window */
    icons_forget();
    return 0;
}
