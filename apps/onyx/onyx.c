/* Onyx -- Minecraft launcher for Colibri: the window.

   Built like Settings: the sidebar, a toolbar for each page, groups of rows on cards. Everything that
   asks something (a new instance, signing in, an offline name, deleting) is a card in front of the
   window (c_sheet), and a problem is said on a card too, in plain words (c_tell).

   Play      the chosen instance on a large dark card with its stone and the Play button (and the
             progress while the game's files come); below it every instance
   Mods      the instance's mods (on/off, newer versions, remove) and Modrinth's (search, install)
   Accounts  who plays: a Microsoft account (a code typed at microsoft.com/link) or an offline name
   Settings  the instance's memory and Java arguments, Microsoft's app ID, where everything lives
   Log       what the game writes while it runs

   Everything that waits for the network draws the window meanwhile (while_waiting), so Onyx never
   freezes; while it waits, a running bar says what for and the controls rest ("busy"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include "onyx.h"

#define CUBE_FILE "/apps/onyx/data/cube.png"
#define CX (C_SIDEBAR_W + 24)                 /* the page, as in Settings */
#define CW (win.w - C_SIDEBAR_W - 48)

static CWindow win;
static CUi ui;
static CMenu menu;
static int page, chosen;                      /* chosen: the instance (index in instances[]) */
static int scroll, page_h;                    /* a page taller than the window scrolls */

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

/* --- What is going on ------------------------------------------------------------------------------ */
enum { IDLE, DOWNLOADING, RUNNING };
static int state;
static CTerm *term;
static int term_pid = -1;

static int busy;                              /* waiting for the network: the controls rest */
static char busy_text[200];
static char news[300];                        /* "Sodium installed": a strip on the page for a while */
static int news_kind;
static uint64_t news_at;

/* The cards in front of the window: one at a time */
enum { CARD_NONE, CARD_NEW, CARD_MICROSOFT, CARD_OFFLINE, CARD_DELETE, CARD_REMOVE_ACCOUNT, CARD_PROBLEM };
static CSheet card, hold;                     /* hold: the input taken away while busy */
static int card_kind, card_arg;
static char problem_title[160], problem_text[400];

static void open_card(int kind) { card_kind = kind; c_sheet_open(&card, &ui); }

static void say(int kind, const char *text) {
    snprintf(news, sizeof(news), "%s", text);
    news_kind = kind;
    news_at = c_millis();
}

/* Something went wrong: a card says what, and what to do. text: the reason (already in plain words) */
static void problem(const char *title, const char *text) {
    snprintf(problem_title, sizeof(problem_title), "%s", c_tr(title));
    snprintf(problem_text, sizeof(problem_text), "%s", text && text[0] ? text : c_tr("Something unexpected happened. Please try again."));
    if (strstr(problem_text, "network") || strstr(problem_text, "DNS") || strstr(problem_text, "no answer") ||
        strstr(problem_text, "Netzwerk") || strstr(problem_text, "keine Antwort"))
        snprintf(problem_text + strlen(problem_text), sizeof(problem_text) - strlen(problem_text), "\n\n%s",
                 c_tr("Check that the computer is online, then try again."));
    open_card(CARD_PROBLEM);
}

static void wait_begin(const char *text) { busy = 1; snprintf(busy_text, sizeof(busy_text), "%s", text); }
static void wait_end(void) { busy = 0; busy_text[0] = 0; }

static Instance *current(void) { return chosen >= 0 && chosen < instance_count ? &instances[chosen] : 0; }

/* --- Pictures ----------------------------------------------------------------------------------- */
static uint32_t *cube_px;                     /* the stone (drawn smaller with c_image_scaled) */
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
    int busy_icons = 0, changed = 0;
    for (int i = 0; i < 40; i++) {
        Icon *c = &icons[i];
        if (!c->f) continue;
        busy_icons = 1;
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
    return busy_icons || changed;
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
    char dot = c_decimal_point();
    if (n >= 1000000) snprintf(out, max, "%lld%c%lld M", n / 1000000, dot, n / 100000 % 10);
    else if (n >= 1000) snprintf(out, max, "%lld%c%lld k", n / 1000, dot, n / 100 % 10);
    else snprintf(out, max, "%lld", n);
}

static void letter_tile(int x, int y, int s, const char *name, CColor col) {
    char l[8] = "?";
    if (name[0]) { int n = 1; while (((unsigned char)name[n] & 0xC0) == 0x80) n++; snprintf(l, sizeof(l), "%.*s", n, name); }
    c_smooth_rect(&win, x, y, s, s, s / 4.0f, col, col, 0);
    c_text(&win, x + (s - c_text_width(l, C_FONT_BOLD)) / 2, y + (s - c_font_height(C_FONT_BOLD)) / 2, l, C_FONT_BOLD, C_RGB(255, 255, 255));
}

static void instance_line(const Instance *in, char *out, int max) {
    if (in->fabric) snprintf(out, max, c_tr("Minecraft %s  \xC2\xB7  Fabric"), in->version);
    else snprintf(out, max, c_tr("Minecraft %s"), in->version);
}

/* the widest of these labels (translated), for the column where the controls of a group start */
static int labels_w(const char *const *labels, int n) {
    int w = 0;
    for (int i = 0; i < n; i++) { int t = c_text_width(c_tr(labels[i]), C_FONT_NORMAL); if (t > w) w = t; }
    return w;
}

/* a card for rows of their own height (the rows of c_group are C_ROW_H high) */
static int tall_group(int x, int y, int w, const char *heading, int h) {
    if (heading) { c_text(&win, x + 4, y, c_tr(heading), C_FONT_BOLD, c_theme.text_dim); y += 26; }
    c_round_rect(&win, x, y, w, h, 12, c_theme.surface);
    return y;
}

/* what is going on, at the top of a page: the running bar while waiting, else the latest news */
static int draw_news(int x, int y, int w) {
    if (busy && busy_text[0] && page != P_PLAY) {             /* (on Play the dark card shows it) */
        int h = c_notice(&win, x, y, w, C_NOTICE_NEWS, busy_text);
        c_progress(&win, x + 36, y + h - 12, w - 52, 0, 0);
        return h + 16;
    }
    if (news[0] && c_millis() - news_at < 6000) {
        int h = c_notice(&win, x, y, w, news_kind, news);
        c_animate(250);                       /* (it goes away by itself) */
        return h + 16;
    }
    return 0;
}

/* --- Starting the game ------------------------------------------------------------------------------ */
static char java_bin[200];                    /* the Java this game runs on (/system/runtimes/java-17/bin/java) */

static void play(void) {
    Instance *in = current();
    char err[300] = "";
    if (!in || state != IDLE || busy) return;
    if (!account_count) {
        page = P_ACCOUNTS;
        say(C_NOTICE_NEWS, c_tr("Choose who plays first: sign in with Microsoft, or add an offline name."));
        return;
    }
    wait_begin(c_tr("Getting Minecraft ready ..."));
    if (!game_java(in, 1, java_bin, sizeof(java_bin), err, sizeof(err))) { wait_end(); problem("Java is missing", err); return; }   /* missing: offered */
    if (game_prepare(in, err, sizeof(err)) < 0) { wait_end(); problem("Minecraft could not be made ready", err); return; }
    wait_end();
    state = DOWNLOADING;
}

