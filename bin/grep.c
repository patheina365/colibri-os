/* grep [-i] [-n] [-v] [-c] [-r] TEXT [file or folder ...] -- the lines that contain TEXT */
#include <ctype.h>
#include "common.h"

static int opt_i, opt_n, opt_v, opt_c, opt_r, found, count, line_no, many;
static const char *pat, *label;

static const char *find_nocase(const char *h, const char *n) {
    size_t l = strlen(n);
    for (; *h; h++) if (!strncasecmp(h, n, l)) return h;
    return l ? 0 : h;
}

static void line(const char *t, const char *file) {
    int m = (opt_i ? find_nocase(t, pat) : strstr(t, pat)) != 0;
    (void)file;
    line_no++;
    if (m == opt_v) return;
    count++;
    found++;
    if (opt_c) return;
    if (label && opt_n) printf("%s:%d: %s\n", label, line_no, t);
    else if (label) printf("%s: %s\n", label, t);
    else if (opt_n) printf("%d: %s\n", line_no, t);
    else printf("%s\n", t);
}

static int is_binary(const char *p) {
    char b[512];
    int fd = open(p, O_RDONLY);
    ssize_t n;
    if (fd < 0) return 0;
    n = read(fd, b, sizeof(b));
    close(fd);
    return n > 0 && memchr(b, 0, n) != 0;
}

static void one_file(const char *path, const char *name) {
    char *v[2] = {(char *)"grep", (char *)path};
    if (is_binary(path)) return;
    label = many ? name : 0;
    count = line_no = 0;
    each_line(2, v, 1, line);
    if (opt_c) { if (label) printf("%s: %d\n", label, count); else printf("%d\n", count); }
}

static void walk(const char *dir, int depth) {
    DIR *d;
    struct dirent *e;
    if (depth > 24 || !(d = opendir(dir))) return;
    while ((e = readdir(d))) {
        char q[600];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name);
        if (e->d_type == DT_DIR) walk(q, depth + 1);
        else one_file(q, q);
    }
    closedir(d);
}

int main(int argc, char **argv) {
    int i = 1, bad = 0;
    cmd_start(argc, argv);
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
        for (char *o = argv[i] + 1; *o; o++) {
            if (*o == 'i') opt_i = 1;
            else if (*o == 'n') opt_n = 1;
            else if (*o == 'v') opt_v = 1;
            else if (*o == 'c') opt_c = 1;
            else if (*o == 'r' || *o == 'R') opt_r = 1;
            else { fail("-%c? (-i any case, -n line numbers, -v the other lines, -c count, -r all files in a folder)", *o); return 2; }
        }
    if (i >= argc) { fail("what? e.g. grep -i hello notes.txt   or   ps | grep term"); return 2; }
    pat = argv[i++];
    many = argc - i > 1 || opt_r;
    if (i == argc && opt_r) walk(".", 0);
    else if (i == argc) {
        char *v[1] = {(char *)"grep"};
        each_line(1, v, 1, line);
        if (opt_c) printf("%d\n", count);
    }
    for (; i < argc; i++) {
        char p[512];
        full_path(argv[i], p, sizeof(p));
        if (is_dir(p)) { if (opt_r) walk(p, 0); else { fail("%s is a folder (grep -r looks in all its files)", argv[i]); bad = 2; } }
        else if (!exists(p)) { fail_missing(argv[i]); bad = 2; }
        else one_file(p, argv[i]);
    }
    if (bad) return bad;
    return found ? 0 : 1;                               /* like Linux: 1 = nothing found */
}
