/* Colibri SDK -- unpacking an archive (ZIP, TAR, .tar.gz, .gz), like the Mac's Archive Utility.

   The file reader reads the archive ("list", then "part N" for each file: whole and with the right
   checksum); this side writes. It believes the reader nothing: every name is made safe here, and what
   really comes out is counted against the room, not only what the archive claims. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include "colibri.h"

#define MOST_FILES 100000

/* A name out of an archive as a safe path inside the new folder: "a/b.txt". 0 = dangerous (.. or from the
   top of the disk): then nothing at all is unpacked. Letters a FAT stick cannot keep become _ */
static int safe_name(const char *in, char *out, int max) {
    int k = 0, depth = 0;
    if (in[0] == '/' || in[0] == '\\' || (in[0] && in[1] == ':')) return 0;
    while (*in) {
        char part[256];
        int p = 0;
        while (*in == '/' || *in == '\\') in++;
        while (*in && *in != '/' && *in != '\\') { if (p < 200) part[p++] = *in; in++; }
        part[p] = 0;
        if (!strcmp(part, "..")) return 0;
        if (!strcmp(part, ".")) continue;
        while (p && (part[p - 1] == ' ' || part[p - 1] == '.')) part[--p] = 0;     /* (FAT, Windows: no dot or space at the end) */
        if (!p) continue;
        for (int i = 0; i < p; i++) if ((unsigned char)part[i] < 32 || strchr("<>:\"|?*", part[i])) part[i] = '_';
        if (++depth > 64 || k + p + 2 > max) return 0;
        k += snprintf(out + k, (size_t)(max - k), "%s%s", k ? "/" : "", part);
    }
    out[k] = 0;
    return 1;
}

/* hidden folders of an unpacking that was ended halfway (power gone, the program ended): ".unpacking <pid> ..." of
   programs that run no more are taken away */
static void sweep(const char *folder) {
    static CProcess list[64];
    int n = c_processes(list, 64);                          /* (64 at most: then some may be missing -- nothing is taken away) */
    DIR *d = opendir(folder);
    struct dirent *de;
    while (d && (de = readdir(d))) {
        int pid, alive = 0;
        char p[700];
        if (strncmp(de->d_name, ".unpacking ", 11) || sscanf(de->d_name + 11, "%d", &pid) != 1 || pid == (int)getpid()) continue;
        for (int i = 0; i < n; i++) alive |= list[i].pid == pid;
        if (alive || n <= 0 || n >= 64) continue;
        snprintf(p, sizeof(p), "%s/%s", folder, de->d_name);
        c_remove_all(p);
    }
    if (d) closedir(d);
}

/* first everything is checked: names, locks, sizes (all: what the files say they are). -> the problem, 0 = none.
   A single gzip file: base gets its name */
static const char *check_list(const CReadList *list, int single, char *base, int base_max, uint64_t *all, char *why, int max) {
    const CReadEntry *e = list->e;
    const char *problem = 0;
    if (list->n > MOST_FILES) problem = "The archive has too many files.";
    for (int i = 0; i < list->n && !problem; i++) {
        char safe[600];
        if (!safe_name(e[i].name, safe, sizeof(safe))) { snprintf(why, (size_t)max, "The archive has a dangerous name in it (\"%.60s\"): nothing was unpacked.", e[i].name); problem = why; }
        else if (e[i].locked) problem = "The archive is locked with a password; Colibri cannot unpack such archives yet.";
        else if (!e[i].folder && !e[i].link && !e[i].readable) problem = "The archive is packed in a way Colibri does not know yet.";
        else *all += e[i].size;
    }
    if (single && !safe_name(list->single, base, base_max)) problem = "The packed file has a dangerous name: nothing was unpacked.";
    return problem;
}

/* how much may be written: the files live in memory (some must stay free), and on the stick, if they are saved there */
static uint64_t room_left(void) {
    uint64_t room = (uint64_t)1 << 40;
    CSysInfo si;
    CDiskInfo di;
    if (c_sysinfo(&si) == 0 && si.mem_total) {
        uint64_t keep = si.mem_total / 8 > ((uint64_t)256 << 20) ? si.mem_total / 8 : ((uint64_t)256 << 20);
        room = si.mem_free > keep ? si.mem_free - keep : 0;
    }
    if (c_disk_info(&di) == 0 && di.found && di.saving && di.free != ~0ull && di.free < room) room = di.free;
    return room;
}

/* the name: "Photos.zip" -> "Photos"; a single gzip file: its own name (base has it already) */
static void unpacked_name(const char *path, int single, char *base, int base_max) {
    if (!single) {
        static const char *const ends[] = {".tar.gz", ".tgz", ".tar", ".zip", ".gz"};
        size_t l;
        snprintf(base, (size_t)base_max, "%s", c_path_name(path));
        l = strlen(base);
        for (unsigned i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
            size_t el = strlen(ends[i]);
            if (l > el && !strcasecmp(base + l - el, ends[i])) { base[l - el] = 0; break; }
        }
    }
    if (!base[0] || strchr(base, '/')) snprintf(base, (size_t)base_max, "Unpacked");
}