static void start_game(void) {
    Instance *in = current();
    Account *a = account_count ? &accounts[account_chosen] : 0;
    char err[300] = "", args[400], at[420];
    const char *argv[2];
    if (!in || !a) { state = IDLE; return; }
    if (a->microsoft) {
        wait_begin(c_tr("Checking the sign-in with Microsoft ..."));
        if (ms_refresh(a, err, sizeof(err)) < 0) { wait_end(); state = IDLE; problem("The sign-in has run out", err); return; }
        wait_end();
    }
    if (game_write_args(in, a->name, a->uuid, a->token, a->microsoft, args, sizeof(args), err, sizeof(err)) < 0) {
        state = IDLE; problem("Minecraft could not be started", err); return;
    }
    if (term) c_term_free(term);
    if (!(term = c_term_new(100, 30))) { state = IDLE; problem("Minecraft could not be started", c_tr("There is not enough memory left.")); return; }
    snprintf(at, sizeof(at), "@%s", args);                  /* everything else is in the file (Java reads it itself) */
    argv[0] = "java";
    argv[1] = at;
    term_pid = c_term_start(term, java_bin, argv, 2);
    if (term_pid < 0) { state = IDLE; problem("Minecraft could not be started", c_tr("Java did not start.")); return; }
    in->played = now_seconds();
    store_save_instance(in);
    state = RUNNING;
}

/* --- New instance (a card) ---------------------------------------------------------------------- */
static int show_snapshots, new_fabric = 1, version_pick = -1;
static char new_name[48];
static long version_scroll;

static int listed(int i) { return !strcmp(mc_versions[i].type, "release") || (show_snapshots && !strcmp(mc_versions[i].type, "snapshot")); }

static void open_creating(void) {
    char err[200] = "";
    if (busy) return;
    page = P_PLAY;
    if (!mc_version_count) {
        wait_begin(c_tr("Loading Mojang's list of versions ..."));
        if (game_load_versions(err, sizeof(err)) < 0) { wait_end(); problem("The versions could not be loaded", err); return; }
        wait_end();
    }
    new_name[0] = 0;
    version_pick = -1;
    version_scroll = 0;
    for (int i = 0; i < mc_version_count; i++) if (listed(i)) { version_pick = i; break; }      /* the newest release */
    open_card(CARD_NEW);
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
    if (store_new_instance(&in) < 0) { problem("The instance could not be made", c_tr("Its folder could not be made in Documents.")); return; }
    store_load_instances();
    chosen = 0;
    card.open = 0;
    {
        char t[200];
        snprintf(t, sizeof(t), c_tr("%s is ready: press Play"), in.name);
        say(C_NOTICE_GOOD, t);
    }
}

#define LIST_H (5 * C_ROW_H)

static void draw_new_card(void) {
    int rx, ry, rw, a, fh = c_font_height(C_FONT_NORMAL), rows = 0, lw, y, lx;
    static const char *const labels[] = {"Name", "With mods (Fabric)"};
    a = c_sheet(&win, &ui, &card, "New Instance", "Choose a Minecraft version. With Fabric you can add mods to it later.",
                600, 2 * C_ROW_H + 24 + 26 + LIST_H, version_pick >= 0 ? "Make Instance" : "!Make Instance", 0, &rx, &ry, &rw);
    if (!card.open) return;
    if ((ui.key == K_UP || ui.key == K_DOWN) && version_pick >= 0) {      /* arrows: the next version up or down */
        int step = ui.key == K_DOWN ? 1 : -1, r = 0;
        for (int i = version_pick + step; i >= 0 && i < mc_version_count; i += step) if (listed(i)) { version_pick = i; break; }
        for (int i = 0; i < version_pick; i++) if (listed(i)) r++;
        if (r * C_ROW_H < version_scroll) version_scroll = r * C_ROW_H;
        if ((r + 1) * C_ROW_H > version_scroll + LIST_H) version_scroll = (r + 1) * C_ROW_H - LIST_H;
        ui.key = 0;
    }
    /* name and Fabric */
    lw = labels_w(labels, 2);
    lx = rx + 16 + lw + 24;
    y = c_group(&win, rx, ry, rw, 0, 2);
    c_group_row(&win, rx, y, rw, 0, labels[0], 0);
    if (c_textfield(&win, &ui, 1, lx, y + 7, rw - (lx - rx) - 12, new_name, sizeof(new_name),
                    version_pick >= 0 ? mc_versions[version_pick].id : "My World") && version_pick >= 0) a = 1;
    c_group_row(&win, rx, y + C_ROW_H, rw, 1, labels[1], 0);
    c_switch(&win, &ui, rx + rw - 64, y + C_ROW_H + (C_ROW_H - 28) / 2, &new_fabric);
    /* the versions */
    y += 2 * C_ROW_H + 24;
    c_text(&win, rx + 4, y, c_tr("VERSION"), C_FONT_BOLD, c_theme.text_dim);
    c_text_right(&win, rx + rw - 48 - 12, y, c_tr("Snapshots"), C_FONT_NORMAL, c_theme.text_dim);
    if (c_switch(&win, &ui, rx + rw - 48, y - 5, &show_snapshots)) {
        version_scroll = 0;
        if (version_pick >= 0 && !listed(version_pick)) version_pick = -1;
        for (int i = 0; version_pick < 0 && i < mc_version_count; i++) if (listed(i)) version_pick = i;
    }
    y += 26;
    c_round_rect(&win, rx, y, rw, LIST_H, 12, c_theme.surface);
    for (int i = 0; i < mc_version_count; i++) if (listed(i)) rows++;
    if (c_ui_hover(&ui, rx, y, rw, LIST_H) && ui.wheel) { version_scroll += ui.wheel * C_ROW_H; ui.wheel = 0; }
    if (version_scroll > (long)rows * C_ROW_H - LIST_H) version_scroll = (long)rows * C_ROW_H - LIST_H;
    if (version_scroll < 0) version_scroll = 0;
    c_clip(&win, rx, y, rw, LIST_H);
    for (int i = 0, r = 0; i < mc_version_count; i++) {
        int vy, mine = i == version_pick;
        char when[40];
        if (!listed(i)) continue;
        vy = y + r * C_ROW_H - (int)version_scroll;
        r++;
        if (vy + C_ROW_H < y || vy > y + LIST_H) continue;
        if (c_group_row_lit(&win, &ui, rx, vy, rw - 14, C_ROW_H, mine) && ui.clicked && ui.my >= y && ui.my < y + LIST_H) version_pick = i;
        c_text(&win, rx + 16, vy + (C_ROW_H - fh) / 2, mc_versions[i].id, mine ? C_FONT_BOLD : C_FONT_NORMAL, mine ? c_theme.accent_text : c_theme.text);
        if (strcmp(mc_versions[i].type, "release")) snprintf(when, sizeof(when), "%s", c_tr("snapshot"));
        else snprintf(when, sizeof(when), "%.10s", mc_versions[i].time);
        c_text_right(&win, rx + rw - 30, vy + (C_ROW_H - fh) / 2, when, C_FONT_NORMAL, mine ? c_theme.accent_text : c_theme.text_dim);
    }
    c_clip(&win, 0, 0, 0, 0);
    c_scrollbar(&win, &ui, rx + rw - 14, y + 6, 10, LIST_H - 12, (long)rows * C_ROW_H, LIST_H, &version_scroll);
    if (!rows) c_text(&win, rx + 16, y + 14, c_tr("No versions to show."), C_FONT_NORMAL, c_theme.text_dim);
    if (a == 1) create();
}

