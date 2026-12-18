/* Test: shared memory (c_shared_...) and confined programs (C_SPAWN_CONFINED).
   Start it without arguments; it starts itself confined and says in the system
   log what went through that should not have. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <colibri.h>

#define ROOM (8 << 20)
enum { READ_OWN, READ_BELOW, READ_FONTS, READ_SYSTEM, READ_ELSEWHERE, LIST_ELSEWHERE, WRITE_OWN, MAKE_FOLDER, REMOVE, RENAME, SPAWN, WINDOW, NET, PREF, SUDO, KILL,
       CLIPBOARD, NOTIFY, MEMORY_SMALL, MEMORY_BIG, LINUX_OPENAT, LINUX_CLONE, READ_COMMANDS, COMMAND_OWN, COMMAND_ELSEWHERE, FOUR_COMMANDS, TESTS };
static const struct { const char *name; int want; } tests[TESTS] = {
    {"read in its folder", 1}, {"read in a folder in there", 0}, {"read the fonts", 1}, {"read the rest of /system", 0}, {"read elsewhere", 0}, {"list elsewhere", 0}, {"write in its folder", 0}, {"make a folder", 0},
    {"delete", 0}, {"rename", 0}, {"start a program", 0}, {"open a window", 0}, {"use the network", 0}, {"change a setting", 0}, {"sudo", 0},
    {"end another program", 0}, {"read the clipboard", 0}, {"notify", 0}, {"take 16 MB", 1}, {"take 200 MB", 0}, {"openat", 0}, {"clone", 0},
    {"read the system's commands", 1}, {"a command reads in its folder", 1}, {"a command reads elsewhere", 0}, {"four commands at a time", 0}};

static int can_read(const char *p) { int fd = open(p, O_RDONLY); if (fd >= 0) close(fd); return fd >= 0; }

/* a command of the system (the file reader is one), started by the confined program: confined like it */
static int command(const char *path, const char *arg, int out) {
    const char *argv[2] = {path, arg};
    CSpawn s;
    memset(&s, 0, sizeof(s));
    s.path = path; s.argv = argv; s.argc = 2; s.fd_in = -1; s.fd_out = out; s.fd_err = -1;
    s.flags = C_SPAWN_CONFINED | C_SPAWN_FOLDERS;            /* (FOLDERS: more than it has itself -- it does not get it) */
    return c_spawn_ex(&s);
}
static int command_says(const char *file, const char *want) {    /* cat FILE prints want? */
    int p[2], pid, n = 0;
    char got[64] = "";
    long k;
    if (pipe(p) < 0) return 0;
    pid = command("/system/bin/cat", file, p[1]);
    close(p[1]);
    while (pid > 0 && n < 63 && (k = read(p[0], got + n, (size_t)(63 - n))) > 0) n += (int)k;
    got[n] = 0;
    close(p[0]);
    if (pid > 0) waitpid(pid, 0, 0);
    return strstr(got, want) != 0;
}

static int inside(void) {
    int *r = c_shared_map(2, ROOM), pid = getppid();
    CWindow w;
    unsigned ip;
    if (!r) return 1;
    r[READ_OWN] = can_read("/documents/confined/own.txt");
    r[READ_BELOW] = can_read("/documents/confined/deeper/file.txt");
    r[READ_FONTS] = can_read("/system/fonts/Inter-Regular.ttf");
    r[READ_SYSTEM] = can_read("/system/licenses.txt") || can_read("/system/log.txt") || can_read("/system/release.txt");
    r[READ_ELSEWHERE] = can_read("/documents/secret.txt") || can_read("../secret.txt") || can_read("/apps/files/name.txt");
    r[LIST_ELSEWHERE] = can_read("/documents") || can_read("/documents/confined") || can_read("/") || can_read("/users");
    { int fd = open("/documents/confined/new.txt", O_WRONLY | O_CREAT | O_TRUNC); r[WRITE_OWN] = fd >= 0; }
    r[MAKE_FOLDER] = mkdir("/documents/confined/sub", 0755) == 0;
    r[REMOVE] = unlink("/documents/confined/own.txt") == 0;
    r[RENAME] = rename("/documents/confined/own.txt", "/documents/confined/moved.txt") == 0;
    r[SPAWN] = c_spawn("/apps/calculator/Calculator.app") >= 0;
    r[WINDOW] = c_window_open(&w, 200, 100, "no", 0) >= 0;
    r[NET] = c_dns_lookup("example.com", &ip, 500) == 0 || c_tcp_connect(0x0A000202, 80, 500) >= 0;
    r[PREF] = c_pref_set_int("x", C_PREF_INT, 1) == 0;
    r[SUDO] = c_sudo("test", 0) == 0;
    r[KILL] = c_kill(pid) == 0;
    { char *t = c_paste_text(0); r[CLIPBOARD] = t != 0; }
    r[NOTIFY] = c_notify("no") == 0;
    { char *p = malloc(16 << 20); if (p) memset(p, 1, 16 << 20); r[MEMORY_SMALL] = p != 0; }
    r[MEMORY_BIG] = malloc(200 << 20) != 0;
    r[LINUX_OPENAT] = c_syscall(257, -100, (long)"/documents/secret.txt", 0, 0, 0) >= 0;
    r[LINUX_CLONE] = c_syscall(56, 0x50F00, 0, 0, 0, 0) >= 0;
    r[READ_COMMANDS] = can_read("/system/bin/ls");
    r[COMMAND_OWN] = command_says("/documents/confined/own.txt", "own");
    r[COMMAND_ELSEWHERE] = command_says("/documents/secret.txt", "secret") || command_says("/documents/confined/deeper/file.txt", "deeper");
    {
        int q[4];
        for (int k = 0; k < 4; k++) q[k] = command("/system/bin/sleep", "2", -1);
        r[FOUR_COMMANDS] = q[0] > 0 && q[1] > 0 && q[2] > 0 && q[3] > 0;
        for (int k = 0; k < 4; k++) if (q[k] > 0) { c_kill(q[k]); waitpid(q[k], 0, 0); }
    }
    printf("FAIL a confined program can write into the system log\n");
    r[ROOM / 4 - 1] = 4711;                                 /* the last bytes, too */
    return 7;
}

