/* du -- how much room files and folders take
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static long long du_size(const char *p, int depth) {
    struct stat st;
    long long sum = 0;
    DIR *d;
    struct dirent *e;
    if (stat(p, &st) < 0) return 0;
    if (!S_ISDIR(st.st_mode)) return st.st_size;
    if (depth > 32 || !(d = opendir(p))) return 0;
    while ((e = readdir(d))) {
        char q[600];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(p, "/") ? p : "", e->d_name);
        sum += du_size(q, depth + 1);
    }
    closedir(d);
    return sum;
}

typedef struct { long long size; char name[256]; int dir; } DuEntry;
static int du_cmp(const void *a, const void *b) {
    long long x = ((const DuEntry *)a)->size, y = ((const DuEntry *)b)->size;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void b_du(void) {
    const char *target = ".";
    char p[512], g[32];
    static DuEntry e[256];
    int n = 0, summary = 0;
    long long total = 0;
    DIR *d;
    struct dirent *de;
    for (int i = 1; i < argc_; i++) { if (!strcmp(argv_[i], "-s") || !strcmp(argv_[i], "-sh")) summary = 1; else if (argv_[i][0] != '-') target = argv_[i]; }
    full_path(target, p, sizeof(p));
    if (!exists(p)) { out(COL_ERROR, "du: %s: does not exist", target); return; }
    if (!is_dir(p) || summary) {
        c_size_text(g, sizeof(g), (unsigned long long)du_size(p, 0));
        out(COL_TEXT, "%10s  %s", g, p);
        return;
    }
    if (!(d = opendir(p))) return;
    while ((de = readdir(d)) && n < 256) {
        char q[600];
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(p, "/") ? p : "", de->d_name);
        e[n].size = du_size(q, 1);
        e[n].dir = de->d_type == DT_DIR;
        snprintf(e[n].name, sizeof(e[n].name), "%s", de->d_name);
        total += e[n++].size;
    }
    closedir(d);
    qsort(e, n, sizeof(DuEntry), du_cmp);
    for (int i = 0; i < n; i++) {
        c_size_text(g, sizeof(g), (unsigned long long)e[i].size);
        out(e[i].dir ? COL_FOLDER : COL_TEXT, "%10s  %s%s", g, e[i].name, e[i].dir ? "/" : "");
    }
    c_size_text(g, sizeof(g), (unsigned long long)total);
    out(COL_YELLOW, "%10s  in all (%s)", g, p);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_du();
    return out_failed;
}