/* --- Play --------------------------------------------------------------------------------------- */
static void draw_hero(int x, int y, int w, int h) {
    Instance *in = current();
    CTheme keep = c_theme;
    int big = c_font_height(C_FONT_TITLE), cs = h - 40, tx = x + 32, tw = w - cs - 80, by = y + h - 72;
    char line[200];
    c_smooth_rect(&win, x, y, w, h, 18, C_RGB(28, 28, 38), C_RGB(10, 10, 15), C_RGBA(255, 255, 255, 24));
    draw_cube(x + w - cs - 24, y + 20, cs);
    c_theme_make(&c_theme, 1, 0);                           /* the card is always dark: its controls too */
    c_theme.accent = keep.accent;
    c_theme.accent_text = keep.accent_text;
    snprintf(line, sizeof(line), "ONYX  \xC2\xB7  %s", c_tr("Minecraft launcher for Colibri"));
    c_text_fit(&win, tx, y + 28, tw, line, C_FONT_BOLD, C_RGBA(255, 255, 255, 120));
    if (in) {
        c_text_fit(&win, tx, y + 54, tw, in->name, C_FONT_TITLE, C_RGB(255, 255, 255));
        instance_line(in, line, sizeof(line));
        c_text_fit(&win, tx, y + 60 + big, tw, line, C_FONT_NORMAL, C_RGBA(255, 255, 255, 170));
    } else {
        c_text(&win, tx, y + 54, c_tr("Welcome"), C_FONT_TITLE, C_RGB(255, 255, 255));
        c_text_wrap(&win, tx, y + 60 + big, tw, c_tr("Make an instance to begin: a Minecraft version, with mods or without."),
                    C_FONT_NORMAL, C_RGBA(255, 255, 255, 170));
    }
    if (state == DOWNLOADING) {                             /* the game's files come */
        char a[32], b[32];
        long long total = dl_bytes_total(), done = dl_bytes_done();
        c_text(&win, tx, by, c_tr("Loading the game's files ..."), C_FONT_BOLD, C_RGB(255, 255, 255));
        if (total > 0) c_progress(&win, tx, by + 30, tw, done, total);
        else c_progress(&win, tx, by + 30, tw, dl_done(), dl_total());
        c_size_text(a, sizeof(a), (unsigned long long)done);
        c_size_text(b, sizeof(b), (unsigned long long)total);
        snprintf(line, sizeof(line), c_tr("%d of %d files  \xC2\xB7  %s of %s"), dl_done(), dl_total(), a, b);
        c_text_fit(&win, tx, by + 46, tw, line, C_FONT_NORMAL, C_RGBA(255, 255, 255, 150));
        if (dl_now(line, sizeof(line))) c_text_fit(&win, tx, by + 46 + c_font_height(C_FONT_NORMAL) + 4, tw, line, C_FONT_NORMAL, C_RGBA(255, 255, 255, 120));
    } else if (busy && page == P_PLAY && busy_text[0]) {   /* getting ready (lists, Java) */
        c_text_fit(&win, tx, by, tw, busy_text, C_FONT_BOLD, C_RGB(255, 255, 255));
        c_progress(&win, tx, by + 30, tw, 0, 0);
    } else if (in) {
        Account *acc = account_count ? &accounts[account_chosen] : 0;
        int bw = c_button_width(state == RUNNING ? "Stop Game" : "Play", 150), ty = by + 12 + (44 - c_font_height(C_FONT_NORMAL)) / 2;
        if (state == RUNNING) { if (c_button(&win, &ui, tx, by + 12, bw, 44, "Stop Game", 0) && term) c_term_stop(term); }
        else if (c_button(&win, &ui, tx, by + 12, bw, 44, "Play", 1)) play();
        if (state == RUNNING) snprintf(line, sizeof(line), "%s", c_tr("Playing now"));
        else if (acc) snprintf(line, sizeof(line), c_tr("as %s  \xC2\xB7  %s"), acc->name, acc->microsoft ? "Microsoft" : c_tr("offline"));
        else snprintf(line, sizeof(line), "%s", c_tr("Nobody has signed in yet"));
        c_text_fit(&win, tx + bw + 16, ty, tw - bw - 16, line, C_FONT_NORMAL, C_RGBA(255, 255, 255, 150));
    } else if (c_button(&win, &ui, tx, by + 12, c_button_width("New Instance ...", 170), 44, "New Instance ...", 1)) open_creating();
    c_theme = keep;
}

static int instance_menu = -1;

static int draw_play(int x, int y, int w) {
    int sy, fh = c_font_height(C_FONT_NORMAL), fb = c_font_height(C_FONT_BOLD);
    draw_hero(x, y, w, 260);
    y += 260 + 24;
    if (!instance_count) return y;
    sy = tall_group(x, y, w, "INSTANCES", instance_count * 60);
    for (int i = 0; i < instance_count; i++) {
        int ry = sy + i * 60, mine = i == chosen, hover;
        char line[120], when[60] = "";
        CColor tc = mine ? c_theme.accent_text : c_theme.text, dc = mine ? c_theme.accent_text : c_theme.text_dim;
        if (i && !mine && i != chosen + 1) c_fill(&win, x + 64, ry, w - 80, 1, c_theme.line);
        hover = c_group_row_lit(&win, &ui, x, ry, w, 60, mine);
        letter_tile(x + 16, ry + 14, 32, instances[i].name, mine ? C_RGBA(255, 255, 255, 70) : C_RGB(46, 46, 60));
        if (instances[i].played) {
            time_t t = (time_t)instances[i].played;
            struct tm *tm = localtime(&t);
            if (tm) strftime(when, sizeof(when), c_language() == C_LANG_DE ? "%d.%m.%Y" : "%Y-%m-%d", tm);
        }
        c_text_right(&win, x + w - 20, ry + (60 - fh) / 2, when, C_FONT_NORMAL, dc);
        c_text_fit(&win, x + 62, ry + 30 - fb - 1, w - 62 - 140, instances[i].name, C_FONT_BOLD, tc);
        instance_line(&instances[i], line, sizeof(line));
        c_text_fit(&win, x + 62, ry + 32, w - 62 - 140, line, C_FONT_NORMAL, dc);
        if (hover && ui.clicked && state == IDLE) chosen = i;
        if (hover && ui.right_clicked) { instance_menu = i; c_menu_open(&menu, &ui); }
    }
    return sy + instance_count * 60;
}

