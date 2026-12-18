/* nslookup -- the address of a name
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_nslookup(void) {
    unsigned ip;
    if (argc_ < 2) { out(COL_ERROR, "nslookup: which name? e.g. nslookup example.com"); return; }
    if (net_resolve(argv_[1], &ip)) out(COL_TEXT, "%s  =  %s", argv_[1], c_ip_text(ip));
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_nslookup();
    return out_failed;
}
