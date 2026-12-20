/* Viewer for archives (ZIP, TAR, .tar.gz, .gz): what is in them (the file reader's "list"), without unpacking
   anything -- for the quick look (space in Files). Unpacking is c_unpack (Preview does it when the archive is opened). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static CTextView *view;
static char *text;                      /* the list (the text area reads it from here: it stays) */

static int open_(const char *path, int w, int h, CViewInfo *info) {
    char why[200] = "", size[32], all_size[32];
    CRead *r = c_read_open(path, 0);
    CReadList *l = c_read_list(r, why, sizeof(why));
    const CFileType *t = c_file_type(path);
    size_t at = 0, cap;
    unsigned long long all = 0;
    int files = 0, folders = 0, locked = 0, links = 0;
    (void)w; (void)h;
    c_read_close(r);
    if (!l) { snprintf(info->why, sizeof(info->why), "%s", why); return -1; }
    cap = (size_t)l->n * 80 + 64;
    if (!(text = malloc(cap)) || !(view = c_textview_new(C_TEXT_WRAP))) { c_read_list_free(l); snprintf(info->why, sizeof(info->why), "There is not enough memory for it."); return -1; }
    for (int i = 0; i < l->n; i++) {                        /* one line each: size, name */
        const CReadEntry *e = &l->e[i];
        if (e->folder) folders++; else if (e->link) links++; else { files++; all += e->size; }
        locked |= e->locked;
        if (e->folder) snprintf(size, sizeof(size), "folder");
        else if (e->link) snprintf(size, sizeof(size), "link");
        else c_size_text(size, sizeof(size), e->size);
        {
            int need = snprintf(0, 0, "%10s   %s%s\n", size, e->name, e->locked ? "   (locked)" : "");
            if (at + (size_t)need + 1 > cap) {
                char *q = realloc(text, cap = (at + (size_t)need + 1) * 2);
                if (!q) break;
                text = q;
            }
            at += (size_t)snprintf(text + at, cap - at, "%10s   %s%s\n", size, e->name, e->locked ? "   (locked)" : "");
        }
    }
    c_textview_text(view, text, at, 0);
    c_size_text(all_size, sizeof(all_size), all);
    snprintf(info->kind, sizeof(info->kind), "%s, %d file%s", t ? t->name : "Archive", files, files == 1 ? "" : "s");
    snprintf(info->facts, sizeof(info->facts), "Kind\t%s\nFiles\t%d\nFolders\t%d\nUnpacked\t%s\n%s%s", l->kind, files, folders, all_size,
             locked ? "Password\tyes (Colibri cannot unpack it yet)\n" : "", links ? "Links\tleft out when unpacking\n" : "");
    if (locked) snprintf(info->why, sizeof(info->why), "This archive is locked with a password.");
    c_read_list_free(l);
    return 0;
}

int main(int argc, char **argv) { return c_textview_viewer(open_, &view, argc, argv); }
