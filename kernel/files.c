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

static void node_unlink_memory(Node *k);

/* rename / move (mv). A file there already is replaced; a folder there is not. */
int node_rename(Node *k, const char *to) {
    /* A file still on the stick (not read yet, or read piece by piece) moves without being read: only its entry
       moves at the next save (fat.c, fat_moved). Anything else is read first and saved anew at its new place. */
    int moves = !k->is_dir && (k->lazy || k->paged) && fat_move_room(k) &&
                !(strlen(to) >= 5 && !memcmp(to, "/tmp/", 5));           /* (/tmp is never on the stick: a file going there is read first) */
    char dir[256], from[256];
    int i, last = -1, n;
    Node *p, *there;
    if (!moves && !node_ready_all(k)) return -C_EIO;   /* (on the stick under its old name -- a folder's files too: read before it moves) */
    there = node_find(to);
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
    fat_node_path(k, from, sizeof(from));
    if (!moves && fat_deleted(k) < 0) return -C_ENOMEM;
    /* The replacement will switch the destination entry on disk. Deleting
       it first would lose the old version if the new one cannot be saved. */
    if (there) node_unlink_memory(there);
    {
        Node **pp;
        for (pp = &k->parent->child; *pp && *pp != k; pp = &(*pp)->next) ;
        if (*pp) *pp = k->next;
    }
    if (node_in_apps(k)) { apps_changed = 1; apps_changed_at = time_ms(); }
    memcpy(k->name, to + last + 1, n);
    k->name[n] = 0;
    node_link(p, k);
    if (moves) { fat_moved(k, from); return 0; }       /* (its content stays on the stick, untouched; the room was looked at above, with the lock) */
    node_all_changed(k);
    return 0;
}

/* (with the lock) how much memory the files' contents take: written ones and those read from the stick
   (a big file read piece by piece: only the pieces there now) */
static u64 files_bytes(Node *n) {
    u64 b = 0;
    for (Node *k = n->child; k; k = k->next) {
        if (k->is_dir) { b += files_bytes(k); continue; }
        if (k->lazy || !k->data) continue;
        if (k->paged) { for (u64 at = 0; at < k->size; at += PAGE_SIZE) b += fa_present(k->data + at) ? PAGE_SIZE : 0; continue; }
        b += k->capacity ? k->capacity : (k->size + PAGE_SIZE - 1) & ~(u64)(PAGE_SIZE - 1);
    }
    return b;
}
u64 files_memory(void) { return files_bytes(node_root()); }

/* --- Pages shared with programs (mmap) --------------------------------------------- */
FileMem *node_share(Node *k) {
    if (!k || k->is_dir || (!k->paged && !node_ready(k)) || !k->size || ((u64)k->data & 0xFFF)) return 0;   /* (only whole pages can be shown) */
    if (!k->fm) {
        FileMem *fm = kmalloc(sizeof(FileMem));
        if (!fm) return 0;
        fm->data = k->data;
        fm->pages = k->capacity ? k->capacity / PAGE_SIZE : (k->size + PAGE_SIZE - 1) / PAGE_SIZE;
        fm->owned = k->capacity != 0;
        fm->refs = 1;                                   /* the file's own */
        fm->node = k;                                   /* (a big file read piece by piece: vm.c fetches what is missing) */
        k->fm = fm;
    }
    k->fm->size = k->size;
    if ((k->size & 0xFFF) && (!k->paged || fa_present(k->data + (k->size & ~0xFFFull))))
        memset(k->data + k->size, 0, PAGE_SIZE - (k->size & 0xFFF));   /* programs see zeros behind the end */
    k->fm->refs++;
    return k->fm;
}
/* A file's content goes: in the files' area (memory.c) or, from the start, where the firmware put it */
static void content_free(u8 *d, u64 pages) {
    if (fa_is(d)) fa_free(d, 0, pages);
    else pages_free((u64)d, pages);
}
void fm_unref(FileMem *fm) {
    if (!fm || --fm->refs) return;
    if (fm->owned) content_free(fm->data, fm->pages);
    kfree(fm);
}
/* The file lets go of its pages (it grows into new ones, or goes): programs that map them keep them */
static void paged_forget(Node *k);
static void node_drop_data(Node *k) {
    if (k->paged && k->fm) node_ready(k);          /* programs keep its pages: all of them, then (else they would miss pieces) */
    if (k->paged) paged_forget(k);
    if (k->fm) { k->fm->node = 0; fm_unref(k->fm); k->fm = 0; }
    else if (k->capacity) content_free(k->data, k->capacity / PAGE_SIZE);
}

