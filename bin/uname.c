/* uname -- the system's name
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_uname(void) {
    CSysInfo i;
    c_sysinfo(&i);
    if (argc_ > 1 && !strcmp(argv_[1], "-a")) out(COL_TEXT, "Colibri %s x86_64 (%s)", i.version, i.cpu);
    else if (argc_ > 1 && !strcmp(argv_[1], "-r")) out(COL_TEXT, "%s", i.version);
    else out(COL_TEXT, "Colibri");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_uname();
    return out_failed;
}
