/* Colibri SDK -- asking the file reader: "open this file, give me its text / a picture of it / page 3 ...".

   Reading files from strangers (pictures, PDF, models, Office files, archives ...) is done in one place: the
   system's file reader, /system/bin/open (reader/). Programs only ask it. It runs confined, so a broken or
   wicked file can at worst end the reader: the program then hears "could not be read", and the next question
   starts a new one. The same questions are a command (open --info FILE ...). read.h has the conversation. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include "colibri.h"
#include "read.h"

#define READER "/system/bin/open"
#define FIRST_ROOM ((size_t)1 << 20)

struct CRead {
    char path[512];                     /* "" = no file of its own: questions about bytes that come with them */
    int how;                            /* C_READ_... */
    int pid, to, from, mem;             /* the reader (0 = not running), its pipes and the shared memory */
    unsigned char *map;
    size_t room;                        /* so much of the shared memory is mapped */
    int wait_ms;
};

void *(*read_here)(const char *path, int how, const char *question, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max);

static void say(char *why, int max, const char *t) { if (why && max > 0) snprintf(why, (size_t)max, "%s", t); }

static void stop(CRead *r) {
    if (r->pid > 0) { c_kill(r->pid); waitpid(r->pid, 0, 0); }
    r->pid = 0;
    if (r->to >= 0) close(r->to);
    if (r->from >= 0) close(r->from);
    if (r->mem >= 0) close(r->mem);
    r->to = r->from = r->mem = -1;
    if (r->map) c_shared_unmap(r->map, r->room);
    r->map = 0;
    r->room = 0;
}

static int start(CRead *r) {
    char folder[512];
    const char *argv[3] = {READER, "--serve", r->path[0] ? r->path : "-"};
    int to[2], from[2];
    CSpawn s;
    if ((r->mem = c_shared_make(FIRST_ROOM)) < 0) return -1;
    if (!(r->map = c_shared_map(r->mem, FIRST_ROOM))) { stop(r); return -1; }
    r->room = FIRST_ROOM;
    if (pipe(to) < 0) { stop(r); return -1; }
    if (pipe(from) < 0) { close(to[0]); close(to[1]); stop(r); return -1; }
    memset(&s, 0, sizeof(s));
    s.path = READER;
    s.argv = argv;
    s.argc = 3;
    s.fd_in = to[0];
    s.fd_out = from[1];
    s.fd_err = r->mem;                                      /* (its third file: the shared memory) */
    s.flags = C_SPAWN_CONFINED | (r->how & C_READ_FOLDERS ? C_SPAWN_FOLDERS : 0);
    if (r->path[0]) { c_path_folder(r->path, folder, sizeof(folder)); s.cwd = folder; }
    s.memory_mb = 1024;
    r->pid = c_spawn_ex(&s);
    close(to[0]);
    close(from[1]);
    r->to = to[1];
    r->from = from[0];
    if (r->pid <= 0) { r->pid = 0; stop(r); return -1; }
    c_keep_on_broken_pipe();                                /* (it may end at any time) */
    fcntl(r->from, F_SETFL, O_NONBLOCK);
    return 0;
}

CRead *c_read_open(const char *path, int how) {
    CRead *r = calloc(1, sizeof(CRead));
    if (!r) return 0;
    if (path && strlen(path) >= sizeof(r->path)) { free(r); return 0; }
    snprintf(r->path, sizeof(r->path), "%s", path ? path : "");
    r->how = how;
    r->to = r->from = r->mem = -1;
    r->wait_ms = 60000;
    return r;
}

void c_read_close(CRead *r) {
    if (!r) return;
    stop(r);
    free(r);
}

void c_read_wait(CRead *r, int ms) { if (r && ms > 0) r->wait_ms = ms; }

static int room_for(CRead *r, uint64_t n) {             /* the shared memory holds at least n bytes, mapped */
    size_t room = r->room;
    unsigned char *map;
    if (n <= r->room) return 0;
    while (room < n) room *= 2;
    if (ftruncate(r->mem, (off_t)room) < 0 || !(map = c_shared_map(r->mem, room))) return -1;
    c_shared_unmap(r->map, r->room);
    r->map = map;
    r->room = room;
    return 0;
}

static int write_all(int fd, const void *p, size_t n) {
    while (n) {
        long k = write(fd, p, n);
        if (k <= 0) return -1;
        p = (const char *)p + k;
        n -= (size_t)k;
    }
    return 0;
}