int node_delete(Node *k) {
    if (!k->parent) return -C_EINVAL;
    if (k->is_dir && k->child) return -C_EINVAL;
    if (fat_deleted(k) < 0) return -C_ENOMEM;
    node_unlink_memory(k);
    return 0;
}

static void node_unlink_memory(Node *k) {
    Node **p;
    if (node_in_apps(k)) { apps_changed = 1; apps_changed_at = time_ms(); }
    for (p = &k->parent->child; *p && *p != k; p = &(*p)->next) ;
    if (*p) *p = k->next;
    node_drop_data(k);
    k->data = 0; k->size = 0; k->capacity = 0;     /* a file still open reads nothing instead of freed memory */
    k->lazy = 0;                                   /* (a read from the stick that ends now leaves it alone: node_ready) */
}

/* Room for content: whole pages. Small files from the stick keep their
   memory until they grow. */
static int node_reserve(Node *k, u64 n) {
    u64 cap, pages;
    u8 *d;
    if (n < k->size) n = k->size;       /* what is there must fit too: a file from the stick has no room of its own yet
                                           (capacity 0), so writing 512 bytes into an 8 MB file needs room for 8 MB */
    if (n <= k->capacity) return 1;
    pages = (n + PAGE_SIZE - 1) / PAGE_SIZE;
    pages += pages / 8 < 2048 ? pages / 8 : 2048;       /* a little room to grow (the area adds pages: no doubling needed) */
    cap = k->capacity / PAGE_SIZE;
    if (cap && fa_is(k->data) && (!k->fm || k->fm->owned)) {   /* its own pages in the files' area: just more of them. The pages
                                                               keep their place in memory (fa_grow moves only addresses), so
                                                               programs that map them (MAP_SHARED) still see the same file */
        if (!(d = fa_grow(k->data, cap, pages, running_program()))) return 0;
        if (k->fm) { k->fm->data = d; k->fm->pages = pages; }
    } else {                                            /* from the start (the firmware's place) or shown to programs: anew */
        if (!(d = fa_alloc(pages, running_program()))) return 0;   /* (a program's file leaves the kernel's reserve alone) */
        if (k->size) memcpy(d, k->data, k->size);
        node_drop_data(k);
    }
    k->data = d;
    k->capacity = pages * PAGE_SIZE;
    return 1;
}

int node_write(Node *k, u64 pos, const u8 *src, u64 n) {
    if (pos + n > 0xFFFFFFFFull) return -C_EFBIG;       /* the stick's FAT32 keeps a file up to 4 GB - 1 byte */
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
    if (k->paged && !size) { node_drop_data(k); k->data = 0; k->capacity = 0; }   /* a big file read piece by piece, emptied */
    else if (k->paged && size < k->size && !node_ready(k)) return;              /* (cut: it is saved whole, so all of it first) */
    else if (!node_ready(k)) return;                   /* (shortened: read first, or the reading would bring the old size back) */
    if (size < k->size) { k->size = size; files_changed(k); }
    else if (size > k->size && size <= 0xFFFFFFFFull && node_reserve(k, size)) {   /* longer (ftruncate up, like SQLite's -shm):
                                                                                      the new part reads as zeros */
        memset(k->data + k->size, 0, size - k->size);
        k->size = size;
        if (k->fm) k->fm->size = size;
        files_changed(k);
    }
}

