/* runtimes -- installed runtimes (Java, Linux ...)
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static long long du_size(const char *p, int depth) {
    struct stat st;
    long long sum = 0;
    DIR *d;
    struct dirent *e;
    if (stat(p, &st) < 0) return 0;
    if (!S_ISDIR(st.st_mode)) return st.st_size;
    if (depth > 32 || !(d = opendir(p))) return 0;
    while ((e = readdir(d))) {
        char q[600];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(q, sizeof(q), "%s/%s", strcmp(p, "/") ? p : "", e->d_name);
        sum += du_size(q, depth + 1);
    }
    closedir(d);
    return sum;
}

static void b_runtimes(void) {
    DIR *d = opendir("/system/runtimes");
    struct dirent *e;
    int n = 0;
    if (d) {
        while ((e = readdir(d))) {
            char version[32], path[160], size[24];
            if (e->d_name[0] == '.') continue;
            if (c_runtime_version(e->d_name, version, sizeof(version)) < 0) snprintf(version, sizeof(version), "?");
            snprintf(path, sizeof(path), "/system/runtimes/%s", e->d_name);
            c_size_text(size, sizeof(size), (unsigned long long)du_size(path, 0));
            if (!n++) out(COL_DIM, "%-16s %-14s %10s", "runtime", "version", "size");
            out(COL_TEXT, "%-16s %-14s %10s", e->d_name, version, size);
        }
        closedir(d);
    }
    if (!n) out(COL_TEXT, "No runtimes installed. A program that needs one (e.g. Java) says so; install its .colibri package.");
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_runtimes();
    return out_failed;
}
