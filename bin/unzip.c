/* unzip [-l] FILE -- unpack an archive (ZIP, TAR, .tar.gz, .tgz, .gz) into a new folder next to it,
   like a double click in Files: nothing is overwritten, the archive stays. -l: only show what is in it.
   The file reader reads the archive (its "list", as open --list), the SDK writes (c_unpack, sdk/lib/unpack.c). */
#include "common.h"

static long last;
static int shown;                       /* the progress line is on the screen (only when it takes longer than a second) */
static int progress(void *ctx, uint64_t done, uint64_t all) {
    (void)ctx;
    if (on_screen && all && now_s() > last) { last = now_s(); shown = 1; fprintf(stderr, "\r%s: %d %%", prog, (int)(done * 100 / all)); }
    return 1;
}

int main(int argc, char **argv) {
    char path[512], made[600], why[200];
    int list = 0, i = 1;
    cmd_start(argc, argv);
    if (i < argc && !strcmp(argv[i], "-l")) { list = 1; i++; }
    if (i >= argc) { fail("which archive? e.g. unzip photos.zip   (-l: only list it)"); return 2; }
    full_path(argv[i], path, sizeof(path));
    if (!exists(path)) { fail_missing(argv[i]); return 1; }
    if (list) {
        CRead *r = c_read_open(path, 0);
        CReadList *l = c_read_list(r, why, sizeof(why));
        unsigned long long all = 0;
        c_read_close(r);
        if (!l) { fail("%s", why); return 1; }
        for (int k = 0; k < l->n; k++) {
            const CReadEntry *e = &l->e[k];
            char size[32];
            if (e->folder) snprintf(size, sizeof(size), "folder"); else if (e->link) snprintf(size, sizeof(size), "link"); else size_text(size, sizeof(size), (long)e->size);
            printf("%10s  %s%s%s\n", size, on_screen && e->folder ? col(C_FOLDER) : "", e->name, on_screen && e->folder ? col(C_OFF) : "");
            if (!e->folder && !e->link) all += e->size;
        }
        size_text(made, sizeof(made), (long)all);
        printf("%s%d entries, %s unpacked (%s)%s\n", col(C_DIM), l->n, made, l->kind, col(C_OFF));
        c_read_list_free(l);
        return 0;
    }
    last = now_s();
    if (c_unpack(path, made, sizeof(made), why, sizeof(why), progress, 0) < 0) { if (shown) fprintf(stderr, "\n"); fail("%s", why); return 1; }
    if (shown) fprintf(stderr, "\n");
    printf("%s\n", made);
    if (why[0]) printf("%s%s%s\n", col(C_DIM), why, col(C_OFF));
    return 0;
}
