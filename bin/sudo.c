/* sudo COMMAND ... -- run one command with the right to change the system.

   How it works:
   1. sudo asks the kernel: did this Terminal window say the password in the
      last 5 minutes? Then no question.
   2. Otherwise it asks for the password (the typing is not shown) and lets
      the kernel check it. Wrong passwords count, like everywhere in Colibri:
      after 3 you wait, after 10 the PC is locked.
   3. It starts the command and hands it the right -- only to that command;
      the Terminal itself never gets it. When the command ends, the right is
      gone with it.
   sudo -k forgets the 5 minutes at once. Only the commands in /system/bin
   can be started this way. */
#include <termios.h>
#include <sys/wait.h>
#include "common.h"

int main(int argc, char **argv) {
    char path[300];
    int r, status = 0, pid;
    CSpawn s;
    cmd_start(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "-k")) { c_sudo_ticket((const char *)-1); printf("sudo: the password is asked again next time.\n"); return 0; }
    if (argc < 2) { fail("what? e.g. sudo rm /apps/old"); return 2; }
    if (strchr(argv[1], '/')) full_path(argv[1], path, sizeof(path));
    else snprintf(path, sizeof(path), "/system/bin/%s", argv[1]);
    if (strncmp(path, "/system/bin/", 12) || !exists(path) || is_dir(path)) {
        fail("%s is not a command in /system/bin", argv[1]);
        return 127;
    }
    r = c_sudo_ticket(0);                               /* still a yes from the last 5 minutes? */
    if (r != 0) {                                       /* someone without the sudo right: an administrator may help */
        CUser u[16];
        int n = c_users(u, 16);
        for (int i = 0; i < n && i < 16; i++)
            if (u[i].current && !(u[i].rights & C_RIGHT_SUDO))
                fail("%s may not use sudo -- someone who may can type their password here", u[i].name);
    }
    for (int tries = 0; r != 0 && tries < 3; tries++) {
        char pw[130];
        if (read_secret("Password for sudo: ", pw, sizeof(pw)) < 0) return 1;
        r = c_sudo_ticket(pw);
        memset(pw, 0, sizeof(pw));
        if (r == -C_EAGAIN) { fail("too many wrong passwords -- wait a few minutes, then try again (right after a wrong one: 2 seconds)"); return 1; }
        if (r == -C_EACCES) { fail("locked after 10 wrong passwords -- use the emergency console (hold F8 for 5 seconds)"); return 1; }
        if (r != 0) fail("wrong password");
        if (r != 0 && tries < 2) sleep(2);              /* right after a wrong one, the kernel waits 2 seconds anyway */
    }
    if (r != 0) return 1;
    memset(&s, 0, sizeof(s));
    s.path = path;
    s.argv = (const char *const *)argv + 1;
    s.argc = argc - 1;
    s.fd_in = 0;
    s.fd_out = 1;
    s.fd_err = 2;
    s.flags = C_SPAWN_SUDO;
    if ((pid = c_spawn_ex(&s)) < 0) { fail("could not start %s", argv[1]); return 126; }
    if (waitpid(pid, &status, 0) < 0) return 1;
    return WEXITSTATUS(status);
}
