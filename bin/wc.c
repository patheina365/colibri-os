/* wc [file ...] -- count lines, words and bytes */
#include "common.h"

static long lines, words, bytes;

static void line(const char *t, const char *file) {
    int in = 0;
    (void)file;
    lines++;
    bytes += (long)strlen(t) + 1;
    for (; *t; t++) {
        if (*t == ' ' || *t == '\t') in = 0;
        else if (!in) { in = 1; words++; }
    }
}

static void show(const char *label) {
    printf("%7ld lines %7ld words %9ld bytes%s%s\n", lines, words, bytes, label ? "   " : "", label ? label : "");
}

int main(int argc, char **argv) {
    int bad = 0, files = 0;
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) {
        char *one[2];
        if (argv[i][0] == '-') continue;
        files++;
        lines = words = bytes = 0;
        one[0] = argv[0];
        one[1] = argv[i];
        bad |= each_line(2, one, 1, line);
        show(argv[i]);
    }
    if (!files) { bad = each_line(argc, argv, argc, line); show(0); }
    return bad;
}
