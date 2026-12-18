/* uptime -- how long Colibri runs
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_uptime(void) {
    CSysInfo i;
    unsigned long long s;
    char t[64];
    time_t start;
    c_sysinfo(&i);
    s = i.uptime_ms / 1000;
    start = time(0) - (time_t)s;
    strftime(t, sizeof(t), "%H:%M", localtime(&start));
    if (s < 3600) out(COL_TEXT, "up %llu min %llu s (since %s), %d programs running", s / 60, s % 60, t, i.processes);
    else out(COL_TEXT, "up %llu h %llu min (since %s), %d programs running", s / 3600, s / 60 % 60, t, i.processes);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_uptime();
    return out_failed;
}
