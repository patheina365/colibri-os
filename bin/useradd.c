/* useradd NAME [--sudo] [--no-password] -- a new account (needs sudo).

   The new user gets folders of their own (/users/NAME/documents, desktop,
   downloads) and appears on the lock screen. --sudo: they may use sudo too
   (like an administrator). The password is asked twice, the typing hidden. */
#include "common.h"

static int new_password(char *pw, int max) {
    char again[130];
    for (;;) {
        if (read_secret("New password: ", pw, max) < 0) return -1;
        if (strlen(pw) < 4) { fail("at least 4 characters"); continue; }
        if (read_secret("Again: ", again, sizeof(again)) < 0) return -1;
        if (!strcmp(pw, again)) break;
        fail("the two were not the same -- once more");
    }
    memset(again, 0, sizeof(again));
    return 0;
}

int main(int argc, char **argv) {
    const char *name = 0;
    char pw[130] = "";
    unsigned rights = C_RIGHT_LOGIN;
    int no_pw = 0, r;
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--sudo") || !strcmp(argv[i], "--admin")) rights |= C_RIGHT_SUDO;
        else if (!strcmp(argv[i], "--no-password")) no_pw = 1;
        else if (argv[i][0] == '-') { fail("unknown option %s", argv[i]); return 2; }
        else name = argv[i];
    }
    if (!name) { fail("whom? e.g. sudo useradd Anna   (--sudo: may use sudo too)"); return 2; }
    if (!have_sudo()) { fail("needs sudo -- try: sudo useradd %s", name); return 1; }
    if (!no_pw && new_password(pw, sizeof(pw)) < 0) return 1;
    r = c_user_add(name, no_pw ? 0 : pw, rights);
    memset(pw, 0, sizeof(pw));
    if (r < 0) { fail("%s", why(r)); return 1; }
    printf("%s%s can sign in now%s%s\n", col(C_OK), name, (rights & C_RIGHT_SUDO) ? " (and use sudo)" : "", col(C_OFF));
    return 0;
}