/* A file that stayed on the stick at the start, because more was there than fit into memory
   then (boot.c): read it now, the first time somebody opens or starts it. 1 = its content is there */
/* --- Big files from the stick, piece by piece ---------------------------------------------------
   A file of 2 MB or more that stayed on the stick at the start is not read whole when a program opens it:
   it gets its addresses in the files' area (memory.c) and the list of its clusters, and a piece comes
   only when somebody reads it (node_load: sys_read, a program's mapping in vm.c) -- a 2 GB film plays
   with only what is being watched in memory. Pieces nobody read lately may go again when memory is
   short (files_squeeze); they come back from the stick. Writing to it, renaming it or starting it as a
   program reads it whole first (paged_whole), and from then on it is an ordinary file. */
#define PAGED_MIN (512u << 10)                      /* (bigger ones piece by piece: a whole read holds the kernel lock) */
#define PAGED_AHEAD 32                              /* pages read ahead of a reader (128 KB) */
#define PAGED_MAX 1024
static Node *paged[PAGED_MAX];
static int paged_n;

static void paged_forget(Node *k) {
    for (int i = 0; i < paged_n; i++) if (paged[i] == k) { paged[i] = paged[--paged_n]; break; }
    kfree(k->chain);
    k->chain = 0; k->chain_n = 0; k->paged = 0;
}
/* Ready to be read piece by piece: its clusters and its addresses. 0 = not now (busy: the call runs again) */
static int paged_start(Node *k) {
    char path[600];
    u32 n = 0, *chain;
    u64 pages = (k->size + PAGE_SIZE - 1) / PAGE_SIZE, fl;
    int busy = 0;
    u8 *va;
    if (paged_n >= PAGED_MAX) return node_ready(k);                 /* (many open at once: this one whole) */
    fl = irq_save(); fat_node_path(k, path, sizeof(path)); irq_restore(fl);
    if (!(chain = fat_chain(path, &n, &busy))) { if (busy) syscall_again(); return 0; }
    if (!(va = fa_reserve(pages))) { kfree(chain); return 0; }
    fl = irq_save();
    if (!k->lazy) { irq_restore(fl); kfree(chain); fa_free(va, 0, pages); return 1; }   /* (somebody else was quicker) */
    k->data = va; k->capacity = pages * PAGE_SIZE; k->chain = chain; k->chain_n = n;
    k->paged = 1; k->lazy = 0;
    paged[paged_n++] = k;
    irq_restore(fl);
    klog("%s: read piece by piece (%lu MB)", path, k->size >> 20);
    return 1;
}
int node_open_ready(Node *k) {
    if (k && k->paged) return 1;                    /* (opened before: already read piece by piece) */
    if (k && !k->is_dir && k->lazy && k->size >= PAGED_MIN && running_program()) return paged_start(k);
    return node_ready(k);
}
/* The pieces of [pos, pos + len) -- and a little ahead -- from the stick. 1 = there */
/* In a system call the stick is read with the kernel lock held: everything else -- the screen, the mouse,
   the emergency console -- stands still meanwhile. So a program gets at most NODE_LOAD_STEP pages a call
   (256 KB: a few ms on a real stick); for more its call runs again a moment later (syscall_again) and goes on
   where it stopped, and the rest of Colibri runs in between. (A 150 MB library at once was seconds.) */
