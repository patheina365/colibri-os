/* Colibri SDK -- Privacy: which programs get no network. The kernel keeps to the list (kernel/sock.c);
   Settings > Privacy and the command "privacy" change it, both through these. Changing needs sudo. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <colibri.h>

int c_net_blocked_list(char list[][128], int max) {
    FILE *f = fopen(C_NO_NETWORK_FILE, "r");
    char line[200];
    int n = 0;
    if (!f) return 0;
    while (n < max && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        while (*line && line[strlen(line) - 1] == ' ') line[strlen(line) - 1] = 0;
        if (line[0] != '/' || strlen(line) >= 128) continue;
        snprintf(list[n++], 128, "%s", line);
    }
    fclose(f);
    return n;
}

int c_net_blocked(const char *path) {                   /* the same rule as the kernel's net_allowed */
    char list[64][128];
    int n = c_net_blocked_list(list, 64);
    for (int i = 0; i < n; i++) {
        size_t l = strlen(list[i]);
        if (!strncasecmp(path, list[i], l) && (path[l] == 0 || path[l] == '/' || list[i][l - 1] == '/')) return 1;
    }
    return 0;
}

int c_net_block(const char *path, int block) {
    char list[64][128];
    int n = c_net_blocked_list(list, 64), k = 0;
    FILE *f;
    if (path[0] != '/' || strlen(path) >= 128) return -C_EINVAL;
    for (int i = 0; i < n; i++) if (strcasecmp(list[i], path)) snprintf(list[k++], 128, "%s", list[i]);   /* it out ... */
    if (block && k < 64) snprintf(list[k++], 128, "%s", path);                                          /* ... and in again */
    mkdir("/system/privacy", 0755);
    if (!(f = fopen(C_NO_NETWORK_FILE, "w"))) return -C_EPERM;      /* (only with sudo) */
    fputs("# Programs without network (Settings > Privacy, the command \"privacy\"): one a line\n", f);
    for (int i = 0; i < k; i++) fprintf(f, "%s\n", list[i]);
    return fclose(f) == 0 ? 0 : -C_EIO;
}

int c_program_place(const char *name, char *out, int max) {
    char p[160];
    struct stat st;
    if (name[0] == '/') { snprintf(out, (size_t)max, "%s", name); return stat(name, &st) == 0; }
    snprintf(p, sizeof(p), "/apps/%s", name);
    if (stat(p, &st) == 0) { snprintf(out, (size_t)max, "%s", p); return 1; }
    snprintf(p, sizeof(p), "/system/runtimes/%s", name);
    if (stat(p, &st) == 0) { snprintf(out, (size_t)max, "%s", p); return 1; }
    snprintf(p, sizeof(p), "/system/core/%s", name);
    if (stat(p, &st) == 0) { snprintf(out, (size_t)max, "%s", p); return 1; }
    snprintf(p, sizeof(p), "/system/bin/%s", name);
    if (stat(p, &st) == 0) { snprintf(out, (size_t)max, "%s", p); return 1; }
    return 0;
}
