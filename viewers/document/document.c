/* Viewer for documents of other programs: Word, Excel, PowerPoint, OpenDocument, EPUB, RTF, and
   PageBird, PowerBird, CountBird files. Their text only, without the looks (the file reader: "text"); to see
   or change them as they are: "Open with" the program that makes them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static CTextView *view;
static char *text;                      /* (the text area reads it from here) */

static int open_(const char *path, int w, int h, CViewInfo *info) {
    char kind[64], why[200] = "", note[200] = "", size[32], *facts;
    size_t n = 0;
    int words = 0, in = 0, lines = 1;
    CRead *r = c_read_open(path, 0);
    (void)w; (void)h;
    text = c_read_text(r, &n, why, sizeof(why));
    facts = text ? c_read_ask(r, "info", 0, 0, 0) : 0;
    c_read_close(r);
    if (!text) { snprintf(info->why, sizeof(info->why), "%s", why); free(facts); return -1; }
    if (!facts || !c_read_fact(facts, "document", kind, sizeof(kind))) snprintf(kind, sizeof(kind), "Document");
    if (facts) c_read_fact(facts, "note", note, sizeof(note));
    free(facts);
    if (!(view = c_textview_new(C_TEXT_WRAP))) return -1;
    c_textview_text(view, text, n, 0);
    for (size_t i = 0; i < n; i++) { lines += text[i] == '\n'; if ((unsigned char)text[i] > ' ') { words += !in; in = 1; } else in = 0; }
    c_size_text(size, sizeof(size), n);
    snprintf(info->kind, sizeof(info->kind), "%s, %d words", kind, words);
    snprintf(info->facts, sizeof(info->facts), "Words\t%d\nLines of text\t%d\nText\t%s\n", words, lines, size);
    snprintf(info->why, sizeof(info->why), "%s", note[0] ? note : "Only the text is shown, not how it looks.");
    return 0;
}

static void draw(CWindow *c, CUi *ui) { c_textview_draw(view, c, ui, 0, 0, c->w, c->h); }
static int event(const CEvent *e, CUi *ui) { (void)ui; return c_textview_event(view, e); }
static int command(int what, int number, const char *t) {
    size_t n;
    char *m;
    if (what != C_VIEW_COPY) return c_textview_do(view, what, number, t);
    m = c_textview_marked(view, &n);
    c_viewer_give_text(m, n);
    free(m);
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
