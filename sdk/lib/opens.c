/* Colibri SDK -- which app opens a file? The only place that decides it: double clicks in
   Files and on the desktop, "start" in the Terminal, Preview and Settings all end here.

   1. what the person chose for this ending, or for this kind of file (Settings, "Default Apps")
   2. the app that names the ending in its opens.txt (of several: the one installed first)
   3. the app that opens everything ("*": Preview)

   opens.txt:  endings, e.g. "page";  "*" = everything;  after the word "also:" what the app can
   open, but only when one asks for it. "type:code" stands for all endings of a kind of file
   (c_type_group). An app that is gone, or does not open the ending any more, is never taken.

   The choice lives in the settings "settings.open.<person>.<ending or type:group>". Only the app
   Settings may write them (kernel/prefs.c: everyone only their own), and it asks the person
   first: so no app can make itself the default in secret. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include "colibri.h"

/* How well does an app fit? 3 = names the ending, 2 = opens everything, 1 = can also open it, 0 = no */
static int app_opens(const char *app, const char *ending, int group) {
    char p[300], *buf, *t;
    size_t n;
    int best = 0, also = 0;
    snprintf(p, sizeof(p), "/apps/%s/opens.txt", app);
    buf = c_file_load(p, 8192, &n, 0);
    if (!buf) return 0;
    for (t = strtok(buf, " ,\r\n\t"); t; t = strtok(0, " ,\r\n\t")) {
        int k = 0;
        if (!strcasecmp(t, "also:")) { also = 1; continue; }
        if (*t == '.') t++;
        if (!strcmp(t, "*")) k = 2;
        else if (!strncasecmp(t, "type:", 5)) k = group && !strcasecmp(t + 5, c_type_group(group)) ? 3 : 0;
        else if (ending && !strcasecmp(t, ending)) k = 3;
        if (k && also) k = 1;
        if (k > best) best = k;
    }
    free(buf);
    return best;
}

/* When the Installer put the app there (its setting "installer.<app>_since"); 0 = came with Colibri.
   So a new app that names an ending which another one already opens does not take it over. */
static long long installed_since(const char *app) {
    char key[48];
    if (strlen(app) > 30) return 1LL << 62;
    snprintf(key, sizeof(key), "installer.%s_since", app);
    return c_pref_int(key, 0);
}

static const char *ending_of(const char *name) {
    const char *e = strrchr(c_path_name(name), '.');
    return e && e[1] && strlen(e) <= 16 ? e + 1 : 0;
}

int c_apps_for_file(const char *name, char apps[][64], int max) {
    const char *e = ending_of(name);
    int n = 0, group = c_file_type_name(name)->group;
    for (int want = 3; want && n < max; want--) {
        DIR *d = opendir("/apps");
        struct dirent *de;
        if (!d) return 0;
        int from = n;
        while (n < max && (de = readdir(d))) {
            char p[300];
            if (de->d_name[0] == '.' || strlen(de->d_name) > 63 || app_opens(de->d_name, e, group) != want) continue;
            snprintf(p, sizeof(p), "/apps/%s", de->d_name);
            if (c_is_app_dir(p)) snprintf(apps[n++], 64, "%s", de->d_name);
        }
        closedir(d);
        for (int i = from + 1; i < n; i++)                  /* of two that fit as well: the one there first */
            for (int j = i; j > from && installed_since(apps[j]) < installed_since(apps[j - 1]); j--) {
                char t[64];
                memcpy(t, apps[j], 64); memcpy(apps[j], apps[j - 1], 64); memcpy(apps[j - 1], t, 64);
            }
    }
    return n;
}

