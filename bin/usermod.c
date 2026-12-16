/* usermod NAME +sudo|-sudo|+login|-login ... -- change what a user may do
   (needs sudo).

   +sudo / -sudo    may / may not use sudo
   +login / -login  may sign in / account switched off (files stay)
   The last one who may sign in and use sudo always keeps both. */
#include "common.h"

int main(int argc, char **argv) {
    CUser u[16];
    int n, i, r, me = -1;
    unsigned rights;
    cmd_start(argc, argv);
    if (argc < 3) { fail("e.g. sudo usermod Anna +sudo   (+sudo -sudo +login -login)"); return 2; }
    n = c_users(u, 16);
    for (i = 0; i < n && i < 16; i++) if (!strcasecmp(u[i].name, argv[1])) me = i;
    if (me < 0) { fail("no user %s -- see: users", argv[1]); return 1; }
    rights = u[me].rights;
    for (i = 2; i < argc; i++) {
        unsigned bit = !strcmp(argv[i] + 1, "sudo") || !strcmp(argv[i] + 1, "admin") ? C_RIGHT_SUDO
                     : !strcmp(argv[i] + 1, "login") ? C_RIGHT_LOGIN : 0;
        if (!bit || (argv[i][0] != '+' && argv[i][0] != '-')) { fail("what is %s? +sudo -sudo +login -login", argv[i]); return 2; }
        if (argv[i][0] == '+') rights |= bit; else rights &= ~bit;
    }
    if (!have_sudo()) { fail("needs sudo -- try: sudo usermod %s ...", argv[1]); return 1; }
    r = c_user_rights(u[me].name, rights);
    if (r < 0) {
        fail("%s", r == -C_EPERM ? "the last one who may sign in and use sudo keeps both"
                 : r == -C_EBUSY ? "you cannot switch off your own account while signed in" : why(r));
        return 1;
    }
    printf("%s%s: sudo %s, sign in %s%s\n", col(C_OK), u[me].name, (rights & C_RIGHT_SUDO) ? "yes" : "no",
           (rights & C_RIGHT_LOGIN) ? "yes" : "off", col(C_OFF));
    return 0;
}
