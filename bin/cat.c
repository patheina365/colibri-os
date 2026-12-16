/* cat [file ...] -- show files (no file: what comes in) */
#include "common.h"

int main(int argc, char **argv) {
    int bad = 0, any = 0;
    char buf[4096];
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) {
        char p[512];
        int fd;
        ssize_t n;
        any = 1;
        full_path(argv[i], p, sizeof(p));
        if (is_dir(p)) { fail("%s is a folder", argv[i]); bad = 1; continue; }
        if ((fd = open(p, O_RDONLY)) < 0) { fail_missing(argv[i]); bad = 1; continue; }
        while ((n = read(fd, buf, sizeof(buf))) > 0) fwrite(buf, 1, n, stdout);
        close(fd);
    }
    if (!any) {
        ssize_t n;
        while ((n = read(0, buf, sizeof(buf))) > 0) fwrite(buf, 1, n, stdout);
    }
    return bad;
}
