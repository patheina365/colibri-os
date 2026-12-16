/* head [-n N] [file ...] / tail [-n N] [file ...] -- the first / last lines (10 if not said) */
#include "common.h"

static int n = 10, seen, tail;
static char **keep;                     /* tail: the last n lines (a ring) */

static void line(const char *t, const char *file) {
    (void)file;
    if (!tail) {
        if (seen++ < n) printf("%s\n", t);
        else exit(0);                                   /* enough: no need to read the rest */
        return;
    }
    if (!n) return;
    free(keep[seen % n]);
    keep[seen % n] = strdup(t);
    seen++;
}

int main(int argc, char **argv) {
    int first = 1, bad;
    cmd_start(argc, argv);
    tail = !strcmp(prog, "tail");
    if (argc > 2 && !strcmp(argv[1], "-n")) { n = atoi(argv[2]); first = 3; }
    else if (argc > 1 && argv[1][0] == '-' && argv[1][1] >= '0' && argv[1][1] <= '9') { n = atoi(argv[1] + 1); first = 2; }
    if (n < 0) n = 0;
    if (tail) keep = calloc(n ? n : 1, sizeof(char *));
    bad = each_line(argc, argv, first, line);
    if (tail) for (int i = seen > n ? seen - n : 0; i < seen; i++) printf("%s\n", keep[i % n]);
    return bad;
}
