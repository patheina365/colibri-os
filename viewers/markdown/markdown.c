/* Viewer for Markdown: laid out to read (c_markdown). To change it: "Edit" in Preview (the text). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

static CMarkdown *md;
static char *text;                      /* the text itself (Copy gives it) */
static int found, found_at;
static size_t text_n;
static int W, H, top, height;
static float zoom = 1;

static void inside(void) { if (top > height - H) top = height - H; if (top < 0) top = 0; }

static int open_(const char *path, int w, int h, CViewInfo *info) {
    size_t n;
    char *d = c_file_load(path, 16u << 20, &n, 0), *u;
    size_t un;
    W = w; H = h;
    if (!d) { snprintf(info->why, sizeof(info->why), "The file cannot be read, or it is too big."); return -1; }
    u = c_text_to_utf8(d, n, &un);                          /* (UTF-16, Latin 1 ...) */
    free(d);
    if (!u || !(md = c_markdown_new(u, un))) { free(u); snprintf(info->why, sizeof(info->why), "There is not enough memory for it."); return -1; }
    text = u;
    text_n = un;
    {
        int lines = 1, words = 0, in = 0;
        char size[32];
        for (size_t i = 0; i < un; i++) { lines += u[i] == '\n'; if (u[i] > ' ') { words += !in; in = 1; } else in = 0; }
        c_size_text(size, sizeof(size), n);
        snprintf(info->kind, sizeof(info->kind), "Markdown, %d words", words);
        snprintf(info->facts, sizeof(info->facts), "Lines\t%d\nWords\t%d\nFile size\t%s\n", lines, words, size);
    }
    return 0;
}

static void show_found(int which) {
    int y;
    if (c_markdown_found(md, which, &y) && (y < top + 40 || y > top + H - 60)) top = y - H / 3;
    inside();
}

static void draw(CWindow *c, CUi *ui) {
    (void)ui;
    W = c->w; H = c->h;
    height = c_markdown_layout(md, W < 900 ? W : 900, zoom);       /* (lines not longer than one can read) */
    inside();
    c_fill(c, 0, 0, W, H, c_theme.dark ? C_RGB(24, 26, 33) : C_RGB(255, 255, 255));
    c_markdown_draw(md, c, W > 900 ? (W - 900) / 2 : 0, 0, top, H);
}

static int event(const CEvent *e, CUi *ui) {
    (void)ui;
    switch (e->type) {
    case EV_WHEEL: top -= e->wheel * 60; inside(); return 1;
    case EV_KEY:
        if (e->key == K_DOWN) top += 40; else if (e->key == K_UP) top -= 40;
        else if (e->key == K_PAGE_DOWN || e->key == ' ') top += H - 60; else if (e->key == K_PAGE_UP) top -= H - 60;
        else if (e->key == K_HOME) top = 0; else if (e->key == K_END) top = height;
        else return 0;
        inside();
        return 1;
    }
    return 0;
}

static int command(int what, int number, const char *t) {
    switch (what) {
    case C_VIEW_FIND: found = c_markdown_find(md, t ? t : ""); found_at = found ? 1 : 0; if (found) show_found(1); return 1;
    case C_VIEW_FIND_NEXT:
        if (found) { found_at = (found_at - 1 + (number < 0 ? found - 1 : 1)) % found + 1; show_found(found_at); }
        return 1;
    case C_VIEW_COPY: c_viewer_give_text(text, text_n); return 0;     /* (no marking here: all of it) */
    case C_VIEW_ZOOM_IN: if (zoom < 3) zoom *= 1.15f; return 1;
    case C_VIEW_ZOOM_OUT: if (zoom > 0.5f) zoom /= 1.15f; return 1;
    case C_VIEW_ZOOM_FIT: case C_VIEW_ZOOM_REAL: zoom = 1; return 1;
    }
    return 0;
}

static void info(CViewInfo *i) {
    i->zoom = (int)(zoom * 100 + 0.5f);
    i->found = found;
    i->found_at = found_at;
}

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY, open_, draw, event, command, info, 0};
    return c_viewer_main(&v, argc, argv);
}
