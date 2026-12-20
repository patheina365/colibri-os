/* Installer -- puts a program from a .colibri package into /apps,
   or a runtime (Java, the Linux base ...) into /system/runtimes.
   A runtime is not an app: it is not in the app list, other programs use
   it. A package can need runtimes (its file needs.txt): then they must be
   installed first, and a runtime that an app needs cannot be removed.

   Opened with a package (double-click on a .colibri file, or
   "start installer /desktop/powerbird.colibri"). Like the macOS installer it
   walks through a few steps:

     Introduction  what it is, version, size -- or "already installed"
     Password      new programs need the sudo password (the kernel only lets
                   programs change /apps with it)
     Install       checks every file (checksum) and writes it, with progress
     Summary       done -- open it right away

   It can also remove an installed program again (Uninstall).

   "installer --need 'java 8'" (what c_runtime_need starts when a program needs a runtime that is missing):
   it first says what is needed and asks whether to download it (/system/runtime-list.txt says which
   package and from where), downloads it, and then goes on like with a package that was opened.
   The package format is described in build.py (make_package). */
#include <colibri.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define W 620
static int H = 530;            /* grows to fit the introduction (intro_height) */
#define SIDE 180

/* --- The package ------------------------------------------------------------ */
typedef struct {
    char magic[8];
    uint32_t format, files, crc, kind;      /* kind (format 2): 0 app, 1 runtime */
    char id[32], name[48], version[16], author[48], description[256];
    uint64_t size;
    char free_[16];
} PkgHeader;

typedef struct {
    char path[104];
    uint64_t offset, size;
    uint32_t crc, zero;
} PkgFile;

static unsigned char *pkg;
static long pkg_size;                   /* the file's size ... */
static size_t content;                  /* ... and of the package in it (without its signature) */
static int signature;                   /* C_SIGNED_... (sdk/lib/sign.c) */
static PkgHeader *head;
static PkgFile *files;
static char pkg_path[300], app_dir[160], problem[160];
static uint32_t *icon;
static char installed_version[32];
static int installed;
static int runtime;                                 /* the package is a runtime */
static char missing[160];                           /* runtimes it needs that are not there */
static char clash[120];                             /* its Terminal commands (bin/x) that already are someone else's */
static char needed_by[160];                         /* (a runtime) installed programs that need it */
static char saved[200];                            /* the package it downloaded itself (--need) */

static int safe_path(const char *p);
/* The receipt: an app's version is a setting of the installer; a runtime's is
   the file "version" in its folder (c_runtime_version, also for the Terminal) */
static void pref_key(char *key, int max) { snprintf(key, max, "%s_version", head->id); }
static void since_key(char *key, int max) { snprintf(key, max, "%s_since", head->id); }   /* when first installed (opens.c) */

/* What the app opens by itself (its opens.txt, before "also:"), for the person to see first */
static char opens[120];
static void check_opens(void) {
    opens[0] = 0;
    for (uint32_t i = 0; i < head->files; i++) {
        char text[1024], *t;
        size_t n = files[i].size < sizeof(text) - 1 ? files[i].size : sizeof(text) - 1;
        if (strcmp(files[i].path, "opens.txt")) continue;
        memcpy(text, pkg + files[i].offset, n);
        text[n] = 0;
        for (t = strtok(text, " ,\r\n\t"); t; t = strtok(0, " ,\r\n\t")) {
            size_t l = strlen(opens);
            if (!strcmp(t, "also:")) break;
            if (*t == '.') t++;
            if (!*t || l + strlen(t) + 8 > sizeof(opens)) { if (l + 4 < sizeof(opens)) strcat(opens, " ..."); break; }
            snprintf(opens + l, sizeof(opens) - l, "%s%s%s", l ? ", " : "", strcmp(t, "*") ? "." : "",
                     !strcmp(t, "*") ? c_tr("every kind of file") : !strncmp(t, "type:", 5) ? t + 5 : t);
        }
    }
}


static void add_name(char *list, int max, const char *name) {
    int n = strlen(list);
    if (n) snprintf(list + n, max - n, ", ");
    n = strlen(list);
    snprintf(list + n, max - n, "%c%s", name[0] >= 'a' && name[0] <= 'z' ? name[0] - 32 : name[0], name + 1);
}

/* Does a line of the needs list ("java", "java 8", "java>=21") rest on the runtime id alone -- id gives it,
   and no other installed runtime does? */
static int needs_only(const char *text, long len, const char *id) {
    for (long i = 0; i < len; ) {
        char need[64];
        long e = i;
        int k = 0;
        while (e < len && text[e] != '\n' && text[e] != '\r') e++;
        for (long j = i; j < e && k < 63; j++) need[k++] = text[j];
        need[k] = 0;
        if (k && c_runtime_fits(id, need) && !c_runtime_find(need, id, 0, 0)) return 1;
        i = e + 1;
    }
    return 0;
}

/* An app's Terminal commands (bin/<name> in the package) may not take a name that already is a
   command: of Colibri (always first), of a runtime or of another app (c_find_command finds those) */
