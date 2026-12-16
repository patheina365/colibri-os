/* tree [folder] -- a folder and everything in it, as a tree */
#include "common.h"

static int dirs, files, shown;

static int name_cmp(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static void walk(const char *path, char *prefix, int depth) {
    char *names[512];
    int n = 0;
    DIR *d = opendir(path);
    struct dirent *de;
    if (!d) return;
    while ((de = readdir(d)) && n < 512)
        if (de->d_name[0] != '.') names[n++] = strdup(de->d_name);
    closedir(d);
    qsort(names, n, sizeof(char *), name_cmp);
    for (int i = 0; i < n; i++) {
        char p[512];
        int last = i == n - 1, dir;
        snprintf(p, sizeof(p), "%s%s%s", path, strcmp(path, "/") ? "/" : "", names[i]);
        dir = is_dir(p);
        if (shown++ < 5000)
            printf("%s%s%s%s%s%s\n", prefix, last ? "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80 " : "\xe2\x94\x9c\xe2\x94\x80\xe2\x94\x80 ",
                   dir ? col(C_FOLDER) : "", names[i], dir ? "/" : "", dir ? col(C_OFF) : "");
        if (dir) {
            dirs++;
            if (depth < 10) {
                size_t pl = strlen(prefix);
                if (pl + 8 < 256) {
                    strcat(prefix, last ? "    " : "\xe2\x94\x82   ");
                    walk(p, prefix, depth + 1);
                    prefix[pl] = 0;
                }
            }
        } else files++;
        free(names[i]);
    }
}

int main(int argc, char **argv) {
    char p[512], prefix[256] = "";
    cmd_start(argc, argv);
    full_path(argc > 1 ? argv[1] : ".", p, sizeof(p));
    if (!is_dir(p)) { fail("%s is not a folder", argc > 1 ? argv[1] : p); return 1; }
    printf("%s%s%s\n", col(C_FOLDER), p, col(C_OFF));
    walk(p, prefix, 0);
    if (shown > 5000) printf("... (%d more lines not shown)\n", shown - 5000);
    printf("%s%d folders, %d files%s\n", col(C_DIM), dirs, files, col(C_OFF));
    return 0;
}
