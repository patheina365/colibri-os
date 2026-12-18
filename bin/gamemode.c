/* gamemode -- game mode: who has it
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_gamemode(void) {
    static CProcess list[64];
    int pid = c_game_mode(C_GAME_WHO), np;
    if (argc_ > 1) {
        if (strcmp(argv_[1], "off")) { out(COL_ERROR, "gamemode: only \"off\" -- switch it on with Win+G in your game"); return; }
        if (!pid) { out(COL_DIM, "Game mode is already off."); return; }
        if (!have_sudo()) { out(COL_ERROR, "gamemode off for another program -- use sudo gamemode off (or Win+G in the game)"); return; }
        c_game_mode(C_GAME_OFF);
        out(COL_GREEN, "Game mode off.");
        return;
    }
    if (!pid) { out(COL_TEXT, "Game mode is off. In your game, press Win+G to switch it on."); return; }
    np = c_processes(list, 64);
    for (int j = 0; j < np; j++)
        if (list[j].pid == pid) { out(COL_GREEN, "Game mode is on for %s (pid %d).", list[j].name, pid); return; }
    out(COL_GREEN, "Game mode is on (pid %d).", pid);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_gamemode();
    return out_failed;
}
