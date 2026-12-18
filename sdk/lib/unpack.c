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

int c_unpack(const char *path, char *made, int made_max, char *why, int max, int (*step)(void *ctx, uint64_t done, uint64_t all), void *ctx) {
    char tmp_why[160], folder[512], base[256], tmp[700], target[700];
    const char *problem = 0;
    CRead *r;
    CReadList *list;
    CReadEntry *e;
    uint64_t all = 0, done = 0, room = (uint64_t)1 << 40;
    int count, links = 0, ok = 1, single;
    if (!why) { why = tmp_why; max = sizeof(tmp_why); }
    why[0] = 0;
    if (made && made_max > 0) made[0] = 0;
    if (!(r = c_read_open(path, 0))) { snprintf(why, (size_t)max, "There is not enough memory."); return -1; }
    if (!(list = c_read_list(r, why, max))) { c_read_close(r); return -1; }
    count = list->n;
    e = list->e;
    single = list->single[0] != 0;
    if (count > MOST_FILES) problem = "The archive has too many files.";
    /* first everything is checked: names, locks, sizes; only then is anything written */
    for (int i = 0; i < count && !problem; i++) {
        char safe[600];
        if (!safe_name(e[i].name, safe, sizeof(safe))) { snprintf(why, (size_t)max, "The archive has a dangerous name in it (\"%.60s\"): nothing was unpacked.", e[i].name); problem = why; }
        else if (e[i].locked) problem = "The archive is locked with a password; Colibri cannot unpack such archives yet.";
        else if (!e[i].folder && !e[i].link && !e[i].readable) problem = "The archive is packed in a way Colibri does not know yet.";
        else all += e[i].size;
    }
    if (single && !safe_name(list->single, base, sizeof(base))) problem = "The packed file has a dangerous name: nothing was unpacked.";
    if (!problem) {
        CSysInfo si;
        CDiskInfo di;
        if (c_sysinfo(&si) == 0 && si.mem_total) {          /* the files live in memory: some must stay free */
            uint64_t keep = si.mem_total / 8 > ((uint64_t)256 << 20) ? si.mem_total / 8 : ((uint64_t)256 << 20);
            room = si.mem_free > keep ? si.mem_free - keep : 0;
        }
        if (c_disk_info(&di) == 0 && di.found && di.saving && di.free != ~0ull && di.free < room) room = di.free;
        if (all > room) problem = "There is not enough room for what is in the archive.";
    }
    if (problem) {
        if (problem != why) snprintf(why, (size_t)max, "%s", problem);
        c_read_list_free(list); c_read_close(r);
        return -1;
    }
    /* the name: "Photos.zip" -> "Photos"; a single gzip file: its own name */
    if (!single) {
        static const char *const ends[] = {".tar.gz", ".tgz", ".tar", ".zip", ".gz"};
        size_t l;
        snprintf(base, sizeof(base), "%s", c_path_name(path));
        l = strlen(base);
        for (unsigned i = 0; i < sizeof(ends) / sizeof(ends[0]); i++) {
            size_t el = strlen(ends[i]);
            if (l > el && !strcasecmp(base + l - el, ends[i])) { base[l - el] = 0; break; }
        }
    }
    if (!base[0] || strchr(base, '/')) snprintf(base, sizeof(base), "Unpacked");
    /* first into a hidden folder next to it (else in Documents); only when all is there, it gets its name */
    c_path_folder(path, folder, sizeof(folder));
    tmp[0] = 0;
    for (int place = 0; place < 2 && !tmp[0]; place++) {
        sweep(place ? "/documents" : folder);
        snprintf(tmp, sizeof(tmp), "%s/.unpacking %d %s", place ? "/documents" : folder, (int)getpid(), base);
        if (mkdir(tmp, 0755) == 0) { if (place) snprintf(folder, sizeof(folder), "/documents"); }
        else tmp[0] = 0;
    }
    if (!tmp[0]) { snprintf(why, (size_t)max, "Nothing can be written here."); c_read_list_free(list); c_read_close(r); return -1; }
    for (int i = 0; i < count && ok; i++) {
        char safe[600], out[1400], q[32];
        unsigned char *d;
        size_t n;
        FILE *f;
        struct stat st;
        safe_name(e[i].name, safe, sizeof(safe));
        if (e[i].link) { links++; continue; }               /* (links are not made: they could point anywhere) */
        if (single) snprintf(out, sizeof(out), "%s/%s", tmp, base);
        else if (!safe[0]) continue;
        else snprintf(out, sizeof(out), "%s/%s", tmp, safe);
        if (strlen(out) > 600) { snprintf(why, (size_t)max, "A name in the archive is too long."); ok = 0; break; }
        if (c_make_folders(out) < 0) { snprintf(why, (size_t)max, "A folder could not be made (\"%.60s\").", safe); ok = 0; break; }
        if (e[i].folder) {
            if (stat(out, &st) < 0 && mkdir(out, 0755) < 0) { snprintf(why, (size_t)max, "A folder could not be made (\"%.60s\").", safe); ok = 0; }
            continue;
        }
        c_name_free(out, sizeof(out));                      /* (the same name twice in it: the second gets " 2") */
        snprintf(q, sizeof(q), "part %d", i);
        if (!(d = c_read_ask(r, q, &n, why, max))) { ok = 0; break; }
        if (done + n > room) { snprintf(why, (size_t)max, "There is not enough room for what is in the archive."); free(d); ok = 0; break; }
        f = fopen(out, "w");
        if (!f || fwrite(d, 1, n, f) != n) ok = 0;
        if (f && fclose(f) != 0) ok = 0;
        if (!ok) snprintf(why, (size_t)max, "\"%.60s\" could not be written (the stick may be full).", safe);
        free(d);
        done += n;
        if (ok && step && !step(ctx, done, all > done ? all : done)) { snprintf(why, (size_t)max, "Stopped: nothing was unpacked."); ok = 0; }
    }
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
    if (links) snprintf(why, (size_t)max, "%d link%s in the archive %s left out.", links, links == 1 ? "" : "s", links == 1 ? "was" : "were");
    return 0;
}