static void check_commands(void) {
    char mine[200];
    snprintf(mine, sizeof(mine), "/apps/%s/", head->id);
    clash[0] = 0;
    for (uint32_t i = 0; i < head->files; i++) {
        const char *name;
        char found[300];
        if (strncmp(files[i].path, "bin/", 4) || strchr(files[i].path + 4, '/')) continue;
        name = files[i].path + 4;
        if (c_find_command(name, found, sizeof(found)) && strncmp(found, mine, strlen(mine))) {
            size_t l = strlen(clash);
            snprintf(clash + l, sizeof(clash) - l, "%s%s", l ? ", " : "", name);
        }
    }
}

/* Which runtimes does the package need that are missing? */
static void check_needs(void) {
    for (uint32_t i = 0; i < head->files; i++) {
        const char *t = (const char *)pkg + files[i].offset;
        long len = files[i].size;
        if (strcmp(files[i].path, "needs.txt")) continue;
        for (long a = 0; a < len; ) {
            char need[64], text[64];
            long e = a;
            int k = 0;
            while (e < len && t[e] != '\n' && t[e] != '\r') e++;
            for (long j = a; j < e && k < 63; j++) need[k++] = t[j];
            need[k] = 0;
            if (k && !c_runtime_find(need, 0, 0, 0)) {       /* "java 8" -> "Java 8" */
                c_runtime_need_text(need, text, sizeof(text));
                add_name(missing, sizeof(missing), text);
            }
            a = e + 1;
        }
    }
}

/* A runtime: which installed apps and runtimes need it? */
static void check_needed_by(void) {
    static const char *const places[] = {"/apps", "/system/runtimes"};
    for (int k = 0; k < 2; k++) {
        DIR *d = opendir(places[k]);
        struct dirent *e;
        if (!d) continue;
        while ((e = readdir(d))) {
            char p[300], text[512];
            FILE *f;
            long n;
            if (e->d_name[0] == '.' || !strcmp(e->d_name, head->id)) continue;
            snprintf(p, sizeof(p), "%s/%s/needs.txt", places[k], e->d_name);
            if (!(f = fopen(p, "r"))) continue;
            n = fread(text, 1, sizeof(text), f);
            fclose(f);
            if (n > 0 && needs_only(text, n, head->id)) add_name(needed_by, sizeof(needed_by), e->d_name);
        }
        closedir(d);
    }
}


static int safe_path(const char *p) {           /* no "..", no absolute paths: stays inside the app folder */
    if (!p[0] || p[0] == '/') return 0;
    for (const char *s = p; *s; s++)
        if (s[0] == '.' && s[1] == '.' && (s == p || s[-1] == '/')) return 0;
    for (const char *s = p; *s; s++)                    /* (+ @ , =: Linux files have them -- libstdc++.so.6, sr@latin) */
        if (!strchr("/.-_+@,=", *s) && !(*s >= '0' && *s <= '9') && !(*s >= 'a' && *s <= 'z') && !(*s >= 'A' && *s <= 'Z')) return 0;
    return 1;
}

static char subtitle[160];                         /* what the app is (its subtitle.txt), shown under its name */

