/* ps -- the running programs
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_ps(void) {
    CProcess l[64];
    int n = c_processes(l, 64);
    out(COL_DIM, " PID  STATE     MEMORY     TIME      NAME");
    for (int i = 0; i < n; i++) {
        char g[32];
        c_size_text(g, sizeof(g), (unsigned long long)l[i].memory);
        out(COL_TEXT, "%4d  %-8s  %9s  %6llu s  %s", l[i].pid, l[i].state == 2 ? "waiting" : "running", g,
            l[i].cpu_ms / 1000, l[i].name);
    }
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_ps();
    return out_failed;
}
