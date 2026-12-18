/* cores -- the processor's cores and what runs on them
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_cores(void) {
    static CCoreInfo ci;
    static CProcess list[64];
    int n, np;
    if (argc_ > 1) {
        int on = !strcmp(argv_[1], "on");
        if (!on && strcmp(argv_[1], "off")) { out(COL_ERROR, "cores: on or off? e.g. sudo cores off"); return; }
        if (!have_sudo()) { out(COL_ERROR, "cores %s changes how Colibri starts -- use sudo cores %s", argv_[1], argv_[1]); return; }
        if (c_cores_enable(on) < 0) { out(COL_ERROR, "cores: not allowed"); return; }
        out(COL_GREEN, "Several cores %s from the next start.", on ? "on" : "off");
        return;
    }
    n = c_cores(&ci);
    if (n <= 0) { out(COL_ERROR, "cores: this kernel knows nothing about cores"); return; }
    np = c_processes(list, 64);
    out(COL_TEXT, "%d core%s running, %d working right now%s", ci.online, ci.online == 1 ? "" : "s", ci.active,
        ci.multicore ? "" : "  (several cores are switched off: sudo cores on)");
    for (int i = 0; i < n && i < 64; i++) {
        const char *who = i == 0 ? "Colibri (desktop, taskbar, system)" : "shared";
        char what[64] = "";
        for (int j = 0; j < np; j++) {
            if (ci.core[i].owner && list[j].pid == ci.core[i].owner) who = list[j].name;
            if (ci.core[i].pid && list[j].pid == ci.core[i].pid) snprintf(what, sizeof(what), "  now: %s", list[j].name);
        }
        if (i >= ci.active) out(COL_DIM, "  core %-2d  asleep (power saving)", i);
        else out(ci.core[i].load >= 80 ? COL_YELLOW : COL_TEXT, "  core %-2d  %3d %%  %s%s%s", i, ci.core[i].load,
                 ci.core[i].owner ? "only for " : "", who, what);
    }
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_cores();
    return out_failed;
}
