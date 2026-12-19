/* cp [-r] SOURCE DEST  /  mv SOURCE DEST -- copy or move files and folders */
#include <strings.h>
#include "common.h"

/* a folder copied over one that is there: what is inside goes in (cp -r a b, b there) */
static int copy_into_existing(const char *a, const char *b) {
    DIR *d;
    struct dirent *e;
    int r = 0;
    if (!is_dir(a)) return c_copy_tree(a, b);
    if (!(d = opendir(a))) return -1;
    while ((e = readdir(d))) {
        char x[600], y[600];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(x, sizeof(x), "%s/%s", a, e->d_name);
        snprintf(y, sizeof(y), "%s/%s", b, e->d_name);
        if (exists(y) && !is_dir(x)) unlink(y);
        if ((exists(y) ? copy_into_existing(x, y) : c_copy_tree(x, y)) < 0) r = -1;
    }
    closedir(d);
    return r;
}

int main(int argc, char **argv) {
    char a[512], b[512];
    const char *src = 0, *dst = 0;
    int move, recursive, n = 0;
    cmd_start(argc, argv);
    move = !strcmp(prog, "mv");
    recursive = move;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") || !strcmp(argv[i], "-R") || !strcmp(argv[i], "-a")) recursive = 1;
        else if (argv[i][0] == '-' && argv[i][1]) { fail("%s? (cp -r copies folders)", argv[i]); return 2; }
        else if (n++ == 0) src = argv[i]; else dst = argv[i];
    }
    if (n != 2) { fail("%s SOURCE DEST  (e.g. %s notes.txt /documents/old.txt)", prog, prog); return 2; }
    full_path(src, a, sizeof(a));
    full_path(dst, b, sizeof(b));
    if (!exists(a)) { fail_missing(src); return 1; }
    if (is_dir(b)) {                                    /* into the folder, same name */
        const char *nm = strrchr(a, '/');
        if (strcmp(b, "/")) strncat(b, nm, sizeof(b) - strlen(b) - 1);
        else snprintf(b, sizeof(b), "%s", nm);
    }
    if (move ? !strcmp(a, b) : !strcasecmp(a, b)) { fail("%s and %s are the same", src, dst); return 1; }   /* (a.txt and A.TXT: one file; mv may change the case) */
    {
        size_t l = strlen(a);
        if (is_dir(a) && !strncasecmp(b, a, l) && b[l] == '/') { fail("cannot put %s inside itself", src); return 1; }
    }
    if (move) {
        if (rename(a, b) == 0) return 0;                /* the fast way: only the name changes */
        if (errno == EPERM) { fail("%s is part of the system -- use sudo mv", c_is_system_path(a) ? a : b); return 1; }
        if (errno != EEXIST) { fail("failed"); return 1; }
        fail("%s already exists", dst);
        return 1;
    }
    if (is_dir(a) && !recursive) { fail("%s is a folder -- cp -r copies it with everything inside", src); return 1; }
    if (exists(b) && !is_dir(a)) unlink(b);              /* (a file is replaced) */
    if (exists(b) ? copy_into_existing(a, b) < 0 : c_copy_tree(a, b) < 0) {
        if (errno == EPERM) fail("%s is part of the system -- use sudo cp", b);
        else fail("failed (part of it may be copied)");
        return 1;
    }
    return 0;
}
