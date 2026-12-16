/* sort [-r] [-n] [file ...] -- the lines in order (-r backwards, -n as numbers) */
#include "common.h"

static char **l;
static int n, max, rev, num;

static void line(const char *t, const char *file) {
    (void)file;
    if (n == max) { max = max ? max * 2 : 256; l = realloc(l, max * sizeof(char *)); }
    l[n++] = strdup(t);
}

static int cmp(const void *a, const void *b) {
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    int r;
    if (num) { long long p = strtoll(x, 0, 10), q = strtoll(y, 0, 10); r = p < q ? -1 : p > q; }
    else r = strcasecmp(x, y);
    return rev ? -r : r;
}

int main(int argc, char **argv) {
    int bad;
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) if (argv[i][0] == '-') { if (strchr(argv[i], 'r')) rev = 1; if (strchr(argv[i], 'n')) num = 1; }
    bad = each_line(argc, argv, 1, line);
    qsort(l, n, sizeof(char *), cmp);
    for (int i = 0; i < n; i++) printf("%s\n", l[i]);
    return bad;
}