/* first into a hidden folder next to it (else in Documents; then folder becomes "/documents"). -1 = nowhere */
static int hidden_folder(const char *path, const char *base, char *folder, int folder_max, char *tmp, int tmp_max) {
    c_path_folder(path, folder, folder_max);
    tmp[0] = 0;
    for (int place = 0; place < 2 && !tmp[0]; place++) {
        sweep(place ? "/documents" : folder);
        snprintf(tmp, (size_t)tmp_max, "%s/.unpacking %d %s", place ? "/documents" : folder, (int)getpid(), base);
        if (mkdir(tmp, 0755) == 0) { if (place) snprintf(folder, (size_t)folder_max, "/documents"); }
        else tmp[0] = 0;
    }
    return tmp[0] ? 0 : -1;
}

/* the writing of all files: where to, how much room, what to tell */
typedef struct {
    CRead *r;
    const CReadEntry *e;
    int single, links;
    const char *tmp, *base;
    uint64_t all, done, room;
    char *why;
    int max;
    int (*step)(void *ctx, uint64_t done, uint64_t all);
    void *ctx;
} Job;

/* file (or folder) i of the archive into the hidden folder. 0 = failed (why says it) */
static int write_part(Job *j, int i) {
    const CReadEntry *e = &j->e[i];
    char safe[600], out[1400], q[32];
    unsigned char *d;
    size_t n;
    FILE *f;
    struct stat st;
    int ok = 1;
    safe_name(e->name, safe, sizeof(safe));
    if (e->link) { j->links++; return 1; }               /* (links are not made: they could point anywhere) */
    if (j->single) snprintf(out, sizeof(out), "%s/%s", j->tmp, j->base);
    else if (!safe[0]) return 1;
    else snprintf(out, sizeof(out), "%s/%s", j->tmp, safe);
    if (strlen(out) > 600) { snprintf(j->why, (size_t)j->max, "A name in the archive is too long."); return 0; }
    if (c_make_folders(out) < 0) { snprintf(j->why, (size_t)j->max, "A folder could not be made (\"%.60s\").", safe); return 0; }
    if (e->folder) {
        if (stat(out, &st) < 0 && mkdir(out, 0755) < 0) { snprintf(j->why, (size_t)j->max, "A folder could not be made (\"%.60s\").", safe); return 0; }
        return 1;
    }
    c_name_free(out, sizeof(out));                      /* (the same name twice in it: the second gets " 2") */
    snprintf(q, sizeof(q), "part %d", i);
    if (!(d = c_read_ask(j->r, q, &n, j->why, j->max))) return 0;
    if (j->done + n > j->room) { snprintf(j->why, (size_t)j->max, "There is not enough room for what is in the archive."); free(d); return 0; }
    f = fopen(out, "w");
    if (!f || fwrite(d, 1, n, f) != n) ok = 0;
    if (f && fclose(f) != 0) ok = 0;
    if (!ok) snprintf(j->why, (size_t)j->max, "\"%.60s\" could not be written (the stick may be full).", safe);
    free(d);
    j->done += n;
    if (ok && j->step && !j->step(j->ctx, j->done, j->all > j->done ? j->all : j->done)) { snprintf(j->why, (size_t)j->max, "Stopped: nothing was unpacked."); ok = 0; }
    return ok;
}

int c_unpack(const char *path, char *made, int made_max, char *why, int max, int (*step)(void *ctx, uint64_t done, uint64_t all), void *ctx) {
    char tmp_why[160], folder[512], base[256], tmp[700], target[700];
    const char *problem;
    CRead *r;
    CReadList *list;
    Job j;
    uint64_t all = 0, room = (uint64_t)1 << 40;
    int count, ok = 1, single;
    if (!why) { why = tmp_why; max = sizeof(tmp_why); }
    why[0] = 0;
    if (made && made_max > 0) made[0] = 0;
    if (!(r = c_read_open(path, 0))) { snprintf(why, (size_t)max, "There is not enough memory."); return -1; }
    if (!(list = c_read_list(r, why, max))) { c_read_close(r); return -1; }
    count = list->n;
    single = list->single[0] != 0;
    problem = check_list(list, single, base, sizeof(base), &all, why, max);
    if (!problem) {
        room = room_left();
        if (all > room) problem = "There is not enough room for what is in the archive.";
    }
    if (problem) {
        if (problem != why) snprintf(why, (size_t)max, "%s", problem);
        c_read_list_free(list); c_read_close(r);
        return -1;
    }
    unpacked_name(path, single, base, sizeof(base));
    if (hidden_folder(path, base, folder, sizeof(folder), tmp, sizeof(tmp)) < 0) { snprintf(why, (size_t)max, "Nothing can be written here."); c_read_list_free(list); c_read_close(r); return -1; }
    j = (Job){r, list->e, single, 0, tmp, base, all, 0, room, why, max, step, ctx};
    for (int i = 0; i < count && ok; i++) ok = write_part(&j, i);
    c_read_list_free(list);
    c_read_close(r);
    if (ok) {
        char from[800];
        snprintf(from, sizeof(from), "%s/%s", tmp, base);
        snprintf(target, sizeof(target), "%s/%s", folder, base);
        c_name_free(target, sizeof(target));
        if (rename(single ? from : tmp, target) < 0) { snprintf(why, (size_t)max, "The unpacked files could not be put in place."); ok = 0; }
    }
    c_remove_all(tmp);                                      /* (on success: only the empty hidden folder of a gzip file) */
    if (!ok) return -1;
    if (made && made_max > 0) snprintf(made, (size_t)made_max, "%s", target);
    if (j.links) snprintf(why, (size_t)max, "%d link%s in the archive %s left out.", j.links, j.links == 1 ? "" : "s", j.links == 1 ? "was" : "were");
    return 0;
}