/* --- Mods ------------------------------------------------------------------------------------------- */
static ModFile mods[256];
static int mod_n = -1, mods_of = -1, updates_known, updates_found;
static ModHit hits[20];
static int hit_n = -1;
static char query[80], searched[80];

static void mods_reload(void) {
    Instance *in = current();
    mod_n = in ? mods_list(in, mods, 256) : 0;
    mods_of = chosen;
}

static void search(void) {
    char err[200] = "";
    Instance *in = current();
    if (!in || busy) return;
    wait_begin(c_tr("Searching Modrinth ..."));
    hit_n = mods_search(in, query, hits, 20, err, sizeof(err));
    wait_end();
    snprintf(searched, sizeof(searched), "%s", query);
    if (hit_n < 0) { hit_n = 0; problem("Modrinth could not be searched", err); }
}

static int is_installed(const char *project) {
    for (int i = 0; i < mod_n; i++) if (!strcmp(mods[i].project, project)) return 1;
    return 0;
}

static void check_updates(void) {
    Instance *in = current();
    char err[200] = "", t[200];
    if (!in || busy) return;
    wait_begin(c_tr("Asking Modrinth for newer versions ..."));
    updates_found = mods_check_updates(in, mods, mod_n, err, sizeof(err));
    wait_end();
    if (updates_found < 0) { updates_found = 0; problem("The updates could not be checked", err); return; }
    updates_known = 1;
    if (updates_found) { snprintf(t, sizeof(t), c_tr(updates_found == 1 ? "%d mod has a newer version" : "%d mods have a newer version"), updates_found); say(C_NOTICE_NEWS, t); }
    else say(C_NOTICE_GOOD, c_tr("Every mod is up to date"));
}

static void update_all(void) {
    Instance *in = current();
    char err[200] = "", t[200];
    int n;
    if (!in || busy) return;
    wait_begin(c_tr("Updating the mods ..."));
    n = mods_update_all(in, err, sizeof(err));
    wait_end();
    mods_reload();
    updates_known = updates_found = 0;
    if (n < 0) problem("The mods could not be updated", err);
    else { snprintf(t, sizeof(t), c_tr(n == 1 ? "%d mod updated" : "%d mods updated"), n); say(C_NOTICE_GOOD, t); }
}

static void install(const ModHit *h) {
    Instance *in = current();
    char err[300] = "", t[200];
    if (!in || busy) return;
    snprintf(t, sizeof(t), c_tr("Installing %s ..."), h->title);
    wait_begin(t);
    if (mods_install(in, h->id, err, sizeof(err)) < 0) { wait_end(); snprintf(t, sizeof(t), c_tr("%s could not be installed"), h->title); problem(t, err); }
    else { wait_end(); snprintf(t, sizeof(t), c_tr("%s installed (with what it needs)"), h->title); say(C_NOTICE_GOOD, t); }
    mods_reload();
}

