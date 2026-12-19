/* Colibri OS -- files in memory.
   At boot Colibri loads everything from the folder \COLIBRI on the stick
   into memory. Programs can read, create and change files; fat.c writes
   every change back to the stick a moment later. */
#include "kernel.h"

static Node *fs_root;

Node *node_root(void) { return fs_root; }

static int name_equal_n(const char *a, const char *b, int n);

/* Inside /apps (the installed programs), /system/core (the system's own programs),
   /system/bin (commands) or /system/runtimes (runtimes such as Java)? */
int node_in_apps(Node *n) {
    for (; n && n->parent; n = n->parent) {
        if (n->parent == fs_root) return name_equal_n("apps", n->name, 4);
        if (n->parent->parent == fs_root && name_equal_n("system", n->parent->name, 6) &&
            (name_equal_n("core", n->name, 4) || name_equal_n("bin", n->name, 3) ||
             name_equal_n("runtimes", n->name, 8))) return 1;   /* /system/bin: the commands; /system/runtimes: Java & co */
    }
    return 0;
}

/* /apps changed (a program installed or removed): the dock should look again */
volatile int apps_changed;
volatile u64 apps_changed_at;

/* A file changed: written back to the stick a moment later (see fat.c) */
void files_changed(Node *n) {
    if (n->lazy && n->size && !node_ready(n)) return;  /* (saving writes the content: it has to be here; not read: nothing to save) */
    fat_changed(n);
    if (n->parent && node_in_apps(n)) { apps_changed = 1; apps_changed_at = time_ms(); }
}

