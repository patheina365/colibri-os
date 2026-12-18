/* kill -- end a program: kill pagebird, kill 7
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_kill(void) {
        CProcess l[64];
        int n = c_processes(l, 64), by_number = argc_ > 1 && isdigit((unsigned char)argv_[1][0]), found = 0;
        if (argc_ < 2) { out(COL_ERROR, "kill: which program? e.g. kill pagebird or kill 7 (ps shows them)"); return; }
        for (int i = 0; i < n; i++) {
            const char *nm = l[i].name;
            int sys = !strcmp(nm, "desktop") || !strcmp(nm, "taskbar") || !strcmp(nm, "setup");
            if (by_number ? l[i].pid != atoi(argv_[1]) : strcasecmp(nm, argv_[1]) != 0) continue;
            found++;
            if (l[i].pid == getpid()) continue;
            if (sys && !have_sudo()) { out(COL_ERROR, "kill: %s is part of the system -- use sudo kill %s", nm, argv_[1]); continue; }
            if (c_kill(l[i].pid) < 0) out(COL_ERROR, "kill: %s (%d) could not be ended", nm, l[i].pid);
            else out(COL_GREEN, "%s (%d) ended", nm, l[i].pid);
        }
        if (!found) out(COL_ERROR, "kill: no program called %s is running (ps shows them)", argv_[1]);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_kill();
    return out_failed;
}
