/* Onyx -- many downloads at once (the SDK's c_fetch), each checked against the checksum the
   server named before it is saved. A file that is already there with the right size is kept. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "onyx.h"

#define AT_ONCE 6                           /* downloads running at the same time */
#define TRIES 3

static Job *jobs;
static int job_n, job_cap, next_job, finished;
static long long bytes_total, bytes_done;
static char error[300];
static struct { CFetch *f; int job, tries; } run[AT_ONCE];
void (*while_waiting)(void);

void dl_clear(void) {
    for (int i = 0; i < AT_ONCE; i++) if (run[i].f) { c_fetch_free(run[i].f); run[i].f = 0; }
    free(jobs);
    jobs = 0;
    job_n = job_cap = next_job = finished = 0;
    bytes_total = bytes_done = 0;
    error[0] = 0;
}

static int already_there(const char *path, long long size, const char *hash) {
    struct stat st;
    if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) return 0;
    if (size > 0) return st.st_size == size;            /* (checking every checksum at each start would take minutes) */
    if (hash && hash[0]) {
        size_t n;
        char *d = c_file_load(path, 256 << 20, &n, 0);
        int ok = d && c_hash_matches(d, n, hash);
        free(d);
        return ok;
    }
    return 1;
}

void dl_add(const char *url, const char *path, const char *hash, long long size) {
    Job *j;
    for (int i = 0; i < job_n; i++) if (!strcmp(jobs[i].path, path)) return;     /* asked for twice */
    if (already_there(path, size, hash)) return;
    if (job_n == job_cap) {
        int cap = job_cap ? job_cap * 2 : 256;
        Job *n = realloc(jobs, cap * sizeof(Job));
        if (!n) { snprintf(error, sizeof(error), "%s", c_tr("Out of memory")); return; }
        jobs = n;
        job_cap = cap;
    }
    j = &jobs[job_n++];
    snprintf(j->url, sizeof(j->url), "%s", url);
    snprintf(j->path, sizeof(j->path), "%s", path);
    snprintf(j->hash, sizeof(j->hash), "%s", hash ? hash : "");
    j->size = size;
    bytes_total += size;
}

static int save(const Job *j, const char *data, size_t n) {
    char dir[300];
    c_path_folder(j->path, dir, sizeof(dir));
    store_make_dirs(dir);
    return c_save_file(j->path, data, n);
}

/* one download came back: check it, keep it, or try again */
static void landed(int k) {
    Job *j = &jobs[run[k].job];
    CFetch *f = run[k].f;
    size_t n = 0;
    char *body = c_fetch_ok(f) && c_fetch_status(f) == 200 ? c_fetch_body(f, &n) : 0;
    if (body && j->hash[0] && !c_hash_matches(body, n, j->hash)) body = 0;      /* broken or swapped on the way */
    if (body && save(j, body, n) == 0) {
        bytes_done += j->size ? j->size : (long long)n;
        finished++;
    } else if (++run[k].tries < TRIES) {
        c_fetch_free(f);
        run[k].f = c_fetch_start(j->url);                  /* once more */
        return;
    } else {
        if (!error[0]) {
            const char *nm = c_path_name(j->path);
            if (!c_fetch_ok(f)) snprintf(error, sizeof(error), c_tr("%s could not be loaded: %s"), nm, c_fetch_error(f));
            else if (c_fetch_status(f) != 200) snprintf(error, sizeof(error), c_tr("%s could not be loaded (the server said %d)"), nm, c_fetch_status(f));
            else snprintf(error, sizeof(error), c_tr("%s came broken (its checksum is wrong)"), nm);
        }
        finished++;
    }
    c_fetch_free(f);
    run[k].f = 0;
}

int dl_pump(void) {
    for (int k = 0; k < AT_ONCE; k++) {
        if (!run[k].f && next_job < job_n && !error[0]) {
            run[k].job = next_job++;
            run[k].tries = 0;
            run[k].f = c_fetch_start(jobs[run[k].job].url);
            if (!run[k].f) { snprintf(error, sizeof(error), "%s", c_tr("Out of memory")); finished++; continue; }
        }
        if (run[k].f && c_fetch_pump(run[k].f)) landed(k);
    }
    if (error[0]) {                                         /* stop the rest: one broken file is enough to say */
        int any = 0;
        for (int k = 0; k < AT_ONCE; k++) if (run[k].f) any = 1;
        return !any;
    }
    return finished >= job_n;
}

int dl_busy(void) {
    for (int k = 0; k < AT_ONCE; k++) if (run[k].f) return 1;
    return !error[0] && finished < job_n;
}
int dl_total(void) { return job_n; }
int dl_done(void) { return finished; }
long long dl_bytes_total(void) { return bytes_total; }
long long dl_bytes_done(void) { return bytes_done; }
const char *dl_error(void) { return error; }

/* --- One small file now (lists, answers of services): the window keeps being drawn ----------- */
static char *wait_for(CFetch *f, int *status, size_t *n, char *err, int errmax) {
    char *body = 0;
    if (!f) { snprintf(err, errmax, "%s", c_tr("Out of memory")); return 0; }
    while (!c_fetch_pump(f)) { if (while_waiting) while_waiting(); else usleep(2000); }   /* (the Terminal command: no window) */
    if (status) *status = c_fetch_status(f);
    if (!c_fetch_ok(f)) snprintf(err, errmax, "%s", c_fetch_error(f));
    else body = c_fetch_take_body(f, n);
    c_fetch_free(f);
    return body;
}

char *fetch_now(const char *url, size_t *n, char *err, int errmax) {
    int status = 0;
    char *body = wait_for(c_fetch_start(url), &status, n, err, errmax);
    if (body && status != 200) {
        snprintf(err, errmax, c_tr("The server said %d"), status);
        free(body);
        return 0;
    }
    return body;
}

char *post_now(const char *url, const char *body, const char *type, const char *headers, int *status, size_t *n, char *err, int errmax) {
    return wait_for(c_fetch_request("POST", url, headers, body, body ? strlen(body) : 0, type), status, n, err, errmax);
}
