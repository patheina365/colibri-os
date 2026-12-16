/* passwd [NAME] -- change a password.

   passwd          your own: first the one you have now, then the new one twice
   sudo passwd N   someone else's (or yours without the old one)
   --none          no password any more (the lock screen opens with Enter) */
#include "common.h"

int main(int argc, char **argv) {
    char me[40], old[130] = "", pw[130] = "", again[130];
    const char *name = 0;
    int none = 0, r, mine;
    CUser u[16];
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--none")) none = 1;
        else if (argv[i][0] == '-') { fail("unknown option %s", argv[i]); return 2; }
        else name = argv[i];
    }
    if (c_whoami(me, sizeof(me)) < 0) snprintf(me, sizeof(me), "?");
    mine = !name || !strcasecmp(name, me);
    if (!mine && !have_sudo()) { fail("someone else's password needs sudo -- try: sudo passwd %s", name); return 1; }
    if (!none) {
        for (;;) {
            if (read_secret("New password: ", pw, sizeof(pw)) < 0) return 1;
            if (strlen(pw) < 4) { fail("at least 4 characters"); continue; }
            if (read_secret("Again: ", again, sizeof(again)) < 0) return 1;
            if (!strcmp(pw, again)) break;
            fail("the two were not the same -- once more");
        }
        memset(again, 0, sizeof(again));
    }
    if (mine && !have_sudo()) {
        int n = c_users(u, 16), has = 0;
        for (int i = 0; i < n && i < 16; i++) if (u[i].current) has = u[i].has_password;
        if (none) { fail("no password: only with sudo -- try: sudo passwd --none"); return 1; }
        if (has && read_secret("Your password now: ", old, sizeof(old)) < 0) return 1;
        r = c_sudo(has ? old : 0, pw);
    } else {
        r = c_user_password(mine ? me : name, none ? 0 : pw);
    }
    memset(old, 0, sizeof(old));
    memset(pw, 0, sizeof(pw));
    if (r < 0) { fail("%s", r == -C_EPERM ? (mine ? "wrong password" : why(r)) : why(r)); return 1; }
    printf("%s%s%s\n", col(C_OK), none ? "No password any more." : "Password changed.", col(C_OFF));
    return 0;
}
