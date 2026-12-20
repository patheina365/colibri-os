/* Draws a file on the Mac with the file reader's and the SDK's own code, to look at it or compare it:
     show <what> <file> <page> <scale> <out.png>     (tests/host/show.py builds and starts it) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"
#include "stubs.h"
#include "reader.h"              /* (the file reader's parts: they draw what they read) */

static void canvas(CWindow *c, int w, int h, uint32_t color) {
    memset(c, 0, sizeof(*c));
    c->w = c->pw = c->cx1 = w;
    c->h = c->ph = c->cy1 = h;
    c->scale = 1;
    c->pixels = malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; i++) c->pixels[i] = color;
}

static void shapes(CWindow *c) {
    CPath p = {0};
    CPaint g, keep;
    CStroke s = {12, 1, 1, 10, {30, 20}, 2, 0}, t = {14, 0, 0, 10, {0}, 0, 0}, u = {0.3f, 0, 0, 10, {0}, 0, 0};
    CMatrix turn = {0.9f, 0.3f, -0.3f, 0.9f, 300, 60};
    canvas(c, 600, 400, 0xFFFFFFFF);
    c_paint_start(&g, c);
    c_path_circle(&p, 100, 100, 80, 60);
    c_path_circle(&p, 100, 100, 40, 30);
    c_paint_fill(&g, &p, c_matrix_none, 1, C_RGB(220, 60, 60));
    c_path_clear(&p);
    c_path_move(&p, 30, 230); c_path_line(&p, 90, 380); c_path_line(&p, 150, 230); c_path_curve(&p, 180, 100, 250, 400, 280, 250);
    c_paint_stroke(&g, &p, c_matrix_none, &t, C_RGBA(30, 90, 220, 150));
    c_paint_stroke(&g, &p, c_matrix_none, &u, C_RGB(0, 0, 0));
    c_path_clear(&p);
    c_path_rect(&p, 0, 0, 200, 120);
    c_paint_stroke(&g, &p, turn, &s, C_RGB(20, 150, 80));
    c_paint_keep(&keep, &g);
    c_path_clear(&p);
    c_path_circle(&p, 450, 300, 90, 90);
    c_paint_clip(&g, &p, c_matrix_none, 0);
    c_path_clear(&p);
    for (int i = 0; i < 20; i++) c_path_rect(&p, 340, 200 + i * 12.5f, 300, 6);
    c_paint_fill(&g, &p, c_matrix_none, 0, C_RGB(120, 60, 200));
    c_paint_end(&g);
    keep.blend = C_BLEND_MULTIPLY;
    c_path_clear(&p);
    c_path_rect(&p, -100, 280, 2000, 40);
    c_paint_fill(&keep, &p, c_matrix_none, 0, C_RGB(255, 230, 0));
    c_paint_end(&keep);
}

/* every symbol (but "Aa", that is a font's) in every kind, on light and on dark: show icons x 0 <size> out.png */
CTheme c_theme;
static void icons(CWindow *c, int size) {
    static const int syms[] = { C_SYM_GEAR, C_SYM_INFO, C_SYM_USERS, C_SYM_NETWORK, C_SYM_REMOTE, C_SYM_COMPUTER, C_SYM_DESKTOP,
        C_SYM_SYSTEM, C_SYM_BATTERY, C_SYM_APPEARANCE, C_SYM_GLOBE, C_SYM_KEYBOARD, C_SYM_APPS, C_SYM_DOCUMENTS, C_SYM_FOLDER, C_SYM_DOWNLOADS };
    static const CColor colours[] = { C_RGB(142, 146, 160), C_RGB(10, 132, 255), C_RGB(255, 159, 10), C_RGB(10, 132, 255), C_RGB(46, 196, 182),
        C_RGB(88, 86, 214), C_RGB(10, 132, 255), C_RGB(88, 86, 214), C_RGB(52, 199, 89), C_RGB(10, 132, 255), C_RGB(10, 132, 255),
        C_RGB(142, 146, 160), C_RGB(255, 149, 0), C_RGB(230, 70, 110), C_RGB(52, 170, 220), C_RGB(48, 176, 120) };
    int n = (int)(sizeof(syms) / sizeof(syms[0])), step = size + size / 2, half = 5 * step + size / 2;
    canvas(c, n * step + size / 2, 2 * half, 0xFFFAFAFC);
    for (int y = half; y < 2 * half; y++) for (int x = 0; x < c->w; x++) c->pixels[y * c->w + x] = 0xFF1E2028;
    for (int dark = 0; dark < 2; dark++) {
        c_theme.dark = dark;
        for (int k = 0; k < 5; k++)
            for (int i = 0; i < n; i++)
                c_draw_icon(c, size / 2 + i * step, dark * half + size / 2 + k * step, size, syms[i], C_ICON_TILE + k,
                            k == 4 ? (dark ? C_RGB(242, 244, 248) : C_RGB(24, 26, 32)) : colours[i]);
    }
}

