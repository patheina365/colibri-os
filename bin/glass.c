/* glass -- the glass look
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_glass(void) {
    const char *what = argc_ > 1 ? argv_[1] : "";
    int locked = c_setting(SET_GLASS_LOCKED), ms = c_setting(SET_GLASS_SPEED);
    if (!strcmp(what, "on")) {
        if (!locked) { c_setting_set(SET_GLASS, 1); out(COL_GREEN, "  glass look on"); return; }
        if (c_pref_set_int("system.glass_anyway", C_PREF_BOOL, 1) == -C_EPERM) {
            out(COL_ERROR, "glass: this PC is too slow for the glass look -- \"sudo glass on\" turns it on anyway");
            return;
        }
        out(COL_GREEN, "  glass look on, even though this PC is slow (\"sudo glass auto\" undoes it)");
    } else if (!strcmp(what, "off")) {
        c_setting_set(SET_GLASS, 0);
        out(COL_GREEN, "  glass look off");
    } else if (!strcmp(what, "auto")) {
        if (c_pref_set_int("system.glass_anyway", C_PREF_BOOL, 0) == -C_EPERM) { out(COL_ERROR, "glass: use sudo glass auto"); return; }
        out(COL_GREEN, "  the speed test decides again%s", c_setting(SET_GLASS_LOCKED) ? " -- glass look off" : "");
    } else {
        out(COL_TEXT, "Glass look: %s", c_setting(SET_GLASS) ? "on" : "off");
        out(COL_TEXT, "Speed test: a whole screen of glass takes about %d ms here (limit 45 ms)", ms);
        if (locked) out(COL_YELLOW, "  too slow -- the glass look is off and hidden in Settings");
        else if (ms > 45) out(COL_YELLOW, "  too slow, but switched on anyway (sudo glass on)");
        out(COL_DIM, "  glass on / glass off   switch it");
        out(COL_DIM, "  sudo glass on          on, even on a slow PC");
        out(COL_DIM, "  sudo glass auto        let the speed test decide again");
    }
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_glass();
    return out_failed;
}
