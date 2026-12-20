/* Viewer for text and program code: in the colours of its language, with search and marking */
#include <stdio.h>
#include <stdlib.h>
#include <colibri.h>

#define MOST (64u << 20)                /* of a bigger file only the start */

static CTextView *view;

static int open_(const char *path, int w, int h, CViewInfo *info) {
    const CFileType *t = c_file_type(path);
    const char *why = "This file cannot be read.";
    (void)w; (void)h;
    view = t ? c_textview_new(t->group == C_TYPE_CODE || t->group == C_TYPE_VECTOR ? C_TEXT_NUMBERS : C_TEXT_WRAP) : 0;
    if (!view || c_textview_load(view, path, MOST, &why) < 0) { snprintf(info->why, sizeof(info->why), "%s", why); return -1; }
    snprintf(info->why, sizeof(info->why), "%s", why);
    c_textview_facts(view, t->name, info);
    return 0;
}

int main(int argc, char **argv) { return c_textview_viewer(open_, &view, argc, argv); }