extern const char *c_fonts_folder;
int main(int argc, char **argv) {
    CWindow c;
    if (argc < 6) return 2;
    if (getenv("FONTS")) c_fonts_folder = getenv("FONTS");
    if (!strcmp(argv[1], "journey")) {               /* show journey x <seconds> <scale> <out.png>: the waiting picture */
        int sc = atoi(argv[4]) > 0 ? atoi(argv[4]) : 1;
        canvas(&c, 1280 * sc, 800 * sc, 0xFF000000);
        c.w = 1280; c.h = 800; c.scale = sc;
        c_journey_frame(&c, (float)atof(argv[3]));
    } else if (!strcmp(argv[1], "shapes")) shapes(&c);
    else if (!strcmp(argv[1], "icons")) icons(&c, atoi(argv[4]));
#ifdef WITH_PDF
    else if (!strcmp(argv[1], "pdf")) {
        size_t n;
        char why[200] = "";
        unsigned char *d = c_file_load(argv[2], 1u << 30, &n, 0);
        CPdf *pdf = d ? c_pdf_open(d, n, why, sizeof(why)) : 0;
        float scale = strtof(argv[4], 0), w, h;
        int page = atoi(argv[3]);
        if (!pdf) { printf("%s\n", why); return 1; }
        printf("%d pages\n", c_pdf_pages(pdf));
        c_pdf_size(pdf, page, &w, &h);
        canvas(&c, (int)(w * scale + 0.5f), (int)(h * scale + 0.5f), 0xFFFFFFFF);
        c_pdf_draw(pdf, page, &c, 0, 0, scale);
        if (c_pdf_note(pdf)[0]) printf("note: %s\n", c_pdf_note(pdf));
        if (getenv("TEXT")) {
            CPdfText *t = c_pdf_text(pdf, page);
            for (int i = 0; t && i < t->n; i++) { char b[5]; b[c_utf8_encode(b, t->ch[i].code)] = 0; fputs(b, stdout); }
            printf("\n");
        }
    }
#endif
    else if (!strcmp(argv[1], "model")) {           /* show model <file> <turn, degrees> <fine 0/1> <out.png> */
        char why[200] = "";
        CModel *m = c_model_open(argv[2], why, sizeof(why));
        CModelView v;
        CModelInfo i;
        if (!m) { printf("%s\n", why); return 1; }
        c_model_info(m, &i);
        printf("%s: %d points, %d triangles, %d parts, %d pictures, %g x %g x %g %s%s%s\n", i.format, i.points, i.triangles, i.parts, i.pictures,
               i.size[0], i.size[1], i.size[2], i.units, i.note[0] ? " -- " : "", i.note);
        canvas(&c, 640, 480, 0xFFE8EAF0);
        c_model_view_fit(m, &v);
        v.turn += strtof(argv[3], 0) * 3.14159265f / 180;
        c_model_draw(m, &v, &c, 0, 0, 640, 480, atoi(argv[4]));
        c_model_free(m);
    }
    else if (!strcmp(argv[1], "svg")) {              /* show svg <file> x <scale> <out.png> */
        size_t n;
        char why[200] = "";
        char *d = c_file_load(argv[2], 64u << 20, &n, 0);
        CSvg *g = d ? c_svg_load(d, n, why, sizeof(why)) : 0;
        float w, h, k = strtof(argv[4], 0);
        if (!g) { printf("%s\n", why); return 1; }
        c_svg_size(g, &w, &h);
        printf("%g x %g, %d shapes %s\n", w, h, c_svg_count(g), c_svg_note(g));
        canvas(&c, (int)(w * k + 0.5f), (int)(h * k + 0.5f), 0xFFFFFFFF);
        c_svg_draw(g, &c, (CMatrix){k, 0, 0, k, 0, 0});
        c_svg_free(g);
    }
    else return 2;
    return c_image_save(argv[5], c.pixels, c.pw, c.ph) == 0 ? 0 : 1;
}
