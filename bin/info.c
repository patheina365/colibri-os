/* info -- this PC in short
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_info(void) {
    CSysInfo i;
    unsigned long long s;
    c_sysinfo(&i);
    s = i.uptime_ms / 1000;
    out(COL_FOLDER, "Colibri OS %s", i.version);
    out(COL_TEXT, "Processor   %s", i.cpu);
    out(COL_TEXT, "Memory      %llu MB free of %llu MB", i.mem_free >> 20, i.mem_total >> 20);
    out(COL_TEXT, "Screen      %d × %d", i.screen_w, i.screen_h);
    out(COL_TEXT, "Uptime      %llu:%02llu:%02llu", s / 3600, s / 60 % 60, s % 60);
    out(COL_TEXT, "Processes   %d", i.processes);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_info();
    return out_failed;
}
