/* What is known about an app and a folder: its version (the installer keeps it), how much room it takes,
   Settings → Apps and the command "apps" show the same. Also the accent
   colours that Settings and "accent" offer. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <colibri.h>

static const CAccent accents[] = {
    {"teal", 0x2EC4B6}, {"blue", 0x0A84FF}, {"indigo", 0x5E5CE6}, {"purple", 0xBF5AF2}, {"pink", 0xFF375F},
    {"red", 0xFF3B30}, {"orange", 0xFF9F0A}, {"yellow", 0xFFCC00}, {"green", 0x30D158}, {"mint", 0x00C7BE},
    {"brown", 0xA2845E}, {"graphite", 0x8E8E93},
};
int c_accent_count(void) { return (int)(sizeof(accents) / sizeof(accents[0])); }
const CAccent *c_accent(int i) { return i >= 0 && i < c_accent_count() ? &accents[i] : 0; }

static long long size_of(const char *p, int depth) {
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
        sum += size_of(q, depth + 1);
    }
    closedir(d);
    return sum;
}
long long c_folder_size(const char *path) { return size_of(path, 0); }

int c_app_version(const char *app, char *out, int max) {
    char key[64];                                           /* the installer's receipt (apps/installer: "<id>_version") */
    out[0] = 0;
    snprintf(key, sizeof(key), "installer.%s_version", app);
    if (c_pref_text(key, out, max) != 0) out[0] = 0;
    return out[0] != 0;                                     /* 0: part of Colibri (it has Colibri's version) */
}
