/* mkdir [-p] folder ... -- make folders */
#include "common.h"

static int make(const char *p, int parents) {
    if (parents) {                                      /* every folder on the way */
        char t[512];
        snprintf(t, sizeof(t), "%s", p);
        for (char *s = t + 1; *s; s++)
            if (*s == '/') { *s = 0; if (!exists(t) && mkdir(t, 0755) < 0) return -1; *s = '/'; }
        if (is_dir(t)) return 0;
    }
    return mkdir(p, 0755);
}

int main(int argc, char **argv) {
    int bad = 0, parents = 0;
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-p")) parents = 1;
    for (int i = 1; i < argc; i++) {
        char p[512];
        if (argv[i][0] == '-') continue;
        full_path(argv[i], p, sizeof(p));
        if (exists(p) && !parents) { fail("%s already exists", argv[i]); bad = 1; continue; }
        if (make(p, parents) < 0) {
            if (errno == EPERM) fail("%s is part of the system -- use sudo mkdir %s", p, argv[i]);
            else fail("%s: not possible (is the folder above there?)", argv[i]);
            bad = 1;
        }
    }
    if (argc < 2) { fail("which folder? e.g. mkdir photos"); return 2; }
    return bad;
}
