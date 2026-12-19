/* sftp-server -- files over SSH, the way today's computers copy (SFTP, version 3).

   The SSH service (bin/sshd.c) starts it when the other side asks for the "sftp" subsystem: Finder-like
   programs (FileZilla, Cyberduck, WinSCP), "sftp NAME@pc" and the scp of macOS and Linux (which uses SFTP
   today). It speaks over its input and output; every file call is an ordinary one, with the rights of the
   person who signed in: what they may not do at the PC (write into /system without sudo, read another
   person's files), they may not do here either. Its folder at the start: /documents.

   What it can: open, read, write, close; list folders; stat; make and remove folders; delete; rename;
   where-is (realpath). Not: links (FAT has none), owners and rights (Colibri has its own). */
#include <errno.h>
#include <time.h>
#include "common.h"

enum { INIT = 1, VERSION = 2, OPEN = 3, CLOSE = 4, READ = 5, WRITE = 6, LSTAT = 7, FSTAT = 8, SETSTAT = 9, FSETSTAT = 10,
       OPENDIR = 11, READDIR = 12, REMOVE = 13, MKDIR = 14, RMDIR = 15, REALPATH = 16, STAT = 17, RENAME = 18,
       READLINK = 19, SYMLINK = 20, EXTENDED = 200,
       STATUS = 101, HANDLE = 102, DATA = 103, NAME = 104, ATTRS = 105, EXTENDED_REPLY = 201 };
enum { FX_OK, FX_EOF, FX_NO_SUCH_FILE, FX_PERMISSION_DENIED, FX_FAILURE, FX_BAD_MESSAGE, FX_OP_UNSUPPORTED = 8 };
enum { A_SIZE = 1, A_UIDGID = 2, A_PERMISSIONS = 4, A_ACMODTIME = 8, A_EXTENDED = 0x80000000u };
enum { P_READ = 1, P_WRITE = 2, P_APPEND = 4, P_CREAT = 8, P_TRUNC = 0x10, P_EXCL = 0x20 };

#define MAX_PACKET (256 * 1024 + 1024)
#define MAX_READ   (64 * 1024)
#define HANDLES    32

typedef struct { int used, fd; DIR *dir; char path[512]; } Handle;
static Handle handles[HANDLES];

static uint8_t in[MAX_PACKET], outb[MAX_PACKET];
static int in_n, in_at, out_n, bad;

/* --- reading a packet ----------------------------------------------------------------------------------- */
static uint32_t g32(void) {
    if (in_at + 4 > in_n) { bad = 1; return 0; }
    uint32_t v = (uint32_t)in[in_at] << 24 | (uint32_t)in[in_at + 1] << 16 | (uint32_t)in[in_at + 2] << 8 | in[in_at + 3];
    in_at += 4;
    return v;
}
static uint64_t g64(void) { uint64_t h = g32(); return h << 32 | g32(); }
static const uint8_t *gstr(uint32_t *len) {
    uint32_t l = g32();
    if (bad || l > (uint32_t)(in_n - in_at)) { bad = 1; *len = 0; return (const uint8_t *)""; }
    in_at += (int)l;
    *len = l;
    return in + in_at - l;
}
static void gtext(char *out, int max) {                 /* a string as text (a path) */
    uint32_t l;
    const uint8_t *p = gstr(&l);
    if (l >= (uint32_t)max) { bad = 1; l = 0; }
    memcpy(out, p, l);
    out[l] = 0;
}
static void gattrs(uint32_t *flags, uint64_t *size) {   /* what may be set: only the size is used */
    *flags = g32();
    *size = 0;
    if (*flags & A_SIZE) *size = g64();
    if (*flags & A_UIDGID) { g32(); g32(); }
    if (*flags & A_PERMISSIONS) g32();
    if (*flags & A_ACMODTIME) { g32(); g32(); }
    if (*flags & A_EXTENDED) for (uint32_t n = g32(), i = 0; i < n && !bad; i++) { uint32_t l; gstr(&l); gstr(&l); }
}