#define NODE_LOAD_STEP 64
int node_load(Node *k, u64 pos, u64 len) {
    u64 total, p, end, read = 0;
    int program = running_program();
    if (!k || !k->paged) return 1;
    total = (k->size + PAGE_SIZE - 1) / PAGE_SIZE;
    if (pos >= k->size) return 1;
    if (len > k->size - pos) len = k->size - pos;
    p = pos / PAGE_SIZE;
    end = (pos + len + PAGE_SIZE - 1) / PAGE_SIZE;
    if (k->paged == 1 && end + PAGED_AHEAD < total) end += PAGED_AHEAD; else if (k->paged == 1) end = total;
    while (p < end) {
        u64 a, b;
        int busy = 0;
        while (p < end && fa_present(k->data + p * PAGE_SIZE)) p++;
        if (p >= end) break;
        if (program && read >= NODE_LOAD_STEP) { syscall_again_soon(); return 0; }   /* (the rest: at once, after the others ran) */
        a = p;
        while (p < end && p - a < (program ? NODE_LOAD_STEP : 256) && !fa_present(k->data + p * PAGE_SIZE)) p++;   /* a run of missing pieces: one read */
        b = p;
        read += b - a;
        if (!fa_fill_pages(k->data, a, b, running_program())) return 0;
        if (fat_read_span(k->chain, k->chain_n, a * PAGE_SIZE, (b * PAGE_SIZE < k->size ? b * PAGE_SIZE : k->size) - a * PAGE_SIZE,
                          k->data + a * PAGE_SIZE, &busy) < 0) {
            fa_drop(k->data, a, b - a);
            if (busy) syscall_again();
            return 0;
        }
    }
    return 1;
}
/* The rest of it, then it is an ordinary file */
static int paged_whole(Node *k) {
    int r;
    k->paged = 2;                                   /* (files_squeeze leaves it alone meanwhile) */
    r = node_load(k, 0, k->size);
    if (!r) { k->paged = 1; return 0; }
    paged_forget(k);
    return 1;
}
/* Memory short: pieces of big files nobody read lately go (programs that map such a file got copies: vm.c) */
u64 files_squeeze(u64 want) {
    static u64 out[512];
    u64 n = 0;
    if (want > 512) want = 512;
    for (int i = 0; i < paged_n && n < want; i++) {
        Node *k = paged[i];
        u64 pages = (k->size + PAGE_SIZE - 1) / PAGE_SIZE;
        if (k->paged != 1) continue;
        for (u64 p = 0; p < pages && n < want; p++) {
            u64 phys = fa_take_old(k->data + p * PAGE_SIZE);
            if (phys) out[n++] = phys;
        }
    }
    if (n) {
        smp_tlb_flush(0, 0, 0);                     /* every core forgets them first */
        for (u64 i = 0; i < n; i++) pages_free(out[i], 1);
    }
    return n;
}
/* The kernel itself touched a missing piece (every reader should have called node_load first: this is
   only the net under it). The stick may be busy and a fault may not wait: then the piece reads as zeros,
   and the log says so. 1 = there */
int files_fault(u64 addr) {
    for (int i = 0; i < paged_n; i++) {
        Node *k = paged[i];
        if (addr >= (u64)k->data && addr < (u64)k->data + k->capacity) {
            u64 at = (addr - (u64)k->data) & ~0xFFFull;
            if (node_load(k, at, 1)) return 1;
            klog("Files: a piece of a big file was missing and the stick was busy -- it reads as zeros");
            return fa_fill_pages(k->data, at / PAGE_SIZE, at / PAGE_SIZE + 1, 0);
        }
    }
    return 0;
}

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
    if (k->paged) return paged_whole(k);           /* a big file read piece by piece: the rest of it now */
    fl = irq_save();
    if (!k->lazy) { irq_restore(fl); return 1; }
    fat_node_path(k, path, sizeof(path));
    irq_restore(fl);
    d = program ? fat_read_file_now(path, &size, &busy) : fat_read_file(path, &size);   /* (a system call may not sleep in the middle) */
    if (busy) { syscall_again(); return 0; }
    if (!d) { klog("%s could not be read from the stick", path); return 0; }
    if (size & 0xFFF) memset(d + size, 0, PAGE_SIZE - (size & 0xFFF));          /* nothing old behind the end */
    fl = irq_save();
    if (!k->lazy) { irq_restore(fl); content_free(d, size ? (size + PAGE_SIZE - 1) / PAGE_SIZE : 1); return 1; }   /* (somebody else was quicker) */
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