static int draw_mods(int x, int y, int w) {
    Instance *in = current();
    int fh = c_font_height(C_FONT_NORMAL), fb = c_font_height(C_FONT_BOLD), sy, rows;
    char t[200];
    if (!in) { c_text_wrap(&win, x, y, w, c_tr("Make an instance first: Play, New Instance."), C_FONT_NORMAL, c_theme.text_dim); return y + 30; }
    if (mods_of != chosen || mod_n < 0) { mods_reload(); hit_n = -1; updates_known = 0; }
    if (!in->fabric) {
        sy = c_group(&win, x, y, w, 0, 1);
        c_text_fit(&win, x + 16, sy + (C_ROW_H - fh) / 2, w - 32, c_tr("This instance plays Minecraft without mods."), C_FONT_NORMAL, c_theme.text);
        y = sy + C_ROW_H + 8;
        y += c_text_wrap(&win, x + 4, y, w - 8, c_tr("For mods, make an instance with Fabric (New Instance) and choose it on Play."),
                         C_FONT_NORMAL, c_theme.text_dim);
        return y;
    }
    /* installed */
    snprintf(t, sizeof(t), c_tr("INSTALLED (%d)"), mod_n);
    rows = mod_n ? mod_n : 1;
    sy = c_group(&win, x, y, w, t, rows);
    for (int i = 0; i < mod_n; i++) {
        int ry = sy + i * C_ROW_H, rw = c_button_width("Remove", 80), vx = x + w - 16 - rw - 16;
        if (i) c_fill(&win, x + 16, ry, w - 32, 1, c_theme.line);
        if (c_switch(&win, &ui, x + 16, ry + (C_ROW_H - 28) / 2, &mods[i].enabled)) {
            mods[i].enabled = !mods[i].enabled;             /* (the switch flipped it: mods_toggle flips the file) */
            if (mods_toggle(in, &mods[i]) < 0) problem("The mod could not be switched", c_tr("Its file in the mods folder could not be renamed."));
        }
        {
            char v[40];
            int vw;
            c_text_cut(mods[i].version, C_FONT_NORMAL, 180, v, sizeof(v));
            if (mods[i].update) vw = c_text_right(&win, vx, ry + (C_ROW_H - fh) / 2, c_tr("newer version"), C_FONT_BOLD, c_theme.accent);
            else vw = c_text_right(&win, vx, ry + (C_ROW_H - fh) / 2, v, C_FONT_NORMAL, c_theme.text_dim);
            c_text_fit(&win, x + 80, ry + (C_ROW_H - fh) / 2, vx - vw - 24 - (x + 80), mods[i].title, C_FONT_NORMAL,
                       mods[i].enabled ? c_theme.text : c_theme.text_dim);
        }
        if (c_button(&win, &ui, x + w - 16 - rw, ry + (C_ROW_H - C_BUTTON_H) / 2, rw, C_BUTTON_H, "Remove", 0)) {
            if (mods_remove(in, &mods[i]) == 0) { snprintf(t, sizeof(t), c_tr("%s removed"), mods[i].title); say(C_NOTICE_NEWS, t); }
            mods_reload();
            break;
        }
    }
    if (!mod_n) c_group_row(&win, x, sy, w, 0, "No mods yet: find some below", 0);
    y = sy + rows * C_ROW_H + 28;

    /* Modrinth */
    c_text(&win, x + 4, y, c_tr("FIND MODS ON MODRINTH"), C_FONT_BOLD, c_theme.text_dim);
    y += 26;
    {
        int bw = c_button_width("Search", 100);
        if (c_textfield(&win, &ui, 2, x, y, w - bw - 12, query, sizeof(query), "Search mods (e.g. Sodium, minimap)")) search();
        if (c_button(&win, &ui, x + w - bw, y - 1, bw, 34, "Search", 1)) search();
    }
    y += 50;
    if (hit_n < 0 && !busy && !card.open) search();         /* the first time: the most loved mods for this version */
    if (hit_n <= 0) {
        if (hit_n == 0 && !busy) {
            sy = c_group(&win, x, y, w, 0, 1);
            c_text_fit(&win, x + 16, sy + (C_ROW_H - fh) / 2, w - 32,
                       c_tr(searched[0] ? "Nothing found for this Minecraft version." : "Modrinth has nothing for this Minecraft version yet."),
                       C_FONT_NORMAL, c_theme.text_dim);
            y = sy + C_ROW_H;
        }
        return y;
    }
    sy = tall_group(x, y, w, 0, hit_n * 72);
    for (int i = 0; i < hit_n; i++) {
        ModHit *h = &hits[i];
        int ry = sy + i * 72, installed = is_installed(h->id), right = x + w - 16, tw;
        Icon *ic;
        char d[32];
        if (i) c_fill(&win, x + 72, ry, w - 88, 1, c_theme.line);
        if (ry > win.h || ry + 72 < C_TOOLBAR_H) continue;
        ic = icon_for(h->icon_url);
        if (ic) c_image_scaled(&win, x + 16, ry + 16, 40, 40, ic->px, ic->w, ic->h, 1);
        else letter_tile(x + 16, ry + 16, 40, h->title, C_RGB(48, 176, 120));
        if (installed) right -= c_text_right(&win, right, ry + (72 - fb) / 2, c_tr("Installed"), C_FONT_BOLD, C_COLOR_GOOD);
        else {
            int bw = c_button_width("Install", 90);
            if (c_button(&win, &ui, right - bw, ry + (72 - C_BUTTON_H) / 2, bw, C_BUTTON_H, "Install", 1)) install(h);
            right -= bw;
        }
        tw = right - 16 - (x + 72);
        short_number(h->downloads, d, sizeof(d));
        snprintf(t, sizeof(t), c_tr("%s downloads"), d);
        {
            int dw = c_text_width(t, C_FONT_NORMAL);
            int nw = c_text_fit(&win, x + 72, ry + 14, tw - dw - 16, h->title, C_FONT_BOLD, c_theme.text);
            char by[120];
            snprintf(by, sizeof(by), c_tr("by %s"), h->author);
            c_text_fit(&win, x + 72 + nw + 8, ry + 14 + (fb - fh) / 2, tw - nw - 8 - dw - 16, by, C_FONT_NORMAL, c_theme.text_dim);
            c_text_right(&win, x + 72 + tw, ry + 14 + (fb - fh) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
        }
        c_text_fit(&win, x + 72, ry + 40, tw, h->description, C_FONT_NORMAL, c_theme.text_dim);
    }
    return sy + hit_n * 72;
}

/* --- Accounts ----------------------------------------------------------------------------------------- */
static DeviceCode code;
static int code_on;
static uint64_t code_next;
static char offline_name[24];

static void sign_in(void) {
    char err[300] = "";
    if (busy) return;
    code_on = 0;
    open_card(CARD_MICROSOFT);
    if (!ms_client_ready()) return;                         /* the card says what is missing */
    wait_begin(c_tr("Asking Microsoft for a code ..."));
    if (ms_start(&code, err, sizeof(err)) == 0) { code_on = 1; code_next = c_millis() + code.interval * 1000; }
    wait_end();
    if (!code_on) { card.open = 0; problem("Microsoft did not answer", err); }
}

static void poll_code(void) {
    char err[300] = "", t[200];
    int r;
    if (!code_on || busy || c_millis() < code_next) return;
    if (!card.open || card_kind != CARD_MICROSOFT) { code_on = 0; return; }   /* cancelled */
    r = ms_poll(&code, err, sizeof(err));                   /* (short: no running bar) */
    code_next = c_millis() + code.interval * 1000;
    if (r > 0) {
        code_on = 0;
        card.open = 0;
        snprintf(t, sizeof(t), c_tr("Signed in as %s"), accounts[account_chosen].name);
        say(C_NOTICE_GOOD, t);
    } else if (r < 0) { code_on = 0; card.open = 0; problem("The sign-in did not work", err); }
}

static void draw_microsoft_card(void) {
    int rx, ry, rw, a;
    if (!ms_client_ready()) {
        a = c_sheet(&win, &ui, &card, "Sign in with Microsoft",
                    "Microsoft only lets registered apps sign people in. Put the app ID of yours into Settings first "
                    "(Microsoft sign-in). Until then an offline name works for playing alone.", 520, 0, "Open Settings", 0, 0, 0, 0);
        if (a == 1) { card.open = 0; page = P_SETTINGS; scroll = 0; ui.focus = 4; }
        return;
    }
    a = c_sheet(&win, &ui, &card, "Sign in with Microsoft",
                "Sign in on Microsoft's own page, on this computer or on your phone. Onyx never sees your password.",
                520, code_on ? 196 : 40, 0, 0, &rx, &ry, &rw);
    (void)a;
    if (!card.open) { code_on = 0; return; }
    if (!code_on) {                                          /* the code is coming */
        c_text(&win, rx, ry + 4, c_tr("Asking Microsoft for a code ..."), C_FONT_NORMAL, c_theme.text_dim);
        c_progress(&win, rx, ry + 30, rw, 0, 0);
        return;
    }
    {
        int sy = c_group(&win, rx, ry, rw, 0, 2), fh = c_font_height(C_FONT_NORMAL), bw = c_button_width("Open in Browser", 120);
        char t[160];
        snprintf(t, sizeof(t), c_tr("1. Open %s"), code.verify_url);
        c_text_fit(&win, rx + 16, sy + (C_ROW_H - fh) / 2, rw - bw - 48, t, C_FONT_NORMAL, c_theme.text);
        if (c_button(&win, &ui, rx + rw - 16 - bw, sy + (C_ROW_H - C_BUTTON_H) / 2, bw, C_BUTTON_H, "Open in Browser", 0))
            c_spawn_app("browser", code.verify_url);
        c_group_row(&win, rx, sy + C_ROW_H, rw, 1, "2. Type this code there", 0);
        bw = c_button_width("Copy", 80);
        c_text_right(&win, rx + rw - 16 - bw - 16, sy + C_ROW_H + (C_ROW_H - c_font_height(C_FONT_LARGE)) / 2, code.user_code, C_FONT_LARGE, c_theme.accent);
        if (c_button(&win, &ui, rx + rw - 16 - bw, sy + C_ROW_H + (C_ROW_H - C_BUTTON_H) / 2, bw, C_BUTTON_H, "Copy", 0)) {
            c_copy_text(code.user_code, strlen(code.user_code));
            say(C_NOTICE_NEWS, c_tr("The code is copied"));
        }
        c_text(&win, rx, sy + 2 * C_ROW_H + 24, c_tr("Waiting until you have signed in there ..."), C_FONT_NORMAL, c_theme.text_dim);
        c_progress(&win, rx, sy + 2 * C_ROW_H + 52, rw, 0, 0);
    }
}

static void draw_offline_card(void) {
    int rx, ry, rw, a, ok, n = (int)strlen(offline_name);
    ok = n >= 3 && n <= 16;
    for (int i = 0; i < n; i++) {
        char c = offline_name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) ok = 0;
    }
    a = c_sheet(&win, &ui, &card, "Add an Offline Name",
                "For playing alone and for testing: servers that check sign-ins do not let offline names in.",
                480, 64, ok ? "Add" : "!Add", 0, &rx, &ry, &rw);
    if (!card.open) return;
    if (c_textfield(&win, &ui, 3, rx, ry, rw, offline_name, sizeof(offline_name), "Name") && ok) a = 1;
    c_text(&win, rx + 4, ry + 42, c_tr("3 to 16 letters, digits or _ (no spaces)"), C_FONT_NORMAL, n && !ok ? C_COLOR_BAD : c_theme.text_dim);
    if (a == 1 && ok) {
        char t[120];
        if (account_add_offline(offline_name) == 0) {
            snprintf(t, sizeof(t), c_tr("%s added"), offline_name);
            say(C_NOTICE_GOOD, t);
            offline_name[0] = 0;
            card.open = 0;
        } else { card.open = 0; problem("The name could not be added", c_tr("There are too many accounts: remove one first.")); }
    }
}

