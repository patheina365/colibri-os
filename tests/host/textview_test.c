/* The text editor's core (sdk/lib/textedit.c, textview.c), as the Text Editor and the code views use it:
   typing, the keys that move and mark, Enter that keeps the indent, Tab, Backspace and Delete over UTF-8,
   undo and redo (typing counts as one step), cut and paste, files with Windows line ends.
   clang -I tests/host tests/host/textview_test.c sdk/lib/textedit.c sdk/lib/textview.c sdk/lib/code.c sdk/lib/utf8.c sdk/lib/file.c -Wl,-undefined,dynamic_lookup && /tmp/tv */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "colibri.h"
#include "check.h"
#include "stubs.h"

/* what loading asks the rest of the SDK: a plain text file */
static const CFileType plain = {"text", C_TYPE_TEXT, "Text"};
const CFileType *c_file_type(const char *path) { (void)path; return &plain; }
int c_is_text(const void *d, size_t n) { (void)d; (void)n; return 1; }

static CTextView *t;
static void key(int k, int mods) { CEvent e; memset(&e, 0, sizeof(e)); e.type = EV_KEY; e.key = k; e.mods = mods; c_textview_event(t, &e); }
static void type(const char *s) { const char *p = s; while (*p) key(c_utf8_decode(&p), 0); }
static const char *text(void) { static char out[4096]; size_t n; const char *s = c_textview_get(t, &n); memcpy(out, s, n < 4095 ? n : 4095); out[n < 4095 ? n : 4095] = 0; return out; }
static void fresh(const char *start) {
    if (t) c_textview_free(t);
    t = c_textview_new(C_TEXT_EDIT);
    c_textview_insert(t, start);
    key(K_HOME, MOD_CTRL);
}

int main(void) {
    int line, col;
    CHECKS_START();
    fresh("");
    type("Hello");
    must_str("typing", text(), "Hello");
    c_textview_cursor(t, &line, &col);
    must("the cursor is behind it (line 1, column 6)", line == 1 && col == 6);
    must("changed", c_textview_modified(t));
    type(" Colibri");
    c_textview_command(t, 'z');
    must_str("undo takes back what was typed in one go", text(), "");
    c_textview_command(t, 'y');
    must_str("redo brings it back", text(), "Hello Colibri");
    key(K_BACKSPACE, 0); key(K_BACKSPACE, 0);
    must_str("Backspace", text(), "Hello Colib");
    key(K_HOME, 0); key(K_DELETE, 0);
    must_str("Home, then Delete", text(), "ello Colib");
    fresh("Gr\xC3\xBC\xC3\x9F" "e");
    key(K_END, 0); key(K_LEFT, 0); key(K_BACKSPACE, 0);
    must_str("Backspace takes a whole letter (ß is two bytes)", text(), "Gr\xC3\xBC" "e");
    key(K_LEFT, 0); key(K_DELETE, 0);
    must_str("Delete too (ü)", text(), "Gre");
    type("\xE2\x82\xAC");
    must_str("a euro sign typed", text(), "Gr\xE2\x82\xAC" "e");
    c_textview_cursor(t, &line, &col);
    must_int("the column counts letters, not bytes", col, 4);
    fresh("    indented");
    key(K_END, 0); key(K_ENTER, 0); type("next");
    must_str("Enter keeps the indent of the line", text(), "    indented\n    next");
    fresh("ab");
    key(K_END, 0); key(K_TAB, 0); type("x");
    must_str("Tab: spaces up to the next 4", text(), "ab  x");
    fresh("one two three");
    key(K_HOME, 0); key(K_RIGHT, MOD_CTRL); key(K_RIGHT, MOD_CTRL | MOD_SHIFT);
    c_textview_command(t, 'x');
    must_str("Ctrl+Right jumps words; with Shift it marks; Ctrl+X cuts", text(), "one three");
    key(K_END, 0); c_textview_command(t, 'v');
    must_str("Ctrl+V pastes what was cut", text(), "one threetwo ");
    c_textview_command(t, 'z');
    must_str("undo the paste", text(), "one three");
    c_textview_command(t, 'z');
    must_str("undo the cut", text(), "one two three");
    c_textview_command(t, 'a');
    type("all new");
    must_str("mark all, then typing replaces everything", text(), "all new");
    fresh("line 1\nline 2\nline 3");
    key(K_DOWN, 0); key(K_DOWN, 0); key(K_END, 0);
    c_textview_cursor(t, &line, &col);
    must("down twice, End: line 3, column 7", line == 3 && col == 7);
    must_int("3 lines", c_textview_count(t), 3);
    key(K_UP, MOD_SHIFT); c_textview_command(t, 'x');
    must_str("Shift+Up marks up to the line above", text(), "line 1\nline 2");
    {
        char path[] = "/tmp/colibri-tv-XXXXXX";
        int fd = mkstemp(path);
        const char *why = 0;
        FILE *f = fdopen(fd, "w");
        fputs("a\r\nb\r\n", f); fclose(f);
        c_textview_free(t);
        t = c_textview_new(C_TEXT_EDIT);
        must_int("a file with Windows line ends loads", c_textview_load(t, path, 1 << 20, &why), 0);
        must_str("... and reads like any other", text(), "a\nb\n");
        must("... not changed yet", !c_textview_modified(t));
        key(K_END, MOD_CTRL); type("c");
        must_int("saving works", c_textview_save(t, path), 0);
        must("... and it is not changed any more", !c_textview_modified(t));
        f = fopen(path, "rb");
        { char got[32] = ""; size_t n = fread(got, 1, sizeof(got) - 1, f); got[n] = 0; fclose(f);
          must_str("... with its Windows line ends kept", got, "a\r\nb\r\nc"); }
        unlink(path);
    }
    fresh("x");
    for (int i = 0; i < 3000; i++) type("y");
    must_int("3000 letters typed", (int)strlen(text()), 3001);
    c_textview_command(t, 'z');
    must("undo of a long typing run", strlen(text()) < 3001);
    c_textview_free(t);
    t = c_textview_new(0);
    c_textview_insert(t, "read only");
    must_str("a view that cannot be changed takes no text", text(), "");
    return checks_done();
}
