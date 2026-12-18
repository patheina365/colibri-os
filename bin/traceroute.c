/* traceroute -- the way to a computer, step by step
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_traceroute(void) {
    unsigned ip;
    if (argc_ < 2) { out(COL_ERROR, "traceroute: where to? e.g. traceroute google.com"); return; }
    if (!net_resolve(argv_[1], &ip)) return;
    out(COL_TEXT, "the way to %s (%s), at most 30 steps", argv_[1], c_ip_text(ip));
    for (int ttl = 1; ttl <= 30; ttl++) {
        CPingResult r = {0, 0};
        int ms;
        fflush(stdout);
        ms = c_ping_ex(ip, 1500, ttl, &r);
        if (ms < 0) { out(COL_DIM, "%2d  *  (no answer)", ttl); continue; }
        if (!r.from) r.from = ip;                        /* (a kernel without traceroute: only the end answers) */
        out(r.kind == 3 ? COL_ERROR : COL_TEXT, "%2d  %-16s %d ms%s", ttl, c_ip_text(r.from), ms, r.kind == 3 ? "  (cannot go on)" : "");
        if (r.kind != 11) { if (r.kind == 0) out(COL_GREEN, "arrived after %d steps", ttl); return; }
    }
    out(COL_ERROR, "not arrived after 30 steps");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_traceroute();
    return out_failed;
}
