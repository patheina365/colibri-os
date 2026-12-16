/* ls [-l] [-a] [folder or file ...] -- what is in a folder */
#include <sys/ioctl.h>
#include "common.h"

static int long_fmt, all, bad;

static void list(const char *arg) {
    char p[512];
    DIR *d;
    struct dirent *e;
    char names[512][72];
    int dirs[512], n = 0, width = 80;
    full_path(arg, p, sizeof(p));
    if (!exists(p)) { fail_missing(arg); bad = 1; return; }
    if (!is_dir(p)) { printf("%s\n", arg); return; }
    if (!(d = opendir(p))) { fail("cannot read %s", arg); bad = 1; return; }
    while ((e = readdir(d)) && n < 512) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (e->d_name[0] == '.' && !all) continue;
        snprintf(names[n], sizeof(names[0]), "%s", e->d_name);
        dirs[n++] = e->d_type == DT_DIR;
    }
    closedir(d);
    if (long_fmt) {
        for (int i = 0; i < n; i++) {
            char q[600], g[32] = "-";
            struct stat s;
            snprintf(q, sizeof(q), "%s/%s", strcmp(p, "/") ? p : "", names[i]);
            if (!dirs[i] && stat(q, &s) == 0) size_text(g, sizeof(g), s.st_size);
            printf("%s%-8s  %10s  %s%s%s\n", dirs[i] ? col(C_FOLDER) : "", dirs[i] ? "folder" : "file", g, names[i], dirs[i] ? "/" : "", col(C_OFF));
        }
    } else if (on_screen) {                                 /* the screen: several per line */
        struct winsize w;
        int x = 0;
        if (ioctl(1, TIOCGWINSZ, &w) == 0 && w.ws_col > 10) width = w.ws_col;
        for (int i = 0; i < n; i++) {
            int l = (int)strlen(names[i]) + dirs[i];
            if (x && x + 2 + l > width) { printf("\n"); x = 0; }
            printf("%s%s%s%s", x ? "  " : "", names[i], dirs[i] ? "/" : "", "");
            x += (x ? 2 : 0) + l;
        }
        if (x) printf("\n");
    } else for (int i = 0; i < n; i++) printf("%s%s\n", names[i], dirs[i] ? "/" : "");   /* a pipe or file: one per line */
    if (!n && on_screen) printf("%s(empty)%s\n", col(C_DIM), col(C_OFF));
}

int main(int argc, char **argv) {
    int given = 0;
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-') { given++; continue; }
        for (const char *o = argv[i] + 1; *o; o++) {
            if (*o == 'l') long_fmt = 1;
            else if (*o == 'a') all = 1;
            else { fail("-%c? (ls -l shows sizes, ls -a hidden names)", *o); return 2; }
        }
    }
    if (!given) list(".");
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-') continue;
        if (given > 1) printf("%s%s:%s\n", col(C_FOLDER), argv[i], col(C_OFF));
        list(argv[i]);
    }
    return bad;
}
