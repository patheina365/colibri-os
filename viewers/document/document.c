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

int main(int argc, char **argv) { return c_textview_viewer(open_, &view, argc, argv); }
