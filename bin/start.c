/* start -- start an app, or open a document with its app
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_start(void) {
    char p[512];
    int pid;
    if (argc_ < 2) { out(COL_ERROR, "start: which app? (e.g. start calculator)"); return; }
    if (!strchr(argv_[1], '/')) {
        char dir[300];
        snprintf(dir, sizeof(dir), "/apps/%s", argv_[1]);
        if (!c_app_program(dir, p, sizeof(p))) full_path(argv_[1], p, sizeof(p));   /* or a .app here */
    } else {
        full_path(argv_[1], p, sizeof(p));
        if (is_dir(p)) { char dir[512]; strcpy(dir, p); c_app_program(dir, p, sizeof(p)); }
    }
    if (argc_ == 2 && !c_is_app_file(p) && c_file_type(p)) {        /* a document: like a double click */
        if (c_open_path(p) < 0) out(COL_ERROR, "start: no app opens %s", argv_[1]);
        return;
    }
    if (argc_ > 2) {
        char d[512];
        full_path(argv_[2], d, sizeof(d));
        pid = c_spawn_with(p, d);
    } else pid = c_spawn(p);
    if (pid < 0) out(COL_ERROR, "start: could not start %s", argv_[1]);
    else out(COL_GREEN, "started (pid %d)", pid);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_start();
    return out_failed;
}