static int draw_accounts(int x, int y, int w) {
    int fh = c_font_height(C_FONT_NORMAL), fb = c_font_height(C_FONT_BOLD), sy;
    static const char *const add_labels[] = {"Microsoft account", "Offline name"};
    /* who plays */
    sy = c_group(&win, x, y, w, "WHO PLAYS", account_count ? account_count : 1);
    for (int i = 0; i < account_count; i++) {
        int ry = sy + i * C_ROW_H, mine = i == account_chosen, hover;
        int rw = c_button_width("Remove", 80), kx = x + w - 16 - rw - 16;
        const char *kind = accounts[i].microsoft ? "Microsoft" : c_tr("Offline");
        if (i) c_fill(&win, x + 16, ry, w - 32, 1, c_theme.line);
        hover = c_ui_hover(&ui, x, ry, kx - x, C_ROW_H);
        if (hover && !mine) c_round_rect(&win, x + 4, ry + 4, kx - x - 4, C_ROW_H - 8, 8, c_theme.surface2);
        /* the one who plays: a filled circle with a tick-dot, the others an empty ring */
        if (mine) { c_circle(&win, x + 26, ry + C_ROW_H / 2, 9, c_theme.accent); c_circle(&win, x + 26, ry + C_ROW_H / 2, 3, c_theme.accent_text); }
        else { c_circle(&win, x + 26, ry + C_ROW_H / 2, 9, c_theme.line); c_circle(&win, x + 26, ry + C_ROW_H / 2, 7, c_theme.surface); }
        letter_tile(x + 46, ry + 8, 28, accounts[i].name, accounts[i].microsoft ? C_RGB(16, 124, 16) : C_RGB(120, 120, 135));
        c_text_right(&win, kx, ry + (C_ROW_H - fh) / 2, kind, C_FONT_NORMAL, c_theme.text_dim);
        c_text_fit(&win, x + 86, ry + (C_ROW_H - fb) / 2, kx - 16 - c_text_width(kind, C_FONT_NORMAL) - (x + 86), accounts[i].name, C_FONT_BOLD, c_theme.text);
        if (hover && ui.clicked && !mine) { account_chosen = i; accounts_save(); }
        if (c_button(&win, &ui, x + w - 16 - rw, ry + (C_ROW_H - C_BUTTON_H) / 2, rw, C_BUTTON_H, "Remove", 0)) {
            card_arg = i;
            open_card(CARD_REMOVE_ACCOUNT);
        }
    }
    if (!account_count) c_group_row(&win, x, sy, w, 0, "Nobody yet: add someone below", 0);
    y = sy + (account_count ? account_count : 1) * C_ROW_H + 8;
    y += c_text_wrap(&win, x + 4, y, w - 8, c_tr("Click a name to play with it."), C_FONT_NORMAL, c_theme.text_dim) + 20;

    /* add someone */
    sy = c_group(&win, x, y, w, "ADD SOMEONE", 2);
    {
        int lw = labels_w(add_labels, 2), dx = x + 16 + lw + 24, sw = c_button_width("Sign In ...", 110), aw = c_button_width("Add ...", 110);
        if (aw > sw) sw = aw; else aw = sw;                 /* (the two buttons one above the other: as wide) */
        c_group_row(&win, x, sy, w, 0, add_labels[0], 0);
        c_text_fit(&win, dx, sy + (C_ROW_H - fh) / 2, x + w - 16 - sw - 16 - dx, c_tr("for servers and Realms"), C_FONT_NORMAL, c_theme.text_dim);
        if (c_button(&win, &ui, x + w - 16 - sw, sy + (C_ROW_H - C_BUTTON_H) / 2, sw, C_BUTTON_H, "Sign In ...", 1)) sign_in();
        c_group_row(&win, x, sy + C_ROW_H, w, 1, add_labels[1], 0);
        c_text_fit(&win, dx, sy + C_ROW_H + (C_ROW_H - fh) / 2, x + w - 16 - aw - 16 - dx, c_tr("only for playing alone"), C_FONT_NORMAL, c_theme.text_dim);
        if (c_button(&win, &ui, x + w - 16 - aw, sy + C_ROW_H + (C_ROW_H - C_BUTTON_H) / 2, aw, C_BUTTON_H, "Add ...", 0)) {
            offline_name[0] = 0;
            open_card(CARD_OFFLINE);
            ui.focus = 3;
        }
    }
    return sy + 2 * C_ROW_H;
}

/* --- Settings ---------------------------------------------------------------------------------------- */
static char client_id[80];
static int client_loaded;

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
    for (int i = 0; i < n; i++) {
        size_t l = strlen(out);
        if (i && have[i] == have[i - 1]) continue;          /* (the same version twice: an older folder) */
        snprintf(out + l, max - l, "%s%d", l ? ", " : "", have[i]);
    }
    if (!n) snprintf(out, max, "%s", c_tr("none yet (Onyx asks for it when a game needs it)"));
}

/* How to get the app ID, step by step: Microsoft signs people in only for programs it knows (each has an ID,
   like an ID card), and for Minecraft Mojang has to allow that ID too. Every launcher has gone this way. */