/* the answer's head; -1 = the reader is gone, -2 = it takes too long */
static int read_head(CRead *r, ReadAnswer *a) {
    size_t got = 0;
    uint64_t until = c_millis() + (uint64_t)r->wait_ms;
    unsigned nap = 0;
    while (got < sizeof(*a)) {
        long k = read(r->from, (char *)a + got, sizeof(*a) - got);
        if (k > 0) { got += (size_t)k; continue; }
        if (k == 0 || errno != EAGAIN) return -1;
        if (c_millis() > until) return -2;
        usleep(nap);
        if (nap < 4000) nap += 250;
    }
    return 0;
}

/* has it ended? Then its pipes and memory go too. 1 = it ended by itself, for nobody asked it for a while
   (read.h: READ_IDLE_EXIT) */
static int ended_idle(CRead *r) {
    int st;
    if (r->pid <= 0 || waitpid(r->pid, &st, WNOHANG) != r->pid) return 0;
    r->pid = 0;                                             /* (gone: nothing to end) */
    stop(r);
    return WIFEXITED(st) && WEXITSTATUS(st) == READ_IDLE_EXIT;
}

/* one question: -1 = the reader is gone, -2 = it takes too long, -3 = no memory; 0 = the answer's head is in a */
static int ask_once(CRead *r, const char *question, const void *data, size_t n, const char *name, ReadAnswer *a) {
    ReadAsk q;
    size_t qn = strlen(question), nn = name ? strlen(name) : 0;
    if (n && room_for(r, n) < 0) return -3;
    if (n) memcpy(r->map, data, n);
    memset(&q, 0, sizeof(q));
    q.magic = READ_MAGIC;
    q.name_n = (uint32_t)nn;
    q.question_n = (uint32_t)qn;
    q.data_n = n;
    q.room = r->room;
    if (write_all(r->to, &q, sizeof(q)) < 0 || write_all(r->to, name ? name : "", nn) < 0 || write_all(r->to, question, qn) < 0) return -1;
    return read_head(r, a);
}

void *c_read_ask_data(CRead *r, const char *question, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max) {
    ReadAnswer a;
    unsigned char *out;
    int got;
    size_t qn = strlen(question), nn = name ? strlen(name) : 0;
    if (out_n) *out_n = 0;
    if (!r) { say(why, max, "There is not enough memory."); return 0; }
    if (qn > READ_TEXT_MOST || nn > READ_TEXT_MOST) { say(why, max, "The question is too long."); return 0; }
    if (n > READ_MOST) { say(why, max, "This is too big to be read."); return 0; }
    if (read_here) return read_here(r->path, r->how, question, data, n, name, out_n, why, max);
    for (int again = 1;; again = 0) {                       /* (a reader that ended for nobody asked it: a new one, once) */
        ended_idle(r);
        if (!r->pid && start(r) < 0) { say(why, max, "The file reader (/system/bin/open) cannot be started."); return 0; }
        if ((got = ask_once(r, question, data, n, name, &a)) != -1 || !again || !ended_idle(r)) break;
    }
    if (got == -3) { say(why, max, "There is not enough memory to read this."); return 0; }
    if (got == -2) {
        stop(r);
        say(why, max, "Reading this file takes too long: it was stopped.");
        return 0;
    }
    if (got < 0 || a.magic != READ_MAGIC || a.size > READ_MOST || a.room > READ_MOST || a.size > a.room) goto gone;
    if (a.room > r->room) {                                 /* it made the memory bigger (it says): it is made that big here too,
                                                               so that a reader that lies cannot make the copy below fault */
        unsigned char *map = ftruncate(r->mem, (off_t)a.room) == 0 || errno == EINVAL ? c_shared_map(r->mem, (size_t)a.room) : 0;
        if (!map) { stop(r); say(why, max, "There is not enough memory to read this."); return 0; }
        c_shared_unmap(r->map, r->room);
        r->map = map;
        r->room = (size_t)a.room;
    }
    if (!(out = malloc((size_t)a.size + 1))) { say(why, max, "There is not enough memory to read this."); return 0; }
    memcpy(out, r->map, (size_t)a.size);
    out[a.size] = 0;
    if (a.status) {
        say(why, max, a.size ? (char *)out : "This file cannot be read.");
        free(out);
        return 0;
    }
    if (out_n) *out_n = (size_t)a.size;
    return out;
gone:
    stop(r);
    say(why, max, "This file could not be read: the file reader stopped (the file may be damaged).");
    return 0;
}

