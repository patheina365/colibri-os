/* devices -- keyboards and mice that may type and click
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void out_lines(char *text) {
    char *line, *end;
    for (line = text; *line; line = end + 1) {
        end = strchr(line, '\n');
        if (end) *end = 0;
        out(strstr(line, "not ") || strstr(line, "No ") || strstr(line, "stopped") ? COL_ERROR :
            strstr(line, "ready") || strstr(line, "connected --") ? COL_GREEN : COL_TEXT, "%s", line);
        if (!end) break;
    }
}

static void b_devices(void) {
        char t[1200];
        int what = argc_ < 2 ? 0 : !strcmp(argv_[1], "off") ? 3 : !strcmp(argv_[1], "usual") ? 4
                 : !strcmp(argv_[1], "on") || !strcmp(argv_[1], "strict") ? 5 : !strcmp(argv_[1], "forget") ? 6 : -1;
        if (what < 0) { out(COL_ERROR, "devices: on | off | usual | forget"); return; }
        if (what && !have_sudo()) { out(COL_ERROR, "devices %s changes a safety setting -- use sudo devices %s", argv_[1], argv_[1]); return; }
        if (c_devices(what, t, sizeof(t)) < 0) { out(COL_ERROR, "devices: not allowed"); return; }
        if (what) { out(COL_GREEN, "Done."); return; }
        {
            char *l = strchr(t, '\n');
            int mode = atoi(t);
            out(COL_YELLOW, "Check new keyboards and mice: %s", mode == 0 ? "off (every one works at once)"
                : mode == 2 ? "on (only the remembered ones work; a new one must show a code)"
                : "usual (the ones there at start work; one plugged in later must show a code)");
            if (l && l[1]) { out(COL_TEXT, "Remembered:"); out_lines(l + 1); }
            else out(COL_DIM, "Nothing remembered yet.");
            out(COL_DIM, "sudo devices on | off | usual | forget");
        }
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_devices();
    return out_failed;
}
