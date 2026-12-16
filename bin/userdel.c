/* userdel NAME [--keep-files] -- remove an account (needs sudo).

   Their files in /users/NAME go too -- unless --keep-files. Not the one who
   is signed in, and never the last one who may sign in and use sudo. */
#include "common.h"

int main(int argc, char **argv) {
    const char *name = 0;
    int keep = 0, r;
    char q[200];
    cmd_start(argc, argv);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--keep-files")) keep = 1;
        else if (argv[i][0] == '-') { fail("unknown option %s", argv[i]); return 2; }
        else name = argv[i];
    }
    if (!name) { fail("whom? e.g. sudo userdel Anna   (--keep-files: their files stay)"); return 2; }
    if (!have_sudo()) { fail("needs sudo -- try: sudo userdel %s", name); return 1; }
    snprintf(q, sizeof(q), keep ? "The account %s goes, the files in /users/%s stay.\nDelete it? (y/n): "
                                : "The account %s and ALL files in /users/%s will be deleted for good.\nDelete it? (y/n): ", name, name);
    if (!ask_yes(q)) { printf("Nothing deleted.\n"); return 1; }
    r = c_user_delete(name, !keep);
    if (r < 0) {
        fail("%s", r == -C_EPERM ? "the last one who may sign in and use sudo stays" : why(r));
        return 1;
    }
    printf("%s%s deleted.%s\n", col(C_OK), name, col(C_OFF));
    return 0;
}