static int load_package(const char *path) {
    FILE *f = fopen(path, "r");
    struct stat st;
    snprintf(pkg_path, sizeof(pkg_path), "%s", path);
    if (!f) { snprintf(problem, sizeof(problem), "%s", c_tr("The package could not be opened.")); return -1; }
    fseek(f, 0, SEEK_END);
    pkg_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    pkg = malloc(pkg_size > 0 ? pkg_size : 1);
    {                                                   /* in pieces of 4 MB: one read of 300 MB (Firefox) keeps the
                                                           kernel busy fetching it from the stick, and the screen still */
        long done = 0;
        while (pkg && done < pkg_size) {
            size_t n = pkg_size - done > (4l << 20) ? (4u << 20) : (size_t)(pkg_size - done);
            if (fread(pkg + done, 1, n, f) != n) break;
            done += (long)n;
        }
        if (!pkg || done != pkg_size) { fclose(f); snprintf(problem, sizeof(problem), "%s", c_tr("The package could not be read.")); return -1; }
    }
    fclose(f);
    head = (PkgHeader *)pkg;
    if (pkg_size < (long)sizeof(PkgHeader) || memcmp(head->magic, "COLIBPKG", 8) || head->format < 1 || head->format > 2) {
        snprintf(problem, sizeof(problem), "%s", c_tr("This is not a Colibri package."));
        return -1;
    }
    signature = c_package_signed(pkg, (size_t)pkg_size, &content);
    if (signature == C_SIGNED_CHANGED) {                /* someone changed it after it was signed */
        snprintf(problem, sizeof(problem), "%s", c_tr("This package was changed after it was signed. Do not install it: it may contain harmful code."));
        return -1;
    }
    if (head->format == 1) head->kind = 0;
    if (head->kind > 1) { snprintf(problem, sizeof(problem), "%s", c_tr("This package needs a newer Colibri.")); return -1; }
    runtime = head->kind == 1;
    if ((uint64_t)content < sizeof(PkgHeader) + (uint64_t)head->files * sizeof(PkgFile) ||
        c_crc32(pkg + sizeof(PkgHeader), content - sizeof(PkgHeader)) != head->crc) {
        snprintf(problem, sizeof(problem), "%s", c_tr("The package is damaged (checksum wrong). Download it again."));
        return -1;
    }
    head->id[31] = head->name[47] = head->version[15] = head->author[47] = head->description[255] = 0;
    files = (PkgFile *)(pkg + sizeof(PkgHeader));
    for (uint32_t i = 0; i < head->files; i++) {
        files[i].path[103] = 0;
        if (!safe_path(files[i].path) || files[i].offset > (uint64_t)content || files[i].size > (uint64_t)content - files[i].offset) {
            snprintf(problem, sizeof(problem), c_tr("The package contains a file it must not: %s"), files[i].path);
            return -1;
        }
        if (!strcmp(files[i].path, "icon.rgba") && files[i].size == C_ICON_SIZE * C_ICON_SIZE * 4)
            icon = c_icon_scaled((const uint32_t *)(pkg + files[i].offset), 80);
    }
    {                                                   /* what it is (its subtitle.txt), in the language of its own lang file */
        const char *sub = 0, *tr = 0;
        size_t sub_n = 0, tr_n = 0;
        char want[32], line[160];
        snprintf(want, sizeof(want), "lang/%s.txt", c_language_code(c_language()));
        for (uint32_t i = 0; i < head->files; i++) {
            if (!strcmp(files[i].path, "subtitle.txt")) { sub = (const char *)pkg + files[i].offset; sub_n = files[i].size; }
            if (!strcmp(files[i].path, want)) { tr = (const char *)pkg + files[i].offset; tr_n = files[i].size; }
        }
        if (sub && sub_n) {
            size_t n = 0;
            while (n < sub_n && n < sizeof(line) - 1 && sub[n] != '\n' && sub[n] != '\r') { line[n] = sub[n]; n++; }
            line[n] = 0;
            if (line[0]) c_tr_with(tr, tr_n, line, subtitle, sizeof(subtitle));
        }
    }
    for (const char *s = head->id; *s; s++) if (*s >= 'A' && *s <= 'Z') head->id[0] = 0;   /* folder names: small letters */
    if (!safe_path(head->id) || strchr(head->id, '/') || head->id[0] == '~' || !strcmp(head->id, "system")) {   /* (~ and system: kernel/process.c, prefs_owner) */ snprintf(problem, sizeof(problem), "%s", c_tr("The package has a bad name.")); return -1; }
    snprintf(app_dir, sizeof(app_dir), runtime ? "/system/runtimes/%s" : "/apps/%s", head->id);
    installed = stat(app_dir, &st) == 0;
    {
        char key[64];
        pref_key(key, sizeof(key));
        if (runtime ? c_runtime_version(head->id, installed_version, sizeof(installed_version)) < 0
                    : c_pref_text(key, installed_version, sizeof(installed_version)) < 0) installed_version[0] = 0;
    }
    check_needs();
    if (!runtime) { check_opens(); check_commands(); }
    if (runtime && installed) check_needed_by();
    return 0;
}

/* --- Steps ---------------------------------------------------------------------- */
enum { S_INTRO, S_PASSWORD, S_WORK, S_DONE, S_PROBLEM, S_GET, S_LOADING };
static int step, uninstalling, file_index, need_new_pw;
static uint64_t unsigned_asked;         /* "install it anyway?" is open since then (0 = it is not) */
static char pw[64], pw2[64], pw_msg[120], current[120];
static CWindow win;
static CUi ui;


/* one piece of work per frame, so the progress bar moves */
static void work(void) {
    if (uninstalling) {
        char key[64];
        snprintf(current, sizeof(current), c_tr("Removing %s ..."), app_dir);
        if (c_remove_all(app_dir) < 0) { snprintf(problem, sizeof(problem), c_tr("%s could not be removed."), head->name); step = S_PROBLEM; return; }
        pref_key(key, sizeof(key));
        if (!runtime) c_pref_delete(key);
        since_key(key, sizeof(key));
        if (!runtime) c_pref_delete(key);
        step = S_DONE;
        return;
    }
    if (file_index == 0 && installed) c_remove_all(app_dir);         /* the old version goes first */
    if (file_index == 0) mkdir(app_dir, 0755);
    if (file_index < (int)head->files) {
        PkgFile *f = &files[file_index];
        char p[300];
        FILE *o;
        const unsigned char *data = pkg + f->offset;
        snprintf(current, sizeof(current), "%s", f->path);
        if (c_crc32(data, f->size) != f->crc) { snprintf(problem, sizeof(problem), c_tr("%s is damaged in the package."), f->path); step = S_PROBLEM; c_remove_all(app_dir); return; }
        snprintf(p, sizeof(p), "%s/%s", app_dir, f->path);
        c_make_folders(p);
        o = fopen(p, "w");
        {                                               /* in pieces of 4 MB: one big write keeps the kernel busy
                                                           (and the screen still) for a second and more */
            uint64_t done = 0;
            while (o && done < f->size) {
                size_t n = f->size - done > (4u << 20) ? (4u << 20) : (size_t)(f->size - done);
                if (fwrite(data + done, 1, n, o) != n || fflush(o)) break;
                done += n;
            }
            if (o && done != f->size) { fclose(o); o = 0; }
        }
        if (!o) {
            snprintf(problem, sizeof(problem), c_tr("Could not write %s (stick full or not allowed)."), f->path);
            c_remove_all(app_dir);
            step = S_PROBLEM;
            return;
        }
        fclose(o);
        file_index++;
        return;
    }
    {
        char key[64], p[200];
        FILE *o;
        pref_key(key, sizeof(key));
        if (!runtime) {
            c_pref_set_text(key, head->version);                      /* a receipt, like macOS keeps one */
            since_key(key, sizeof(key));
            if (c_pref_int(key, 0) <= 0) c_pref_set_int(key, C_PREF_INT, time(0) > 0 ? (long long)time(0) : 1);   /* (an update keeps its place) */
        } else if ((o = fopen((snprintf(p, sizeof(p), "%s/version", app_dir), p), "w"))) {   /* (an older package has none) */
            fprintf(o, "%s\n", head->version);
            fclose(o);
        }
    }
    if (saved[0]) unlink(saved);                           /* the download is in place now: no copy left behind */
    step = S_DONE;
}

