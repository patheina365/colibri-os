/* version -- the version of Colibri
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_version(void) {
    CSysInfo i;
    c_sysinfo(&i);
    out(COL_FOLDER, "Colibri OS %s", i.version);
    out(COL_DIM, "release . big . medium . small change -- the first number becomes 1 with the first real version");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_version();
    return out_failed;
}
