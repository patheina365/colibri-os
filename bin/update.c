/* update -- a newer Colibri from a USB stick
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_update(void) {
    CUpdate u;
    out(COL_DIM, "Looking at the USB sticks ...");
    fflush(stdout);
    if (c_update_look(&u) < 0) { out(COL_ERROR, "update: the drives are busy -- try again"); return; }
    if (u.state == C_UPDATE_NO_STICK) { out(COL_TEXT, "No stick with a newer Colibri. This is Colibri %s.", u.old_version); return; }
    if (u.state == C_UPDATE_NOT_NEWER) { out(COL_GREEN, "Colibri %s is up to date (the stick has %s).", u.old_version, u.new_version); return; }
    out(COL_YELLOW, "Colibri %s is ready for %s (now: %s).", u.new_version, u.drive, u.old_version[0] ? u.old_version : "an older one");
    if (!have_sudo()) { out(COL_TEXT, "Install it with:  sudo update   (files and settings stay, the PC restarts)"); return; }
    c_update_run(&u);                                             /* does not come back when it worked */
    out(COL_ERROR, "update: %s", u.error[0] ? u.error : "it did not start");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_update();
    return out_failed;
}