static void try_password(void) {
    int r;
    if (need_new_pw) {
        if (strlen(pw) < 4) { snprintf(pw_msg, sizeof(pw_msg), "%s", c_tr("At least 4 characters, please.")); return; }
        if (strcmp(pw, pw2)) { snprintf(pw_msg, sizeof(pw_msg), "%s", c_tr("The two passwords are not the same.")); pw2[0] = 0; return; }
        r = c_sudo(0, pw);
        if (r == 0) r = c_sudo(pw, 0);
    } else r = c_sudo(pw, 0);
    memset(pw, 0, sizeof(pw));
    memset(pw2, 0, sizeof(pw2));
    if (r == 0) { step = S_WORK; file_index = 0; pw_msg[0] = 0; return; }
    snprintf(pw_msg, sizeof(pw_msg), "%s", c_sudo_text(r));
    ui.focus = 1;
}

static void go_password(int remove) {
    uninstalling = remove;
    if (c_sudo(0, 0) == 0) { step = S_WORK; file_index = 0; return; }      /* still allowed from before */
    need_new_pw = c_sudo(0, 0) == 1;
    step = S_PASSWORD;
    ui.focus = 1;
}

/* --- Drawing ----------------------------------------------------------------------- */
static void draw_steps(void) {
    const char *names[] = {"Introduction", "Password", uninstalling ? "Remove" : "Install", "Summary"};
    int at = step == S_PROBLEM ? 3 : step == S_DONE ? 3 : step;
    c_fill(&win, 0, 0, SIDE, H, c_sidebar_color());
    c_fill(&win, SIDE - 1, 0, 1, H, c_theme.line);
    c_text(&win, 24, 26, c_tr(uninstalling ? "Uninstall" : "Install"), C_FONT_BOLD, c_theme.text_dim);
    for (int i = 0; i < 4; i++) {
        int y = 66 + i * 38, done = i < at, now = i == at;
        CColor dot = now || done ? c_theme.accent : (c_theme.dark ? C_RGBA(255, 255, 255, 50) : C_RGBA(0, 0, 0, 45));
        c_circle(&win, 32, y + 9, 6, dot);
        if (done) c_circle(&win, 32, y + 9, 3, C_RGB(255, 255, 255));
        c_text(&win, 50, y, c_tr(names[i]), now ? C_FONT_BOLD : C_FONT_NORMAL, now ? c_theme.text : c_theme.text_dim);
    }
    if (icon) c_image(&win, (SIDE - 80) / 2, H - 120, 80, 80, icon);
}

/* The introduction from y 34 down; to 0: only measured. Returns where it ends */
static int intro_text(CWindow *to, int x, int w) {
    char size[32], line[200];
    int y = 34;
    if (to) c_text(to, x, y, head->name, C_FONT_LARGE, c_theme.text);
    y += 40;
    if (subtitle[0]) { if (to) c_text(to, x, y - 6, subtitle, C_FONT_NORMAL, c_theme.text); y += 22; }   /* what it is */
    snprintf(line, sizeof(line), c_tr("Version %s  ·  by %s"), head->version, head->author[0] ? head->author : c_tr("unknown"));
    y += c_text_wrap(to, x, y, w, line, C_FONT_NORMAL, c_theme.text_dim) + 6;
    y += c_text_wrap(to, x, y, w, c_tr(signature == C_SIGNED_COLIBRI ? "\xE2\x9C\x93 Checked by Colibri: unchanged since it was made."
                                                                   : "Not signed: only install it if you trust the source."),
                     C_FONT_NORMAL, signature == C_SIGNED_COLIBRI ? C_COLOR_GOOD : C_COLOR_WARN) + 14;
    y += c_text_wrap(to, x, y, w, head->description, C_FONT_NORMAL, c_theme.text) + 18;
    c_size_text(size, sizeof(size), head->size);
    {
        int rows = opens[0] ? 5 : 4, gy = y;
        if (to) {
            gy = c_group(to, x, y, w, 0, rows);
            c_group_row(to, x, gy, w, 0, "Kind", c_tr(runtime ? "Runtime (for other programs)" : "App"));
            c_group_row(to, x, gy + C_ROW_H, w, 1, "Size", size);
            c_group_row(to, x, gy + 2 * C_ROW_H, w, 2, "Goes to", app_dir);
            snprintf(line, sizeof(line), "%u", head->files);
            c_group_row(to, x, gy + 3 * C_ROW_H, w, 3, "Files", line);
            if (opens[0]) c_group_row(to, x, gy + 4 * C_ROW_H, w, 4, "Opens", opens);   /* (an app already there keeps them; Settings, Default Apps) */
        }
        y = gy + rows * C_ROW_H + 18;
    }
    if (missing[0]) {
        snprintf(line, sizeof(line), c_tr("Needs first: %s. Install that runtime, then this package."), missing);
        y += c_text_wrap(to, x, y, w, line, C_FONT_NORMAL, C_RGB(230, 70, 70)) + 8;
    }
    if (clash[0]) {
        snprintf(line, sizeof(line), c_tr("Its command \"%s\" already belongs to Colibri or another app, so it cannot be installed."), clash);
        y += c_text_wrap(to, x, y, w, line, C_FONT_NORMAL, C_RGB(230, 70, 70)) + 8;
    }
    if (needed_by[0]) {
        snprintf(line, sizeof(line), c_tr("Installed. %s needs it, so it cannot be removed."), needed_by);
        y += c_text_wrap(to, x, y, w, line, C_FONT_NORMAL, c_theme.accent);
    } else if (installed) {
        if (installed_version[0]) snprintf(line, sizeof(line), c_tr("Version %s is installed already -- it will be replaced."), installed_version);
        else snprintf(line, sizeof(line), c_tr("%s is installed already -- it will be replaced."), head->name);
        y += c_text_wrap(to, x, y, w, line, C_FONT_NORMAL, c_theme.accent);
    }
    return y;
}