static int id_guide(int x, int y, int w) {
    static const char *const steps[] = {
        "Your own directory at Microsoft: a private account (@icloud.com, @outlook.com ...) has none. Make a free Azure "
        "account at azure.microsoft.com/free with the same Microsoft account. Microsoft asks for a phone number and a credit "
        "card to check it is you; it costs nothing. This makes your own directory.",
        "Open portal.azure.com and sign in. Check at the top right that your directory is shown (\"Default Directory\"), "
        "not \"Microsoft Services\". If not: the gear, then \"Directories + subscriptions\", and switch.",
        "Type \"App registrations\" into the search field at the top and open it. Click \"New registration\".",
        "Name: Onyx. Supported account types: \"Personal Microsoft accounts only\". Click \"Register\".",
        "On the left, open \"Authentication\". At the bottom (or on its tab \"Settings\"), switch \"Allow public client "
        "flows\" to Yes and save.",
        "On the left, open \"Overview\". Copy the \"Application (client) ID\", put it in above and press Save.",
        "Ask Mojang to allow the ID for Minecraft: fill in the form at aka.ms/mce-reviewappid (the ID and the name Onyx). "
        "The answer comes by e-mail and can take a few days.",
    };
    int fh = c_font_height(C_FONT_NORMAL), nw = c_text_width("7.", C_FONT_BOLD) + 10;
    y += c_text_wrap(&win, x + 4, y, w - 8, c_tr("Why: Microsoft signs people in only for programs it knows, and Mojang has to allow them "
                                                  "for Minecraft. That needs an app ID, once. How to get one:"), C_FONT_NORMAL, c_theme.text_dim) + 10;
    for (int i = 0; i < (int)(sizeof(steps) / sizeof(steps[0])); i++) {
        char num[8];
        snprintf(num, sizeof(num), "%d.", i + 1);
        c_text(&win, x + 4, y, num, C_FONT_BOLD, c_theme.text);
        y += c_text_wrap(&win, x + 4 + nw, y, w - 8 - nw, c_tr(steps[i]), C_FONT_NORMAL, c_theme.text) + 6;
    }
    (void)fh;
    return y + 4 + c_text_wrap(&win, x + 4, y + 4, w - 8, c_tr("Until Mojang says yes: play alone with an offline name (Accounts)."),
                               C_FONT_NORMAL, c_theme.text_dim);
}

static int draw_settings(int x, int y, int w) {
    Instance *in = current();
    int sy, fh = c_font_height(C_FONT_NORMAL), lw, cx;
    char t[200], java[80];
    static const char *const labels[] = {"Memory for the game", "Java arguments", "Its folder", "App ID", "Everything lives in", "Java", "Version"};
    if (!client_loaded) { if (c_pref_text("client_id", client_id, sizeof(client_id)) != 0) client_id[0] = 0; client_loaded = 1; }
    lw = labels_w(labels, 7);
    cx = x + 16 + lw + 24;
    if (in) {
        int mem = in->memory_mb / 256, vw = c_text_width("16.0 GB", C_FONT_NORMAL);
        int fw = c_button_width("Show in Files", 110), dw = c_button_width("Delete Instance ...", 130);
        sy = c_group(&win, x, y, w, "THIS INSTANCE", 3);
        c_group_row(&win, x, sy, w, 0, labels[0], 0);
        if (c_slider(&win, &ui, cx, sy + (C_ROW_H - 20) / 2, x + w - 16 - vw - 16 - cx, &mem, 4, 32)) { in->memory_mb = mem * 256; store_save_instance(in); }
        snprintf(t, sizeof(t), "%d%c%d GB", in->memory_mb / 1024, c_decimal_point(), in->memory_mb % 1024 * 10 / 1024);
        c_text_right(&win, x + w - 16, sy + (C_ROW_H - fh) / 2, t, C_FONT_NORMAL, c_theme.text_dim);
        c_group_row(&win, x, sy + C_ROW_H, w, 1, labels[1], 0);
        if (c_textfield(&win, &ui, 5, cx, sy + C_ROW_H + 7, x + w - 16 - cx, in->java_args, sizeof(in->java_args), "e.g. -XX:+UseSerialGC") ||
            (ui.focus != 5 && ui.clicked)) store_save_instance(in);
        c_group_row(&win, x, sy + 2 * C_ROW_H, w, 2, labels[2], 0);
        if (c_button(&win, &ui, x + w - 16 - dw - 8 - fw, sy + 2 * C_ROW_H + 7, fw, C_BUTTON_H, "Show in Files", 0)) { instance_dir(in, t, sizeof(t)); c_spawn_app("files", t); }
        if (c_button(&win, &ui, x + w - 16 - dw, sy + 2 * C_ROW_H + 7, dw, C_BUTTON_H, state == IDLE && !busy ? "Delete Instance ..." : "!Delete Instance ...", 0)) { card_arg = chosen; open_card(CARD_DELETE); }
        y = sy + 3 * C_ROW_H + 28;
    }
    sy = c_group(&win, x, y, w, "MICROSOFT SIGN-IN", 1);
    c_group_row(&win, x, sy, w, 0, labels[3], 0);
    {
        int bw = c_button_width("Save", 80);
        if (c_textfield(&win, &ui, 4, cx, sy + 7, x + w - 16 - bw - 12 - cx, client_id, sizeof(client_id), "the client ID of your app at Microsoft") ||
            c_button(&win, &ui, x + w - 16 - bw, sy + 7, bw, C_BUTTON_H, "Save", 0)) {
            if (client_id[0]) c_pref_set_text("client_id", client_id); else c_pref_delete("client_id");
            say(C_NOTICE_GOOD, c_tr("The app ID is saved"));
        }
    }
    y = sy + C_ROW_H + 8;
    y = id_guide(x, y, w) + 24;
    sy = c_group(&win, x, y, w, "ONYX", 3);
    c_group_row(&win, x, sy, w, 0, labels[4], ONYX_DIR);
    java_versions(java, sizeof(java));
    c_text_cut(java, C_FONT_NORMAL, x + w - 16 - cx, t, sizeof(t));
    c_group_row(&win, x, sy + C_ROW_H, w, 1, labels[5], t);
    c_group_row(&win, x, sy + 2 * C_ROW_H, w, 2, labels[6], ONYX_VERSION);
    return sy + 3 * C_ROW_H;
}

/* --- Log ------------------------------------------------------------------------------------------------ */
static void draw_log(int x, int y, int w) {
    int h = win.h - y - 24, cw, ch;
    if (!term) {
        int sy = c_group(&win, x, y, w, 0, 1);
        c_text_fit(&win, x + 16, sy + (C_ROW_H - c_font_height(C_FONT_NORMAL)) / 2, w - 32, c_tr("When the game runs, its messages show here."),
                   C_FONT_NORMAL, c_theme.text_dim);
        return;
    }
    c_round_rect(&win, x, y, w, h, 12, C_RGB(14, 14, 20));
    c_term_cell(&cw, &ch);
    c_term_resize(term, (w - 32) / cw, (h - 32) / ch);
    c_term_draw(term, &win, x + 16, y + 16, C_RGB(220, 222, 235), C_RGB(14, 14, 20), 0);
}

