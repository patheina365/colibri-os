/* runtimes -- installed runtimes (Java, Linux ...), and which one a program gets
     runtimes                    what is installed: id, kind, version, size
     runtimes find "java 8"      the one that fits (also "java>=21", "python"): its folder; exit 1 = none
     runtimes need "java 8"      the same, and when it is missing the Installer offers to download it
     runtimes offer "java 8"     which package Colibri would download for it (/system/runtime-list.txt)
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <string.h>

static void list(void) {
    DIR *d = opendir("/system/runtimes");
    struct dirent *e;
    int n = 0;
    if (d) {
        while ((e = readdir(d))) {
            char version[32], family[40], path[160], size[24];
            if (e->d_name[0] == '.') continue;
            if (c_runtime_version(e->d_name, version, sizeof(version)) < 0) snprintf(version, sizeof(version), "?");
            if (c_runtime_family(e->d_name, family, sizeof(family)) < 0) snprintf(family, sizeof(family), "?");
            snprintf(path, sizeof(path), "/system/runtimes/%s", e->d_name);
            c_size_text(size, sizeof(size), (unsigned long long)c_folder_size(path));
            if (!n++) out(COL_DIM, "%-16s %-10s %-14s %10s", "runtime", "kind", "version", "size");
            out(COL_TEXT, "%-16s %-10s %-14s %10s", e->d_name, family, version, size);
        }
        closedir(d);
    }
    if (!n) out(COL_TEXT, "No runtimes installed. A program that needs one (e.g. Java) says so; install its .colibri package.");
}

/* "java" "8" (two words, without quotes) is "java 8" too */
static void join(int argc, char **argv, char *need, int max) {
    need[0] = 0;
    for (int i = 2; i < argc; i++) {
        size_t l = strlen(need);
        snprintf(need + l, (size_t)max - l, "%s%s", l ? " " : "", argv[i]);
    }
}

int main(int argc, char **argv) {
    char need[64], id[64], text[64];
    cmd_start(argc, argv);
    if (argc < 2) { list(); return out_failed; }
    join(argc, argv, need, sizeof(need));
    if (!need[0] && strcmp(argv[1], "list")) { out(COL_ERROR, "Say which, e.g.: runtimes %s \"java 8\"", argv[1]); return 1; }
    c_runtime_need_text(need, text, sizeof(text));
    if (!strcmp(argv[1], "list")) list();
    else if (!strcmp(argv[1], "find") || !strcmp(argv[1], "need")) {
        int there = !strcmp(argv[1], "need") ? c_runtime_need(need, id, sizeof(id)) : c_runtime_find(need, 0, id, sizeof(id));
        if (!there) { out(COL_ERROR, "%s is not installed.", text); return 1; }
        out(COL_TEXT, "/system/runtimes/%s", id);
    } else if (!strcmp(argv[1], "offer")) {
        char version[40];
        long long bytes;
        if (!c_runtime_offer(need, id, sizeof(id), version, sizeof(version), &bytes)) { out(COL_ERROR, "Colibri knows no package of %s.", text); return 1; }
        c_size_text(text, sizeof(text), (unsigned long long)bytes);
        out(COL_TEXT, "%s %s (%s)", id, version, text);
    } else { out(COL_ERROR, "Unknown: %s. Try: runtimes, runtimes find \"java 8\", runtimes need \"java>=21\"", argv[1]); return 1; }
    return out_failed;
}
