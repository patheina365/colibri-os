/* free -- the working memory
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_free(void) {
    CSysInfo i;
    c_sysinfo(&i);
    out(COL_DIM, "%-10s %10s %10s %10s", "", "total", "used", "free");
    CMemInfo m;
    if (c_meminfo(&m) != 0) {
        out(COL_TEXT, "%-10s %7llu MB %7llu MB %7llu MB", "Memory", i.mem_total >> 20, (i.mem_total - i.mem_free) >> 20, i.mem_free >> 20);
        return;
    }
    out(COL_TEXT, "%-10s %7llu MB %7llu MB %7llu MB", "Memory", m.total >> 20, (m.total - m.free) >> 20, m.free >> 20);
    out(COL_DIM, "of the used:");
    out(COL_TEXT, "  %-24s %7llu MB", "programs", m.programs >> 20);
    out(COL_TEXT, "  %-24s %7llu MB", "files kept in memory", m.files >> 20);
    out(COL_TEXT, "  %-24s %7llu MB", "system", m.system >> 20);
    out(COL_TEXT, "  %-24s %7llu MB  (shared by programs, counted once)", "shared", m.shared >> 20);
    if (m.zipped) out(COL_TEXT, "  %-24s %7llu MB  packed into %llu MB", "unused for a while", m.zipped >> 20, m.zipped_size >> 20);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_free();
    return out_failed;
}