/* --- writing the answer ------------------------------------------------------------------------------- */
static void p8(int v) { if (out_n < MAX_PACKET) outb[out_n++] = (uint8_t)v; }
static void p32(uint32_t v) { p8(v >> 24); p8(v >> 16); p8(v >> 8); p8(v); }
static void p64(uint64_t v) { p32((uint32_t)(v >> 32)); p32((uint32_t)v); }
static void pbytes(const void *p, uint32_t n) {
    p32(n);
    if (out_n + (int)n > MAX_PACKET) n = (uint32_t)(MAX_PACKET - out_n);
    memcpy(outb + out_n, p, n);
    out_n += (int)n;
}
static void ptext(const char *t) { pbytes(t, (uint32_t)strlen(t)); }
static void start(int type, uint32_t id) { out_n = 4; p8(type); p32(id); }
static void send_out(void) {
    int at = 0;
    uint32_t l = (uint32_t)(out_n - 4);
    outb[0] = (uint8_t)(l >> 24); outb[1] = (uint8_t)(l >> 16); outb[2] = (uint8_t)(l >> 8); outb[3] = (uint8_t)l;
    while (at < out_n) {
        int w = (int)write(1, outb + at, (size_t)(out_n - at));
        if (w <= 0) exit(1);                            /* the other side is gone */
        at += w;
    }
}
static void status(uint32_t id, int code, const char *text) {
    start(STATUS, id);
    p32((uint32_t)code);
    ptext(text);
    ptext("en");
    send_out();
}
static void status_errno(uint32_t id) {
    int e = errno;
    status(id, e == ENOENT ? FX_NO_SUCH_FILE : e == EACCES || e == EPERM ? FX_PERMISSION_DENIED : FX_FAILURE, why(e));
}
static void pattrs(const struct stat *s) {
    unsigned mode = S_ISDIR(s->st_mode) ? 040755 : 0100644;     /* (Colibri has its own rights: shown plainly) */
    p32(A_SIZE | A_UIDGID | A_PERMISSIONS | A_ACMODTIME);
    p64((uint64_t)s->st_size);
    p32(1000); p32(1000);
    p32(mode);
    p32((uint32_t)s->st_mtime_); p32((uint32_t)s->st_mtime_);
}
static void long_name(char *out, int max, const char *name, const struct stat *s) {   /* like "ls -l" (sftp's ls -l shows it) */
    char when[20] = "Jan  1 00:00";
    time_t t = (time_t)s->st_mtime_;
    struct tm *tm = localtime(&t);
    if (tm) strftime(when, sizeof(when), "%b %e %H:%M", tm);
    snprintf(out, max, "%s 1 user user %10ld %s %s", S_ISDIR(s->st_mode) ? "drwxr-xr-x" : "-rw-r--r--", s->st_size, when, name);
}

/* --- handles ---------------------------------------------------------------------------------------- */
static int new_handle(int fd, DIR *d, const char *path) {
    for (int i = 0; i < HANDLES; i++)
        if (!handles[i].used) {
            handles[i].used = 1; handles[i].fd = fd; handles[i].dir = d;
            snprintf(handles[i].path, sizeof(handles[i].path), "%s", path);
            return i;
        }
    return -1;
}
static void send_handle(uint32_t id, int h) {
    char t[12];
    snprintf(t, sizeof(t), "%d", h);
    start(HANDLE, id);
    ptext(t);
    send_out();
}
static Handle *get_handle(void) {
    char t[16];
    gtext(t, sizeof(t));
    int h = atoi(t);
    if (bad || h < 0 || h >= HANDLES || !handles[h].used || !t[0]) return 0;
    return &handles[h];
}
static void drop_handle(Handle *h) {
    if (h->fd >= 0) close(h->fd);
    if (h->dir) closedir(h->dir);
    memset(h, 0, sizeof(*h));
    h->fd = -1;
}

/* --- the calls ---------------------------------------------------------------------------------------- */
static void do_open(uint32_t id) {
    char raw[512], path[512];
    uint32_t pf, af;
    uint64_t sz;
    int flags, fd, h;
    gtext(raw, sizeof(raw));
    pf = g32();
    gattrs(&af, &sz);
    if (bad) return;
    full_path(raw, path, sizeof(path));
    if (is_dir(path)) { status(id, FX_FAILURE, "that is a folder"); return; }
    flags = (pf & P_READ) && (pf & P_WRITE) ? O_RDWR : (pf & P_WRITE) || (pf & P_APPEND) ? O_WRONLY : O_RDONLY;
    if (pf & P_APPEND) flags |= O_APPEND;
    if (pf & P_CREAT) flags |= O_CREAT;
    if (pf & P_TRUNC) flags |= O_TRUNC;
    if (pf & P_EXCL) flags |= O_EXCL;
    if ((fd = open(path, flags, 0644)) < 0) { status_errno(id); return; }
    if ((h = new_handle(fd, 0, path)) < 0) { close(fd); status(id, FX_FAILURE, "too many files open"); return; }
    send_handle(id, h);
}

