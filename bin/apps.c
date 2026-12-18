/* apps -- the installed apps: name, version, room they take, folder (the same as Settings → Apps) */
#include "common.h"
#include <dirent.h>

int main(int argc, char **argv) {
    DIR *d;
    struct dirent *e;
    int n = 0;
    cmd_start(argc, argv);
    if (!(d = opendir("/apps"))) { fail("%s", c_tr("no apps folder")); return 1; }
    while ((e = readdir(d))) {
        char p[300], name[64], version[24], size[24];
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof(p), "/apps/%s", e->d_name);
        if (!c_is_app_dir(p)) continue;
        c_app_title(e->d_name, name, sizeof(name));
        if (!c_app_version(e->d_name, version, sizeof(version))) snprintf(version, sizeof(version), "%s", c_tr("built in"));
        c_size_text(size, sizeof(size), (unsigned long long)c_folder_size(p));
        out(COL_TEXT, "  %-20s %-10s %10s   %s", name, version, size, p);
        n++;
    }
    closedir(d);
    out(COL_DIM, c_tr("%d apps"), n);
    return 0;
}
