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

static void draw(CWindow *c, CUi *ui) { c_textview_draw(view, c, ui, 0, 0, c->w, c->h); }
static int event(const CEvent *e, CUi *ui) { (void)ui; return c_textview_event(view, e); }

static int command(int what, int number, const char *text) {
    size_t n;
    char *t;
    if (what != C_VIEW_COPY) return c_textview_do(view, what, number, text);
    t = c_textview_marked(view, &n);                /* (a viewer may not touch the clipboard: its host does) */
    c_viewer_give_text(t, n);
    free(t);
    return 0;
}

static void info(CViewInfo *i) {
    i->zoom = c_textview_font_size(view) * 100 / 14;
    c_textview_found(view, &i->found, &i->found_at);
}

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
