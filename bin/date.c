/* date -- the date and the time
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_date(void) {
    char t[64];
    time_t j = time(0);
    strftime(t, sizeof(t), "%A, %B %d, %Y  %H:%M:%S", localtime(&j));
    out(COL_TEXT, "%s", t);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_date();
    return out_failed;
}