void *c_read_ask(CRead *r, const char *question, size_t *n, char *why, int max) {
    return c_read_ask_data(r, question, 0, 0, 0, n, why, max);
}

void *read_common(const char *question, const void *data, size_t n, const char *name, size_t *out_n, char *why, int max) {
    static CRead *common;
    if (!common && !(common = c_read_open(0, 0))) { say(why, max, "There is not enough memory."); return 0; }
    return c_read_ask_data(common, question, data, n, name, out_n, why, max);
}

/* --- The answers, taken apart (and checked: the reader read a stranger's file) --------------------------- */
static uint32_t *picture_of(unsigned char *a, size_t n, int *w, int *h, int *alpha, char *why, int max) {
    ReadPicture p;
    uint32_t *px;
    if (!a) return 0;
    if (n < sizeof(p)) goto bad;
    memcpy(&p, a, sizeof(p));
    if (p.magic != READ_PICTURE_MAGIC || !p.w || !p.h || p.w > 32768 || p.h > 32768 || (uint64_t)p.w * p.h * 4 != n - sizeof(p)) goto bad;
    memmove(a, a + sizeof(p), n - sizeof(p));               /* (the pixels to the front: no second copy) */
    px = (uint32_t *)a;
    *w = (int)p.w;
    *h = (int)p.h;
    if (alpha) *alpha = p.alpha != 0;
    return px;
bad:
    free(a);
    say(why, max, "The file reader sent a picture that does not fit together.");
    return 0;
}

uint32_t *c_read_pixels(CRead *r, const char *question, int *w, int *h, char *why, int max) {
    size_t n;
    return picture_of(c_read_ask(r, question, &n, why, max), n, w, h, 0, why, max);
}

uint32_t *c_read_picture(CRead *r, int w, int h, int *pw, int *ph, int *alpha, char *why, int max) {
    char q[64];
    size_t n;
    snprintf(q, sizeof(q), "picture %d %d", w > 0 ? w : 0, h > 0 ? h : 0);
    return picture_of(c_read_ask(r, q, &n, why, max), n, pw, ph, alpha, why, max);
}

uint32_t *c_read_page(CRead *r, int page, float scale, int x, int y, int w, int h, char *why, int max) {
    char q[96];
    size_t n;
    int pw, ph;
    uint32_t *px;
    snprintf(q, sizeof(q), "page %d %.5f %d %d %d %d", page, (double)scale, x, y, w, h);
    px = picture_of(c_read_ask(r, q, &n, why, max), n, &pw, &ph, 0, why, max);
    if (px && w > 0 && (pw != w || ph != h)) { free(px); px = 0; if (why && max > 0) snprintf(why, (size_t)max, "The file reader sent a page of another size."); }
    return px;
}

char *c_read_text(CRead *r, size_t *n, char *why, int max) { return c_read_ask(r, "text", n, why, max); }

static int fine(float v) { return v == v && v > -1e7f && v < 1e7f; }

CPdfChar *c_read_page_text(CRead *r, int page, int *count) {
    char q[32];
    size_t n;
    CPdfChar *c;
    int k = 0;
    *count = 0;
    snprintf(q, sizeof(q), "pagetext %d", page);
    if (!(c = c_read_ask(r, q, &n, 0, 0))) return 0;
    if (n % sizeof(CPdfChar)) { free(c); return 0; }
    for (size_t i = 0; i < n / sizeof(CPdfChar); i++)       /* (only letters that are letters, at places that are places) */
        if (c[i].code > 0 && c[i].code <= 0x10FFFF && fine(c[i].x0) && fine(c[i].y0) && fine(c[i].x1) && fine(c[i].y1)) c[k++] = c[i];
    *count = k;
    return c;
}

int c_read_page_links(CRead *r, int page, CPdfLink *out, int max) {
    char q[32];
    size_t n;
    CPdfLink *l;
    int k = 0;
    snprintf(q, sizeof(q), "links %d", page);
    if (!(l = c_read_ask(r, q, &n, 0, 0))) return 0;
    for (size_t i = 0; i < n / sizeof(CPdfLink) && k < max; i++)
        if (fine(l[i].x0) && fine(l[i].y0) && fine(l[i].x1) && fine(l[i].y1) && l[i].page > 0) out[k++] = l[i];
    free(l);
    return k;
}

CModel *c_read_model(CRead *r, char *why, int max) {
    size_t n;
    unsigned char *a = c_read_ask(r, "model", &n, why, max);
    CModel *m = a ? c_model_unpack(a, n, why, max) : 0;
    free(a);
    return m;
}

