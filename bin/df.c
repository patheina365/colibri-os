/* df -- the free space
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_df(void) {
    CDiskInfo d;
    CSysInfo i;
    char a[32], b[32], c[32];
    c_sysinfo(&i);
    out(COL_DIM, "%-24s %10s %10s %10s  %s", "", "size", "used", "free", "use");
    if (c_disk_info(&d) == 0 && d.saving) {
        if (d.free == ~0ull) {
            c_size_text(a, sizeof(a), (unsigned long long)d.total);
            out(COL_TEXT, "%-24s %10s %10s %10s", "stick (Colibri saves here)", a, "?", "?");
        } else {
            c_size_text(a, sizeof(a), (unsigned long long)d.total);
            c_size_text(b, sizeof(b), (unsigned long long)(d.total - d.free));
            c_size_text(c, sizeof(c), (unsigned long long)d.free);
            out(COL_TEXT, "%-24s %10s %10s %10s  %llu%%", "stick (Colibri saves here)", a, b, c, d.total ? (d.total - d.free) * 100 / d.total : 0);
        }
        if (d.unsaved) out(COL_YELLOW, "Some changes are not on the stick yet (Colibri saves about a second after a change).");
    } else out(COL_TEXT, "%-24s %s", "stick", d.found ? "found, but Colibri cannot save there (read-only?)" : "Colibri cannot save to a stick: changes stay in memory only");
    c_size_text(a, sizeof(a), (unsigned long long)i.mem_total);
    c_size_text(b, sizeof(b), (unsigned long long)(i.mem_total - i.mem_free));
    c_size_text(c, sizeof(c), (unsigned long long)i.mem_free);
    out(COL_TEXT, "%-24s %10s %10s %10s  %llu%%", "working memory (RAM)", a, b, c, i.mem_total ? (i.mem_total - i.mem_free) * 100 / i.mem_total : 0);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_df();
    return out_failed;
}