static void draw_intro(int x, int w) {
    intro_text(&win, x, w);
    const char *main_label = installed ? "Reinstall" : "Install";
    int mw = c_button_width(main_label, 120), cw = c_button_width("Cancel", 100);
    if (installed && !needed_by[0] && c_button(&win, &ui, x, H - 56, c_button_width("Uninstall", 120), 34, "Uninstall", 0)) go_password(1);
    if (c_button(&win, &ui, W - 24 - mw - 12 - cw, H - 56, cw, 34, "Cancel", 0)) exit(0);
    if (!missing[0] && !clash[0] && (c_button(&win, &ui, W - 24 - mw, H - 56, mw, 34, main_label, 1) || ui.key == K_ENTER)) {
        ui.key = 0;
        if (signature == C_SIGNED_COLIBRI) go_password(0);
        else { unsigned_asked = c_millis(); }    /* not signed: ask once more, in a window of its own */
    }
}

/* "Install it anyway?" over the page, for a package nobody signed. Its button counts only after a second,
   and never by Enter: nobody says yes to it by typing on */
static void draw_unsigned_question(void) {
    int cw = 420, ch = 236, x = (W - cw) / 2, y = (H - ch) / 2, iw = cw - 48, ready = c_millis() - unsigned_asked > 1000;
    char line[200];
    c_fill(&win, 0, 0, W, H, C_RGBA(0, 0, 0, 110));
    c_round_rect(&win, x, y, cw, ch, 14, c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(250, 250, 252));
    c_circle(&win, x + 24 + 16, y + 40, 16, C_COLOR_WARN);
    c_round_rect(&win, x + 24 + 14, y + 28, 4, 14, 2, C_RGB(255, 255, 255));
    c_circle(&win, x + 24 + 16, y + 48, 2, C_RGB(255, 255, 255));
    c_text(&win, x + 72, y + 28, c_tr("Install it anyway?"), C_FONT_BOLD, c_theme.text);
    snprintf(line, sizeof(line), c_tr("\"%s\" is not signed. Colibri cannot say who made it or whether someone changed it. "
                                      "Only install it if you trust where it came from."), head->name);
    c_text_wrap(&win, x + 24, y + 72, iw, line, C_FONT_NORMAL, c_theme.text_dim);
    {
        int b1 = c_button_width("Cancel", 110), b2 = c_button_width("Install Anyway", 150), by = y + ch - 24 - 34;
        if (c_button(&win, &ui, x + cw - 24 - b2 - 12 - b1, by, b1, 34, "Cancel", 1) || ui.key == K_ESC) { unsigned_asked = 0; ui.key = 0; return; }
        if (c_button(&win, &ui, x + cw - 24 - b2, by, b2, 34, "Install Anyway", 0) && ready) { unsigned_asked = 0; go_password(0); }
    }
    ui.key = 0;
}

static void draw_password(int x, int w) {
    int y = 34;
    c_text(&win, x, y, c_tr(need_new_pw ? "Choose a password" : "Your password, please"), C_FONT_LARGE, c_theme.text);
    y += 44;
    y += c_text_wrap(&win, x, y, w, c_tr(need_new_pw ?
        "Colibri only lets programs be installed with the sudo password. There is none yet -- choose one now (you will need it for sudo in the Terminal, too)." :
        uninstalling ? "Removing a program needs the sudo password." : "Installing a new program needs the sudo password."),
        C_FONT_NORMAL, c_theme.text_dim) + 20;
    if (c_password_field(&win, &ui, 1, x, y, w, pw, sizeof(pw), "Password")) {
        if (need_new_pw) ui.focus = 2; else try_password();
    }
    y += 50;
    if (need_new_pw && c_password_field(&win, &ui, 2, x, y, w, pw2, sizeof(pw2), "Repeat the password")) try_password();
    if (need_new_pw) y += 50;
    if (pw_msg[0]) c_text(&win, x, y, pw_msg, C_FONT_NORMAL, C_RGB(230, 70, 70));
    {
        const char *main_label = uninstalling ? "Remove" : "Install";
        int mw = c_button_width(main_label, 120), cw = c_button_width("Back", 100);
        if (c_button(&win, &ui, W - 24 - mw - 12 - cw, H - 56, cw, 34, "Back", 0)) { step = S_INTRO; pw[0] = pw2[0] = pw_msg[0] = 0; }
        if (c_button(&win, &ui, W - 24 - mw, H - 56, mw, 34, main_label, 1)) try_password();
    }
}