static int name_equal_n(const char *a, const char *b, int n) {
    int i;
    for (i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;      /* case does not matter, like on the stick */
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return b[n] == 0;
}

static Node *node_find_child(Node *dir, const char *name, int n) {
    Node *k;
    for (k = dir->child; k; k = k->next)
        if (name_equal_n(name, k->name, n)) return k;
    return 0;
}

int name_ends_with(const char *name, const char *end) {
    int n = (int)strlen(name), e = (int)strlen(end);
    return n >= e && name_equal_n(end, name + n - e, e);
}

int node_put(const char *path, const void *data, u64 len) {
    char dir[192];
    Node *n;
    int r;
    for (int k = 1; path[k] && k < (int)sizeof(dir); k++)      /* the folders on the way */
        if (path[k] == '/') {
            memcpy(dir, path, k);
            dir[k] = 0;
            if (!node_find(dir)) node_create(dir, 1);
        }
    if (!(n = node_find(path))) n = node_create(path, 0);
    if (!n || n->is_dir) return -C_EINVAL;
    node_truncate(n, 0);
    r = node_write(n, 0, (const u8 *)data, len);
    return r < 0 ? r : 0;
}

int is_app_file(const char *name) {
    int n = (int)strlen(name);
    return n > 4 && name[n - 4] == '.' && (name[n - 3] | 32) == 'a' && (name[n - 2] | 32) == 'p' && (name[n - 1] | 32) == 'p';
}

int app_program(const char *dir, char *out, int max) {
    Node *d = node_find(dir), *k;
    if (!d || !d->is_dir) return 0;
    for (k = d->child; k; k = k->next)
        if (!k->is_dir && is_app_file(k->name)) { format(out, max, "%s/%s", dir, k->name); return 1; }
    for (k = d->child; k; k = k->next)
        if (!k->is_dir && name_equal_n("program", k->name, 7)) { format(out, max, "%s/program", dir); return 1; }
    return 0;
}

/* Walk the path. Returns the node or 0. */
Node *node_find(const char *path) {
    Node *k = fs_root;
    while (*path) {
        int n = 0;
        while (*path == '/') path++;
        if (!*path) break;
        while (path[n] && path[n] != '/') n++;
        if (n == 1 && path[0] == '.') { path += n; continue; }
        if (n == 2 && path[0] == '.' && path[1] == '.') { if (k->parent) k = k->parent; path += n; continue; }
        if (!k->is_dir) return 0;
        k = node_find_child(k, path, n);
        if (!k) return 0;
        path += n;
    }
    return k;
}

/* Creates the last part of the path (the folders before it must exist) */
/* put k into folder p: alphabetically, folders first */
static void node_link(Node *p, Node *k) {
    Node **pp = &p->child;
    k->parent = p;
    while (*pp) {
        Node *q = *pp;
        int before;
        if (q->is_dir != k->is_dir) before = q->is_dir;
        else {
            int j = 0;
            while (q->name[j] && q->name[j] == k->name[j]) j++;
            before = (u8)q->name[j] < (u8)k->name[j];
        }
        if (!before) break;
        pp = &q->next;
    }
    k->next = *pp;
    *pp = k;
}

Node *node_create(const char *path, int is_dir) {
    char parent_path[256];
    int i, last = -1, n;
    Node *p, *k;
    for (i = 0; path[i] && i < 255; i++) if (path[i] == '/' && path[i + 1]) last = i;
    if (last < 0) { parent_path[0] = '/'; parent_path[1] = 0; last = -1; }
    else { memcpy(parent_path, path, last); parent_path[last] = 0; if (!last) { parent_path[0] = '/'; parent_path[1] = 0; } }
    p = node_find(parent_path);
    if (!p || !p->is_dir) return 0;
    path += last + 1;
    n = 0;
    while (path[n] && path[n] != '/') n++;
    if (n == 0 || n > 255) return 0;
    k = node_find_child(p, path, n);
    if (k) return k;
    k = kmalloc(sizeof(Node));
    if (!k) return 0;                                  /* memory full: "no room", not a crash */
    files_changed(k);
    memcpy(k->name, path, n);
    k->name[n] = 0;
    k->is_dir = is_dir;
    node_link(p, k);
    return k;
}

/* everything in it changed (written again on the stick, at its new place) */
static void node_all_changed(Node *k) {
    files_changed(k);
    for (Node *c = k->child; c; c = c->next) node_all_changed(c);
}

/* Everything in it that is still only on the stick, read now (under its old name). 1 = all there */
static int node_ready_all(Node *k) {
    if (!k->is_dir) return node_ready(k);
    for (Node *c = k->child; c; c = c->next) if (!node_ready_all(c)) return 0;
    return 1;
}

/* rename / move (mv). A file there already is replaced; a folder there is not. */
int node_rename(Node *k, const char *to) {
    if (!node_ready_all(k)) return -C_EIO;             /* (on the stick under its old name -- a folder's files too: read before it moves) */
    char dir[256];
    int i, last = -1, n;
    Node *p, *there = node_find(to);
    if (!k->parent) return -C_EINVAL;
    if (there == k) return 0;
    if (there && (there->is_dir || k->is_dir)) return -C_EEXIST;
    for (i = 0; to[i] && i < 255; i++) if (to[i] == '/' && to[i + 1]) last = i;
    if (last <= 0) { dir[0] = '/'; dir[1] = 0; } else { memcpy(dir, to, last); dir[last] = 0; }
    p = node_find(dir);
    if (!p || !p->is_dir) return -C_ENOENT;
    n = 0;
    while (to[last + 1 + n] && to[last + 1 + n] != '/') n++;
    if (!n || n > 255) return -C_EINVAL;
    for (Node *q = p; q; q = q->parent) if (q == k) return -C_EINVAL;     /* not into itself */
    if (there && node_delete(there) < 0) return -C_EBUSY;
    if (fat_deleted(k) < 0) return -C_ENOMEM;          /* away from the old place on the stick (a folder with all in it); no room to note it: nothing moves */
    {
        Node **pp;
        for (pp = &k->parent->child; *pp && *pp != k; pp = &(*pp)->next) ;
        if (*pp) *pp = k->next;
    }
    if (node_in_apps(k)) { apps_changed = 1; apps_changed_at = time_ms(); }
    memcpy(k->name, to + last + 1, n);
    k->name[n] = 0;
    node_link(p, k);
    node_all_changed(k);
    return 0;
}

/* --- Pages shared with programs (mmap) --------------------------------------------- */
FileMem *node_share(Node *k) {
    if (!k || k->is_dir || !node_ready(k) || !k->size || ((u64)k->data & 0xFFF)) return 0;   /* (only whole pages can be shown) */
    if (!k->fm) {
        FileMem *fm = kmalloc(sizeof(FileMem));
        if (!fm) return 0;
        fm->data = k->data;
        fm->pages = k->capacity ? k->capacity / PAGE_SIZE : (k->size + PAGE_SIZE - 1) / PAGE_SIZE;
        fm->owned = k->capacity != 0;
        fm->refs = 1;                                   /* the file's own */
        k->fm = fm;
    }
    k->fm->size = k->size;
    if (k->size & 0xFFF) memset(k->data + k->size, 0, PAGE_SIZE - (k->size & 0xFFF));   /* programs see zeros behind the end */
    k->fm->refs++;
    return k->fm;
}
void fm_unref(FileMem *fm) {
    if (!fm || --fm->refs) return;
    if (fm->owned) pages_free((u64)fm->data, fm->pages);
    kfree(fm);
}
/* The file lets go of its pages (it grows into new ones, or goes): programs that map them keep them */
static void node_drop_data(Node *k) {
    if (k->fm) { fm_unref(k->fm); k->fm = 0; }
    else if (k->capacity) pages_free((u64)k->data, k->capacity / PAGE_SIZE);
}

int node_delete(Node *k) {
    Node **p;
    if (!k->parent) return -C_EINVAL;
    if (k->is_dir && k->child) return -C_EINVAL;
    if (fat_deleted(k) < 0) return -C_ENOMEM;          /* (could not even be noted for the stick: it stays, nothing is lost) */
    if (node_in_apps(k)) { apps_changed = 1; apps_changed_at = time_ms(); }
    for (p = &k->parent->child; *p && *p != k; p = &(*p)->next) ;
    if (*p) *p = k->next;
    node_drop_data(k);
    k->data = 0; k->size = 0; k->capacity = 0;     /* a file still open reads nothing instead of freed memory */
    k->lazy = 0;                                   /* (a read from the stick that ends now leaves it alone: node_ready) */
    return 0;
}

/* Room for content: whole pages. Small files from the stick keep their
   memory until they grow. */
static int node_reserve(Node *k, u64 n) {
    u64 cap, pages;
    u8 *d;
    if (n < k->size) n = k->size;       /* what is there must fit too: a file from the stick has no room of its own yet
                                           (capacity 0), so writing 512 bytes into an 8 MB file needs room for 8 MB */
    if (n <= k->capacity) return 1;
    cap = k->capacity ? k->capacity : 4096;
    while (cap < n) cap *= 2;
    pages = (cap + PAGE_SIZE - 1) / PAGE_SIZE;
    d = (u8 *)(running_program() ? pages_alloc_user(pages) : pages_alloc(pages));   /* a program's file leaves the reserve alone */
    if (!d) return 0;
    if (k->size) memcpy(d, k->data, k->size);
    node_drop_data(k);
    k->data = d;
    k->capacity = pages * PAGE_SIZE;
    return 1;
}

int node_write(Node *k, u64 pos, const u8 *src, u64 n) {
    if (pos + n > 256ull * 1024 * 1024) return -C_ENOMEM;
    if (!node_ready(k)) return -C_EIO;
    if (!node_reserve(k, pos + n)) return -C_ENOMEM;
    if (pos > k->size) memset(k->data + k->size, 0, pos - k->size);
    memcpy(k->data + pos, src, n);
    if (pos + n > k->size) k->size = pos + n;
    files_changed(k);
    return n;
}

void node_truncate(Node *k, u64 size) {
    if (k->lazy && !size) { k->lazy = 0; k->data = 0; k->capacity = 0; }    /* emptied before it was read: nothing to read */
    else if (!node_ready(k)) return;                   /* (shortened: read first, or the reading would bring the old size back) */
    if (size < k->size) { k->size = size; files_changed(k); }
}

/* A file that stayed on the stick at the start, because more was there than fit into memory
   then (boot.c): read it now, the first time somebody opens or starts it. 1 = its content is there */
/* (Called from system calls, which hold the kernel lock, from the kernel loop, and from drivers' workers,
   which do not hold it: the file's fields are only looked at and changed under the lock, and reading the
   stick in between may give the lock away -- devlock_take, smp.c. A Node is never freed (only unlinked;
   node_delete clears lazy), so k stays valid; after the read it is filled in only if it is still lazy.) */
int node_ready(Node *k) {
    char path[600];
    u8 *d;
    u64 size = 0, t0 = time_ms(), fl;
    int busy = 0, program = running_program();
    if (!k || k->is_dir) return 1;
    fl = irq_save();
    if (!k->lazy) { irq_restore(fl); return 1; }
    fat_node_path(k, path, sizeof(path));
    irq_restore(fl);
    d = program ? fat_read_file_now(path, &size, &busy) : fat_read_file(path, &size);   /* (a system call may not sleep in the middle) */
    if (busy) { syscall_again(); return 0; }
    if (!d) { klog("%s could not be read from the stick", path); return 0; }
    if (size & 0xFFF) memset(d + size, 0, PAGE_SIZE - (size & 0xFFF));          /* nothing old behind the end */
    fl = irq_save();
    if (!k->lazy) { irq_restore(fl); pages_free((u64)d, size ? (size + PAGE_SIZE - 1) / PAGE_SIZE : 1); return 1; }   /* (somebody else was quicker) */
    k->data = d;
    k->size = size;
    k->capacity = (size ? (size + PAGE_SIZE - 1) / PAGE_SIZE : 1) * PAGE_SIZE;
    k->lazy = 0;
    irq_restore(fl);
    klog("%s read from the stick (%lu KB, %lu ms)", path, size >> 10, time_ms() - t0);
    return 1;
}

void files_init(BootInfo *info) {
    int i, lazy = 0;
    u64 lazy_bytes = 0;
    fs_root = kmalloc(sizeof(Node));
    fs_root->is_dir = 1;
    node_create("/apps", 1);
    node_create("/documents", 1);
    node_create("/downloads", 1);                    /* the browser and curl save here */
    node_create("/desktop", 1);
    node_create("/system", 1);
    node_create("/system/core", 1);                  /* the system's own programs: desktop, taskbar, setup, installer */
    node_create("/system/bin", 1);                   /* the commands (ls, cat, sudo ...): one program each */
    for (i = 0; i < info->file_count; i++) {
        StickFile *s = &info->files[i];
        Node *k;
        k = node_create(s->path, s->is_dir);
        if (!k) { klog("File %s does not fit", s->path); continue; }
        if (s->later) {                 /* still on the stick: there, with its size; read when it is opened (node_ready) */
            k->size = s->size;
            k->lazy = 1;
            k->dirty = 0;
            lazy++;
            lazy_bytes += s->size;
            continue;
        }
        if (!s->is_dir) {
            k->data = s->data;          /* stays where the firmware put it (whole pages: boot.c) ... */
            k->size = s->size;
            k->capacity = s->size && !((u64)s->data & 0xFFF) ? (s->size + PAGE_SIZE - 1) & ~(u64)0xFFF : 0;   /* ... and is its own: given back when it goes */
        }
    }
    klog("Files from the stick: %d (%d of them, %lu MB, stay there until they are opened)", info->file_count, lazy, lazy_bytes >> 20);
}
