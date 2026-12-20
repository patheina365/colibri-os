/* Colibri SDK -- runtimes by kind and version.
   Several runtimes of one kind can be installed side by side: /system/runtimes/java-8, java-17, java-21 ...
   Each folder has a file "version" ("17.0.21-2") and, when it is one of several, "family" ("java").
   A program (or a needs.txt line) says what it needs:
       "java"        any Java
       "java 8"      Java 8 (the first number of the version is 8)
       "java>=21"    Java 21 or newer
   c_runtime_find gives the installed one that fits (the newest of them); c_runtime_need also asks the
   person to download it when it is missing (the Installer fetches it, checks its signature, asks for sudo).
   Programs need not know folder names: they ask for "java 8" and get the folder back. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <colibri.h>

#ifndef RUNTIMES                                       /* (a host test puts them into a folder of its own) */
#define RUNTIMES "/system/runtimes"
#define RUNTIME_LIST "/system/runtime-list.txt"
#endif

static int read_line(const char *path, char *out, int max) {
    FILE *f = fopen(path, "r");
    int n;
    if (!f) return -1;
    n = (int)fread(out, 1, max - 1, f);
    fclose(f);
    if (n < 0) n = 0;
    out[n] = 0;
    for (int i = 0; i < n; i++) if (out[i] == '\n' || out[i] == '\r') { out[i] = 0; break; }
    while (n > 0 && out[n - 1] == ' ') out[--n] = 0;
    return (int)strlen(out);
}

/* "java-21" -> "java" (its file "family"; else the id without a "-<number>" end) */
int c_runtime_family(const char *id, char *out, int max) {
    char p[200];
    int n;
    if (!id || !*id || strchr(id, '/') || max < 2) return -1;
    snprintf(p, sizeof(p), RUNTIMES "/%s/family", id);
    if (read_line(p, out, max) > 0) return 0;
    snprintf(out, (size_t)max, "%s", id);
    n = (int)strlen(out);
    for (int i = n - 1; i > 0; i--) {
        if (out[i] >= '0' && out[i] <= '9') continue;
        if (out[i] == '-' && i < n - 1) out[i] = 0;
        break;
    }
    return 0;
}