static void draw_work(int x, int w) {
    int total = uninstalling ? 1 : (int)head->files + 1, done = uninstalling ? 0 : file_index;
    c_text(&win, x, 34, c_tr(uninstalling ? "Removing ..." : "Installing ..."), C_FONT_LARGE, c_theme.text);
    c_text(&win, x, 90, current, C_FONT_NORMAL, c_theme.text_dim);
    c_progress(&win, x, 124, w, done, total);
}

static void draw_done(int x, int w) {
    char line[200];
    int cx = x + 30, cy = 64;
    c_circle(&win, cx, cy, 26, C_RGB(52, 199, 89));
    for (int t = -2; t <= 2; t++) {                 /* a thick tick */
        c_line(&win, cx - 12, cy + t, cx - 4, cy + 8 + t, C_RGB(255, 255, 255));
        c_line(&win, cx - 4, cy + 8 + t, cx + 12, cy - 8 + t, C_RGB(255, 255, 255));
    }
    c_text(&win, x, 112, c_tr(uninstalling ? "Removed" : "Installed"), C_FONT_LARGE, c_theme.text);
    if (uninstalling) snprintf(line, sizeof(line), c_tr("%s was removed from this PC."), head->name);
    else if (runtime) snprintf(line, sizeof(line), c_tr("%s %s is ready. Programs that need it can use it now (it is not an app, so it is not in the app list)."), head->name, head->version);
    else snprintf(line, sizeof(line), c_tr("%s %s is ready. You find it in All Apps (the dots at the left of the dock); drag it to the dock to keep it there."), head->name, head->version);
    c_text_wrap(&win, x, 156, w, line, C_FONT_NORMAL, c_theme.text_dim);
    if (!uninstalling && !runtime && c_button(&win, &ui, W - 24 - c_button_width("Close", 100) - 12 - c_button_width("Open now", 150), H - 56, c_button_width("Open now", 150), 34, "Open now", 0)) {
        char p[320];
        if (c_app_program(app_dir, p, sizeof(p))) c_spawn(p);
        exit(0);
    }
    if (c_button(&win, &ui, W - 24 - c_button_width("Close", 100), H - 56, c_button_width("Close", 100), 34, "Close", 1) || ui.key == K_ENTER) exit(0);
}

static void draw_problem(int x, int w) {
    c_circle(&win, x + 30, 64, 26, C_RGB(255, 69, 58));
    c_round_rect(&win, x + 27, 46, 6, 24, 3, C_RGB(255, 255, 255));
    c_circle(&win, x + 30, 78, 3, C_RGB(255, 255, 255));
    c_text(&win, x, 112, c_tr("That did not work"), C_FONT_LARGE, c_theme.text);
    c_text_wrap(&win, x, 156, w, problem, C_FONT_NORMAL, c_theme.text_dim);
    if (c_button(&win, &ui, W - 24 - c_button_width("Close", 100), H - 56, c_button_width("Close", 100), 34, "Close", 1)) exit(0);
}

/* --- A runtime a program needs: ask, then download it ("installer --need 'java 8'") ------------------ */
static char need_text[64], offer_id[64], offer_version[40], url[400];
static long long offer_bytes;
static CFetch *dl;

static void get_problem(const char *what) {
    snprintf(problem, sizeof(problem), "%s", what);
    step = S_PROBLEM;
    head = 0;
}

static void start_need(const char *need) {
    char source[300];
    c_runtime_need_text(need, need_text, sizeof(need_text));
    if (c_runtime_find(need, 0, offer_id, sizeof(offer_id))) {     /* (it came meanwhile) */
        snprintf(problem, sizeof(problem), c_tr("%s is installed already."), need_text);
        step = S_PROBLEM;
        return;
    }
    if (!c_runtime_offer(need, offer_id, sizeof(offer_id), offer_version, sizeof(offer_version), &offer_bytes) ||
        !c_runtime_source(source, sizeof(source))) {
        snprintf(problem, sizeof(problem), c_tr("A program needs %s, but Colibri knows no package of it to download."), need_text);
        step = S_PROBLEM;
        return;
    }
    snprintf(url, sizeof(url), "%s/", source);
    for (char *o = url + strlen(url), *i = offer_id; *i && o < url + sizeof(url) - 10; i++)   /* JAVA-8.COLIBRI */
        *o++ = *i >= 'a' && *i <= 'z' ? *i - 32 : *i, *o = 0;
    strncat(url, ".COLIBRI", sizeof(url) - strlen(url) - 1);
    step = S_GET;
}