/* --- The cards ------------------------------------------------------------------------------------------ */
static void draw_card(void) {
    char t[200];
    int a;
    if (!card.open) { c_sheet_input(&ui, &card); return; }
    switch (card_kind) {
    case CARD_NEW: draw_new_card(); break;
    case CARD_MICROSOFT: draw_microsoft_card(); break;
    case CARD_OFFLINE: draw_offline_card(); break;
    case CARD_DELETE:
        if (card_arg < 0 || card_arg >= instance_count) { card.open = 0; break; }
        snprintf(t, sizeof(t), c_tr("Delete %s?"), instances[card_arg].name);
        a = c_sheet(&win, &ui, &card, t, "Its worlds, mods and settings are deleted too. The game's own files stay for your other instances.",
                    0, 0, "Delete", 0, 0, 0, 0);
        if (a == 1 && (state != IDLE || busy)) {           /* (its files may be coming or its game running) */
            card.open = 0;
            say(C_NOTICE_BAD, c_tr("Not now: a game is loading or running. Stop it first."));
        } else if (a == 1) {
            char name[80];
            snprintf(name, sizeof(name), "%s", instances[card_arg].name);
            if (store_delete_instance(card_arg) < 0) snprintf(t, sizeof(t), c_tr("%s could not be deleted"), name);
            else snprintf(t, sizeof(t), c_tr("%s deleted"), name);
            chosen = 0;
            mods_of = -1;
            card.open = 0;
            say(C_NOTICE_NEWS, t);
        }
        break;
    case CARD_REMOVE_ACCOUNT:
        if (card_arg < 0 || card_arg >= account_count) { card.open = 0; break; }
        snprintf(t, sizeof(t), c_tr("Remove %s?"), accounts[card_arg].name);
        a = c_sheet(&win, &ui, &card, t, accounts[card_arg].microsoft ? "To play with it again, sign in again." : "You can add the name again at any time.",
                    0, 0, "Remove", 0, 0, 0, 0);
        if (a == 1) { account_remove(card_arg); card.open = 0; }
        break;
    case CARD_PROBLEM:
        c_sheet_input(&ui, &card);
        if (c_tell(&win, &ui, problem_title, problem_text)) card.open = 0;
        break;
    }
}

/* --- The window --------------------------------------------------------------------------------------- */
static void draw(void) {
    int clicked, y, bottom = 0, right = win.w, top;
    static const char *const inst_items[] = {"Show in Files", "-", "Delete ..."};
    const char *title = pages[page].label;
    char title_buf[200];
    c_menu_hide_input(&ui, &menu);
    c_sheet_hide_input(&ui, &card);
    hold.open = busy;                                       /* waiting: nothing to click meanwhile */
    c_sheet_hide_input(&ui, &hold);
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    clicked = c_sidebar(&win, &ui, "Onyx", pages, PAGES, page);
    if (clicked >= 0 && clicked != page) { page = clicked; scroll = 0; news[0] = 0; }

    /* the toolbar: the page's title (with the instance it is about) and its buttons */
    if ((page == P_MODS || page == P_SETTINGS) && current()) {
        char whole[200];
        snprintf(whole, sizeof(whole), "%s  \xC2\xB7  %s", c_tr(title), current()->name);
        c_text_cut(whole, C_FONT_LARGE, win.w - C_SIDEBAR_W - 480, title_buf, sizeof(title_buf));
        title = title_buf;
    }
    top = c_toolbar(&win, C_SIDEBAR_W, title);
    if (page == P_PLAY && c_toolbar_button(&win, &ui, &right, 0, "New Instance ...", 0)) open_creating();
    if (page == P_MODS && current() && current()->fabric) {
        if (updates_known && updates_found && c_toolbar_button(&win, &ui, &right, 0, "Update All", 1)) update_all();
        if (c_toolbar_button(&win, &ui, &right, 0, "Check for Updates", 0)) check_updates();
        if (c_toolbar_button(&win, &ui, &right, 0, "Show in Files", 0)) { char d[300]; instance_mods_dir(current(), d, sizeof(d)); c_spawn_app("files", d); }
    }
    if (page == P_LOG && state == RUNNING && c_toolbar_button(&win, &ui, &right, 0, "Stop Game", 0)) c_term_stop(term);

    /* the page, scrolled */
    if (page != P_LOG && c_ui_hover(&ui, C_SIDEBAR_W, top, win.w - C_SIDEBAR_W, win.h - top) && ui.wheel) {
        scroll += ui.wheel * 44;
        ui.wheel = 0;
    }
    if (scroll > page_h - (win.h - top)) scroll = page_h - (win.h - top);
    if (scroll < 0 || page == P_LOG) scroll = 0;
    if (ui.press_y < top) ui.clicked = 0;                   /* (a row scrolled under the toolbar takes no click) */
    c_clip(&win, C_SIDEBAR_W, top, win.w - C_SIDEBAR_W, win.h - top);
    y = top + 20 - scroll;
    y += draw_news(CX, y, CW);
    switch (page) {
    case P_PLAY: bottom = draw_play(CX, y, CW); break;
    case P_MODS: bottom = draw_mods(CX, y, CW); break;
    case P_ACCOUNTS: bottom = draw_accounts(CX, y, CW); break;
    case P_SETTINGS: bottom = draw_settings(CX, y, CW); break;
    case P_LOG: draw_log(CX, y, CW); bottom = 0; break;
    }
    c_clip(&win, 0, 0, 0, 0);
    page_h = bottom ? bottom + 24 + scroll - top : 0;
    if (page_h > win.h - top) {
        long at = scroll;
        if (c_scrollbar(&win, &ui, win.w - 14, top + 4, 10, win.h - top - 8, page_h, win.h - top, &at)) scroll = (int)at;
    }

    c_sheet_input(&ui, &hold);
    {
        int i = c_menu(&win, &ui, &menu, inst_items, 3);
        if (i >= 0 && instance_menu >= 0 && instance_menu < instance_count) {
            char t[300];
            if (i == 0) { instance_dir(&instances[instance_menu], t, sizeof(t)); c_spawn_app("files", t); }
            if (i == 2 && state == IDLE && !busy) { card_arg = instance_menu; open_card(CARD_DELETE); }
        }
    }
    draw_card();
}

static void frame(void) {
    draw();
    c_ui_end(&ui);
    c_present(&win);
}

/* while a list or an answer comes: keep the window alive (the controls rest: "busy") */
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

static int menu_do(int m) {
    char t[300];
    if (busy || card.open) return 1;                        /* a card is open, or Onyx waits: later */
    if (m >= M_GO_PLAY && m <= M_GO_LOG) {
        if (page != m - M_GO_PLAY) { scroll = 0; news[0] = 0; }
        page = m - M_GO_PLAY;
        if (page == P_MODS) ui.focus = 2;
        return 1;
    }
    if (m == M_NEW) { open_creating(); return 1; }
    if (m == M_PLAY) { page = P_PLAY; play(); return 1; }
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
                if (dl_error()[0]) { state = IDLE; problem("The game's files could not be loaded", dl_error()); }
                else start_game();
            }
            wait = 16;
        }
        if (state == RUNNING && term) {
            if (!c_term_run(term, &changed)) {
                char t[200];
                state = IDLE;
                if (c_term_code(term)) {
                    snprintf(t, sizeof(t), c_tr("Minecraft stopped with code %d. What it wrote before is on the page Log."), c_term_code(term));
                    problem("Minecraft has stopped", t);
                } else say(C_NOTICE_NEWS, c_tr("The game has ended"));
            }
            wait = 30;
        }
        if (icons_pump()) wait = 30;
        poll_code();
        if (code_on) wait = 250;
        if (c_event(&e, wait)) {
            if (e.type == EV_CLOSE) break;
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            if (!shortcut(&e) && !(page == P_LOG && term && !card.open && c_term_event(term, &e, CX + 16, C_TOOLBAR_H + 36))) c_ui_event(&ui, &e);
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
