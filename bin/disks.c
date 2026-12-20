/* disks -- the drives: SSDs, hard disks, USB sticks (disk N: one in detail)
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_disks(void) {
    static char text[32768];
    int detail = !strcmp(prog, "disk"), n, drive = 0;
    unsigned long long block = 0;
    int what = 0;
    if (detail) {
        if (argc_ < 2) { out(COL_ERROR, "disk: which one? e.g. disk 0   (all of them: disks)"); return; }
        drive = atoi(argv_[1]);
        what = 1;
        if (argc_ > 2) {
            if (strcmp(argv_[2], "dump") || argc_ < 4) { out(COL_ERROR, "disk: e.g. sudo disk 0 dump 0   (shows block 0)"); return; }
            what = 2;
            block = strtoull(argv_[3], 0, 0);
        }
    }
    out(COL_DIM, "Reading the drives ...");
    fflush(stdout);
    n = c_disks(what, drive, block, text, sizeof(text));
    if (n == -C_EPERM) { out(COL_ERROR, "disk: showing raw blocks needs the password -- sudo disk %d dump %llu", drive, block); return; }
    if (n < 0) { out(COL_ERROR, "disks: failed (%d)", n); return; }
    for (char *line = text; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        out(!strncmp(line, "Drive ", 6) ? COL_FOLDER : strstr(line, "WARNING") || strstr(line, "warns") || strstr(line, "failed") ? COL_ERROR
            : strstr(line, "Free") ? COL_GREEN : COL_TEXT, "%s", line);
        if (!end) break;
        line = end + 1;
    }
    if (what == 0 && c_disks(3, 0, 0, text, sizeof(text)) > 0) out(COL_DIM, "%s", strtok(text, "\n"));   /* how saving to the stick goes */
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_disks();
    return out_failed;
}