static void do_read(uint32_t id) {
    static uint8_t buf[MAX_READ];
    Handle *h = get_handle();
    uint64_t at = g64();
    uint32_t want = g32();
    int n;
    if (bad || !h || h->fd < 0) { status(id, FX_FAILURE, "no such open file"); return; }
    if (want > MAX_READ) want = MAX_READ;
    if (lseek(h->fd, (off_t)at, SEEK_SET) < 0) { status_errno(id); return; }
    if ((n = (int)read(h->fd, buf, want)) < 0) { status_errno(id); return; }
    if (n == 0) { status(id, FX_EOF, "end of file"); return; }
    start(DATA, id);
    pbytes(buf, (uint32_t)n);
    send_out();
}

static void do_write(uint32_t id) {
    Handle *h = get_handle();
    uint64_t at = g64();
    uint32_t n;
    const uint8_t *p = gstr(&n);
    if (bad || !h || h->fd < 0) { status(id, FX_FAILURE, "no such open file"); return; }
    if (lseek(h->fd, (off_t)at, SEEK_SET) < 0) { status_errno(id); return; }
    while (n) {
        int w = (int)write(h->fd, p, n);
        if (w <= 0) { status_errno(id); return; }
        p += w; n -= (uint32_t)w;
    }
    status(id, FX_OK, "ok");
}

static void do_stat(uint32_t id, int by_handle) {
    char raw[512], path[512];
    struct stat s;
    int r;
    if (by_handle) {
        Handle *h = get_handle();
        if (bad || !h) { status(id, FX_FAILURE, "no such open file"); return; }
        r = h->fd >= 0 ? fstat(h->fd, &s) : stat(h->path, &s);
    } else {
        gtext(raw, sizeof(raw));
        if (bad) return;
        full_path(raw, path, sizeof(path));
        r = stat(path, &s);
    }
    if (r < 0) { status_errno(id); return; }
    start(ATTRS, id);
    pattrs(&s);
    send_out();
}

static void do_setstat(uint32_t id, int by_handle) {   /* only a new size means something here */
    char raw[512], path[512];
    uint32_t f;
    uint64_t size;
    Handle *h = 0;
    if (by_handle) h = get_handle();
    else gtext(raw, sizeof(raw));
    gattrs(&f, &size);
    if (bad || (by_handle && !h)) { status(id, FX_FAILURE, "no such open file"); return; }
    if (f & A_SIZE) {
        int fd = h && h->fd >= 0 ? h->fd : -1, mine = 0, r;
        if (fd < 0) { full_path(raw, path, sizeof(path)); if ((fd = open(path, O_WRONLY)) < 0) { status_errno(id); return; } mine = 1; }
        r = ftruncate(fd, (off_t)size);
        if (mine) close(fd);
        if (r < 0) { status_errno(id); return; }
    }
    status(id, FX_OK, "ok");                            /* times and rights: Colibri keeps its own */
}

static void do_opendir(uint32_t id) {
    char raw[512], path[512];
    DIR *d;
    int h;
    gtext(raw, sizeof(raw));
    if (bad) return;
    full_path(raw, path, sizeof(path));
    if (!(d = opendir(path))) { status_errno(id); return; }
    if ((h = new_handle(-1, d, path)) < 0) { closedir(d); status(id, FX_FAILURE, "too many folders open"); return; }
    send_handle(id, h);
}

static void do_readdir(uint32_t id) {
    Handle *h = get_handle();
    struct dirent *e;
    int count = 0, count_at;
    if (bad || !h || !h->dir) { status(id, FX_FAILURE, "no such open folder"); return; }
    start(NAME, id);
    count_at = out_n;
    p32(0);
    while (count < 64 && out_n < MAX_PACKET - 2048 && (e = readdir(h->dir))) {
        char full[800], ln[600];
        struct stat s;
        snprintf(full, sizeof(full), "%s/%s", strcmp(h->path, "/") ? h->path : "", e->d_name);
        if (stat(full, &s) < 0) { memset(&s, 0, sizeof(s)); s.st_mode = e->d_type == DT_DIR ? 040000 : 0100000; }
        long_name(ln, sizeof(ln), e->d_name, &s);
        ptext(e->d_name);
        ptext(ln);
        pattrs(&s);
        count++;
    }
    if (!count) { status(id, FX_EOF, "no more"); return; }
    outb[count_at] = 0; outb[count_at + 1] = 0; outb[count_at + 2] = (uint8_t)(count >> 8); outb[count_at + 3] = (uint8_t)count;
    send_out();
}

