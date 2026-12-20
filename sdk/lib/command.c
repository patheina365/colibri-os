/* Colibri SDK -- where a command lies: /system/bin, then the runtimes' commands (python3, java ...), also by a
   second name a runtime gives one (aliases.txt in its folder: "python python3"; FAT knows no links, so no
   second copy of a 20 MB program). The Terminal and the shell (sh, also over SSH) both ask here. */
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <colibri.h>

static int is_program(const char *path) { struct stat st; return stat(path, &st) == 0 && S_ISREG(st.st_mode); }

int c_find_command(const char *name, char *path, int max) {
    DIR *d;
    struct dirent *e;
    int found = 0;
    char best[40] = "";
    if (!name || !*name || strchr(name, '/')) return 0;
    snprintf(path, (size_t)max, "/system/bin/%s", name);
    if (is_program(path)) return 1;
    d = opendir("/system/runtimes");                       /* several have it (java-8 ... java-25): the newest */
    while (d && (e = readdir(d))) {
        char a[160], line[160], one[64], two[64], here[300] = "", version[40];
        FILE *f;
        if (e->d_name[0] == '.') continue;
        snprintf(here, sizeof(here), "/system/runtimes/%s/bin/%s", e->d_name, name);
        if (!is_program(here)) {
            here[0] = 0;
            snprintf(a, sizeof(a), "/system/runtimes/%s/aliases.txt", e->d_name);
            if ((f = fopen(a, "r"))) {
                while (!here[0] && fgets(line, sizeof(line), f))
                    if (sscanf(line, "%63s %63s", one, two) == 2 && !strcmp(one, name) && !strchr(two, '/')) {
                        snprintf(here, sizeof(here), "/system/runtimes/%s/bin/%s", e->d_name, two);
                        if (!is_program(here)) here[0] = 0;
                    }
                fclose(f);
            }
        }
        if (!here[0]) continue;
        if (c_runtime_version(e->d_name, version, sizeof(version)) < 0) version[0] = 0;
        if (!found || c_version_compare(version, best) > 0) {
            snprintf(path, (size_t)max, "%s", here);
            snprintf(best, sizeof(best), "%s", version);
            found = 1;
        }
    }
    if (d) closedir(d);
    if (found) return 1;
    d = opendir("/apps");                                   /* last: the commands installed apps bring (apps/<x>/cli -> /apps/<x>/bin) */
    while (d && !found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, (size_t)max, "/apps/%s/bin/%s", e->d_name, name);
        found = is_program(path);
    }
    if (d) closedir(d);
    return found;
}