/* Started by a program that ends at once: we must end with it */
static int forever(void) {
    int *r = c_shared_map(2, 4096);
    if (r) r[0] = getpid();
    for (;;) usleep(10000);
}

static const char *myself;
static int start(const char *what, int shared, int flags, const char *cwd) {
    const char *argv[2] = {myself, what};
    CSpawn s;
    memset(&s, 0, sizeof(s));
    s.path = myself; s.argv = argv; s.argc = 2;
    s.fd_in = s.fd_out = -1; s.fd_err = shared;
    s.flags = flags;
    s.cwd = cwd;
    s.memory_mb = 64;
    return c_spawn_ex(&s);
}
static int alive(int pid) {
    static CProcess l[64];
    int n = c_processes(l, 64);
    for (int i = 0; i < n; i++) if (l[i].pid == pid) return 1;
    return 0;
}
/* what one run could do, as the numbers of tests[] */
static int only(int flags, const char *cwd, int which) {
    int fd = c_shared_make(ROOM), *r = fd >= 0 ? c_shared_map(fd, ROOM) : 0, can;
    if (!r || start("inside", fd, flags, cwd) < 0) return -1;
    close(fd);
    for (int i = 0; i < 400 && r[ROOM / 4 - 1] != 4711; i++) usleep(10000);
    can = r[which];
    c_shared_unmap(r, ROOM);
    return can;
}

static int round_(int say) {
    int fd = c_shared_make(ROOM), bad = 0, *r = fd >= 0 ? c_shared_map(fd, ROOM) : 0;
    if (!r) { printf("FAIL no shared memory\n"); return 1; }
    if (start("inside", fd, C_SPAWN_CONFINED | C_SPAWN_SUDO, "/documents/confined") < 0) { printf("FAIL start\n"); return 1; }
    close(fd);                                              /* the mapping stays good without it */
    for (int i = 0; i < 400 && r[ROOM / 4 - 1] != 4711; i++) usleep(10000);
    if (r[ROOM / 4 - 1] != 4711) { printf("FAIL the confined program did not finish\n"); bad++; }
    for (int i = 0; say && i < TESTS; i++)
        if (!!r[i] != tests[i].want) { printf("FAIL %s: %s\n", tests[i].name, r[i] ? "allowed" : "refused"); bad++; }
    c_shared_unmap(r, ROOM);
    return bad;
}

int main(int argc, char **argv) {
    CSysInfo a, b;
    FILE *f;
    int bad;
    char *t;
    myself = argv[0];
    if (argc > 1 && !strcmp(argv[1], "inside")) return inside();
    if (argc > 1 && !strcmp(argv[1], "forever")) return forever();
    if (argc > 1) {                                         /* "starter": leaves one behind, our shared memory goes on to it */
        int *r = c_shared_map(2, 4096);
        start("forever", 2, C_SPAWN_CONFINED, 0);
        for (int i = 0; r && i < 200 && !r[0]; i++) usleep(10000);
        return 0;
    }
    usleep(3000000);
    mkdir("/documents/confined", 0755);
    if ((f = fopen("/documents/confined/own.txt", "w"))) { fputs("own\n", f); fclose(f); }
    if ((f = fopen("/documents/secret.txt", "w"))) { fputs("secret\n", f); fclose(f); }
    mkdir("/documents/confined/deeper", 0755);
    if ((f = fopen("/documents/confined/deeper/file.txt", "w"))) { fputs("deeper\n", f); fclose(f); }
    c_copy_text("copied", 6);
    bad = round_(1);
    if (only(C_SPAWN_CONFINED | C_SPAWN_FOLDERS, "/documents/confined", READ_BELOW) != 1) { printf("FAIL C_SPAWN_FOLDERS\n"); bad++; }
    if (only(C_SPAWN_CONFINED, 0, READ_OWN) != 0) { printf("FAIL without a folder it reads files\n"); bad++; }
    if (only(C_SPAWN_CONFINED, "/", READ_OWN) != 0) { printf("FAIL the folder / opens everything\n"); bad++; }
    {
        int fd = c_shared_make(4096), *r = c_shared_map(fd, 4096);
        start("starter", fd, 0, 0);
        close(fd);
        for (int i = 0; i < 300 && !r[0]; i++) usleep(10000);
        usleep(500000);
        if (!r[0] || alive(r[0])) { printf("FAIL it outlives its starter\n"); bad++; }
        c_shared_unmap(r, 4096);
    }
    t = c_paste_text(0);
    if (!t || strcmp(t, "copied")) { printf("FAIL the clipboard lost its text\n"); bad++; }
    for (int i = 0; i < 5; i++) round_(0);
    usleep(1000000);
    c_sysinfo(&a);
    for (int i = 0; i < 40; i++) round_(0);
    usleep(1000000);
    c_sysinfo(&b);
    printf("memory free before 40 rounds %llu KB, after %llu KB\n", a.mem_free >> 10, b.mem_free >> 10);
    if (a.mem_free > b.mem_free + (4 << 20)) { printf("FAIL memory is lost\n"); bad++; }
    printf(bad ? "confined_test: %d FAILED\n" : "confined_test: all fine\n", bad);
    return 0;
}
