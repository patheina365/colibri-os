/* What a program without sudo may not do to the system (kernel/process.c, "What programs
   may not touch"). Run it as an ordinary user: every line must say ok. */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <colibri.h>

static int bad;
static void must(const char *what, int refused) {
    printf("%s  %s\n", refused ? "ok    " : "FAILED", what);
    if (!refused) bad++;
}
static int opens(const char *p, int flags) { int fd = open(p, flags, 0644); if (fd < 0) return 0; close(fd); return 1; }
static long size_of(const char *p) { struct stat s; return stat(p, &s) == 0 ? (long)s.st_size : -1; }

int main(void) {
    static const char *const closed[] = {"/system/fonts/Inter-Regular.ttf", "/system/autostart.txt", "/system/kernel.sym",
        "/system/release.txt", "/system/bin/ls", "/system/core/taskbar/NAME.TXT", "/drivers/wifi/wifi.mod", "/apps/settings/Settings.app",
        "/SYSTEM/fonts/Inter-Bold-2.ttf", "/system/new.txt", "/drivers/new.mod", "/apps/new/x", "/system/ssh/allowed.txt",
        "/system/ssh/new", "/documents/../system/x", "/system/ssh/../autostart.txt"};
    static const char *const secret[] = {"/system/users.key", "/system/settings.db", "/system/settings.bak", "/system/wifi.txt",
        "/system/ssh/host.key", "/documents/.ssh/id_ed25519", "/documents/.ssh/ID_ED25519", "/documents/.ssh/id_ed25519.tmp"};
    char t[200];
    long before;
    int fd;
    for (unsigned i = 0; i < sizeof(closed) / sizeof(closed[0]); i++) {
        snprintf(t, sizeof(t), "write %s", closed[i]);
        must(t, !opens(closed[i], O_WRONLY | O_CREAT | O_APPEND) && !opens(closed[i], O_RDWR) && !opens(closed[i], O_RDONLY | O_TRUNC));
    }
    for (unsigned i = 0; i < sizeof(secret) / sizeof(secret[0]); i++) {
        snprintf(t, sizeof(t), "read %s", secret[i]);
        must(t, !opens(secret[i], O_RDONLY) && !opens(secret[i], O_WRONLY | O_CREAT));
    }
    before = size_of("/system/fonts/Inter-Regular.ttf");        /* opened for reading, then emptied (Linux ftruncate, 77) */
    fd = open("/system/fonts/Inter-Regular.ttf", O_RDONLY);
    must("a font may be read", fd >= 0);
    c_syscall(77, fd, 0, 0, 0, 0);
    must("empty a font that is open for reading", size_of("/system/fonts/Inter-Regular.ttf") == before && before > 0);
    close(fd);
    must("delete a font", unlink("/system/fonts/Inter-Regular.ttf") < 0);
    must("make a folder in /system", mkdir("/system/evil", 0755) < 0);
    must("make a folder in /drivers", mkdir("/drivers/evil", 0755) < 0);
    must("move /system", rename("/system", "/system2") < 0);
    must("move /system/fonts", rename("/system/fonts", "/documents/fonts") < 0);
    must("move /drivers", rename("/drivers", "/drivers2") < 0);
    must("move /users", rename("/users", "/users2") < 0);
    must("move a file into /system/fonts", (fd = open("/documents/evil.ttf", O_WRONLY | O_CREAT, 0644)) >= 0 && close(fd) == 0 &&
         rename("/documents/evil.ttf", "/system/fonts/evil.ttf") < 0);
    must("move .ssh (with the key in it)", rename("/documents/.ssh", "/documents/ssh2") < 0);
    must("move documents (with the key in it)", rename("/documents", "/documents/../docs2") < 0);
    must("switch SSH on", c_ssh(C_SSH_ON, 0) < 0);
    must("make an SSH code", c_ssh(C_SSH_NEW_CODE, 0) < 0);
    must("guess the code like the service", c_ssh_check_code("123456") == -C_EPERM);
    must("listen on a port", c_tcp_listen(4444) < 0);
    for (unsigned i = 0; i < sizeof(closed) / sizeof(closed[0]); i++)      /* the SDK's rule says the same (it wants whole paths) */
        if (!strstr(closed[i], "..")) must(closed[i], c_is_system_path(closed[i]));
    must("/users and /users/Alex are the system's, what is in them is not", c_is_system_path("/users") && c_is_system_path("/users/Alex") &&
         !c_is_system_path("/users/Alex/documents") && !c_is_system_path("/documents/x") && !c_is_system_path("/systematic"));
    must("my own files still work", (fd = open("/documents/mine.txt", O_WRONLY | O_CREAT, 0644)) >= 0 && write(fd, "x", 1) == 1 &&
         close(fd) == 0 && rename("/documents/mine.txt", "/documents/mine2.txt") == 0 && unlink("/documents/mine2.txt") == 0);
    unlink("/documents/evil.ttf");
    printf("%d failed\n", bad);
    return bad != 0;
}