CMarkdown *c_read_markdown(CRead *r, int width, float zoom, char *why, int max) {
    char q[64];
    size_t n;
    unsigned char *a;
    CMarkdown *m;
    snprintf(q, sizeof(q), "markdown %d %.4f", width, (double)zoom);
    if (!(a = c_read_ask(r, q, &n, why, max))) return 0;
    if (!(m = c_markdown_unpack(a, n, zoom))) say(why, max, "The file reader sent Markdown that does not fit together.");
    free(a);
    return m;
}

/* a line of an answer, its fields (tabs between) taken apart in place; \t \n \r \\ undone (reader/open.c field_put).
   Fields that are not there: "". -> how many there are */
int c_read_fields(char *line, char **f, int most) {
    int n = 0;
    char *w = line;
    if (most <= 0) return 0;
    f[n++] = w;
    for (char *s = line; *s && *s != '\n'; s++) {
        if (*s == '\t') { *w++ = 0; if (n < most) f[n] = w; n++; }
        else if (*s == '\\' && s[1] && s[1] != '\n') { s++; *w++ = *s == 't' ? '\t' : *s == 'n' ? '\n' : *s == 'r' ? '\r' : *s; }
        else *w++ = *s;
    }
    *w = 0;
    for (int k = n; k < most; k++) f[k] = w;            /* (missing ones: "") */
    return n;
}

/* "list" of an archive: "kind TAB files TAB the name of a single gzip file", then "size TAB how TAB name" each */
CReadList *c_read_list(CRead *r, char *why, int max) {
    size_t n;
    char *t = c_read_ask(r, "list", &n, why, max), *line, *next, *f[3];
    CReadList *l;
    long count;
    if (!t) return 0;
    if (!(l = calloc(1, sizeof(CReadList)))) { free(t); say(why, max, "There is not enough memory."); return 0; }
    l->text = t;
    if ((next = strchr(t, '\n'))) *next++ = 0;
    c_read_fields(t, f, 3);
    snprintf(l->kind, sizeof(l->kind), "%s", f[0]);
    snprintf(l->single, sizeof(l->single), "%s", f[2]);
    count = atol(f[1]);
    if (count < 0 || count > 1000000 || (size_t)count > n || !(l->e = calloc((size_t)count + 1, sizeof(CReadEntry)))) goto bad;
    for (line = next; line && *line && l->n < count; line = next) {
        if ((next = strchr(line, '\n'))) *next++ = 0;
        if (c_read_fields(line, f, 3) != 3) goto bad;
        l->e[l->n].size = strtoull(f[0], 0, 10);
        l->e[l->n].folder = strchr(f[1], 'd') != 0;
        l->e[l->n].link = strchr(f[1], 'l') != 0;
        l->e[l->n].locked = strchr(f[1], 'p') != 0;
        l->e[l->n].readable = strchr(f[1], 'r') != 0;
        l->e[l->n++].name = f[2];
    }
    if (l->n != count) goto bad;
    return l;
bad:
    c_read_list_free(l);
    say(why, max, "The file reader sent a list that does not fit together.");
    return 0;
}
void c_read_list_free(CReadList *l) { if (l) { free(l->e); free(l->text); free(l); } }

int c_read_fact(const char *facts, const char *key, char *out, int max) {
    size_t kl = strlen(key);
    for (const char *l = facts; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : 0)
        if (!strncmp(l, key, kl) && l[kl] == '\t') {
            int n = (int)strcspn(l + kl + 1, "\n");
            if (max > 0) snprintf(out, (size_t)max, "%.*s", n, l + kl + 1);
            return 1;
        }
    if (max > 0) out[0] = 0;
    return 0;
}

/* --- What every program had before: pictures from bytes and from files ----------------------------------- */
uint32_t *c_image_decode(const unsigned char *data, size_t len, int *w, int *h, int *has_alpha) {
    size_t n;
    return picture_of(read_common("picture 0 0", data, len, "", &n, 0, 0), n, w, h, has_alpha, 0, 0);
}

uint32_t *c_image_load(const char *path, int *w, int *h) {
    size_t n;
    unsigned char *d = c_file_load(path, 64u << 20, &n, 0);
    uint32_t *px = 0;
    if (d) { px = picture_of(read_common("picture 0 0", d, n, c_path_name(path), &n, 0, 0), n, w, h, 0, 0, 0); free(d); }
    return px;
}