static void draw_get(int x, int w) {
    char line[400], size[32], host[120] = "";
    CUrl u;
    int y = 34;
    if (!c_url_parse(url, &u)) snprintf(host, sizeof(host), "%s", u.host);
    c_size_text(size, sizeof(size), (unsigned long long)offer_bytes);
    snprintf(line, sizeof(line), c_tr("%s is needed"), need_text);
    c_text(&win, x, y, line, C_FONT_LARGE, c_theme.text);
    y += 48;
    snprintf(line, sizeof(line), c_tr("A program needs %s, which is not on this PC yet. Colibri can download it for you. "
                                      "You see what it is before anything is installed."), need_text);
    y += c_text_wrap(&win, x, y, w, line, C_FONT_NORMAL, c_theme.text_dim) + 18;
    y = c_group(&win, x, y, w, 0, 3);
    c_group_row(&win, x, y, w, 0, "Package", offer_id);
    c_group_row(&win, x, y + C_ROW_H, w, 1, "Version", offer_version);
    snprintf(line, sizeof(line), c_tr("%s from %s"), size, host);
    c_group_row(&win, x, y + 2 * C_ROW_H, w, 2, "Download", line);
    {
        int mw = c_button_width("Download", 130), cw = c_button_width("Cancel", 100);
        if (c_button(&win, &ui, W - 24 - mw - 12 - cw, H - 56, cw, 34, "Cancel", 0)) exit(0);
        if (c_button(&win, &ui, W - 24 - mw, H - 56, mw, 34, "Download", 1) || ui.key == K_ENTER) {
            ui.key = 0;
            if (!(dl = c_fetch_start(url))) { get_problem(c_tr("Out of memory")); return; }
            c_fetch_allow(dl, offer_bytes + (16 << 20));
            step = S_LOADING;
        }
    }
}

/* the download is done: into the Downloads folder (it stays there if something fails), then opened */
static void got_it(void) {
    size_t n = 0;
    char *body;
    FILE *o;
    if (!c_fetch_ok(dl) || c_fetch_status(dl) != 200) {
        char t[300];
        if (!c_fetch_ok(dl)) snprintf(t, sizeof(t), c_tr("The download did not work: %s"), c_fetch_error(dl));
        else snprintf(t, sizeof(t), c_tr("The download did not work (the server answered %d)."), c_fetch_status(dl));
        c_fetch_free(dl);
        dl = 0;
        get_problem(t);
        return;
    }
    body = c_fetch_body(dl, &n);
    snprintf(saved, sizeof(saved), "/documents/Downloads/%s.colibri", offer_id);
    c_make_folders(saved);
    o = fopen(saved, "w");
    if (!o || fwrite(body, 1, n, o) != n) {
        if (o) fclose(o);
        c_fetch_free(dl);
        dl = 0;
        get_problem(c_tr("The download could not be saved (stick full?)."));
        return;
    }
    fclose(o);
    c_fetch_free(dl);                                       /* (the memory, before the package is read) */
    dl = 0;
    if (load_package(saved) < 0) { step = S_PROBLEM; head = 0; return; }
    step = S_INTRO;
}

static void draw_loading(int x, int w) {
    long long total = 0, got = dl ? c_fetch_progress(dl, &total) : 0;
    char line[160], a[32], b[32];
    if (total <= 0) total = offer_bytes;
    c_text(&win, x, 34, c_tr("Downloading ..."), C_FONT_LARGE, c_theme.text);
    c_size_text(a, sizeof(a), (unsigned long long)got);
    c_size_text(b, sizeof(b), (unsigned long long)(total > 0 ? total : 0));
    snprintf(line, sizeof(line), c_tr("%s: %s of %s"), offer_id, a, b);
    c_text(&win, x, 90, line, C_FONT_NORMAL, c_theme.text_dim);
    c_progress(&win, x, 124, w, got, total);
    if (c_button(&win, &ui, W - 24 - c_button_width("Cancel", 100), H - 56, c_button_width("Cancel", 100), 34, "Cancel", 0)) exit(0);
}

static void draw(void) {
    int x = SIDE + 32, w = W - SIDE - 56;
    c_fill(&win, 0, 0, W, H, c_theme.background);
    if (step == S_PROBLEM && !head) { draw_problem(32, W - 64); return; }
    if (step == S_GET) { draw_get(32, W - 64); return; }
    if (step == S_LOADING) { draw_loading(32, W - 64); return; }
    draw_steps();
    if (step == S_INTRO && unsigned_asked) {            /* the question on top: the page below takes no click or key */
        int clicked = ui.clicked, key = ui.key;
        ui.clicked = 0; ui.key = 0;
        draw_intro(x, w);
        ui.clicked = clicked; ui.key = key;
        draw_unsigned_question();
        return;
    }
    if (step == S_INTRO) draw_intro(x, w);
    else if (step == S_PASSWORD) draw_password(x, w);
    else if (step == S_WORK) draw_work(x, w);
    else if (step == S_DONE) draw_done(x, w);
    else draw_problem(x, w);
}

/* --system DIR: the packages Colibri brings along (build.py: "preinstalled": true), put in without asking when
   one is missing or older. Only packages Colibri signed; the kernel starts this once after switch-on, with the
   right to write /system (kernel/services.c). A package that needs another one waits for the next round. */
static void forget_package(void) {
    free(pkg);
    free(icon);
    pkg = 0; head = 0; icon = 0; pkg_size = 0; files = 0;
    installed = runtime = file_index = uninstalling = 0;
    missing[0] = clash[0] = needed_by[0] = installed_version[0] = opens[0] = subtitle[0] = problem[0] = saved[0] = 0;
    step = S_INTRO;
}

