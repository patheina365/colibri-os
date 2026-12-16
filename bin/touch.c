/* touch file ... -- make empty files (a file already there stays as it is) */
#include "common.h"

int main(int argc, char **argv) {
    int bad = 0;
    cmd_start(argc, argv);
    if (argc < 2) { fail("which file? e.g. touch notes.txt"); return 2; }
    for (int i = 1; i < argc; i++) {
        char p[512];
        int fd;
        full_path(argv[i], p, sizeof(p));
        if ((fd = open(p, O_WRONLY | O_CREAT)) < 0) {
            if (errno == EPERM) fail("%s is part of the system -- use sudo touch %s", p, argv[i]);
            else fail("%s: not possible", argv[i]);
            bad = 1;
        } else close(fd);
    }
    return bad;
}
