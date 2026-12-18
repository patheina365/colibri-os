/* privacy -- what programs may: for now, who gets no network (the same list as Settings > Privacy)
     privacy                       the programs without network
     sudo privacy block NAME       NAME gets no network any more (an app, a runtime, or a path)
     sudo privacy allow NAME       it may again */
#include "common.h"

int main(int argc, char **argv) {
    char list[64][128], place[160];
    int n;
    cmd_start(argc, argv);
    if (argc < 2) {
        n = c_net_blocked_list(list, 64);
        out(COL_TEXT, "%s", c_tr(n ? "No network for:" : "Every program may use the network."));
        for (int i = 0; i < n; i++) out(COL_YELLOW, "  %s", list[i]);
        out(COL_DIM, "%s", c_tr("Change it with: sudo privacy block NAME / sudo privacy allow NAME"));
        return 0;
    }
    if (argc != 3 || (strcmp(argv[1], "block") && strcmp(argv[1], "allow"))) {
        fail("%s", c_tr("usage: privacy | sudo privacy block NAME | sudo privacy allow NAME"));
        return 2;
    }
    if (!c_program_place(argv[2], place, sizeof(place))) { fail(c_tr("%s: no such app or program"), argv[2]); return 1; }
    n = c_net_block(place, !strcmp(argv[1], "block"));
    if (n == -C_EPERM) { fail("%s", c_tr("only with sudo: sudo privacy ...")); return 1; }
    if (n < 0) { fail("%s", c_tr("could not change the list")); return 1; }
    out(COL_GREEN, c_tr(!strcmp(argv[1], "block") ? "%s gets no network any more (from its next connection on)." : "%s may use the network again."), place);
    return 0;
}