/* How far the bundled packages are, for the setup's waiting picture (now.prepare 0..1000, the one
   being put in now.prepare_name): by their size, so a big one moves the bar more. */
static long long sys_total, sys_done;
static int sys_shown = -1;
static void sys_progress(long long extra) {
    int pm = sys_total > 0 ? (int)((sys_done + extra) * 1000 / sys_total) : 0;
    if (pm > 999) pm = 999;
    if (pm / 5 == sys_shown / 5) return;                    /* (every half percent is enough) */
    sys_shown = pm;
    c_pref_set_int("now.prepare", C_PREF_INT, pm);
}
static int finished_has(const char *list, const char *name) {
    char k[300];
    snprintf(k, sizeof(k), "|%s|", name);
    return strstr(list, k) != 0;
}

static int install_system_packages(const char *dir) {
    static char finished[4096] = "|";                       /* "|file|file|": done with these (put in, or not needed) */
    char names[400], done_names[400] = "";
    int ok = 0, progress = 1;
    {
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            char path[300];
            struct stat st;
            size_t n = strlen(e->d_name);
            if (n < 9 || strcasecmp(e->d_name + n - 8, ".colibri")) continue;
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
            if (!stat(path, &st)) sys_total += st.st_size;
        }
        if (d) closedir(d);
    }
    sys_progress(0);
    for (int round = 0; round < 8 && progress; round++) {
        DIR *d = opendir(dir);
        struct dirent *e;
        progress = 0;
        while (d && (e = readdir(d))) {
            char path[300];
            struct stat st;
            long long size;
            size_t n = strlen(e->d_name);
            if (n < 9 || strcasecmp(e->d_name + n - 8, ".colibri") || finished_has(finished, e->d_name)) continue;
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
            size = stat(path, &st) ? 0 : st.st_size;
            forget_package();
            if (load_package(path) < 0) { printf("Packages: %s: %s\n", e->d_name, problem); goto finished; }
            if (signature != C_SIGNED_COLIBRI) { printf("Packages: %s is not signed by Colibri: left out\n", e->d_name); goto finished; }
            if (installed && installed_version[0] && c_version_compare(installed_version, head->version) >= 0) goto finished;
            if (missing[0]) continue;                   /* (what it needs comes in this round: the next one) */
            c_pref_set_text("now.prepare_name", head->name);
            while (step != S_DONE && step != S_PROBLEM) {
                work();
                if (head && head->files) sys_progress(size * file_index / (long long)(head->files + 1));
            }
            if (step == S_PROBLEM) { printf("Packages: %s: %s\n", head->name, problem); goto finished; }
            printf("Packages: %s %s put in\n", head->name, head->version);
            add_name(done_names, sizeof(done_names), head->name);
            ok++;
            progress = 1;
        finished:
            if (strlen(finished) + n + 2 < sizeof(finished)) { strcat(finished, e->d_name); strcat(finished, "|"); }
            sys_done += size;
            sys_progress(0);
        }
        if (d) closedir(d);
    }
    forget_package();
    c_pref_set_int("now.prepare", C_PREF_INT, 1000);
    c_pref_set_int("now.prepare_end", C_PREF_BOOL, 1);
    if (ok) {
        snprintf(names, sizeof(names), c_tr("Ready to use: %s"), done_names);
        c_notify(names);
    }
    return ok;
}

int main(int argc, char **argv) {
    CEvent e;
    char title[80];
    if (argc >= 3 && !strcmp(argv[1], "--system")) { install_system_packages(argv[2]); return 0; }
    if (argc >= 3 && !strcmp(argv[1], "--need")) start_need(argv[2]);         /* a program needs a runtime */
    else {
        if (argc < 2) snprintf(problem, sizeof(problem), "%s", c_tr("Open a .colibri package to install it (double-click it in Files or on the desktop)."));
        if (argc < 2 || load_package(argv[1]) < 0) { step = S_PROBLEM; head = 0; }   /* a broken package: only the problem */
    }
    if (head) snprintf(title, sizeof(title), c_tr("Install %s"), head->name);
    else if (need_text[0]) snprintf(title, sizeof(title), c_tr("Install %s"), need_text);

    else snprintf(title, sizeof(title), "Installer");
    if (head) {                 /* tall enough for all of the introduction and the buttons below it */
        int need = intro_text(0, SIDE + 32, W - SIDE - 56) + 24 + 56;
        if (need > H) H = need > 820 ? 820 : need;
    }
    if (c_window_open(&win, W, H, title, WINDOW_TRANSPARENT) < 0) return 1;
    for (;;) {
        int wait = step == S_WORK ? 0 : step == S_LOADING ? 50 : unsigned_asked ? 250 : -1;      /* (the question's button wakes after a second) */
        if (c_event(&e, wait)) {
            if (e.type == EV_CLOSE) return 0;
            c_ui_event(&ui, &e);
            if (e.type == EV_KEY && e.key == K_ESC && step != S_WORK && !unsigned_asked) return 0;
        }
        if (step == S_WORK) work();
        if (step == S_LOADING && dl && c_fetch_pump(dl)) got_it();
        for (int was = -1; was != step; ) {           /* a button led to another page: show that one at once */
            was = step;
            draw();
            c_ui_end(&ui);
        }
        c_present(&win);
    }
}
