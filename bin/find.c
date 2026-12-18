/* find -- look for files and folders by name
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static int wild(const char *p, const char *s) {
    if (!*p) return !*s;
    if (*p == '*') {
        for (;; s++) { if (wild(p + 1, s)) return 1; if (!*s) return 0; }
    }
    if (!*s) return 0;
    if (*p == '?' || tolower((unsigned char)*p) == tolower((unsigned char)*s)) return wild(p + 1, s + 1);
    return 0;
}

static const char *find_nocase(const char *h, const char *n) {
    size_t l = strlen(n);
    for (; *h; h++) if (!strncasecmp(h, n, l)) return h;
    return l ? 0 : h;
}

static int name_matches(const char *pat, const char *name) {
    if (strchr(pat, '*') || strchr(pat, '?')) return wild(pat, name);
    return find_nocase(name, pat) != 0;
}

static int find_count;
static void find_walk(const char *dir, const char *pat, int type, int depth) {
    DIR *d;
    struct dirent *e;
    if (depth > 24 || find_count >= 2000 || !(d = opendir(dir))) return;
    while ((e = readdir(d))) {
        char q[600];
        int isd = e->d_type == DT_DIR;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name);
        if ((!pat || name_matches(pat, e->d_name)) && (!type || (type == 'd') == isd) && find_count++ < 2000)
            out(isd ? COL_FOLDER : COL_TEXT, "%s%s", q, isd ? "/" : "");
        if (isd) find_walk(q, pat, type, depth + 1);
    }
    closedir(d);
}

static void b_find(void) {
    const char *start = ".", *pat = 0;
    char p[512];
    int type = 0;
    for (int i = 1; i < argc_; i++) {
        if ((!strcmp(argv_[i], "-name") || !strcmp(argv_[i], "-iname")) && i + 1 < argc_) pat = argv_[++i];
        else if (!strcmp(argv_[i], "-type") && i + 1 < argc_) type = argv_[++i][0];
        else if (argv_[i][0] == '-') { out(COL_ERROR, "find: %s? e.g. find /documents -name \"*.txt\"  or  find notes", argv_[i]); return; }
        else {
            full_path(argv_[i], p, sizeof(p));
            if (i == 1 && is_dir(p) && argc_ > 2) start = argv_[i];      /* find FOLDER ... */
            else if (i == 1 && is_dir(p) && strchr(argv_[i], '/')) start = argv_[i];
            else pat = argv_[i];                                       /* find NAME: from here */
        }
    }
    full_path(start, p, sizeof(p));
    if (!is_dir(p)) { out(COL_ERROR, "find: %s is not a folder", start); return; }
    find_count = 0;
    find_walk(p, pat, type, 0);
    if (!find_count && on_screen) out(COL_DIM, "(nothing found)");
    else if (find_count > 2000) out(COL_DIM, "... and %d more (stopped after 2000)", find_count - 2000);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_find();
    return out_failed;
}
