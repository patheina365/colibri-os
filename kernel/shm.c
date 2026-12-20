/* Colibri OS -- /dev/shm: shared memory with a name (POSIX shm_open), for Linux programs.

   glibc's shm_open("/x") opens /dev/shm/x: Firefox, Chromium, Python's multiprocessing, PulseAudio
   and many more share memory between their processes so. Colibri keeps no such files on the stick:
   a name here is shared memory as memfd_create makes it (shared.c), with a name others can open
   until it is unlinked (shm_unlink). What one process writes through mmap, the others see.
   The memory goes when the name is gone and no process has it open or mapped any more.
   (System calls run one at a time under the kernel's lock: the table needs no lock of its own.) */

#define SHM_NAMES 64
static struct { char name[64]; CharOpen *mem; } shm_names[SHM_NAMES];

static int shm_find(const char *name) {
    for (int i = 0; i < SHM_NAMES; i++) if (shm_names[i].mem && !strcmp(shm_names[i].name, name)) return i;
    return -1;
}

/* Is it a /dev/shm/<name> path? The name, or 0 */
static const char *shm_name(const char *path) {
    if (memcmp(path, "/dev/shm/", 9) || !path[9] || strlen(path + 9) >= 64) return 0;
    for (const char *c = path + 9; *c; c++) if (*c == '/') return 0;
    return path + 9;
}

/* openat on /dev/shm/<name>: fd, -error, or 1 = not such a path */
static i64 shm_open_path(const char *path, int flags) {
    const char *name = shm_name(path);
    CharOpen *c = 0;
    int i, fd;
    if (!name) return memcmp(path, "/dev/shm/", 9) ? 1 : -C_EINVAL;
    fd = fd_free();
    if (fd == MAX_FILES) return -C_EMFILE;
    i = shm_find(name);
    if (i >= 0 && (flags & 0xC0) == 0xC0) return -C_EEXIST;   /* O_CREAT | O_EXCL */
    if (i >= 0) c = shm_names[i].mem;
    else if (!(flags & C_O_CREAT)) return -C_ENOENT;
    else {
        Shared *s;
        for (i = 0; i < SHM_NAMES && shm_names[i].mem; i++) {}
        if (i == SHM_NAMES || !(s = (Shared *)page_alloc())) return -C_ENOSPC;
        memset(s, 0, PAGE_SIZE);
        if (!(c = chardev_open_nameless(&shared_dev, s))) { pages_free((u64)s, 1); return -C_ENFILE; }
        format(shm_names[i].name, sizeof(shm_names[i].name), "%s", name);
        shm_names[i].mem = c;                           /* (the name holds one reference) */
    }
    chardev_ref(c);                                     /* ... and the open file one */
    memset(&current->files[fd], 0, sizeof(OpenFile));
    current->files[fd].chr = c;
    current->files[fd].used = 1;
    current->files[fd].flags = (flags & (3 | LX_O_CLOEXEC | O_NONBLOCK_));
    return fd;
}

/* unlink of /dev/shm/<name>: 0, -error, or 1 = not such a path */
static i64 shm_unlink_path(const char *path) {
    const char *name = shm_name(path);
    CharOpen *c;
    int i;
    if (!name) return memcmp(path, "/dev/shm/", 9) ? 1 : -C_ENOENT;
    if ((i = shm_find(name)) < 0) return -C_ENOENT;
    c = shm_names[i].mem;
    shm_names[i].mem = 0;
    chardev_unref(c);                                   /* the name's reference: freed when no one has it any more */
    return 0;
}