static void do_path_call(uint32_t id, int type) {        /* remove, mkdir, rmdir */
    char raw[512], path[512];
    uint32_t f;
    uint64_t sz;
    int r;
    gtext(raw, sizeof(raw));
    if (type == MKDIR) gattrs(&f, &sz);
    if (bad) return;
    full_path(raw, path, sizeof(path));
    r = type == REMOVE ? unlink(path) : type == MKDIR ? mkdir(path, 0755) : rmdir(path);
    if (r < 0) status_errno(id);
    else status(id, FX_OK, "ok");
}

static void do_realpath(uint32_t id) {
    char raw[512], path[512];
    struct stat s;
    gtext(raw, sizeof(raw));
    if (bad) return;
    full_path(raw[0] ? raw : ".", path, sizeof(path));
    if (stat(path, &s) < 0) { memset(&s, 0, sizeof(s)); s.st_mode = 040000; }
    start(NAME, id);
    p32(1);
    ptext(path);
    ptext(path);
    pattrs(&s);
    send_out();
}

static void do_rename(uint32_t id, int replace) {
    char a[512], b[512], pa[512], pb[512];
    gtext(a, sizeof(a));
    gtext(b, sizeof(b));
    if (bad) return;
    full_path(a, pa, sizeof(pa));
    full_path(b, pb, sizeof(pb));
    if (!replace && exists(pb)) { status(id, FX_FAILURE, "there is something with that name already"); return; }
    if (rename(pa, pb) < 0) status_errno(id);
    else status(id, FX_OK, "ok");
}

static void do_extended(uint32_t id) {
    char name[64];
    gtext(name, sizeof(name));
    if (bad) return;
    if (!strcmp(name, "posix-rename@openssh.com")) { do_rename(id, 1); return; }
    status(id, FX_OP_UNSUPPORTED, "not here");
}

static void one(void) {
    int type = in[0];
    uint32_t id;
    in_at = 1;
    bad = 0;
    if (type == INIT) {                                 /* the first word: we speak version 3 (+ posix-rename) */
        out_n = 4; p8(VERSION); p32(3);
        ptext("posix-rename@openssh.com"); ptext("1");
        send_out();
        return;
    }
    id = g32();
    switch (type) {
    case OPEN: do_open(id); break;
    case CLOSE: { Handle *h = get_handle(); if (!h) status(id, FX_FAILURE, "no such handle"); else { drop_handle(h); status(id, FX_OK, "ok"); } break; }
    case READ: do_read(id); break;
    case WRITE: do_write(id); break;
    case STAT: case LSTAT: do_stat(id, 0); break;
    case FSTAT: do_stat(id, 1); break;
    case SETSTAT: do_setstat(id, 0); break;
    case FSETSTAT: do_setstat(id, 1); break;
    case OPENDIR: do_opendir(id); break;
    case READDIR: do_readdir(id); break;
    case REMOVE: case MKDIR: case RMDIR: do_path_call(id, type); break;
    case REALPATH: do_realpath(id); break;
    case RENAME: do_rename(id, 0); break;
    case EXTENDED: do_extended(id); break;
    default: status(id, FX_OP_UNSUPPORTED, "not here (no links on Colibri)"); break;
    }
    if (bad) status(id, FX_BAD_MESSAGE, "broken message");
}

static int fill(int want) {                             /* in[] up to want bytes; 0 = the end */
    while (in_n < want) {
        int r = (int)read(0, in + in_n, (size_t)(want - in_n));
        if (r <= 0) return 0;
        in_n += r;
    }
    return 1;
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    for (int i = 0; i < HANDLES; i++) handles[i].fd = -1;
    for (;;) {
        uint32_t len;
        in_n = 0;
        if (!fill(4)) break;
        len = (uint32_t)in[0] << 24 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 8 | in[3];
        if (len < 1 || len > MAX_PACKET) break;
        in_n = 0;
        if (!fill((int)len)) break;
        one();
    }
    for (int i = 0; i < HANDLES; i++) if (handles[i].used) drop_handle(&handles[i]);
    return 0;
}