static int choice_key(const char *what, char *key) {        /* 1 = there can be one */
    char who[32];
    if (!what || !*what || strlen(what) > 20 || what[strcspn(what, "./ ")] || c_whoami(who, sizeof(who)) < 0) return 0;
    snprintf(key, 48, "settings.open.%08x.%s", (unsigned)c_crc32(who, strlen(who)), what);
    for (char *c = key; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
    return 1;
}

int c_default_app(const char *what, char *app, int max) {
    char key[48];
    return choice_key(what, key) && c_pref_text(key, app, max) == 0 && app[0];
}

int c_default_app_set(const char *what, const char *app) {
    char key[48], was[64];
    if (!choice_key(what, key)) return -C_EINVAL;
    if (app && *app) return c_pref_set_text(key, app);
    return c_default_app(what, was, sizeof(was)) ? c_pref_delete(key) : 0;
}

int c_default_app_ask(const char *what, const char *app, const char *path) {
    char order[640];
    int n = snprintf(order, sizeof(order), "default|%s|", what);
    for (char *c = order; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;     /* (keys are small letters, choice_key) */
    snprintf(order + n, sizeof(order) - (size_t)n, "%s|%s", app, path ? path : "");
    return c_spawn_app("settings", order);
}

int c_app_folder_for_file(const char *name, char *app, int max) {
    char apps[16][64], group[32];
    const char *e = ending_of(name);
    int n = c_apps_for_file(name, apps, 16), known = c_file_type_name(name)->group;
    snprintf(group, sizeof(group), "type:%s", c_type_group(known));
    for (int k = 0; k < 2; k++)
        if (c_default_app(k ? (known ? group : 0) : e, app, max))
            for (int i = 0; i < n; i++) if (!strcmp(apps[i], app)) return 1;
    if (n) snprintf(app, (size_t)max, "%s", apps[0]);
    return n > 0;
}

int c_app_for_file(const char *name, char *path, int max) {
    char app[64], p[100];
    if (!c_app_folder_for_file(name, app, sizeof(app))) return 0;
    snprintf(p, sizeof(p), "/apps/%s", app);
    return c_app_program(p, path, max);
}

int c_open_path(const char *path) {
    struct stat st;
    const char *name = c_path_name(path);
    char p[320];
    if (stat(path, &st) < 0) return -1;
    if (S_ISDIR(st.st_mode)) return c_app_program(path, p, sizeof(p)) ? c_spawn(p) : c_spawn_app("files", path);
    if (c_is_app_file(name) || !strcmp(name, "program")) return c_spawn(path);
    if (c_ends_with(name, ".colibri")) return c_spawn_app("installer", path);
    if (c_shortcut_app(path, p, sizeof(p))) return c_spawn_app(p, 0);
    if (c_app_for_file(name, p, sizeof(p))) return c_spawn_with(p, path);
    return c_is_text_file(name) ? c_spawn_app("texteditor", path) : -1;         /* (Preview was deleted) */
}

/* --- "Open with": the card with the apps ---------------------------------------------- */
#define ROW 38
static struct {
    char path[512], apps[8][64], title[8][64];
    uint32_t *icon[8];
    int n, at, always, open;
} card;

static void card_start(const char *path) {
    char now[64] = "", p[100];
    if (card.open) for (int i = 0; i < card.n; i++) free(card.icon[i]);    /* (another file while it was open) */
    memset(&card, 0, sizeof(card));
    card.open = 1;
    snprintf(card.path, sizeof(card.path), "%s", path);
    card.n = c_apps_for_file(path, card.apps, 8);
    c_app_folder_for_file(path, now, sizeof(now));
    for (int i = 0; i < card.n; i++) {
        c_app_title(card.apps[i], card.title[i], 64);
        snprintf(p, sizeof(p), "/apps/%s", card.apps[i]);
        card.icon[i] = c_load_app_icon(p, 26);
        if (!strcmp(card.apps[i], now)) card.at = i;
    }
}

int c_ask_open_with(CWindow *win, CUi *ui, const char *path) {
    const char *e = ending_of(path);
    char t[200];
    int rx, ry, rw, a, can = e && !e[strcspn(e, "./ ")];
    if (!card.open || strcmp(card.path, path)) card_start(path);
    if (ui->key == K_UP && card.at > 0) card.at--;
    if (ui->key == K_DOWN && card.at < card.n - 1) card.at++;
    snprintf(t, sizeof(t), c_tr("Open \xE2\x80\x9C%.80s\xE2\x80\x9D with"), c_path_name(path));
    a = c_ask_room(win, ui, t, 0, card.n ? "Open" : 0, 0, card.n * ROW + (can ? 44 : 0) + (card.n ? 0 : 30), &rx, &ry, &rw);
    if (!card.n) c_text(win, rx, ry, c_tr("No app on this PC opens this file."), C_FONT_NORMAL, c_theme.text_dim);
    for (int i = 0; i < card.n; i++) {
        int y = ry + i * ROW;
        if (i == card.at) c_round_rect(win, rx - 8, y, rw + 16, ROW - 3, 8, c_theme.accent);
        else if (c_ui_hover(ui, rx - 8, y, rw + 16, ROW - 3)) c_round_rect(win, rx - 8, y, rw + 16, ROW - 3, 8, c_theme.surface);
        if (card.icon[i]) c_image(win, rx, y + 5, 26, 26, card.icon[i]); else c_draw_app_letter_icon(win, rx, y + 5, 26, card.title[i]);
        c_text(win, rx + 38, y + 8, card.title[i], C_FONT_NORMAL, i == card.at ? c_theme.accent_text : c_theme.text);
        if (ui->clicked && c_ui_hover(ui, rx - 8, y, rw + 16, ROW - 3)) card.at = i;
    }
    if (can && card.n) {
        snprintf(t, sizeof(t), c_tr("Always open .%s files with it"), e);
        c_text(win, rx, ry + card.n * ROW + 14, t, C_FONT_NORMAL, c_theme.text);
        c_switch(win, ui, rx + rw - 46, ry + card.n * ROW + 10, &card.always);
    }
    if (ui->key == K_ENTER && card.n) a = 1;
    if (!a) return 0;
    if (a == 1) {
        if ((card.always && can ? c_default_app_ask(e, card.apps[card.at], path)        /* Settings asks once more (no app can do this alone), then it opens the file */
                                : c_spawn_app(card.apps[card.at], path)) < 0) c_notify("The app could not be started");
    }
    for (int i = 0; i < card.n; i++) free(card.icon[i]);
    card.open = 0;
    return a;
}
