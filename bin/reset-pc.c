/* reset-pc -- erase all files, users, passwords and settings of this PC and start it again like a new one.
   Needs sudo, and RESET typed. (It was part of the Terminal) */
#include "common.h"

int main(int argc, char **argv) {
    char answer[32];
    cmd_start(argc, argv);
    if (!have_sudo()) { out(COL_ERROR, "reset-pc erases all your files, users and settings -- use sudo reset-pc"); return 1; }
    out(COL_YELLOW, "This erases all files, users, passwords and settings of this PC and restarts it, like a new PC.");
    fprintf(stderr, "Type RESET to erase everything of yours: ");
    if (!fgets(answer, sizeof(answer), stdin)) return 1;
    answer[strcspn(answer, "\r\n")] = 0;
    if (strcmp(answer, "RESET")) { out(COL_TEXT, "Nothing changed."); return 0; }
    out(COL_YELLOW, "Erasing everything and restarting ...");
    c_reset_pc();                                       /* does not come back */
    out(COL_ERROR, "reset-pc: not allowed (password time over? use sudo again)");
    return 1;
}