/* compare two versions number by number: "8.0.514" < "17.0.2" < "21.0.13-3"; >0 when a is newer */
int c_version_compare(const char *a, const char *b) {
    while (*a || *b) {
        long x = 0, y = 0;
        while (*a && (*a < '0' || *a > '9')) a++;
        while (*b && (*b < '0' || *b > '9')) b++;
        if (!*a && !*b) break;
        while (*a >= '0' && *a <= '9') x = x * 10 + (*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (*b++ - '0');
        if (x != y) return x > y ? 1 : -1;
    }
    return 0;
}

/* "java 8" / "java>=21" / "java" -> kind, the number and how to compare (0 any, 1 exactly, 2 at least) */
static int parse_need(const char *need, char *family, int max, long *major, int *how) {
    int k = 0;
    *major = 0;
    *how = 0;
    while (*need == ' ') need++;
    while (*need && *need != ' ' && *need != '>' && *need != '=' && k < max - 1) family[k++] = *need++;
    family[k] = 0;
    while (*need == ' ') need++;
    if (need[0] == '>' && need[1] == '=') { *how = 2; need += 2; }
    else if (*need == '=') { *how = 1; need++; }
    while (*need == ' ') need++;
    if (*need >= '0' && *need <= '9') {
        if (!*how) *how = 1;
        while (*need >= '0' && *need <= '9') *major = *major * 10 + (*need++ - '0');
    } else if (*how) return -1;                            /* ">=" with no number */
    return k ? 0 : -1;
}

static long first_number(const char *v) {
    long n = 0;
    while (*v && (*v < '0' || *v > '9')) v++;
    while (*v >= '0' && *v <= '9') n = n * 10 + (*v++ - '0');
    return n;
}

static int fits(const char *family, const char *version, const char *need) {
    char want[40];
    long major, have;
    int how;
    if (parse_need(need, want, sizeof(want), &major, &how) < 0 || strcmp(want, family)) return 0;
    have = first_number(version);
    return how == 0 || (how == 1 && have == major) || (how == 2 && have >= major);
}

/* Does the installed runtime id give what need asks for? */
int c_runtime_fits(const char *id, const char *need) {
    char family[40], version[40];
    if (c_runtime_family(id, family, sizeof(family)) < 0 || c_runtime_version(id, version, sizeof(version)) < 0) return 0;
    return fits(family, version, need);
}

/* The installed runtime that fits need (the newest of them), not counting skip (0: none) -> its id; 1 = found */
int c_runtime_find(const char *need, const char *skip, char *id, int max) {
    DIR *d = opendir(RUNTIMES);
    struct dirent *e;
    char best[64] = "", best_version[40] = "";
    if (!d || !need) { if (d) closedir(d); return 0; }
    while ((e = readdir(d))) {
        char version[40];
        if (e->d_name[0] == '.' || (skip && !strcmp(e->d_name, skip))) continue;
        if (!c_runtime_fits(e->d_name, need) || c_runtime_version(e->d_name, version, sizeof(version)) < 0) continue;
        if (!best[0] || c_version_compare(version, best_version) > 0) {
            snprintf(best, sizeof(best), "%s", e->d_name);
            snprintf(best_version, sizeof(best_version), "%s", version);
        }
    }
    closedir(d);
    if (!best[0]) return 0;
    if (id && max > 0) snprintf(id, (size_t)max, "%s", best);
    return 1;
}

/* Which runtime to download for need (from /system/runtime-list.txt): for "java 8" Java 8, for "java>=21"
   the oldest that is new enough (it is what the program was made for), for plain "java" the newest.
   -> its id, version and size; 1 = there is one */
int c_runtime_offer(const char *need, char *id, int max, char *version, int vmax, long long *bytes) {
    FILE *f = fopen(RUNTIME_LIST, "r");
    char line[256], want[40], best[64] = "", best_v[40] = "";
    long long best_size = 0;
    long major;
    int how;
    if (!f || parse_need(need, want, sizeof(want), &major, &how) < 0) { if (f) fclose(f); return 0; }
    while (fgets(line, sizeof(line), f)) {
        char rid[64], family[40], v[40];
        long long size = 0;
        int better;
        if (line[0] == '#' || sscanf(line, "%63s %39s %39s %lld", rid, family, v, &size) != 4) continue;
        if (!fits(family, v, need)) continue;
        better = !best[0] || (how == 2 ? c_version_compare(v, best_v) < 0 : c_version_compare(v, best_v) > 0);
        if (better) {
            snprintf(best, sizeof(best), "%s", rid);
            snprintf(best_v, sizeof(best_v), "%s", v);
            best_size = size;
        }
    }
    fclose(f);
    if (!best[0]) return 0;
    if (id) snprintf(id, (size_t)max, "%s", best);
    if (version) snprintf(version, (size_t)vmax, "%s", best_v);
    if (bytes) *bytes = best_size;
    return 1;
}

/* Where the packages of /system/runtime-list.txt are downloaded from ("source <url>" in it) */
int c_runtime_source(char *url, int max) {
    FILE *f = fopen(RUNTIME_LIST, "r");
    char line[300];
    int found = 0;
    if (!f) return 0;
    while (!found && fgets(line, sizeof(line), f))
        if (!strncmp(line, "source ", 7)) {
            char *s = line + 7;
            s[strcspn(s, "\r\n ")] = 0;
            snprintf(url, (size_t)max, "%s", s);
            found = url[0] != 0;
        }
    fclose(f);
    return found;
}

/* "java 8" -> "Java 8", "java>=21" -> "Java 21 or newer", "python" -> "Python" (for messages) */
void c_runtime_need_text(const char *need, char *out, int max) {
    char family[40];
    long major;
    int how;
    if (parse_need(need, family, sizeof(family), &major, &how) < 0) { snprintf(out, (size_t)max, "%s", need); return; }
    if (family[0] >= 'a' && family[0] <= 'z') family[0] -= 32;
    if (how == 2) snprintf(out, (size_t)max, c_tr("%s %ld or newer"), family, major);
    else if (how == 1) snprintf(out, (size_t)max, "%s %ld", family, major);
    else snprintf(out, (size_t)max, "%s", family);
}

/* Find it; when it is missing, the Installer asks the person whether to download it (and installs it).
   Waits until that is over. -> the runtime's id; 1 = it is there now */
int c_runtime_need(const char *need, char *id, int max) {
    CSpawn s;
    const char *argv[3];
    char program[200];
    int pid, status;
    if (c_runtime_find(need, 0, id, max)) return 1;
    if (!c_app_program("/system/core/installer", program, sizeof(program))) return 0;
    memset(&s, 0, sizeof(s));
    argv[0] = "installer";
    argv[1] = "--need";
    argv[2] = need;
    s.path = program;
    s.argv = argv;
    s.argc = 3;
    s.fd_in = s.fd_out = s.fd_err = -1;
    s.memory_mb = 768;                                     /* (the package twice: downloaded, then read) */
    if ((pid = c_spawn_ex(&s)) < 0) return 0;
    waitpid(pid, &status, 0);
    return c_runtime_find(need, 0, id, max);
}
