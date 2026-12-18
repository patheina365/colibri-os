/* brightness -- the screen's brightness
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_brightness(void) {
    if (argc_ > 1) {
        int p = atoi(argv_[1]);
        if (p < 1 || p > 100) { out(COL_ERROR, "brightness: a number from %d to 100", C_BRIGHTNESS_MIN); return; }
        c_setting_set(SET_BRIGHTNESS, p);
    }
    out(COL_GREEN, "%d %%%s", c_setting(SET_BRIGHTNESS), c_setting(SET_BRIGHTNESS_REAL) ? "" : "  (the picture is darkened, not the light itself)");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_brightness();
    return out_failed;
}
