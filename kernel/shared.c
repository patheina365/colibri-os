/* Colibri OS -- shared memory: a file that is only memory, like Linux memfd_create.

     fd = memfd_create("name", 0);  ftruncate(fd, size);
     p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

   Whoever gets the fd (a program started with it, SYS_SPAWN_EX) maps the same
   pages: what one writes, the other sees. It is built as a device without a
   name (chardev.c), which already counts its owners: open files and mappings.
   The last one gone frees the pages. A page is taken when it is first touched,
   so a generous size costs nothing. */

#define SHARED_MAX (1ull << 30)

typedef struct {
    u64 size;
    u64 *page;                          /* the physical pages, 0 = not touched yet */
    u64 table_pages;
} Shared;

static void sh_close(CharDev *d, void *ctx) {
    Shared *s = (Shared *)ctx;
    (void)d;
    for (u64 i = 0; i < s->size / PAGE_SIZE; i++) if (s->page[i]) pages_free(s->page[i], 1);
    if (s->page) pages_free((u64)s->page, s->table_pages);
    pages_free((u64)s, 1);
}

static i64 sh_resize(CharDev *d, void *ctx, u64 size) {
    Shared *s = (Shared *)ctx;
    u64 n = (size + PAGE_SIZE - 1) / PAGE_SIZE, tp = (n * 8 + PAGE_SIZE - 1) / PAGE_SIZE, *t;
    (void)d;
    if (size > SHARED_MAX || n * PAGE_SIZE < s->size) return -C_EINVAL;     /* it only grows: pages may be in use */
    if (n * PAGE_SIZE == s->size) return 0;
    t = (u64 *)pages_alloc(tp);
    if (!t) return -C_ENOMEM;
    memset(t, 0, tp * PAGE_SIZE);
    if (s->page) {
        memcpy(t, s->page, s->size / PAGE_SIZE * 8);
        pages_free((u64)s->page, s->table_pages);
    }
    s->page = t;
    s->table_pages = tp;
    s->size = n * PAGE_SIZE;
    return 0;
}

static i64 sh_page(CharDev *d, void *ctx, u64 off, u64 *phys, int *cache) {
    Shared *s = (Shared *)ctx;
    (void)d;
    if (off >= s->size) return -C_EINVAL;
    off /= PAGE_SIZE;
    if (!s->page[off]) {
        u64 p = page_alloc();
        if (!p) return -C_ENOMEM;
        memset((void *)p, 0, PAGE_SIZE);
        s->page[off] = p;
    }
    *phys = s->page[off];
    *cache = CD_CACHE_WB;
    return 0;
}

static CharDev shared_dev = {.name = "memory", .close = sh_close, .mmap_page = sh_page, .resize = sh_resize, .lazy = 1};

static i64 shared_new(void) {
    Shared *s;
    int fd = fd_free();
    if (fd == MAX_FILES) return -C_EMFILE;
    s = (Shared *)page_alloc();
    if (!s) return -C_ENOMEM;
    memset(s, 0, PAGE_SIZE);
    memset(&current->files[fd], 0, sizeof(OpenFile));
    current->files[fd].chr = chardev_open_nameless(&shared_dev, s);
    if (!current->files[fd].chr) { pages_free((u64)s, 1); return -C_ENFILE; }
    current->files[fd].used = 1;
    current->files[fd].flags = C_O_RDWR;
    return fd;
}
