/* Browser -- the window: tabs, toolbar with address bar, bookmarks bar, and the page.

   The page is drawn into its own picture ("pg", only the visible part of the page).
   Scrolling moves that picture and draws just the strip that came into view;
   it is then copied into the window below the toolbar. The layout is only made
   again when the page, its size or a picture without a known size changes.

   Loading never blocks: the page, its style sheets and pictures are "fetches"
   that the main loop moves on a bit at a time (net.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <math.h>
#include "browser.h"
#include "js.h"

#define TABS_H 38
#define TOOL_H 44
#define BOOK_H 30
#define MAX_TABS 24
#define HIST 64
#define JOBS 6
#define SEARCH_URL "https://html.duckduckgo.com/html/?q="
#define BOOKMARK_DIR  "/documents/.browser"               /* each person has their own */
#define BOOKMARK_FILE BOOKMARK_DIR "/bookmarks.txt"
#define BOOKMARK_OLD  "/system/browser/bookmarks.txt"     /* where they were up to 0.4.7 */

/* --- Colours of the browser itself (light / dark) ----------------------------- */
typedef struct {
    CColor strip, tab_active, tab_hover, toolbar, pill, pill_focus, text, dim, line, hover, accent, bubble, bubble_text;
} Colors;
static Colors col;

static void load_colors(void) {
    if (c_theme.dark) {
        col = (Colors){C_RGB(32, 33, 36), C_RGB(53, 54, 58), C_RGB(44, 45, 49), C_RGB(53, 54, 58), C_RGB(32, 33, 36),
                       C_RGB(40, 41, 45), C_RGB(232, 234, 237), C_RGB(154, 160, 166), C_RGB(74, 76, 80),
                       C_RGBA(255, 255, 255, 30), c_theme.accent, C_RGB(53, 54, 58), C_RGB(232, 234, 237)};
    } else {
        col = (Colors){C_RGB(222, 225, 230), C_RGB(255, 255, 255), C_RGB(235, 238, 241), C_RGB(255, 255, 255), C_RGB(241, 243, 244),
                       C_RGB(255, 255, 255), C_RGB(32, 33, 36), C_RGB(95, 99, 104), C_RGB(218, 220, 224),
                       C_RGBA(60, 64, 67, 24), c_theme.accent, C_RGB(241, 243, 244), C_RGB(60, 64, 67)};
    }
}

/* --- Tabs --------------------------------------------------------------------- */
typedef struct { char url[2048]; char title[128]; int scroll; } Hist;
enum { NAV_NEW, NAV_HIST, NAV_RELOAD, NAV_REPLACE };

typedef struct Tab {
    char url[2048];                 /* the page shown */
    char title[256];
    Document *doc;
    Layout lay;
    int laid, lay_w, restyle;
    int scroll;
    int want_fragment;
    int restore_scroll;             /* -1 = none */
    Hist hist[HIST];
    int nhist, hpos;
    /* loading the next page */
    CFetch *main;
    char pending_url[2048];
    int pending_kind, pending_hpos;
    int view_source;
    /* this page's style sheets and pictures */
    int css_pending;
    uint64_t css_deadline;
    Image *images, *images_tail;
    Image *favicon;                 /* the site's icon while it loads (kept in icons[] once it is there) */
    int relayout, repaint;
    uint64_t relayout_at, last_layout_ms;
    int secure;                     /* 1 https, 0 http, 2 local (file:, about:) */
    int is_error;                   /* showing our "can't be reached" page */
    char typed[2048];               /* address bar text being edited in this tab */
    int typing;
    uint64_t refresh_at;
    char refresh_url[1024];
    Node *focus;                    /* the page's text field being typed into */
    char *source;                   /* the page's bytes, for "Save Page As" */
    size_t source_len;
    /* the page's JavaScript (js.c) */
    JsPage *js;
    uint64_t js_at;                 /* when it wants to run next (0 = only on events) */
    int js_dirty;                   /* scripts changed the page: lay it out again at js_dirty_at */
    uint64_t js_dirty_at;
} Tab;

static Tab *tabs[MAX_TABS];
static int ntabs, cur;
static char closed_urls[8][2048];
static int nclosed;

/* --- Loading jobs: style sheets and pictures ------------------------------------ */
enum { J_FREE, J_CSS, J_IMG };
typedef struct { int kind; CFetch *f; Tab *tab; Document *doc; int css; Image *img; } Job;
static Job jobs[JOBS];

/* --- Window ------------------------------------------------------------------- */
static CWindow win, pg;            /* pg: the visible part of the page */
static int show_bookbar = 1;
static int f_tab, f_url, f_icon, f_icon_small, f_small, f_letter, f_bubble;
static int hover_tab = -1, hover_close = -1, hover_btn = -1, hover_book = -1;
/* bookmarks bar: renaming one in place, and dragging one to a new spot */
static int ren_book = -1, ren_caret, ren_all;
static char ren_text[128];
static int drag_book = -1, drag_book_to = -1;
static char hover_link[2048];
static int addr_focus, addr_caret, addr_all;
static uint64_t caret_time;
static int caret_on = 1;
static int drag_scroll, drag_offset;
static int mouse_x, mouse_y, down_x, down_y, down_btn;

/* popup menu (right click, <select>) */
typedef struct { int open, x, y, w, n, hover; const char *items[24]; int ids[24]; char store[24][96]; } Popup;
static Popup pop;
static char pop_url[2048];
static Node *pop_node;

/* bookmarks */
typedef struct { char url[1024]; char title[128]; } Bookmark;
static Bookmark books[64];
static int nbooks;

static int dirty_chrome, dirty_page, dirty_all;

static Tab *T(void) { return ntabs ? tabs[cur] : 0; }
static int top_h(void) { return TABS_H + TOOL_H + (show_bookbar ? BOOK_H : 0) + 1; }
static int view_h(void) { int h = win.h - top_h(); return h < 1 ? 1 : h; }

/* where the time goes (written to the system log every 10 s when the browser was slow, to find lag on real PCs) */
static struct { uint64_t since, worst, js, lay, img, draw; int slow, rounds; } perf;

static void navigate(Tab *t, const char *url, int kind);
static void do_layout(Tab *t);
static void set_menus(void);

/* --- Small helpers -------------------------------------------------------------- */
static void copy_str(char *dst, const char *src, int max) { snprintf(dst, max, "%s", src ? src : ""); }

static void host_of(const char *url, char *out, int max) {
    CUrl u;
    if (!c_url_parse(url, &u) && u.host[0]) {
        const char *h = u.host;
        if (!strncmp(h, "www.", 4)) h += 4;
        copy_str(out, h, max);
    } else out[0] = 0;
}

/* text cut to fit width w, with "..." */
static void fit_text(const char *s, int font, int w, char *out, int max) {
    copy_str(out, s, max);
    if (c_text_width(out, font) <= w) return;
    int n = (int)strlen(out);
    while (n > 0) {
        n = c_utf8_prev(out, n);
        out[n] = 0;
        char t[600];
        snprintf(t, sizeof(t), "%s...", out);
        if (c_text_width(t, font) <= w) { copy_str(out, t, max); return; }
    }
    copy_str(out, "...", max);
}

static void html_escape(CBuf *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char ch = s[i];
        if (ch == '<') c_buf_adds(b, "&lt;");
        else if (ch == '>') c_buf_adds(b, "&gt;");
        else if (ch == '&') c_buf_adds(b, "&amp;");
        else if (ch == '"') c_buf_adds(b, "&quot;");
        else if (ch) c_buf_addc(b, ch);
    }
}
static void buf_text(CBuf *b, const char *s) { html_escape(b, s, strlen(s)); }   /* a text of our own pages */

static char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    CBuf b = {0};
    char tmp[16384];
    size_t k;
    while ((k = fread(tmp, 1, sizeof(tmp), f)) > 0) c_buf_add(&b, tmp, k);
    fclose(f);
    c_buf_addc(&b, 0);
    *n = b.len - 1;
    return b.data;
}

static CColor letter_color(const char *s) {
    static const CColor c[] = {C_RGB(66, 133, 244), C_RGB(219, 68, 55), C_RGB(244, 160, 0), C_RGB(15, 157, 88),
                               C_RGB(171, 71, 188), C_RGB(0, 172, 193), C_RGB(255, 112, 67), C_RGB(92, 107, 192)};
    unsigned h = 0;
    for (; *s; s++) h = h * 31 + (unsigned char)*s;
    return c[h % 8];
}

/* --- Pictures ------------------------------------------------------------------- */
static Tab *img_owner;
static Image *orphans;

/* data:image/png;base64,.... -> bytes */
static unsigned char *data_url(const char *url, size_t *n) {
    const char *comma = strchr(url, ',');
    if (!comma) return 0;
    int base64 = 0;
    for (const char *p = url; p < comma; p++) if (!strncmp(p, ";base64", 7)) base64 = 1;
    const char *s = comma + 1;
    size_t L = strlen(s);
    if (base64) return c_base64_decode(s, L, n);            /* (the SDK's) */
    unsigned char *out = malloc(L + 1);
    if (!out) return 0;
    size_t o = 0;
    {
        for (; *s; s++) {
            if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
                char h[3] = {s[1], s[2], 0};
                out[o++] = (unsigned char)strtol(h, 0, 16);
                s += 2;
            } else out[o++] = (unsigned char)*s;
        }
    }
    *n = o;
    return out;
}

Image *image_get(const char *url) {
    Tab *t = img_owner;
    Image *list = t ? t->images : orphans;
    for (Image *i = list; i; i = i->next) if (!strcmp(i->url, url)) return i;
    Image *im = calloc(1, sizeof(Image));
    if (!im) return 0;
    im->url = strdup(url);
    im->state = IMG_WAITING;
    if (!strncmp(url, "data:", 5)) {
        size_t n;
        unsigned char *d = data_url(url, &n);
        im->state = d && image_decode(d, n, im) == 0 ? IMG_OK : IMG_FAILED;
        free(d);
    } else if (!strncmp(url, "file:", 5)) {
        CUrl u;
        size_t n;
        char *d = c_url_parse(url, &u) ? 0 : read_file(u.path, &n);
        im->state = d && image_decode((unsigned char *)d, n, im) == 0 ? IMG_OK : IMG_FAILED;
        free(d);
    } else if (strncmp(url, "http:", 5) && strncmp(url, "https:", 6)) im->state = IMG_FAILED;
    /* pictures are kept in page order (the first ones load first) */
    if (t) {
        if (t->images_tail) t->images_tail->next = im; else t->images = im;
        t->images_tail = im;
    } else { im->next = orphans; orphans = im; }
    return im;
}

static void free_images(Image *im) {
    while (im) {
        Image *n = im->next;
        image_free_pixels(im);
        free(im->scaled);
        free(im->url);
        free(im);
        im = n;
    }
}

/* --- Bookmarks -------------------------------------------------------------------- */
static void load_bookmarks(void) {
    size_t n;
    char *d = read_file(BOOKMARK_FILE, &n);
    if (!d) d = read_file(BOOKMARK_OLD, &n);
    nbooks = 0;
    if (!d) {
        /* first start: a few useful places */
        static const char *def[][2] = {
            {"about:start", "Start"},                        /* (the names: in the language of the first start) */
            {"https://en.wikipedia.org/wiki/Hummingbird", "Wikipedia"},
            {"https://html.duckduckgo.com/html/", "DuckDuckGo"},
            {"http://info.cern.ch/hypertext/WWW/TheProject.html", "First website"},
        };
        for (int i = 0; i < 4; i++) { copy_str(books[i].url, def[i][0], 1024); copy_str(books[i].title, c_tr(def[i][1]), 128); }
        nbooks = 4;
        return;
    }
    char *line = d;
    while (line && *line && nbooks < 64) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *tab = strchr(line, '\t');
        if (tab) {
            *tab = 0;
            copy_str(books[nbooks].url, line, 1024);
            copy_str(books[nbooks].title, tab + 1, 128);
            nbooks++;
        }
        line = nl ? nl + 1 : 0;
    }
    free(d);
}

static void save_bookmarks(void) {
    mkdir(BOOKMARK_DIR, 0755);
    FILE *f = fopen(BOOKMARK_FILE, "w");
    if (!f) { c_notify("Could not save the bookmarks"); return; }
    for (int i = 0; i < nbooks; i++) fprintf(f, "%s\t%s\n", books[i].url, books[i].title);
    fclose(f);
}

static void rename_finish(int keep) {
    if (ren_book < 0) return;
    if (keep && ren_book < nbooks) {
        char *p = ren_text;
        while (*p == ' ') p++;
        if (*p) { copy_str(books[ren_book].title, p, sizeof(books[ren_book].title)); save_bookmarks(); }
    }
    ren_book = -1;
    dirty_chrome = 1;
}

/* bookmark "from" goes in front of what is now at "to" (to == nbooks: to the end) */
static void move_bookmark(int from, int to) {
    if (from < 0 || from >= nbooks || to < 0 || to > nbooks || to == from || to == from + 1) return;
    Bookmark b = books[from];
    memmove(&books[from], &books[from + 1], sizeof(Bookmark) * (nbooks - from - 1));
    if (to > from) to--;
    memmove(&books[to + 1], &books[to], sizeof(Bookmark) * (nbooks - 1 - to));
    books[to] = b;
    save_bookmarks();
}

static int bookmark_index(const char *url) {
    for (int i = 0; i < nbooks; i++) if (!strcmp(books[i].url, url)) return i;
    return -1;
}

static void toggle_bookmark(void) {
    Tab *t = T();
    if (!t || !t->url[0]) return;
    int i = bookmark_index(t->url);
    if (i >= 0) {
        memmove(&books[i], &books[i + 1], sizeof(Bookmark) * (nbooks - i - 1));
        nbooks--;
        c_notify("Bookmark removed");
    } else {
        if (nbooks >= 64) { c_notify("Too many bookmarks (64 at most)"); return; }
        copy_str(books[nbooks].url, t->url, 1024);
        char host[256];
        host_of(t->url, host, sizeof(host));
        copy_str(books[nbooks].title, t->title[0] ? t->title : host, 128);
        nbooks++;
        c_notify("Bookmark added");
    }
    save_bookmarks();
    set_menus();
    dirty_chrome = 1;
}

/* --- Built-in pages ------------------------------------------------------------------- */
static const char *page_css =
    "<style>body{font-family:Inter,sans-serif;margin:0;color:#202124;background:#fff}"
    ".wrap{max-width:640px;margin:0 auto;padding:56px 24px}"
    "h1{font-size:30px;font-weight:600;margin:0 0 8px}"
    "p{color:#5f6368;line-height:1.5}"
    "a{color:#1a73e8;text-decoration:none}"
    ".tiles{margin-top:28px}"
    ".tile{display:inline-block;width:112px;margin:0 8px 16px 0;text-align:center;vertical-align:top}"
    ".dot{display:block;width:48px;height:48px;line-height:48px;border-radius:24px;margin:0 auto 8px;color:#fff;font-weight:600;font-size:20px}"
    ".tile span{color:#202124;font-size:13px}.tile .dot{color:#fff}"
    "code{background:#f1f3f4;padding:2px 5px;border-radius:4px;font-family:monospace}"
    ".box{background:#f8f9fa;border:1px solid #dadce0;border-radius:12px;padding:16px 20px;margin-top:24px}"
    "li{margin:6px 0;color:#3c4043}"
    "</style>";

static void site_name(const char *url, char *out, int max);
static const char *start_css =
    "<style>body{font-family:Inter,sans-serif;margin:0;color:#202124;background:#fff}"
    ".hero{max-width:584px;margin:0 auto;padding:96px 24px 40px;text-align:center}"
    ".hi{font-size:34px;font-weight:600;margin:0 0 28px;letter-spacing:-0.5px}"
    ".sb{background:#f1f3f4;border-radius:24px;padding:0 22px;text-align:left}"
    ".q{width:100%;height:48px;border:0;background:#f1f3f4;font-size:16px;color:#202124}"
    ".tiles{margin-top:36px;text-align:center}"
    ".tile{display:inline-block;width:104px;margin:0 4px 12px;padding:14px 0 10px;border-radius:12px;text-align:center;"
    "vertical-align:top;color:#202124;text-decoration:none}"
    ".tile .ic{display:block;width:48px;height:48px;line-height:48px;border-radius:24px;margin:0 auto 10px;color:#fff;"
    "font-weight:600;font-size:21px}"
    ".tile .nm{display:block;font-size:13px;color:#3c4043}"
    ".note{margin:28px auto 0;font-size:13px;color:#80868b;line-height:1.5}"
    ".note a{color:#1a73e8;text-decoration:none}"
    "</style>";

static void start_page(CBuf *b) {
    c_buf_adds(b, "<!DOCTYPE html><html><head><title>");
    buf_text(b, c_tr("New Tab"));
    c_buf_adds(b, "</title>");
    c_buf_adds(b, start_css);
    time_t now = time(0);
    struct tm *tm = localtime(&now);
    int h = tm ? tm->tm_hour : 12;
    const char *hi = c_tr(h >= 5 && h < 12 ? "Good morning" : h >= 12 && h < 18 ? "Good afternoon" : "Good evening");
    c_buf_adds(b, "</head><body><div class=hero><h1 class=hi>");
    c_buf_adds(b, hi);
    c_buf_adds(b, "</h1><form action=\"about:start\" method=get><div class=sb>"
                "<input class=q name=q placeholder=\"");
    buf_text(b, c_tr("Search the web or type an address"));
    c_buf_adds(b, "\"></div></form><div class=tiles>");
    for (int i = 0; i < nbooks; i++) {
        if (!strcmp(books[i].url, "about:start")) continue;
        char t[8] = "?";
        char site[256];
        site_name(books[i].url, site, sizeof(site));
        const char *s = site[0] ? site : books[i].title;
        if (*s) { const char *p = s; int ch = c_utf8_decode(&p); t[c_utf8_encode(t, toupper(ch < 128 ? ch : ch))] = 0; }
        char cl[16];
        CColor c = letter_color(site[0] ? site : books[i].title);
        snprintf(cl, sizeof(cl), "#%06x", (unsigned)(c & 0xFFFFFF));
        c_buf_adds(b, "<a class=tile href=\"");
        html_escape(b, books[i].url, strlen(books[i].url));
        c_buf_adds(b, "\"><span class=ic style=\"background:");
        c_buf_adds(b, cl);
        c_buf_adds(b, "\">");
        html_escape(b, t, strlen(t));
        c_buf_adds(b, "</span><span class=nm>");
        char fit[64];
        copy_str(fit, books[i].title, 18);
        if (strlen(books[i].title) > 17) strcat(fit, "...");
        html_escape(b, fit, strlen(fit));
        c_buf_adds(b, "</span></a>");
    }
    c_buf_adds(b, "</div><p class=note>");
    buf_text(b, c_tr("Pages are shown without JavaScript: Wikipedia, news and simple sites work well; "
                     "apps like YouTube or Google Maps do not."));
    c_buf_adds(b, " <a href=\"about:browser\">");
    buf_text(b, c_tr("More about it"));
    c_buf_adds(b, "</a></p></div></body></html>");
}

static void about_page(CBuf *b) {
    /* (the texts one by one, so that each can be translated) */
    static const char *const works[] = {
        "HTML and CSS: text, fonts, colours, boxes, floats, tables, flexbox, simple grids",
        "Pictures: PNG, JPEG and GIF (first frame)",
        "Links, tabs, history, bookmarks, simple forms and searches",
        "HTTPS with real certificate checks",
        "Downloads go to the Downloads folder"};
    static const char *const not_yet[] = {
        "JavaScript: pages that need it stay empty or look broken (YouTube, Google Maps, web apps)",
        "Videos, sound, SVG pictures, web fonts and animations",
        "Logging in to most sites"};
    c_buf_adds(b, "<!DOCTYPE html><html><head><title>");
    buf_text(b, c_tr("About Browser"));
    c_buf_adds(b, "</title>");
    c_buf_adds(b, page_css);
    c_buf_adds(b, "</head><body><div class=wrap><h1>");
    buf_text(b, c_tr("Browser for Colibri OS"));
    c_buf_adds(b, "</h1><p>");
    buf_text(b, c_tr("Version 1.0. Built from scratch: its own HTML, CSS and layout engine, HTTP, and HTTPS with BearSSL."));
    c_buf_adds(b, "</p><div class=box><b>");
    buf_text(b, c_tr("What works"));
    c_buf_adds(b, "</b><ul>");
    for (size_t i = 0; i < sizeof(works) / sizeof(works[0]); i++) { c_buf_adds(b, "<li>"); buf_text(b, c_tr(works[i])); c_buf_adds(b, "</li>"); }
    c_buf_adds(b, "</ul></div><div class=box><b>");
    buf_text(b, c_tr("What does not work"));
    c_buf_adds(b, "</b><ul>");
    for (size_t i = 0; i < sizeof(not_yet) / sizeof(not_yet[0]); i++) { c_buf_adds(b, "<li>"); buf_text(b, c_tr(not_yet[i])); c_buf_adds(b, "</li>"); }
    c_buf_adds(b, "</ul></div></div></body></html>");
}

static void error_page(CBuf *b, const char *url, const char *why, const char *detail) {
    c_buf_adds(b, "<!DOCTYPE html><html><head><title>");
    char host[256];
    host_of(url, host, sizeof(host));
    html_escape(b, host[0] ? host : url, strlen(host[0] ? host : url));
    c_buf_adds(b, "</title>");
    c_buf_adds(b, page_css);
    c_buf_adds(b, "</head><body><div class=wrap><h1>");
    buf_text(b, c_tr("This site can't be reached"));
    c_buf_adds(b, "</h1><p>");
    buf_text(b, c_tr(why));                              /* (net.c's are translated already: stays) */
    c_buf_adds(b, "</p><p style=\"font-size:13px\">");
    html_escape(b, url, strlen(url));
    c_buf_adds(b, "</p><p><a href=\"");
    html_escape(b, url, strlen(url));
    c_buf_adds(b, "\">");
    buf_text(b, c_tr("Try again"));
    c_buf_adds(b, "</a></p>");
    if (detail && detail[0]) {
        /* the facts, for a photo of the screen when something goes wrong */
        c_buf_adds(b, "<div style=\"margin-top:28px;padding:12px 16px;background:#f1f3f4;border-radius:8px;font-size:12px;color:#5f6368\">"
                    "<b>");
        buf_text(b, c_tr("Details"));
        c_buf_adds(b, "</b><br>");
        for (const char *p = detail; *p;) {
            const char *nl = strchr(p, '\n');
            size_t n = nl ? (size_t)(nl - p) : strlen(p);
            html_escape(b, p, n);
            if (nl) c_buf_adds(b, "<br>");
            p += n + (nl ? 1 : 0);
        }
        c_buf_adds(b, "</div>");
    }
    c_buf_adds(b, "</div></body></html>");
}

static void text_page(CBuf *b, const char *title, const char *text, size_t n) {
    c_buf_adds(b, "<!DOCTYPE html><html><head><title>");
    html_escape(b, title, strlen(title));
    c_buf_adds(b, "</title></head><body style=\"margin:8px\"><pre style=\"white-space:pre-wrap;word-wrap:break-word;font-size:13px\">");
    html_escape(b, text, n);
    c_buf_adds(b, "</pre></body></html>");
}

static void folder_page(CBuf *b, const char *path) {
    c_buf_adds(b, "<!DOCTYPE html><html><head><title>");
    html_escape(b, path, strlen(path));
    c_buf_adds(b, "</title>");
    c_buf_adds(b, page_css);
    c_buf_adds(b, "</head><body><div class=wrap><h1>");
    {
        char t[600];
        snprintf(t, sizeof(t), c_tr("Index of %s"), path);
        buf_text(b, t);
    }
    c_buf_adds(b, "</h1><ul>");
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char full[1200];
            snprintf(full, sizeof(full), "file://%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/", e->d_name);
            c_buf_adds(b, "<li><a href=\"");
            html_escape(b, full, strlen(full));
            c_buf_adds(b, "\">");
            html_escape(b, e->d_name, strlen(e->d_name));
            c_buf_adds(b, "</a></li>");
        }
        closedir(d);
    }
    c_buf_adds(b, "</ul></div></body></html>");
}

/* --- Tabs: create, close ------------------------------------------------------------- */
static void cancel_jobs(Tab *t) {
    for (int i = 0; i < JOBS; i++)
        if (jobs[i].kind && jobs[i].tab == t) {
            c_fetch_free(jobs[i].f);
            if (jobs[i].kind == J_IMG && jobs[i].img && jobs[i].img->state == IMG_LOADING) jobs[i].img->state = IMG_WAITING;
            memset(&jobs[i], 0, sizeof(Job));
        }
}

static void drop_page(Tab *t) {
    if (t->js) { js_page_free(t->js); t->js = 0; }    /* before the document it points into */
    t->js_dirty = 0;
    cancel_jobs(t);
    if (t->laid) layout_free(&t->lay);
    memset(&t->lay, 0, sizeof(t->lay));
    t->laid = 0;
    if (t->doc) {
        /* text typed into fields was malloc'd */
        doc_free(t->doc);
    }
    t->doc = 0;
    free_images(t->images);
    t->images = t->images_tail = 0;
    t->favicon = 0;
    t->focus = 0;
    t->css_pending = 0;
    t->refresh_at = 0;
}

static Tab *new_tab(const char *url, int activate) {
    if (ntabs >= MAX_TABS) { c_notify("Too many tabs"); return 0; }
    Tab *t = calloc(1, sizeof(Tab));
    if (!t) return 0;
    t->restore_scroll = -1;
    t->hpos = -1;
    int at = ntabs ? cur + 1 : 0;
    memmove(&tabs[at + 1], &tabs[at], sizeof(Tab *) * (ntabs - at));
    tabs[at] = t;
    ntabs++;
    if (activate) cur = at;
    else if (at <= cur && ntabs > 1) cur++;
    navigate(t, url ? url : "about:start", NAV_NEW);
    if (activate && (!url || !strcmp(url, "about:start"))) {
        addr_focus = 1;
        addr_all = 1;
        t->typed[0] = 0;
        t->typing = 1;
        addr_caret = 0;
    }
    dirty_all = 1;
    return t;
}

static void close_tab(int i) {
    if (i < 0 || i >= ntabs) return;
    Tab *t = tabs[i];
    if (t->url[0] && strcmp(t->url, "about:start")) {
        memmove(closed_urls[1], closed_urls[0], sizeof(closed_urls[0]) * 7);
        copy_str(closed_urls[0], t->url, 2048);
        if (nclosed < 8) nclosed++;
    }
    if (t->main) c_fetch_free(t->main);
    drop_page(t);
    free(t->source);
    free(t);
    memmove(&tabs[i], &tabs[i + 1], sizeof(Tab *) * (ntabs - i - 1));
    ntabs--;
    if (!ntabs) exit(0);                    /* last tab closed: the window goes too */
    if (cur > i || cur >= ntabs) cur = cur > 0 ? cur - 1 : 0;
    addr_focus = 0;
    dirty_all = 1;
}

static void select_tab(int i) {
    if (i < 0 || i >= ntabs || i == cur) return;
    cur = i;
    addr_focus = T()->typing;
    hover_link[0] = 0;
    Tab *t = T();
    if (t->doc && (!t->laid || t->lay_w != win.w || t->js_dirty)) { t->restyle = 1; t->js_dirty = 0; do_layout(t); }
    dirty_all = 1;
}

/* --- Pages: showing a document ------------------------------------------------------------ */
static void scroll_clamp(Tab *t) {
    int max = t->laid ? t->lay.height - view_h() : 0;
    if (t->scroll > max) t->scroll = max;
    if (t->scroll < 0) t->scroll = 0;
}

static void scroll_to_fragment(Tab *t) {
    CUrl u;
    if (!t->doc || c_url_parse(t->url, &u) || !u.fragment[0]) { t->want_fragment = 0; return; }
    Node *n = doc_find_id(t->doc->root, u.fragment);
    if (n) { t->scroll = n->y; scroll_clamp(t); }
    t->want_fragment = 0;
}

static void do_layout(Tab *t) {
    if (!t->doc) return;
    uint64_t t0 = c_millis();
    img_owner = t;
    if (t->restyle || !t->laid) css_compute(t->doc, win.w);
    t->restyle = 0;
    if (t->laid) layout_free(&t->lay);
    memset(&t->lay, 0, sizeof(t->lay));
    layout_document(t->doc, &t->lay, win.w, view_h());
    img_owner = 0;
    t->laid = 1;
    t->lay_w = win.w;
    t->relayout = 0;
    t->last_layout_ms = c_millis() - t0;
    perf.lay += t->last_layout_ms;
    if (t->js) js_layout_done(t->js);
    if (t->restore_scroll >= 0) { t->scroll = t->restore_scroll; t->restore_scroll = -1; }
    if (t->want_fragment) scroll_to_fragment(t);
    scroll_clamp(t);
    if (t == T()) dirty_page = 1;
}

/* a script asks for sizes after changing the page: lay it out now */
static void js_relayout(void *arg) {
    Tab *t = arg;
    t->restyle = 1;
    t->js_dirty = 0;
    do_layout(t);
}

static void mark_checked(Node *n) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type != N_ELEMENT) continue;
        if ((c->tag == T_INPUT && node_attr(c, "checked")) || (c->tag == T_OPTION && node_attr(c, "selected"))) c->flags |= NF_CHECKED;
        mark_checked(c);
    }
}

/* the new page is here: show it (the address and history change now, like Chrome) */
static void glide_stop(void);
static void aa_pill(float x, float y, float w, float h, uint32_t color);
static void request_icon(Tab *t, const char *url);
static void icon_put(const char *url, Image *im);
static void commit(Tab *t, const char *url, char *html, size_t len, Image *preset) {
    if (t == T()) glide_stop();
    drop_page(t);
    if (t->pending_kind == NAV_NEW) {
        if (t->hpos >= 0 && t->hpos < t->nhist) t->hist[t->hpos].scroll = t->scroll;
        if (t->hpos + 1 >= HIST) { memmove(&t->hist[0], &t->hist[1], sizeof(Hist) * (HIST - 1)); t->hpos--; }
        t->hpos++;
        t->nhist = t->hpos + 1;
        t->scroll = 0;
    } else if (t->pending_kind == NAV_HIST) {
        t->hpos = t->pending_hpos;
        t->restore_scroll = t->hist[t->hpos].scroll;
    } else if (t->pending_kind == NAV_RELOAD) {
        t->restore_scroll = t->scroll;
    } else t->scroll = 0;
    if (t->hpos < 0) { t->hpos = 0; t->nhist = 1; }
    copy_str(t->hist[t->hpos].url, url, 2048);
    copy_str(t->url, url, sizeof(t->url));
    t->secure = !strncmp(url, "https:", 6) ? 1 : !strncmp(url, "http:", 5) ? 0 : 2;
    if (!strncmp(url, "view-source:", 12)) t->secure = !strncmp(url + 12, "https:", 6) ? 1 : 0;
    t->typing = 0;
    t->is_error = 0;
    if (t == T()) addr_focus = 0;
    free(t->source);
    t->source = malloc(len + 1);
    if (t->source) { memcpy(t->source, html, len); t->source[len] = 0; t->source_len = len; }
    if (preset) { t->images = t->images_tail = preset; }
    img_owner = t;
    t->doc = html_parse(html, len, url);
    img_owner = 0;
    if (!t->doc) { t->title[0] = 0; dirty_all = 1; return; }
    mark_checked(t->doc->root);
    /* scripts start after the page is shown (pump runs them) */
    if (js_page_has_scripts(t->doc)) {
        t->js = js_page_new(t->doc, url);
        js_set_layout_hook(t->js, js_relayout, t);
        t->js_at = c_millis();
    }
    if (t->doc->title[0]) copy_str(t->title, t->doc->title, sizeof(t->title));
    else host_of(url, t->title, sizeof(t->title));
    if (!t->title[0]) copy_str(t->title, url, sizeof(t->title));
    copy_str(t->hist[t->hpos].title, t->title, sizeof(t->hist[0].title));
    request_icon(t, url);
    /* style sheets from files right away, from the web through jobs */
    t->css_pending = 0;
    for (int i = 0; i < t->doc->ncss; i++) {
        if (!t->doc->css[i].url || t->doc->css[i].text) continue;
        if (!strncmp(t->doc->css[i].url, "file:", 5)) {
            CUrl u;
            size_t n;
            if (!c_url_parse(t->doc->css[i].url, &u)) t->doc->css[i].text = read_file(u.path, &n);
        } else if (!strncmp(t->doc->css[i].url, "http", 4)) t->css_pending++;
    }
    t->css_deadline = c_millis() + 6000;
    t->want_fragment = strchr(url, '#') != 0;
    if (t->doc->has_refresh && t->doc->refresh_url[0]) {
        char abs[1024];
        c_url_resolve(url, t->doc->refresh_url, abs, sizeof(abs));
        if (strcmp(abs, url)) { copy_str(t->refresh_url, abs, sizeof(t->refresh_url)); t->refresh_at = c_millis() + 1000; }
    }
    if (!t->css_pending) do_layout(t);
    if (t == T()) c_window_title(&win, t->title);
    dirty_all = 1;
}

static void commit_error(Tab *t, const char *url, const char *why, const char *detail) {
    CBuf b = {0};
    error_page(&b, url, why, detail);
    c_buf_addc(&b, 0);
    commit(t, url, b.data, b.len - 1, 0);
    c_buf_free(&b);
    t->is_error = 1;
}

static void commit_html(Tab *t, const char *url, CBuf *b) {
    c_buf_addc(b, 0);
    commit(t, url, b->data, b->len - 1, 0);
    c_buf_free(b);
}

static void save_download(const char *url, char *data, size_t n) {
    mkdir("/downloads", 0755);
    CUrl u;
    char name[256] = "download";
    if (!c_url_parse(url, &u)) {
        char path[2048];
        copy_str(path, u.path, sizeof(path));
        char *q = strchr(path, '?');
        if (q) *q = 0;
        char *slash = strrchr(path, '/');
        if (slash && slash[1]) copy_str(name, slash + 1, sizeof(name));
    }
    for (char *p = name; *p; p++) if (*p == '/' || *p == '\\' || *p == ':' || (unsigned char)*p < 32) *p = '_';
    char full[400];
    snprintf(full, sizeof(full), "/downloads/%s", name);
    struct stat st;
    for (int i = 2; i < 100 && stat(full, &st) == 0; i++) {
        char base[256], ext[64] = "";
        copy_str(base, name, sizeof(base));
        char *dot = strrchr(base, '.');
        if (dot && dot != base) { copy_str(ext, dot, sizeof(ext)); *dot = 0; }
        snprintf(full, sizeof(full), "/downloads/%s (%d)%s", base, i, ext);
    }
    FILE *f = fopen(full, "wb");
    char msg[480];
    if (!f) { snprintf(msg, sizeof(msg), c_tr("Could not save %s"), name); c_notify(msg); return; }
    fwrite(data, 1, n, f);
    fclose(f);
    snprintf(msg, sizeof(msg), c_tr("Downloaded %s to Downloads"), full + 11);
    c_notify(msg);
}

/* the page's own fetch finished */
static void main_done(Tab *t) {
    CFetch *f = t->main;
    t->main = 0;
    const char *url = c_fetch_url(f);
    char shown[2100];
    if (t->view_source) snprintf(shown, sizeof(shown), "view-source:%s", url);
    else copy_str(shown, url, sizeof(shown));
    if (!c_fetch_ok(f)) {
        commit_error(t, shown, c_fetch_error(f), c_fetch_detail(f));
        c_fetch_free(f);
        return;
    }
    size_t n;
    char *body = c_fetch_body(f, &n);
    const char *type = c_fetch_type(f);
    char title[256];
    host_of(url, title, sizeof(title));
    if (t->view_source) {
        CBuf b = {0};
        text_page(&b, url, body, n);
        commit_html(t, shown, &b);
    } else if (!type[0] || str_istr(type, "html") || str_istr(type, "xml")) {
        commit(t, url, body, n, 0);
    } else if (str_ieqn(type, "image/", 6)) {
        Image *im = calloc(1, sizeof(Image));
        if (im) {
            im->url = strdup(url);
            im->state = image_decode((unsigned char *)body, n, im) == 0 ? IMG_OK : IMG_FAILED;
        }
        CBuf b = {0};
        c_buf_adds(&b, "<!DOCTYPE html><html><head><title>");
        const char *slash = strrchr(url, '/');
        html_escape(&b, slash ? slash + 1 : url, strlen(slash ? slash + 1 : url));
        c_buf_adds(&b, "</title></head><body style=\"margin:0;background:#0e0e0e;text-align:center\"><img style=\"max-width:100%\" src=\"");
        html_escape(&b, url, strlen(url));
        c_buf_adds(&b, "\"></body></html>");
        c_buf_addc(&b, 0);
        commit(t, url, b.data, b.len - 1, im);
        c_buf_free(&b);
    } else if (str_ieqn(type, "text/", 5) || str_istr(type, "json") || str_istr(type, "javascript")) {
        CBuf b = {0};
        text_page(&b, title, body, n);
        commit_html(t, url, &b);
    } else {
        save_download(url, body, n);
        if (!t->doc) { CBuf b = {0}; start_page(&b); commit_html(t, "about:start", &b); }
        dirty_all = 1;
    }
    c_fetch_free(f);
}

/* go to an address (already a full URL) */
static void navigate_post(Tab *t, const char *url, int kind, const char *post, size_t post_len, const char *post_type) {
    if (t->main) { c_fetch_free(t->main); t->main = 0; }
    t->pending_kind = kind;
    t->view_source = 0;
    t->refresh_at = 0;
    copy_str(t->pending_url, url, sizeof(t->pending_url));
    hover_link[0] = 0;
    /* only the #part changes: no loading */
    if (kind == NAV_NEW && t->doc && strchr(url, '#')) {
        size_t a = strcspn(url, "#"), b = strcspn(t->url, "#");
        if (a == b && !strncmp(url, t->url, a) && !post) {
            if (t->hpos >= 0) t->hist[t->hpos].scroll = t->scroll;
            if (t->hpos + 1 < HIST) { t->hpos++; t->nhist = t->hpos + 1; }
            copy_str(t->hist[t->hpos].url, url, 2048);
            copy_str(t->hist[t->hpos].title, t->title, sizeof(t->hist[0].title));
            copy_str(t->url, url, sizeof(t->url));
            t->want_fragment = 1;
            scroll_to_fragment(t);
            t->typing = 0;
            addr_focus = 0;
            dirty_all = 1;
            return;
        }
    }
    if (!strncmp(url, "about:", 6)) {
        CBuf b = {0};
        if (!strcmp(url, "about:browser")) about_page(&b);
        else if (!strcmp(url, "about:blank")) c_buf_adds(&b, "<html><head><title>about:blank</title></head><body></body></html>");
        else { start_page(&b); url = "about:start"; }
        commit_html(t, url, &b);
        return;
    }
    if (!strncmp(url, "view-source:", 12)) {
        t->view_source = 1;
        url += 12;
        if (!strncmp(url, "file:", 5)) {
            CUrl u;
            size_t n;
            char *d = c_url_parse(url, &u) ? 0 : read_file(u.path, &n);
            CBuf b = {0};
            if (d) text_page(&b, url, d, n); else error_page(&b, url, c_tr("The file was not found"), 0);
            free(d);
            char shown[2100];
            snprintf(shown, sizeof(shown), "view-source:%s", url);
            commit_html(t, shown, &b);
            return;
        }
    }
    if (!strncmp(url, "file:", 5)) {
        CUrl u;
        if (c_url_parse(url, &u)) return;
        struct stat st;
        CBuf b = {0};
        if (stat(u.path, &st) == 0 && S_ISDIR(st.st_mode)) { folder_page(&b, u.path); commit_html(t, url, &b); return; }
        size_t n;
        char *d = read_file(u.path, &n);
        if (!d) { error_page(&b, url, c_tr("The file was not found"), 0); commit_html(t, url, &b); return; }
        if (c_ends_with(u.path, ".html") || c_ends_with(u.path, ".htm") || c_ends_with(u.path, ".xhtml")) commit(t, url, d, n, 0);
        else if (c_ends_with(u.path, ".png") || c_ends_with(u.path, ".jpg") || c_ends_with(u.path, ".jpeg") || c_ends_with(u.path, ".gif")) {
            c_buf_adds(&b, "<!DOCTYPE html><html><head><title>");
            const char *slash = strrchr(u.path, '/');
            html_escape(&b, slash ? slash + 1 : u.path, strlen(slash ? slash + 1 : u.path));
            c_buf_adds(&b, "</title></head><body style=\"margin:0;background:#0e0e0e;text-align:center\"><img style=\"max-width:100%\" src=\"");
            html_escape(&b, url, strlen(url));
            c_buf_adds(&b, "\"></body></html>");
            commit_html(t, url, &b);
        } else {
            const char *slash = strrchr(u.path, '/');
            text_page(&b, slash ? slash + 1 : u.path, d, n);
            commit_html(t, url, &b);
        }
        free(d);
        return;
    }
    if (!strncmp(url, "javascript:", 11)) { c_notify("This link needs JavaScript, which the browser does not have"); return; }
    if (!strncmp(url, "mailto:", 7) || !strncmp(url, "tel:", 4)) { c_notify("E-mail and phone links are not supported"); return; }
    if (strncmp(url, "http:", 5) && strncmp(url, "https:", 6)) {
        CBuf b = {0};
        error_page(&b, url, c_tr("This kind of address is not supported"), 0);
        commit_html(t, url, &b);
        return;
    }
    t->main = post ? c_fetch_post(url, post, post_len, post_type) : c_fetch_start(url);
    dirty_chrome = 1;
}

static void navigate(Tab *t, const char *url, int kind) { navigate_post(t, url, kind, 0, 0, 0); }

/* what was typed into the address bar -> a URL (or a search) */
static void address_to_url(const char *typed, char *out, int max) {
    char s[2048];
    copy_str(s, typed, sizeof(s));
    char *p = str_trim(s);
    if (!*p) { out[0] = 0; return; }
    if (strstr(p, "://") || !strncmp(p, "about:", 6) || !strncmp(p, "file:", 5) || !strncmp(p, "view-source:", 12) || !strncmp(p, "data:", 5)) {
        copy_str(out, p, max);
        return;
    }
    if (p[0] == '/') { snprintf(out, max, "file://%s", p); return; }
    int has_space = strchr(p, ' ') != 0;
    const char *slash = strchr(p, '/');
    size_t hostlen = slash ? (size_t)(slash - p) : strlen(p);
    int dot = 0;
    for (size_t i = 0; i < hostlen; i++) if (p[i] == '.') dot = 1;
    int localhost = !strncmp(p, "localhost", 9);
    if (!has_space && ((dot && hostlen > 2 && p[hostlen - 1] != '.') || localhost)) {
        /* the home network (192.168.x.x, 10.x, name.local, localhost) usually has no HTTPS: plain http there */
        char host[256];
        size_t hl = hostlen < sizeof(host) ? hostlen : sizeof(host) - 1;
        memcpy(host, p, hl);
        host[hl] = 0;
        host[strcspn(host, ":")] = 0;
        int ip = host[0] != 0;
        for (char *q = host; *q; q++) if (!(isdigit((unsigned char)*q) || *q == '.')) ip = 0;
        int local = ip || localhost || c_ends_with(host, ".local") || c_ends_with(host, ".lan") || c_ends_with(host, ".home");
        snprintf(out, max, "%s%s", local ? "http://" : "https://", p);
        return;
    }
    CBuf b = {0};
    c_buf_adds(&b, SEARCH_URL);
    c_url_encode_component(p, &b);
    c_buf_addc(&b, 0);
    copy_str(out, b.data, max);
    c_buf_free(&b);
}

static void go_typed(void) {
    Tab *t = T();
    if (!t) return;
    char url[2048];
    address_to_url(t->typed, url, sizeof(url));
    if (!url[0]) return;
    t->typing = 0;
    addr_focus = 0;
    navigate(t, url, NAV_NEW);
    dirty_all = 1;
}

static void go_back(void) {
    Tab *t = T();
    if (!t || t->hpos <= 0) return;
    t->hist[t->hpos].scroll = t->scroll;
    t->pending_hpos = t->hpos - 1;
    navigate(t, t->hist[t->hpos - 1].url, NAV_HIST);
}

static void go_forward(void) {
    Tab *t = T();
    if (!t || t->hpos + 1 >= t->nhist) return;
    t->hist[t->hpos].scroll = t->scroll;
    t->pending_hpos = t->hpos + 1;
    navigate(t, t->hist[t->hpos + 1].url, NAV_HIST);
}

static void reload(void) {
    Tab *t = T();
    if (!t) return;
    if (t->main) { c_fetch_free(t->main); t->main = 0; dirty_chrome = 1; return; }   /* stop */
    navigate(t, t->url[0] ? t->url : "about:start", NAV_RELOAD);
}

/* --- Forms --------------------------------------------------------------------------- */
static Node *form_of(Node *n) {
    for (; n; n = n->parent) if (n->type == N_ELEMENT && n->tag == T_FORM) return n;
    return 0;
}

static const char *field_value(Node *n) {
    if (n->form_value) return n->form_value;
    const char *v = node_attr(n, "value");
    return v ? v : "";
}

/* the form's data, either "a=1&b=2" or multipart (with files) */
typedef struct { CBuf *b; int multipart; } FormOut;
#define BOUNDARY "----ColibriBrowserForm7d3f9a2c"

static void form_add(FormOut *o, const char *name, const char *value, int is_file) {
    CBuf *b = o->b;
    if (!o->multipart) {
        if (b->len) c_buf_addc(b, '&');
        c_url_encode_component(name, b);
        c_buf_addc(b, '=');
        if (is_file) { const char *sl = strrchr(value, '/'); value = sl ? sl + 1 : value; }   /* only the name */
        c_url_encode_component(value, b);
        return;
    }
    c_buf_adds(b, "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"");
    c_buf_adds(b, name);
    c_buf_adds(b, "\"");
    if (is_file) {
        const char *sl = strrchr(value, '/');
        c_buf_adds(b, "; filename=\"");
        c_buf_adds(b, value[0] ? (sl ? sl + 1 : value) : "");
        c_buf_adds(b, "\"\r\nContent-Type: application/octet-stream\r\n\r\n");
        size_t n = 0;
        char *d = value[0] ? read_file(value, &n) : 0;
        if (d) c_buf_add(b, d, n);
        free(d);
    } else {
        c_buf_adds(b, "\r\n\r\n");
        c_buf_adds(b, value);
    }
    c_buf_adds(b, "\r\n");
}

static void collect_fields(Node *n, Node *submitter, FormOut *o) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type != N_ELEMENT) continue;
        const char *name = node_attr(c, "name");
        if (name && name[0] && !node_attr(c, "disabled")) {
            if (c->tag == T_INPUT) {
                const char *type = node_attr(c, "type");
                if (!type) type = "text";
                if (str_ieq(type, "submit") || str_ieq(type, "image") || str_ieq(type, "button") || str_ieq(type, "reset")) {
                    if (c == submitter) form_add(o, name, field_value(c), 0);
                } else if (str_ieq(type, "checkbox") || str_ieq(type, "radio")) {
                    if (c->flags & NF_CHECKED) form_add(o, name, node_attr(c, "value") ? node_attr(c, "value") : "on", 0);
                } else if (str_ieq(type, "file")) form_add(o, name, c->form_value ? c->form_value : "", 1);
                else form_add(o, name, field_value(c), 0);
            } else if (c->tag == T_TEXTAREA) {
                char tmp[4096];
                if (c->form_value) form_add(o, name, c->form_value, 0);
                else { node_text(c, tmp, sizeof(tmp)); form_add(o, name, tmp, 0); }
            } else if (c->tag == T_SELECT) {
                Node *pick = 0, *first = 0;
                for (Node *op = c->first; op; op = op->next) {
                    int group = op->type == N_ELEMENT && op->tag == T_OPTGROUP;
                    for (Node *q = group ? op->first : op; q; q = group ? q->next : 0) {
                        if (q->type == N_ELEMENT && q->tag == T_OPTION) {
                            if (!first) first = q;
                            if (q->flags & NF_CHECKED) pick = q;
                        }
                        if (!group) break;
                    }
                }
                if (!pick) pick = first;
                if (pick) {
                    char tmp[512];
                    const char *v = node_attr(pick, "value");
                    if (!v) { node_text(pick, tmp, sizeof(tmp)); v = tmp; }
                    form_add(o, name, v, 0);
                }
            } else if (c->tag == T_BUTTON && c == submitter) form_add(o, name, node_attr(c, "value") ? node_attr(c, "value") : "", 0);
        }
        collect_fields(c, submitter, o);
    }
}

static void submit_form_now(Tab *t, Node *form, Node *submitter);
static void js_apply(Tab *t);
/* the page's script may stop it (a "submit" handler that calls preventDefault) */
static void submit_form(Tab *t, Node *form, Node *submitter) {
    if (!form || !t->doc) return;
    if (t->js) {
        Document *d0 = t->doc;
        int stop = js_event(t->js, form, "submit");
        js_apply(t);
        if (stop || t->doc != d0) return;
    }
    submit_form_now(t, form, submitter);
}

static void submit_form_now(Tab *t, Node *form, Node *submitter) {
    if (!form || !t->doc) return;
    const char *method = node_attr(form, "method");
    const char *enctype = node_attr(form, "enctype");
    int post = method && str_ieq(method, "post");
    CBuf data = {0};
    FormOut o = {&data, post && enctype && str_ieq(enctype, "multipart/form-data")};
    collect_fields(form, submitter, &o);
    if (o.multipart) c_buf_adds(&data, "--" BOUNDARY "--\r\n");
    c_buf_addc(&data, 0);
    data.len--;
    const char *action = node_attr(form, "action");
    if (action && !strcmp(action, "about:start")) {
        /* the search box on the new tab page: like typing into the address bar */
        for (int i = 0; i < t->lay.n; i++) {
            Node *q = t->lay.items[i].node;
            if (t->lay.items[i].kind == IT_FIELD && q && q->form_value && q->form_value[0]) {
                char url[2048];
                address_to_url(q->form_value, url, sizeof(url));
                c_buf_free(&data);
                if (url[0]) navigate(t, url, NAV_NEW);
                return;
            }
        }
        c_buf_free(&data);
        return;
    }
    if (submitter && node_attr(submitter, "formaction")) action = node_attr(submitter, "formaction");
    char url[2048];
    c_url_resolve(t->doc->base_url, action && action[0] ? action : t->url, url, sizeof(url));
    if (post) {
        navigate_post(t, url, NAV_NEW, data.data ? data.data : "", data.len,
                      o.multipart ? "multipart/form-data; boundary=" BOUNDARY : "application/x-www-form-urlencoded");
    } else {
        url[strcspn(url, "?#")] = 0;
        CBuf u = {0};
        c_buf_adds(&u, url);
        c_buf_addc(&u, '?');
        if (data.len) c_buf_add(&u, data.data, data.len);
        c_buf_addc(&u, 0);
        navigate(t, u.data, NAV_NEW);
        c_buf_free(&u);
    }
    c_buf_free(&data);
}

/* accept="image/(any),.pdf" -> "png jpg jpeg gif bmp pdf" (what the Open window shows) */
static void accept_types(const char *accept, char *out, int max) {
    out[0] = 0;
    if (!accept) return;
    char a[256];
    copy_str(a, accept, sizeof(a));
    for (char *p = strtok(a, ","); p; p = strtok(0, ",")) {
        p = str_trim(p);
        const char *add = 0;
        if (p[0] == '.') add = p + 1;
        else if (str_ieqn(p, "image/", 6)) add = "png jpg jpeg gif bmp";
        else if (str_ieq(p, "application/pdf")) add = "pdf";
        else if (str_ieqn(p, "text/", 5)) add = "txt html htm csv";
        else { out[0] = 0; return; }               /* something else: show all files */
        if ((int)(strlen(out) + strlen(add) + 2) >= max) break;
        if (out[0]) strcat(out, " ");
        strcat(out, add);
    }
}

/* --- Loading: move every fetch on a bit ----------------------------------------------------- */
static int start_job(int kind, Tab *t, int css, Image *img, const char *url) {
    for (int i = 0; i < JOBS; i++)
        if (!jobs[i].kind) {
            CFetch *f = c_fetch_start(url);
            if (!f) return 0;
            jobs[i] = (Job){kind, f, t, t->doc, css, img};
            return 1;
        }
    return 0;
}

static int free_jobs(void) {
    int n = 0;
    for (int i = 0; i < JOBS; i++) if (!jobs[i].kind) n++;
    return n;
}

static void queue_more(Tab *t) {
    if (!t->doc || !free_jobs()) return;
    /* style sheets first */
    for (int i = 0; i < t->doc->ncss && free_jobs(); i++) {
        if (!t->doc->css[i].url || t->doc->css[i].text || strncmp(t->doc->css[i].url, "http", 4)) continue;
        int busy = 0;
        for (int k = 0; k < JOBS; k++) if (jobs[k].kind == J_CSS && jobs[k].tab == t && jobs[k].css == i) busy = 1;
        if (!busy) start_job(J_CSS, t, i, 0, t->doc->css[i].url);
    }
    if (t->css_pending) return;
    for (Image *im = t->images; im && free_jobs(); im = im->next)
        if (im->state == IMG_WAITING) { if (start_job(J_IMG, t, 0, im, im->url)) im->state = IMG_LOADING; }
}

static void job_done(Job *j) {
    Tab *t = j->tab;
    if (j->kind == J_CSS) {
        if (j->doc == t->doc && j->css < t->doc->ncss) {
            size_t n;
            char *body = c_fetch_ok(j->f) && c_fetch_status(j->f) < 400 ? c_fetch_take_body(j->f, &n) : 0;
            t->doc->css[j->css].text = body ? body : strdup("");
            if (t->css_pending > 0) t->css_pending--;
            if (t->laid) { t->restyle = 1; t->relayout = 1; t->relayout_at = c_millis() + 200; }
            else if (!t->css_pending) do_layout(t);
        }
    } else if (j->kind == J_IMG) {
        Image *im = j->img;
        size_t n;
        char *body = c_fetch_ok(j->f) && c_fetch_status(j->f) < 400 ? c_fetch_body(j->f, &n) : 0;
        uint64_t d0 = c_millis();
        im->state = body && image_decode((unsigned char *)body, n, im) == 0 ? IMG_OK : IMG_FAILED;
        perf.img += c_millis() - d0;
        if (im == t->favicon) {
            if (im->state == IMG_OK) icon_put(t->url, im);
            else icon_put(t->url, 0);                   /* none: remember that, the letter stays */
            t->favicon = 0;
            dirty_chrome = 1;
        } else if (im->state == IMG_OK) {
            if (im->relayout) {
                t->relayout = 1;
                uint64_t gap = t->last_layout_ms * 3 + 300;
                if (!t->relayout_at || t->relayout_at < c_millis()) t->relayout_at = c_millis() + gap;
            } else t->repaint = 1;
        }
    }
    c_fetch_free(j->f);
    memset(j, 0, sizeof(Job));
}

static int loading(Tab *t) {
    if (t->main || t->css_pending) return 1;
    for (int i = 0; i < JOBS; i++) if (jobs[i].kind && jobs[i].tab == t) return 1;
    return 0;
}

static int any_work(void) {
    for (int i = 0; i < ntabs; i++) if (tabs[i]->main || tabs[i]->relayout || tabs[i]->repaint || tabs[i]->refresh_at || tabs[i]->css_pending) return 1;
    for (int i = 0; i < JOBS; i++) if (jobs[i].kind) return 1;
    return 0;
}

/* --- JavaScript: run what is due, then show what it changed ----------------------------------- */
static int scrolling(void);
static void js_apply(Tab *t) {
    if (!t->js) return;
    JsPage *js = t->js;
    int ch = js_take_changes(js);
    if (ch & JS_CH_DOM) {
        if (!t->js_dirty) {
            /* not more often than the page can be laid out (a script that changes things all the time) */
            t->js_dirty = 1;
            /* (laying out takes at most about a quarter of the time on a slow machine) */
            t->js_dirty_at = c_millis() + (t->last_layout_ms * 3 > 40 ? t->last_layout_ms * 3 : 40);
        }
    }
    if (ch & JS_CH_TITLE) {
        if (t->doc->title[0]) copy_str(t->title, t->doc->title, sizeof(t->title));
        if (t->hpos >= 0) copy_str(t->hist[t->hpos].title, t->title, sizeof(t->hist[0].title));
        if (t == T()) c_window_title(&win, t->title);
        dirty_chrome = 1;
    }
    if (ch & JS_CH_URL) {                               /* history.pushState: the address changes, no loading */
        copy_str(t->url, js_url(js), sizeof(t->url));
        if (t->hpos >= 0) copy_str(t->hist[t->hpos].url, t->url, sizeof(t->hist[0].url));
        dirty_chrome = 1;
    }
    int y;
    if (js_take_scroll(js, &y)) { t->scroll = y; scroll_clamp(t); if (t == T()) dirty_page = 1; }
    Node *form = js_take_submit(js);
    char url[2048];
    int nav = js_take_nav(js, url, sizeof(url));
    if (form) submit_form_now(t, form, 0);
    else if (nav) navigate(t, url, nav == 2 ? NAV_REPLACE : NAV_NEW);
}

static void js_pump(Tab *t, int front) {
    if (!t->js || !t->js_at || c_millis() < t->js_at) return;
    js_set_view(t->js, win.w, view_h(), t->scroll);
    uint64_t j0 = c_millis(), lay0 = perf.lay;
    int next = js_tick(t->js);
    perf.js += c_millis() - j0 - (perf.lay - lay0);     /* (layouts a script asked for count as layout) */
    if (!front && next >= 0 && next < 1000) next = 1000;      /* tabs in the back: at most once a second */
    t->js_at = next < 0 ? 0 : c_millis() + (next ? next : 1);
    js_apply(t);
}

/* after an event: the page's handlers may have started timers or changed things */
static void js_after_event(Tab *t) {
    if (!t->js) return;
    t->js_at = c_millis();
    js_apply(t);
}

/* ms until a page's script wants to run again (-1 = none) */
static int js_wait(void) {
    int best = -1;
    uint64_t now = c_millis();
    for (int i = 0; i < ntabs; i++) {
        Tab *t = tabs[i];
        uint64_t at = t->js && t->js_at ? t->js_at : 0;
        if (t->js_dirty && (!at || t->js_dirty_at < at)) at = t->js_dirty_at;
        if (!at) continue;
        int w = at > now ? (int)(at - now) : 0;
        if (best < 0 || w < best) best = w;
    }
    return best;
}

static void pump(void) {
    uint64_t start = c_millis();
    for (int i = 0; i < ntabs; i++) {
        Tab *t = tabs[i];
        int was_connecting = t->main && c_fetch_connecting(t->main);
        if (t->main && c_fetch_pump(t->main)) { main_done(t); dirty_chrome = 1; }
        else if (t->main && was_connecting != c_fetch_connecting(t->main)) dirty_chrome = 1;
        if (c_millis() - start > 40) break;
    }
    for (int i = 0; i < JOBS; i++) {
        if (!jobs[i].kind) continue;
        if (c_fetch_pump(jobs[i].f)) {
            int img = jobs[i].kind == J_IMG;
            job_done(&jobs[i]);
            if (img && scrolling()) break;              /* unpacking pictures takes a while: one per round while scrolling */
        }
        if (c_millis() - start > 60) break;
    }
    /* the current tab first, then the others */
    if (ntabs) queue_more(T());
    for (int i = 0; i < ntabs; i++) if (i != cur) queue_more(tabs[i]);
    uint64_t now = c_millis();
    for (int i = 0; i < ntabs; i++) {
        Tab *t = tabs[i];
        if (!t->laid && t->doc && t->css_pending && now > t->css_deadline) do_layout(t);   /* slow style sheets: show anyway */
        if (t->refresh_at && now >= t->refresh_at) { t->refresh_at = 0; navigate(t, t->refresh_url, NAV_REPLACE); }
    }
    for (int i = 0; i < ntabs; i++) js_pump(tabs[i], i == cur);
    Tab *t = T();
    if (!t) return;
    if (scrolling()) return;            /* while the page glides, it is not laid out again: scrolling stays smooth */
    if (t->js_dirty && c_millis() >= t->js_dirty_at) { t->js_dirty = 0; t->restyle = 1; do_layout(t); }
    int busy_imgs = 0;
    for (int i = 0; i < JOBS; i++) if (jobs[i].kind == J_IMG && jobs[i].tab == t) busy_imgs = 1;
    if (t->relayout && (now >= t->relayout_at || (!busy_imgs && !t->css_pending))) do_layout(t);
    if (t->repaint) { t->repaint = 0; dirty_page = 1; }
}

/* --- Drawing: the page -------------------------------------------------------------------------- */
static void pg_alloc(void) {
    int vh = view_h();
    free(pg.pixels);
    pg.w = win.w;
    pg.h = vh;
    pg.scale = win.scale;
    pg.pw = pg.w * pg.scale;
    pg.ph = pg.h * pg.scale;
    pg.pixels = malloc((size_t)pg.pw * pg.ph * 4);
    pg.id = win.id;
    c_clip(&pg, 0, 0, 0, 0);
    dirty_page = 1;
}

/* draw rows [y0, y1) of the visible page (points) */
static void paint_rows(int y0, int y1) {
    Tab *t = T();
    if (y0 < 0) y0 = 0;
    if (y1 > pg.h) y1 = pg.h;
    if (y1 <= y0) return;
    if (t && t->laid) paint_layout(&pg, &t->lay, 0, y0, pg.w, t->scroll + y0, y1 - y0);
    else { c_clip(&pg, 0, 0, 0, 0); c_fill(&pg, 0, y0, pg.w, y1 - y0, C_RGB(255, 255, 255)); }
    c_clip(&pg, 0, 0, 0, 0);
}

static void scroll_by_pixels(int dy) {          /* the picture moves up by dy points */
    int S = pg.scale;
    if (dy == 0) return;
    if (dy >= pg.h || -dy >= pg.h) { paint_rows(0, pg.h); return; }
    size_t row = (size_t)pg.pw * 4;
    if (dy > 0) {
        memmove(pg.pixels, pg.pixels + (size_t)dy * S * pg.pw, row * (size_t)(pg.h - dy) * S);
        paint_rows(pg.h - dy, pg.h);
    } else {
        memmove(pg.pixels + (size_t)(-dy) * S * pg.pw, pg.pixels, row * (size_t)(pg.h + dy) * S);
        paint_rows(0, -dy);
    }
}

/* the status bubble: the link under the mouse, or what is loading */
static void bubble_text(char *text, int max) {
    Tab *t = T();
    text[0] = 0;
    if (hover_link[0]) copy_str(text, hover_link, max);
    else if (t && t->main) {
        char host[256] = "";
        CUrl u;
        if (!c_url_parse(t->pending_url, &u)) copy_str(host, u.host, sizeof(host));
        snprintf(text, max, c_tr(c_fetch_connecting(t->main) ? "Connecting to %s..." : "Waiting for %s..."), host);
    } else if (t && loading(t)) copy_str(text, c_tr("Loading pictures..."), max);
}

/* the overlays drawn on top of the page in the window */
static void draw_overlays(int y0, int y1) {
    Tab *t = T();
    int top = top_h();
    c_clip(&win, 0, top + y0, win.w, y1 - y0);
    /* scroll bar */
    if (t && t->laid && t->lay.height > view_h()) {
        int vh = view_h();
        int th = vh * vh / t->lay.height;
        if (th < 30) th = 30;
        int ty = (vh - th) * t->scroll / (t->lay.height - vh);
        int wide = drag_scroll || (mouse_x >= win.w - 14 && mouse_y >= top);
        aa_pill(win.w - (wide ? 11 : 8.5f), top + ty + 3, wide ? 8 : 5, th - 6, drag_scroll ? 0x99000000u : wide ? 0x73000000u : 0x55000000u);
    }
    /* the field being typed into */
    if (t && t->focus && t->laid) {
        for (int i = 0; i < t->lay.n; i++) {
            Item *it = &t->lay.items[i];
            if (it->kind != IT_FIELD || it->node != t->focus) continue;
            int y = top + it->y - t->scroll;
            /* the ring goes around the field's border box (padding and border in px) */
            const Style *fs = it->node->style;
            int e[4] = {0, 0, 0, 0};
            for (int k = 0; k < 4 && fs; k++) e[k] = fs->border_w[k] + (fs->padding[k].u == U_PX ? (int)fs->padding[k].v : 0);
            int rx = it->x - e[3], ry = y - e[0], rw = it->w + e[1] + e[3], rh = it->h + e[0] + e[2];
            c_round_outline(&win, rx - 1, ry - 1, rw + 2, rh + 2, 3, col.accent);
            c_round_outline(&win, rx - 2, ry - 2, rw + 4, rh + 4, 4, (col.accent & 0xFFFFFF) | 0x60000000);
            const char *v = t->focus->form_value ? t->focus->form_value : "";
            int tw = c_text_width(v, it->font);
            int fh = c_font_height(it->font);
            if (caret_on && !addr_focus) {
                int cx = it->x + tw;
                if (cx > it->x + it->w) cx = it->x + it->w;
                int cy = it->sub == 5 ? y : y + (it->h - fh) / 2;
                c_fill(&win, cx, cy, 1, fh, C_RGB(0, 0, 0));
            }
            break;
        }
    }
    char text[600];
    bubble_text(text, sizeof(text));
    if (text[0]) {
        char fit[600];
        fit_text(text, f_bubble, win.w / 2, fit, sizeof(fit));
        int w = c_text_width(fit, f_bubble) + 16, h = 22;
        int y = win.h - h;
        c_fill(&win, 0, y, w, h, col.bubble);
        c_fill(&win, 0, y, w, 1, col.line);
        c_fill(&win, w - 1, y, 1, h, col.line);
        c_text(&win, 8, y + (h - c_font_height(f_bubble)) / 2, fit, f_bubble, col.bubble_text);
    }
    c_clip(&win, 0, 0, 0, 0);
}

/* copy rows [y0, y1) of the page picture into the window, draw overlays, show them */
static void show_page_rows(int y0, int y1) {
    int S = win.scale, top = top_h();
    if (y0 < 0) y0 = 0;
    if (y1 > pg.h) y1 = pg.h;
    if (y1 <= y0) return;
    for (int y = y0 * S; y < y1 * S; y++) {
        int wy = top * S + y;
        if (wy >= win.ph) break;
        memcpy(win.pixels + (size_t)wy * win.pw, pg.pixels + (size_t)y * pg.pw, (size_t)pg.pw * 4);
    }
    draw_overlays(y0, y1);
}

/* --- Drawing: tabs, toolbar, bookmarks bar ---------------------------------------------------------- */
static int tab_w(void) {
    int avail = win.w - 16 - 40;
    int w = ntabs ? avail / ntabs : 240;
    if (w > 240) w = 240;
    if (w < 48) w = 48;
    return w;
}

/* "en.wikipedia.org" -> "wikipedia" (for the round letter icons) */
static void site_name(const char *url, char *out, int max) {
    char host[256];
    host_of(url, host, sizeof(host));
    char *last = strrchr(host, '.');
    if (last && last != host) {
        *last = 0;
        char *prev = strrchr(host, '.');
        copy_str(out, prev ? prev + 1 : host, max);
        if (strlen(out) <= 3 && prev) {             /* "bbc.co.uk": take the part before "co" */
            *prev = 0;
            char *p2 = strrchr(host, '.');
            copy_str(out, p2 ? p2 + 1 : host, max);
        }
    } else copy_str(out, host, max);
}

/* --- Smooth shapes: drawn per real pixel with soft edges (crisp at any scale) --- */
static void blend_px(int X, int Y, uint32_t c, float a) {
    if (X < win.cx0 || Y < win.cy0 || X >= win.cx1 || Y >= win.cy1 || X < 0 || Y < 0 || X >= win.pw || Y >= win.ph) return;
    a *= (float)(c >> 24) / 255.0f;
    if (a <= 0.003f) return;
    if (a > 1) a = 1;
    uint32_t *d = &win.pixels[(size_t)Y * win.pw + X];
    int ia = (int)(a * 256), na = 256 - ia;
    uint32_t r = (((c >> 16) & 255) * ia + ((*d >> 16) & 255) * na) >> 8;
    uint32_t g = (((c >> 8) & 255) * ia + ((*d >> 8) & 255) * na) >> 8;
    uint32_t b = ((c & 255) * ia + (*d & 255) * na) >> 8;
    *d = 0xFF000000u | r << 16 | g << 8 | b;
}

static float minf2(float a, float b) { return a < b ? a : b; }
static float maxf2(float a, float b) { return a > b ? a : b; }
static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* a filled circle; cx, cy, r in points */
static void aa_disc(float cx, float cy, float r, uint32_t color) {
    float S = (float)win.scale, X = cx * S, Y = cy * S, R = r * S;
    for (int y = (int)(Y - R - 1); y <= (int)(Y + R + 1); y++)
        for (int x = (int)(X - R - 1); x <= (int)(X + R + 1); x++) {
            float dx = x + 0.5f - X, dy = y + 0.5f - Y;
            blend_px(x, y, color, clamp01(R - sqrtf(dx * dx + dy * dy) + 0.5f));
        }
}

/* a rounded bar (both ends fully round); in points */
static void aa_pill(float x, float y, float w, float h, uint32_t color) {
    float S = (float)win.scale, X0 = x * S, Y0 = y * S, W = w * S, H = h * S, r = (W < H ? W : H) / 2;
    float cx0 = X0 + r, cx1 = X0 + W - r, cy0 = Y0 + r, cy1 = Y0 + H - r;
    for (int py = (int)Y0 - 1; py <= (int)(Y0 + H) + 1; py++)
        for (int px = (int)X0 - 1; px <= (int)(X0 + W) + 1; px++) {
            float fx = px + 0.5f, fy = py + 0.5f;
            float qx = fx < cx0 ? cx0 : fx > cx1 ? cx1 : fx, qy = fy < cy0 ? cy0 : fy > cy1 ? cy1 : fy;
            float dx = fx - qx, dy = fy - qy;
            blend_px(px, py, color, clamp01(r - sqrtf(dx * dx + dy * dy) + 0.5f));
        }
}

/* the loading circle: a ring with a bright head and a fading tail, turning */
static void draw_spinner(int x, int y, int size) {
    float S = (float)win.scale, R = (size / 2.0f - 1.5f) * S, T = 1.1f * S;
    float X = (x + size / 2.0f) * S, Y = (y + size / 2.0f) * S;
    float head = (float)(c_millis() % 900) / 900.0f * 6.2831853f;
    uint32_t c = col.accent | 0xFF000000u;
    for (int py = (int)(Y - R - T - 1); py <= (int)(Y + R + T + 1); py++)
        for (int px = (int)(X - R - T - 1); px <= (int)(X + R + T + 1); px++) {
            float dx = px + 0.5f - X, dy = py + 0.5f - Y, dist = sqrtf(dx * dx + dy * dy);
            float cover = clamp01(T - fabsf(dist - R) + 0.5f);
            if (cover <= 0) continue;
            float a = atan2f(dy, dx), behind = head - a;
            while (behind < 0) behind += 6.2831853f;
            while (behind >= 6.2831853f) behind -= 6.2831853f;
            float tail = 1 - behind / 4.7f;                   /* 270 degrees of tail */
            if (tail <= 0) { blend_px(px, py, c, cover * 0.12f); continue; }  /* faint track */
            blend_px(px, py, c, cover * (0.12f + 0.88f * tail * tail));
        }
}

/* --- Site icons (favicons), kept per site, shrunk smoothly to the size shown --- */
#define ICONS 48
static struct { char host[128]; uint32_t *px; int size, none; uint64_t used; } icons[ICONS];

static void icon_host(const char *url, char *out, int max) {
    host_of(url, out, max);
    if (!strncmp(out, "www.", 4)) memmove(out, out + 4, strlen(out + 4) + 1);
}

static int icon_find(const char *url) {
    char h[256];
    icon_host(url, h, sizeof(h));
    if (!h[0]) return -1;
    for (int i = 0; i < ICONS; i++) if (icons[i].host[0] && !strcmp(icons[i].host, h)) { icons[i].used = c_millis(); return i; }
    return -1;
}

/* im = 0: the site has no icon we can show */
static void icon_put(const char *url, Image *im) {
    char h[256];
    icon_host(url, h, sizeof(h));
    if (!h[0]) return;
    int k = icon_find(url);
    if (k < 0) {
        k = 0;
        for (int i = 0; i < ICONS; i++) {
            if (!icons[i].host[0]) { k = i; break; }
            if (icons[i].used < icons[k].used) k = i;
        }
    }
    free(icons[k].px);
    memset(&icons[k], 0, sizeof(icons[k]));
    copy_str(icons[k].host, h, sizeof(icons[k].host));
    icons[k].used = c_millis();
    if (!im || !im->px || im->w <= 0 || im->h <= 0) { icons[k].none = 1; return; }
    /* box filter: every target pixel is the average of the source pixels under it (alpha-weighted) */
    int D = 16 * (win.scale > 0 ? win.scale : 1);
    uint32_t *out = calloc((size_t)D * D, 4);
    if (!out) { icons[k].none = 1; return; }
    int big = im->w > im->h ? im->w : im->h;
    float f = (float)big / D;
    int ox = (D - (int)(im->w / f + 0.5f)) / 2, oy = (D - (int)(im->h / f + 0.5f)) / 2;
    for (int y = 0; y < D; y++)
        for (int x = 0; x < D; x++) {
            float sx0 = (x - ox) * f, sy0 = (y - oy) * f, sx1 = sx0 + f, sy1 = sy0 + f;
            if (sx1 <= 0 || sy1 <= 0 || sx0 >= im->w || sy0 >= im->h) continue;
            double r = 0, g = 0, b = 0, a = 0, wsum = 0;
            for (int yy = (int)sy0; yy < (int)ceilf(sy1) && yy < im->h; yy++) {
                if (yy < 0) continue;
                float wy = minf2(sy1, yy + 1) - maxf2(sy0, yy);
                for (int xx = (int)sx0; xx < (int)ceilf(sx1) && xx < im->w; xx++) {
                    if (xx < 0) continue;
                    float w = (minf2(sx1, xx + 1) - maxf2(sx0, xx)) * wy;
                    uint32_t p = im->px[(size_t)yy * im->w + xx];
                    double pa = (im->has_alpha ? (p >> 24) : 255) / 255.0 * w;
                    r += ((p >> 16) & 255) * pa; g += ((p >> 8) & 255) * pa; b += (p & 255) * pa;
                    a += pa; wsum += w;
                }
            }
            if (a <= 0 || wsum <= 0) continue;
            uint32_t A = (uint32_t)(a / wsum * 255 + 0.5);
            out[(size_t)y * D + x] = A << 24 | (uint32_t)(r / a + 0.5) << 16 | (uint32_t)(g / a + 0.5) << 8 | (uint32_t)(b / a + 0.5);
        }
    icons[k].px = out;
    icons[k].size = D;
}

/* load the site's icon for a page that just arrived (unless known already) */
static void request_icon(Tab *t, const char *url) {
    if (strncmp(url, "http:", 5) && strncmp(url, "https:", 6)) return;
    if (icon_find(url) >= 0 || !t->doc) return;
    char u[1100];
    if (t->doc->icon_url[0]) copy_str(u, t->doc->icon_url, sizeof(u));
    else {
        CUrl p;
        if (c_url_parse(url, &p)) return;
        int def = (!strcmp(p.scheme, "https") && p.port == 443) || (!strcmp(p.scheme, "http") && p.port == 80);
        if (def) snprintf(u, sizeof(u), "%s://%s/favicon.ico", p.scheme, p.host);
        else snprintf(u, sizeof(u), "%s://%s:%d/favicon.ico", p.scheme, p.host, p.port);
    }
    img_owner = t;
    Image *im = image_get(u);
    img_owner = 0;
    if (!im || im->state != IMG_WAITING) {
        if (im && im->state == IMG_OK) icon_put(url, im);
        return;
    }
    /* to the front: the icon loads before the page's pictures */
    if (t->images != im) {
        Image *prev = t->images;
        while (prev && prev->next != im) prev = prev->next;
        if (prev) {
            prev->next = im->next;
            if (t->images_tail == im) t->images_tail = prev;
            im->next = t->images;
            t->images = im;
        }
    }
    t->favicon = im;
}

static void draw_letter(int x, int y, int size, const char *url, const char *title) {
    int k = icon_find(url);
    if (k >= 0 && icons[k].px) {
        /* the real icon, pixel for pixel */
        int D = icons[k].size, S = win.scale, X0 = x * S + (size * S - D) / 2, Y0 = y * S + (size * S - D) / 2;
        for (int yy = 0; yy < D; yy++)
            for (int xx = 0; xx < D; xx++) {
                uint32_t p = icons[k].px[(size_t)yy * D + xx];
                if (p >> 24) blend_px(X0 + xx, Y0 + yy, p | 0xFF000000u, (float)(p >> 24) / 255.0f);
            }
        return;
    }
    char host[256];
    site_name(url, host, sizeof(host));
    if (!strncmp(url, "about:", 6) || !strncmp(url, "file:", 5)) host[0] = 0;
    const char *s = host[0] ? host : title;
    char t[8] = "";
    if (s && *s) { const char *p = s; int ch = c_utf8_decode(&p); t[c_utf8_encode(t, toupper(ch < 128 ? ch : ch))] = 0; }
    aa_disc(x + size / 2.0f, y + size / 2.0f, size / 2.0f, letter_color(host[0] ? host : (title ? title : "")) | 0xFF000000u);
    int tw = c_text_width(t, f_letter);
    c_text(&win, x + (size - tw) / 2, y + (size - c_font_height(f_letter)) / 2, t, f_letter, C_RGB(255, 255, 255));
}

static void draw_tabs(void) {
    c_fill(&win, 0, 0, win.w, TABS_H, col.strip);
    int w = tab_w(), x = 8;
    for (int i = 0; i < ntabs; i++, x += w) {
        Tab *t = tabs[i];
        int active = i == cur;
        if (active) {
            c_round_rect(&win, x, 6, w, TABS_H, 8, col.tab_active);
            /* little curves where the tab meets the toolbar */
            c_fill(&win, x - 8, TABS_H - 8, 8, 8, col.tab_active);
            c_circle(&win, x - 8, TABS_H - 8, 8, col.strip);
            c_fill(&win, x + w, TABS_H - 8, 8, 8, col.tab_active);
            c_circle(&win, x + w + 8, TABS_H - 8, 8, col.strip);
        } else {
            if (i == hover_tab) c_round_rect(&win, x + 2, 8, w - 4, TABS_H - 12, 8, col.tab_hover);
            else if (i + 1 != cur && i + 1 < ntabs) c_fill(&win, x + w - 1, 14, 1, TABS_H - 26, col.line);
        }
        int cx = x + 12;
        if (loading(t)) draw_spinner(cx, 14, 16);
        else draw_letter(cx, 14, 16, t->url, t->title);
        int show_close = active || i == hover_tab || w >= 100;
        int title_w = w - 12 - 16 - 8 - (show_close ? 28 : 8);
        if (title_w > 10) {
            char fit[300];
            fit_text(t->title[0] ? t->title : c_tr(t->main ? "Loading..." : "New Tab"), f_tab, title_w, fit, sizeof(fit));
            c_text(&win, cx + 24, 6 + (TABS_H - 6 - c_font_height(f_tab)) / 2, fit, f_tab, active ? col.text : col.dim);
        }
        if (show_close) {
            int bx = x + w - 26, by = 14;
            if (hover_close == i) c_circle(&win, bx + 8, by + 8, 9, col.hover);
            int tw = c_text_width("\xE2\x9C\x95", f_icon_small);
            c_text(&win, bx + 8 - tw / 2, by + 8 - c_font_height(f_icon_small) / 2, "\xE2\x9C\x95", f_icon_small, col.dim);
        }
    }
    /* + new tab */
    int px = x + 6;
    if (hover_btn == 10) c_circle(&win, px + 14, 22, 14, col.hover);
    int tw = c_text_width("+", f_icon);
    c_text(&win, px + 14 - tw / 2, 22 - c_font_height(f_icon) / 2, "+", f_icon, col.dim);
}

/* address bar: the pill between the buttons and the right edge */
static void pill_rect(int *x, int *y, int *w, int *h) {
    *x = 8 + 3 * 36 + 8;
    *y = TABS_H + 5;
    *w = win.w - *x - 12;
    *h = TOOL_H - 10;
}

static void draw_button(int id, int x, int y, const char *glyph, int enabled) {
    if (hover_btn == id && enabled) c_circle(&win, x + 16, y + 16, 16, col.hover);
    int tw = c_text_width(glyph, f_icon);
    c_text(&win, x + 16 - tw / 2, y + 16 - c_font_height(f_icon) / 2 - 1, glyph, f_icon, enabled ? col.text : (col.dim & 0xFFFFFF) | 0x70000000);
}

static void draw_lock(int x, int y, CColor c) {
    c_round_outline(&win, x + 2, y, 8, 9, 4, c);
    c_round_outline(&win, x + 3, y + 1, 6, 8, 3, c);
    c_round_rect(&win, x, y + 6, 12, 9, 2, c);
}

/* the address bar text: [0, len) with the caret at addr_caret */
static int addr_text_x(const char *text, int max_w, int caret_px) {
    (void)text;
    int off = 0;
    if (caret_px > max_w - 4) off = caret_px - (max_w - 4);
    return off;
}

static void draw_toolbar(void) {
    Tab *t = T();
    int y = TABS_H;
    c_fill(&win, 0, y, win.w, TOOL_H, col.toolbar);
    draw_button(1, 8, y + 6, "\xE2\x86\x90", t && t->hpos > 0);
    draw_button(2, 44, y + 6, "\xE2\x86\x92", t && t->hpos + 1 < t->nhist);
    draw_button(3, 80, y + 6, t && t->main ? "\xE2\x9C\x95" : "\xE2\x86\xBB", 1);
    int px, py, pw, ph;
    pill_rect(&px, &py, &pw, &ph);
    if (addr_focus) {
        c_round_rect(&win, px - 1, py - 1, pw + 2, ph + 2, ph / 2 + 1, col.accent);
        c_round_rect(&win, px + 1, py + 1, pw - 2, ph - 2, ph / 2 - 1, col.pill_focus);
    } else c_round_rect(&win, px, py, pw, ph, ph / 2, hover_btn == 5 ? col.tab_hover : col.pill);
    int tx = px + 14;
    int fh = c_font_height(f_url);
    int ty = py + (ph - fh) / 2;
    /* star (bookmark) at the right end */
    int star_x = px + pw - 32;
    if (t && !addr_focus && strncmp(t->url, "about:start", 11)) {
        int on = bookmark_index(t->url) >= 0;
        if (hover_btn == 4) c_circle(&win, star_x + 12, py + ph / 2, 13, col.hover);
        const char *g = on ? "\xE2\x98\x85" : "\xE2\x98\x86";
        int tw = c_text_width(g, f_icon_small);
        c_text(&win, star_x + 12 - tw / 2, py + ph / 2 - c_font_height(f_icon_small) / 2, g, f_icon_small, on ? col.accent : col.dim);
    }
    int text_w = star_x - tx - 8;
    if (!t) return;
    if (addr_focus) {
        c_clip(&win, tx, py, text_w, ph);
        char before[2048];
        copy_str(before, t->typed, sizeof(before));
        before[addr_caret < (int)strlen(before) ? addr_caret : (int)strlen(before)] = 0;
        int caret_px = c_text_width(before, f_url);
        int off = addr_text_x(t->typed, text_w, caret_px);
        int full = c_text_width(t->typed, f_url);
        if (addr_all && t->typed[0]) c_fill(&win, tx - off, ty, full, fh, (col.accent & 0xFFFFFF) | 0x50000000);
        if (!t->typed[0]) c_text(&win, tx, ty, c_tr("Search or type a web address"), f_url, col.dim);
        c_text(&win, tx - off, ty, t->typed, f_url, col.text);
        if (caret_on && !addr_all) c_fill(&win, tx - off + caret_px, ty, 1, fh, col.text);
        c_clip(&win, 0, 0, 0, 0);
        return;
    }
    /* not editing: the page's address, the host darker */
    const char *u = t->main ? t->pending_url : t->url;
    if (!strcmp(u, "about:start")) {
        c_text(&win, tx, ty, c_tr("Search or type a web address"), f_url, col.dim);
        return;
    }
    int secure = !strncmp(u, "https:", 6) && (t->main || !t->is_error), plain = !strncmp(u, "http:", 5);
    if (secure) { draw_lock(tx, py + ph / 2 - 8, col.dim); tx += 22; text_w -= 22; }
    else if (plain) {
        int w = c_text_width(c_tr("Not secure"), f_small);
        c_text(&win, tx, py + (ph - c_font_height(f_small)) / 2, c_tr("Not secure"), f_small, col.dim);
        c_fill(&win, tx + w + 8, py + 9, 1, ph - 18, col.line);
        tx += w + 17;
        text_w -= w + 17;
    }
    const char *shown = u;
    if (!strncmp(u, "https:", 6)) shown = u + 8;
    else if (plain) shown = u + 7;
    char fit[2100];
    fit_text(shown, f_url, text_w, fit, sizeof(fit));
    /* host part */
    size_t hl = strcspn(fit, "/?#");
    if (!secure && !plain) hl = strlen(fit);
    char host[600];
    copy_str(host, fit, hl + 1 < sizeof(host) ? (int)hl + 1 : (int)sizeof(host));
    int w = c_text(&win, tx, ty, host, f_url, col.text);
    c_text(&win, tx + w, ty, fit + strlen(host), f_url, col.dim);
}

static void book_rect(int i, int *x, int *w) {
    int bx = 8;
    for (int k = 0; k < nbooks; k++) {
        char fit[160];
        fit_text(books[k].title, f_small, 140, fit, sizeof(fit));
        int bw = c_text_width(fit, f_small) + 16 + 22;
        if (k == ren_book) {                            /* the name field while renaming */
            int tw = c_text_width(ren_text, f_small);
            bw = (tw < 120 ? 120 : tw > 260 ? 260 : tw) + 16 + 22 + 8;
        }
        if (k == i) { *x = bx; *w = bw; return; }
        bx += bw + 4;
    }
    *x = bx;
    *w = 0;
}

static void draw_bookbar(void) {
    if (!show_bookbar) return;
    int y = TABS_H + TOOL_H;
    c_fill(&win, 0, y, win.w, BOOK_H, col.toolbar);
    if (!nbooks) {
        c_text(&win, 12, y + (BOOK_H - c_font_height(f_small)) / 2, c_tr("Bookmarks appear here (click the star in the address bar)"), f_small, col.dim);
        return;
    }
    for (int i = 0; i < nbooks; i++) {
        int bx, bw;
        book_rect(i, &bx, &bw);
        if (bx + bw > win.w - 8) break;
        if (hover_book == i || drag_book == i) c_round_rect(&win, bx, y + 3, bw, BOOK_H - 6, 12, col.hover);
        draw_letter(bx + 6, y + 7, 16, books[i].url, books[i].title);
        int ty = y + (BOOK_H - c_font_height(f_small)) / 2;
        if (i == ren_book) {
            /* name field with a caret (Enter keeps it, Esc goes back) */
            int fx = bx + 24, fw = bw - 26;
            c_round_rect(&win, fx - 1, y + 3, fw + 2, BOOK_H - 6, 6, col.accent);
            c_round_rect(&win, fx + 1, y + 5, fw - 2, BOOK_H - 10, 5, col.pill_focus);
            int cx0 = win.cx0, cy0 = win.cy0, cx1 = win.cx1, cy1 = win.cy1;
            c_clip(&win, fx + 3, y, fw - 6, BOOK_H);
            int tw = c_text_width(ren_text, f_small);
            int sx = fx + 5;
            char before[128];
            copy_str(before, ren_text, sizeof(before));
            before[ren_caret < (int)strlen(before) ? ren_caret : (int)strlen(before)] = 0;
            int cw = c_text_width(before, f_small);
            if (cw > fw - 14) sx -= cw - (fw - 14);         /* keep the caret in view */
            if (ren_all && ren_text[0]) c_fill(&win, sx, ty, tw, c_font_height(f_small), (col.accent & 0xFFFFFF) | 0x50000000);
            c_text(&win, sx, ty, ren_text, f_small, col.text);
            if (!ren_all) c_fill(&win, sx + cw, ty, 1, c_font_height(f_small), col.text);
            win.cx0 = cx0; win.cy0 = cy0; win.cx1 = cx1; win.cy1 = cy1;
            continue;
        }
        char fit[160];
        fit_text(books[i].title, f_small, 140, fit, sizeof(fit));
        c_text(&win, bx + 28, ty, fit, f_small, col.text);
    }
    /* while dragging: a line where it will land */
    if (drag_book >= 0 && drag_book_to >= 0) {
        int lx, lw;
        book_rect(drag_book_to, &lx, &lw);
        c_round_rect(&win, lx - 3, y + 4, 2, BOOK_H - 8, 1, col.accent);
    }
}

static void draw_chrome(void) {
    c_clip(&win, 0, 0, 0, 0);
    draw_tabs();
    draw_toolbar();
    draw_bookbar();
    c_fill(&win, 0, top_h() - 1, win.w, 1, col.line);
}

static void draw_popup(void) {
    if (!pop.open) return;
    int h = 8;
    for (int i = 0; i < pop.n; i++) h += pop.items[i][0] == '-' ? 9 : 26;
    if (pop.y + h > win.h) pop.y = win.h - h > 0 ? win.h - h : 0;
    if (pop.x + pop.w > win.w) pop.x = win.w - pop.w > 0 ? win.w - pop.w : 0;
    c_round_rect(&win, pop.x + 1, pop.y + 2, pop.w, h, 8, C_RGBA(0, 0, 0, 40));
    c_round_rect(&win, pop.x, pop.y, pop.w, h, 8, c_theme.dark ? C_RGB(45, 46, 50) : C_RGB(255, 255, 255));
    c_round_outline(&win, pop.x, pop.y, pop.w, h, 8, col.line);
    int y = pop.y + 4;
    for (int i = 0; i < pop.n; i++) {
        if (pop.items[i][0] == '-') { c_fill(&win, pop.x + 8, y + 4, pop.w - 16, 1, col.line); y += 9; continue; }
        if (i == pop.hover) c_round_rect(&win, pop.x + 4, y, pop.w - 8, 26, 5, col.accent);
        char fit[200];
        fit_text(pop.items[i], f_tab, pop.w - 28, fit, sizeof(fit));
        c_text(&win, pop.x + 14, y + (26 - c_font_height(f_tab)) / 2, fit, f_tab, i == pop.hover ? C_RGB(255, 255, 255) : col.text);
        y += 26;
    }
}

static int popup_hit(int mx, int my) {
    if (!pop.open || mx < pop.x || mx >= pop.x + pop.w) return -1;
    int y = pop.y + 4;
    for (int i = 0; i < pop.n; i++) {
        int h = pop.items[i][0] == '-' ? 9 : 26;
        if (my >= y && my < y + h) return pop.items[i][0] == '-' ? -1 : i;
        y += h;
    }
    return -1;
}

static void popup_add(const char *text, int id) {
    if (pop.n >= 24) return;
    copy_str(pop.store[pop.n], text, 96);
    pop.items[pop.n] = pop.store[pop.n];
    pop.ids[pop.n] = id;
    pop.n++;
    int w = c_text_width(text, f_tab) + 40;
    if (w > pop.w) pop.w = w;
    if (pop.w > 360) pop.w = 360;
}

/* --- Frame: put everything on the screen ---------------------------------------------------------- */
static void frame_(void);
static void frame(void) {
    uint64_t f0 = c_millis();
    frame_();
    perf.draw += c_millis() - f0;
}
static void frame_(void) {
    if (!(dirty_all | dirty_chrome | dirty_page)) return;
    /* the window's title follows the tab in front */
    static char shown_title[256] = "\x01";
    const char *want = T() ? (T()->title[0] ? T()->title : c_tr("New Tab")) : c_tr("Browser");
    if (strcmp(shown_title, want)) { copy_str(shown_title, want, sizeof(shown_title)); c_window_title(&win, shown_title); }
    if (dirty_all) { dirty_chrome = 1; dirty_page = 1; }
    if (dirty_page) paint_rows(0, pg.h);
    if (dirty_chrome) draw_chrome();
    if (dirty_page) show_page_rows(0, pg.h);
    if (pop.open) { draw_popup(); c_present(&win); }
    else if (dirty_all || (dirty_chrome && dirty_page)) c_present(&win);
    else if (dirty_chrome) c_present_rect(&win, 0, 0, win.w, top_h());
    else c_present_rect(&win, 0, top_h(), win.w, view_h());
    dirty_all = dirty_chrome = dirty_page = 0;
}

/* scroll the current page to y (points) */
static void scroll_to(int y) {
    Tab *t = T();
    if (!t || !t->laid) return;
    int old = t->scroll;
    t->scroll = y;
    scroll_clamp(t);
    int dy = t->scroll - old;
    if (!dy) return;
    if (dirty_page || dirty_all || pop.open) return;     /* drawn whole anyway */
    uint64_t f0 = c_millis();
    scroll_by_pixels(dy);
    show_page_rows(0, pg.h);
    c_present_rect(&win, 0, top_h(), win.w, view_h());
    perf.draw += c_millis() - f0;
}

/* --- Smooth scrolling: wheel and keys glide to the new place (ease-out, ~150 ms) --- */
static struct { Tab *t; int from, to, dur; uint64_t start; } glide;

static int glide_target(Tab *t) { return glide.dur && glide.t == t ? glide.to : t->scroll; }

static void scroll_smooth(int y, int dur) {
    Tab *t = T();
    if (!t || !t->laid) return;
    int max = t->lay.height - view_h();
    if (y > max) y = max;
    if (y < 0) y = 0;
    if (y == glide_target(t)) return;
    glide.t = t;
    glide.from = t->scroll;
    glide.to = y;
    glide.start = c_millis();
    glide.dur = dur;
}

static void glide_stop(void) { glide.dur = 0; }
static int scrolling(void) { return glide.dur || drag_scroll; }

/* one step of the glide; called each round of the main loop */
static void glide_step(void) {
    if (!glide.dur) return;
    Tab *t = T();
    if (glide.t != t || !t || !t->laid) { glide.dur = 0; return; }
    float p = (float)(c_millis() - glide.start) / glide.dur;
    if (p >= 1) { glide.dur = 0; scroll_to(glide.to); return; }
    float e = 1 - (1 - p) * (1 - p) * (1 - p);          /* fast start, soft landing */
    scroll_to(glide.from + (int)((glide.to - glide.from) * e + (glide.to > glide.from ? 0.5f : -0.5f)));
}

/* only the overlays changed (status bubble, caret): show the bottom rows again */
static void refresh_overlays(int y0, int y1) {
    if (dirty_page || dirty_all || pop.open) return;
    show_page_rows(y0, y1);
    c_present_rect(&win, 0, top_h() + y0, win.w, y1 - y0);
}

/* --- Menus ------------------------------------------------------------------------------------------- */
enum {
    M_NEW_TAB = 1, M_CLOSE_TAB, M_REOPEN, M_LOCATION, M_RELOAD = 10, M_STOP, M_BOOKBAR, M_SOURCE, M_NEXT_TAB, M_PREV_TAB,
    M_BACK = 20, M_FORWARD, M_HOME, M_BOOKMARK = 30, M_ABOUT = 40, M_SAVE_PAGE = 50, M_BOOKS = 1000,
    /* popup only */
    P_OPEN_TAB = 2000, P_OPEN_HERE, P_BOOK_DELETE, P_BOOK_OPEN_TAB, P_BOOK_RENAME, P_OPTION = 3000
};

static void set_menus(void) {
    static CMenuItem items[80];
    static char titles[64][130];
    int n = 0;
    CMenuItem fixed[] = {
        {"File", "New Tab", "Ctrl+T", M_NEW_TAB}, {"File", "Reopen Closed Tab", "Ctrl+Shift+T", M_REOPEN},
        {"File", "Open Location", "Ctrl+L", M_LOCATION}, {"File", "Save Page As...", "Ctrl+S", M_SAVE_PAGE},
        {"File", "-", "", 0}, {"File", "Close Tab", "Ctrl+W", M_CLOSE_TAB},
        {"View", "Reload", "Ctrl+R", M_RELOAD}, {"View", "Stop", "Esc", M_STOP}, {"View", "-", "", 0},
        {"View", "Bookmarks Bar", "Ctrl+Shift+B", M_BOOKBAR}, {"View", "Page Source", "Ctrl+U", M_SOURCE}, {"View", "-", "", 0},
        {"View", "Next Tab", "Ctrl+Tab", M_NEXT_TAB}, {"View", "Previous Tab", "Ctrl+Shift+Tab", M_PREV_TAB},
        {"History", "Back", "Alt+Left", M_BACK}, {"History", "Forward", "Alt+Right", M_FORWARD}, {"History", "Start Page", "Alt+Home", M_HOME},
        {"Bookmarks", "Bookmark This Page", "Ctrl+D", M_BOOKMARK},
    };
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) items[n++] = fixed[i];
    if (nbooks) items[n++] = (CMenuItem){"Bookmarks", "-", "", 0};
    for (int i = 0; i < nbooks && i < 40; i++) {
        fit_text(books[i].title, C_FONT_NORMAL, 260, titles[i], sizeof(titles[i]));
        items[n++] = (CMenuItem){"Bookmarks", titles[i], "", M_BOOKS + i};
    }
    items[n++] = (CMenuItem){"Help", "About Browser", "", M_ABOUT};
    c_menu_set(&win, items, n);
}

static void focus_address(void) {
    Tab *t = T();
    if (!t) return;
    if (!t->typing) {
        copy_str(t->typed, strcmp(t->url, "about:start") ? t->url : "", sizeof(t->typed));
        t->typing = 1;
    }
    addr_focus = 1;
    addr_all = 1;
    addr_caret = (int)strlen(t->typed);
    caret_on = 1;
    caret_time = c_millis();
    dirty_chrome = 1;
}

static void save_page(Tab *t) {
    if (!t || !t->source) return;
    char name[200], path[1024];
    copy_str(name, t->title[0] ? t->title : c_tr("page"), 160);
    for (char *p = name; *p; p++) if (*p == '/' || *p == '\\' || *p == ':' || *p == '?' || *p == '*' || *p == '"' || (unsigned char)*p < 32) *p = '_';
    strcat(name, ".html");
    frame();                                            /* the window is up to date before the dialog */
    if (!c_save_dialog(&win, "Save Page As", name, path, sizeof(path))) { dirty_all = 1; return; }
    FILE *f = fopen(path, "wb");
    char msg[300];
    const char *sl = strrchr(path, '/');
    if (f && fwrite(t->source, 1, t->source_len, f) == t->source_len) snprintf(msg, sizeof(msg), c_tr("Saved %s"), sl ? sl + 1 : path);
    else snprintf(msg, sizeof(msg), c_tr("Could not save %s"), sl ? sl + 1 : path);
    if (f) fclose(f);
    c_notify(msg);
    dirty_all = 1;
}

static void command(int id) {
    Tab *t = T();
    switch (id) {
    case M_NEW_TAB: new_tab(0, 1); break;
    case M_CLOSE_TAB: close_tab(cur); break;
    case M_REOPEN: if (nclosed) { new_tab(closed_urls[0], 1); memmove(closed_urls[0], closed_urls[1], sizeof(closed_urls[0]) * 7); nclosed--; } break;
    case M_LOCATION: focus_address(); break;
    case M_RELOAD: if (t && t->main) { c_fetch_free(t->main); t->main = 0; } reload(); break;
    case M_STOP: if (t && t->main) { c_fetch_free(t->main); t->main = 0; cancel_jobs(t); dirty_chrome = 1; } break;
    case M_BOOKBAR:
        show_bookbar = !show_bookbar;
        c_pref_set_int("bookmarks_bar", C_PREF_BOOL, show_bookbar);
        pg_alloc();
        for (int i = 0; i < ntabs; i++) if (tabs[i]->doc) tabs[i]->relayout = 1, tabs[i]->relayout_at = 0;
        dirty_all = 1;
        break;
    case M_SOURCE:
        if (t && strncmp(t->url, "about:", 6) && strncmp(t->url, "view-source:", 12)) {
            char u[2100];
            snprintf(u, sizeof(u), "view-source:%s", t->url);
            new_tab(u, 1);
        }
        break;
    case M_NEXT_TAB: select_tab((cur + 1) % ntabs); break;
    case M_PREV_TAB: select_tab((cur + ntabs - 1) % ntabs); break;
    case M_BACK: go_back(); break;
    case M_FORWARD: go_forward(); break;
    case M_HOME: if (t) navigate(t, "about:start", NAV_NEW); break;
    case M_BOOKMARK: toggle_bookmark(); break;
    case M_SAVE_PAGE: save_page(t); break;
    case M_ABOUT: new_tab("about:browser", 1); break;
    default:
        if (id >= M_BOOKS && id < M_BOOKS + nbooks && t) navigate(t, books[id - M_BOOKS].url, NAV_NEW);
    }
    dirty_chrome = 1;
}

/* --- Mouse ----------------------------------------------------------------------------------------- */
static Item *item_at(Tab *t, int x, int y, int want_link) {
    if (!t || !t->laid) return 0;
    int py = y - top_h() + t->scroll;
    for (int i = t->lay.n - 1; i >= 0; i--) {
        Item *it = &t->lay.items[i];
        if (x < it->x || x >= it->x + it->w || py < it->y || py >= it->y + it->h) continue;
        if (it->clipped && (x < it->clip[0] || x >= it->clip[2] || py < it->clip[1] || py >= it->clip[3])) continue;
        if (it->kind == IT_BOX && it->owner && it->owner->type == N_ELEMENT &&
            (it->owner->tag == T_INPUT || it->owner->tag == T_SELECT || it->owner->tag == T_TEXTAREA)) {
            /* the field's padding and border belong to the field, like in Chrome */
            for (int k = i + 1; k < t->lay.n; k++)
                if (t->lay.items[k].kind == IT_FIELD && t->lay.items[k].node == it->owner) return &t->lay.items[k];
        }
        if (want_link && !it->link && it->kind != IT_FIELD) continue;
        return it;
    }
    return 0;
}

static void link_url(Tab *t, Node *a, char *out, int max) {
    const char *href = node_attr(a, "href");
    out[0] = 0;
    if (!href || !t->doc) return;
    c_url_resolve(t->doc->base_url, href, out, max);
}

static int hit_tab(int mx, int my, int *close) {
    *close = 0;
    if (my >= TABS_H || my < 6) return -1;
    int w = tab_w(), x = 8;
    for (int i = 0; i < ntabs; i++, x += w) {
        if (mx >= x && mx < x + w) {
            int show_close = i == cur || i == hover_tab || w >= 100;
            if (show_close && mx >= x + w - 28 && mx < x + w - 6 && my >= 12 && my < 32) *close = 1;
            return i;
        }
    }
    if (mx >= x + 6 && mx < x + 34) return -2;      /* + */
    return -1;
}

static int hit_button(int mx, int my) {
    if (my < TABS_H || my >= TABS_H + TOOL_H) return -1;
    if (mx >= 8 && mx < 40) return 1;
    if (mx >= 44 && mx < 76) return 2;
    if (mx >= 80 && mx < 112) return 3;
    int px, py, pw, ph;
    pill_rect(&px, &py, &pw, &ph);
    if (mx >= px + pw - 36 && mx < px + pw && T() && !addr_focus && strncmp(T()->url, "about:start", 11)) return 4;
    if (mx >= px && mx < px + pw) return 5;
    return -1;
}

static int hit_book(int mx, int my) {
    if (!show_bookbar || my < TABS_H + TOOL_H || my >= TABS_H + TOOL_H + BOOK_H) return -1;
    for (int i = 0; i < nbooks; i++) {
        int bx, bw;
        book_rect(i, &bx, &bw);
        if (bx + bw > win.w - 8) break;
        if (mx >= bx && mx < bx + bw) return i;
    }
    return -1;
}

static void mouse_move(int mx, int my) {
    mouse_x = mx;
    mouse_y = my;
    Tab *t = T();
    if (pop.open) {
        int h = popup_hit(mx, my);
        if (h != pop.hover) { pop.hover = h; dirty_all = 1; }
        return;
    }
    if (drag_scroll && t && t->laid) {
        int vh = view_h();
        int th = vh * vh / t->lay.height;
        if (th < 30) th = 30;
        int y = my - top_h() - drag_offset;
        glide_stop();
        if (vh - th > 0) scroll_to((int)((long)y * (t->lay.height - vh) / (vh - th)));
        return;
    }
    {   /* the scroll bar gets wider under the mouse */
        static int was_wide;
        int wide = mx >= win.w - 14 && my >= top_h();
        if (wide != was_wide) { was_wide = wide; refresh_overlays(0, pg.h); }
    }
    if (drag_book >= 0 && (abs(mx - down_x) > 4 || abs(my - down_y) > 4)) {
        int to = nbooks;
        for (int i = 0; i < nbooks; i++) {
            int bx, bw;
            book_rect(i, &bx, &bw);
            if (bx + bw > win.w - 8) { to = i; break; }
            if (mx < bx + bw / 2) { to = i; break; }
        }
        if (to != drag_book_to) { drag_book_to = to; dirty_chrome = 1; }
        return;
    }
    int close;
    int ht = hit_tab(mx, my, &close);
    int hb = ht == -2 ? 10 : hit_button(mx, my);
    int hk = hit_book(mx, my);
    int hc = ht >= 0 && close ? ht : -1;
    if (ht < 0) ht = -1;
    if (ht != hover_tab || hb != hover_btn || hk != hover_book || hc != hover_close) {
        hover_tab = ht; hover_btn = hb; hover_book = hk; hover_close = hc;
        dirty_chrome = 1;
    }
    char link[2048] = "";
    if (my >= top_h() && t) {
        Item *it = item_at(t, mx, my, 1);
        if (it && it->link && it->link->tag == T_A) link_url(t, it->link, link, sizeof(link));
    }
    if (strcmp(link, hover_link)) copy_str(hover_link, link, sizeof(hover_link));   /* the main loop shows it */
}

static void open_link(Tab *t, Node *a, int new_tab_mode) {
    char url[2048];
    link_url(t, a, url, sizeof(url));
    if (!url[0]) return;
    if (!strncmp(url, "javascript:", 11)) {               /* runs in the page, nothing is loaded */
        if (t->js && !new_tab_mode) { js_run_url(t->js, url); js_after_event(t); }
        return;
    }
    const char *target = node_attr(a, "target");
    if (!new_tab_mode && target && str_ieq(target, "_blank")) new_tab_mode = 1;
    if (new_tab_mode && strncmp(url, "javascript:", 11)) new_tab(url, new_tab_mode == 1);
    else navigate(t, url, NAV_NEW);
}

/* the element under the mouse, for the page's scripts */
static Node *target_at(Tab *t, int mx, int my) {
    Item *top = item_at(t, mx, my, 0);
    Node *n = top ? (top->node ? top->node : top->owner ? top->owner : top->link) : 0;
    return n ? n : t->doc ? t->doc->body : 0;
}

/* a radio button goes on: the others of its group in the same form go off */
static void radio_others_off(Tab *t, Node *n) {
    const char *name = node_attr(n, "name");
    Node *f = form_of(n);
    if (name && f) {
        for (int i = 0; i < t->lay.n; i++) {
            Node *o = t->lay.items[i].node;
            if (t->lay.items[i].kind == IT_FIELD && o && o != n && t->lay.items[i].sub == 3 && form_of(o) == f &&
                node_attr(o, "name") && !strcmp(node_attr(o, "name"), name)) o->flags &= ~NF_CHECKED;
        }
    }
}

/* a <select> was clicked: a popup with its options under it */
static void open_select(Tab *t, const Item *it, Node *n) {
    memset(&pop, 0, sizeof(pop));
    pop.open = 1;
    pop.x = it->x;
    pop.y = it->y - t->scroll + top_h() + it->h;
    pop.w = it->w;
    pop.hover = -1;
    pop_node = n;
    int k = 0;
    for (Node *o = n->first; o; o = o->next) {
        Node *list = o->type == N_ELEMENT && o->tag == T_OPTGROUP ? o->first : o;
        for (Node *q = list; q; q = (o->type == N_ELEMENT && o->tag == T_OPTGROUP) ? q->next : 0) {
            if (q->type == N_ELEMENT && q->tag == T_OPTION) {
                char txt[96];
                node_text(q, txt, sizeof(txt));
                popup_add(txt, P_OPTION + k);
                k++;
            }
            if (!(o->type == N_ELEMENT && o->tag == T_OPTGROUP)) break;
        }
    }
    dirty_all = 1;
}

/* a text field was clicked: it gets the focus (scripts hear of it) and the caret */
static void focus_field(Tab *t, const Item *it, Node *n, Node *old_focus) {
    t->focus = n;
    if (t->js && n != old_focus) {
        if (old_focus) { js_event(t->js, old_focus, "change"); js_event(t->js, old_focus, "blur"); }
        js_event(t->js, n, "focus");
        js_after_event(t);
    }
    if (!n->form_value) {
        const char *v = it->sub == 5 ? 0 : node_attr(n, "value");
        char tmp[2048] = "";
        if (it->sub == 5) node_text(n, tmp, sizeof(tmp));
        n->form_value = arena_strdup(&t->doc->arena, v ? v : tmp);
    }
    addr_focus = 0;
    caret_on = 1;
    caret_time = c_millis();
    dirty_all = 1;
}

/* a click on a form field (it->node) */
static void click_field(Tab *t, const Item *it, Node *old_focus) {
    Node *n = it->node;
    unsigned char was = n->flags;
    switch (it->sub) {
    case 2:                                         /* checkbox */
        n->flags ^= NF_CHECKED;
        if (t->js) {
            if (js_event(t->js, n, "click")) n->flags = was;
            else { js_event(t->js, n, "input"); js_event(t->js, n, "change"); }
            js_after_event(t);
        }
        break;
    case 3:                                         /* radio: the others in the group go off */
        radio_others_off(t, n);
        n->flags |= NF_CHECKED;
        if (t->js) {
            if (js_event(t->js, n, "click")) n->flags = was;
            else if (!(was & NF_CHECKED)) { js_event(t->js, n, "input"); js_event(t->js, n, "change"); }
            js_after_event(t);
        }
        break;
    case 1: case 8: {                               /* submit button */
        const char *type = node_attr(n, "type");
        if (type && (str_ieq(type, "button") || str_ieq(type, "reset"))) { if (!t->js) c_notify("This button needs JavaScript"); break; }
        submit_form(t, form_of(n), n);
        return;
    }
    case 4:                                         /* select: a popup with the options */
        open_select(t, it, n);
        return;
    default:                                        /* text field */
        if (n->tag == T_INPUT && node_attr(n, "type") && str_ieq(node_attr(n, "type"), "file")) {
            char types[128], path[1024];
            accept_types(node_attr(n, "accept"), types, sizeof(types));
            frame();                                /* the window is up to date before the dialog */
            if (c_open_dialog(&win, "Choose File", types[0] ? types : 0, path, sizeof(path)))
                n->form_value = arena_strdup(&t->doc->arena, path);
            dirty_all = 1;
            return;
        }
        focus_field(t, it, n, old_focus);
        return;
    }
    dirty_page = 1;
}

static void click_page(Tab *t, int mx, int my, int middle) {
    Item *it = item_at(t, mx, my, 1);
    Item itv;                                           /* a copy: scripts may lay the page out again meanwhile */
    if (it) { itv = *it; it = &itv; }
    Node *old_focus = t->focus;
    t->focus = 0;
    int toggle = it && it->kind == IT_FIELD && it->node && (it->sub == 2 || it->sub == 3);
    if (t->js && !middle && !toggle) {
        /* the page's scripts see the click first; preventDefault() stops what the browser would do */
        Node *target = target_at(t, mx, my);
        Document *d0 = t->doc;
        int stop = target && js_event(t->js, target, "click");
        js_after_event(t);
        if (t->doc != d0) return;                     /* the script went to another page */
        if (stop) { if (old_focus) dirty_page = 1; return; }
    }
    if (it && it->kind == IT_FIELD && it->node) {
        click_field(t, it, old_focus);
        return;
    }
    if (old_focus) {
        dirty_page = 1;
        if (t->js) { js_event(t->js, old_focus, "change"); js_event(t->js, old_focus, "blur"); js_after_event(t); }
    }
    if (it && it->link) {
        Node *a = it->link;
        if (a->tag == T_BUTTON) {
            const char *type = node_attr(a, "type");
            if (type && (str_ieq(type, "button") || str_ieq(type, "reset"))) { if (!t->js) c_notify("This button needs JavaScript"); return; }
            submit_form(t, form_of(a), a);
            return;
        }
        open_link(t, a, middle ? 2 : 0);
    }
}

static void mouse_down(int mx, int my, int buttons) {
    Tab *t = T();
    if ((buttons & 2) && !(buttons & 5)) return;        /* right button: EV_RIGHT_CLICK does it */
    down_x = mx; down_y = my; down_btn = buttons;
    if (pop.open) {
        int h = popup_hit(mx, my);
        int id = h >= 0 ? pop.ids[h] : -1;
        pop.open = 0;
        dirty_all = 1;
        if (id < 0) return;
        if (id >= P_OPTION && pop_node) {
            int k = 0;
            for (Node *o = pop_node->first; o; o = o->next) {
                Node *list = o->type == N_ELEMENT && o->tag == T_OPTGROUP ? o->first : o;
                for (Node *q = list; q; q = (o->type == N_ELEMENT && o->tag == T_OPTGROUP) ? q->next : 0) {
                    if (q->type == N_ELEMENT && q->tag == T_OPTION) {
                        if (k == id - P_OPTION) q->flags |= NF_CHECKED; else q->flags &= ~NF_CHECKED;
                        k++;
                    }
                    if (!(o->type == N_ELEMENT && o->tag == T_OPTGROUP)) break;
                }
            }
            if (t && t->js) { js_event(t->js, pop_node, "input"); js_event(t->js, pop_node, "change"); js_after_event(t); }
            return;
        }
        if (id == P_OPEN_TAB && pop_url[0]) new_tab(pop_url, 0);
        else if (id == P_OPEN_HERE && pop_url[0] && t) navigate(t, pop_url, NAV_NEW);
        else if (id == P_BOOK_RENAME) {
            int i = bookmark_index(pop_url);
            if (i >= 0) {
                if (addr_focus) { addr_focus = 0; if (t) t->typing = 0; }
                if (t) t->focus = 0;
                ren_book = i;
                copy_str(ren_text, books[i].title, sizeof(ren_text));
                ren_caret = (int)strlen(ren_text);
                ren_all = 1;
                dirty_chrome = 1;
            }
        } else if (id == P_BOOK_DELETE) {
            rename_finish(0);
            int i = bookmark_index(pop_url);
            if (i >= 0) { memmove(&books[i], &books[i + 1], sizeof(Bookmark) * (nbooks - i - 1)); nbooks--; save_bookmarks(); set_menus(); }
        } else if (id == P_BOOK_OPEN_TAB && pop_url[0]) new_tab(pop_url, 1);
        else command(id);
        return;
    }
    if (ren_book >= 0) {
        if (hit_book(mx, my) == ren_book) return;       /* clicks inside the name field */
        rename_finish(1);
    }
    if ((buttons & 1) && hit_book(mx, my) >= 0) { drag_book = hit_book(mx, my); drag_book_to = -1; }
    int close;
    int ht = hit_tab(mx, my, &close);
    if (ht == -2) { new_tab(0, 1); return; }
    if (ht >= 0) {
        if (close || (buttons & 4)) close_tab(ht);
        else select_tab(ht);
        return;
    }
    int hb = hit_button(mx, my);
    if (hb == 5) {
        if (!addr_focus) focus_address();
        else {
            /* caret to the click */
            int px, py, pw, ph;
            pill_rect(&px, &py, &pw, &ph);
            int x = mx - px - 14, best = 0;
            char tmp[2048];
            int len = (int)strlen(t->typed);
            for (int i = 0; i <= len; i++) {
                if (i < len && ((unsigned char)t->typed[i] & 0xC0) == 0x80) continue;
                copy_str(tmp, t->typed, sizeof(tmp));
                tmp[i] = 0;
                if (c_text_width(tmp, f_url) <= x + 3) best = i;
            }
            addr_caret = best;
            addr_all = 0;
        }
        dirty_chrome = 1;
        return;
    }
    if (hb >= 1 && hb <= 4) return;                     /* acts on release */
    if (addr_focus && my >= TABS_H + TOOL_H) { addr_focus = 0; if (t) t->typing = 0; dirty_chrome = 1; }
    if (my >= top_h() && mx >= win.w - 12 && t && t->laid && t->lay.height > view_h()) {
        int vh = view_h();
        int th = vh * vh / t->lay.height;
        if (th < 30) th = 30;
        int ty = (vh - th) * t->scroll / (t->lay.height - vh);
        int y = my - top_h();
        drag_scroll = 1;
        drag_offset = (y >= ty && y < ty + th) ? y - ty : th / 2;
        mouse_move(mx, my);
        return;
    }
}

static void mouse_up(int mx, int my) {
    Tab *t = T();
    if (drag_book >= 0) {
        int from = drag_book, to = drag_book_to;
        drag_book = drag_book_to = -1;
        dirty_chrome = 1;
        if (to >= 0) { move_bookmark(from, to); set_menus(); hover_book = -1; return; }   /* was a drag, not a click */
    }
    if ((down_btn & 2) && !(down_btn & 5)) return;
    if (drag_scroll) { drag_scroll = 0; dirty_page = 1; return; }
    int moved = abs(mx - down_x) > 4 || abs(my - down_y) > 4;
    if (moved) return;
    int hb = hit_button(mx, my);
    if (hb >= 0 && hb == hit_button(down_x, down_y)) {
        if (hb == 1) go_back();
        else if (hb == 2) go_forward();
        else if (hb == 3) reload();
        else if (hb == 4) toggle_bookmark();
        dirty_chrome = 1;
        return;
    }
    int hk = hit_book(mx, my);
    if (hk >= 0 && t) {
        if (down_btn & 4) new_tab(books[hk].url, 0);
        else navigate(t, books[hk].url, NAV_NEW);
        return;
    }
    if (my >= top_h() && t) click_page(t, mx, my, down_btn & 4);
}

static void right_click(int mx, int my) {
    Tab *t = T();
    memset(&pop, 0, sizeof(pop));
    pop.x = mx;
    pop.y = my;
    pop.w = 200;
    pop.hover = -1;
    pop_url[0] = 0;
    int hk = hit_book(mx, my);
    if (hk >= 0) {
        copy_str(pop_url, books[hk].url, sizeof(pop_url));
        popup_add(c_tr("Open in New Tab"), P_BOOK_OPEN_TAB);
        popup_add(c_tr("Rename..."), P_BOOK_RENAME);
        popup_add(c_tr("Delete Bookmark"), P_BOOK_DELETE);
    } else if (my >= top_h() && t) {
        Item *it = item_at(t, mx, my, 1);
        if (it && it->link && it->link->tag == T_A) {
            link_url(t, it->link, pop_url, sizeof(pop_url));
            popup_add(c_tr("Open Link in New Tab"), P_OPEN_TAB);
            popup_add(c_tr("Open Link"), P_OPEN_HERE);
            popup_add("-", 0);
        }
        popup_add(c_tr("Back"), M_BACK);
        popup_add(c_tr("Forward"), M_FORWARD);
        popup_add(c_tr("Reload"), M_RELOAD);
        popup_add("-", 0);
        popup_add(c_tr("Bookmark This Page"), M_BOOKMARK);
        popup_add(c_tr("Save Page As..."), M_SAVE_PAGE);
        popup_add(c_tr("View Page Source"), M_SOURCE);
    } else return;
    pop.open = 1;
    dirty_all = 1;
}

/* --- Keyboard ------------------------------------------------------------------------------------- */
static void edit_text(char *s, int max, int *caret, int *all, int key) {
    int len = (int)strlen(s);
    if (*all && (key == K_BACKSPACE || key == K_DELETE || (key >= 32 && key < 0x100) || key >= 0x200)) {
        s[0] = 0; len = 0; *caret = 0; *all = 0;
        if (key == K_BACKSPACE || key == K_DELETE) return;
    }
    if (key == K_LEFT) { if (*all) { *all = 0; *caret = 0; return; } *caret = c_utf8_prev(s, *caret); return; }
    if (key == K_RIGHT) { if (*all) { *all = 0; *caret = len; return; } *caret = c_utf8_next(s, len, *caret); return; }
    if (key == K_HOME) { *all = 0; *caret = 0; return; }
    if (key == K_END) { *all = 0; *caret = len; return; }
    if (key == K_BACKSPACE) {
        if (*caret <= 0) return;
        int p = c_utf8_prev(s, *caret);
        memmove(s + p, s + *caret, len - *caret + 1);
        *caret = p;
        return;
    }
    if (key == K_DELETE) {
        if (*caret >= len) return;
        int p = c_utf8_next(s, len, *caret);
        memmove(s + *caret, s + p, len - p + 1);
        return;
    }
    if (key >= 32 && (key < 0x100 || key >= 0x200) && key != 127) {
        char u[8];
        int k = c_utf8_encode(u, key);
        if (len + k >= max) return;
        memmove(s + *caret + k, s + *caret, len - *caret + 1);
        memcpy(s + *caret, u, k);
        *caret += k;
    }
}

static void key(int k, int mods) {
    Tab *t = T();
    int ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT, alt = mods & MOD_ALT;
    if (pop.open) { if (k == K_ESC) { pop.open = 0; dirty_all = 1; } return; }
    if (ren_book >= 0) {
        if (k == K_ENTER) { rename_finish(1); set_menus(); }
        else if (k == K_ESC) rename_finish(0);
        else if (ctrl && (k == 'a' || k == 'A')) ren_all = 1;
        else if (!ctrl && !alt) edit_text(ren_text, sizeof(ren_text), &ren_caret, &ren_all, k);
        dirty_chrome = 1;
        return;
    }
    if (ctrl) {
        int c = k < 0x100 ? tolower(k) : k;
        switch (c) {
        case 't': command(shift ? M_REOPEN : M_NEW_TAB); return;
        case 'w': command(M_CLOSE_TAB); return;
        case 'l': command(M_LOCATION); return;
        case 'r': command(M_RELOAD); return;
        case 'd': command(M_BOOKMARK); return;
        case 'u': command(M_SOURCE); return;
        case 's': command(M_SAVE_PAGE); return;
        case 'b': if (shift) command(M_BOOKBAR); return;
        case K_TAB: command(shift ? M_PREV_TAB : M_NEXT_TAB); return;
        case 'a': if (addr_focus) { addr_all = 1; dirty_chrome = 1; } return;
        }
        if (c >= '1' && c <= '9') { select_tab(c == '9' ? ntabs - 1 : c - '1'); return; }
        return;
    }
    if (alt) {
        if (k == K_LEFT) go_back();
        else if (k == K_RIGHT) go_forward();
        else if (k == K_HOME) command(M_HOME);
        return;
    }
    if (k == K_F5) { command(M_RELOAD); return; }
    if (k == K_F6) { focus_address(); return; }
    if (addr_focus && t) {
        if (k == K_ENTER) { go_typed(); return; }
        if (k == K_ESC) { addr_focus = 0; t->typing = 0; dirty_chrome = 1; return; }
        if (k == K_TAB || k == K_UP || k == K_DOWN) return;
        edit_text(t->typed, sizeof(t->typed), &addr_caret, &addr_all, k);
        caret_on = 1;
        caret_time = c_millis();
        dirty_chrome = 1;
        return;
    }
    if (t && t->focus) {
        Node *n = t->focus;
        int textarea = n->tag == T_TEXTAREA;
        if (k == K_ESC) { t->focus = 0; dirty_page = 1; return; }
        if (k == K_ENTER && !textarea) { submit_form(t, form_of(n), 0); return; }
        char buf[2048];
        copy_str(buf, n->form_value, sizeof(buf));
        int caret = (int)strlen(buf), all = 0;
        if (k == K_ENTER) k = '\n';
        if (k == K_LEFT || k == K_RIGHT || k == K_HOME || k == K_END || k == K_UP || k == K_DOWN || k == K_TAB) return;
        edit_text(buf, sizeof(buf), &caret, &all, k);
        n->form_value = arena_strdup(&t->doc->arena, buf);
        if (t->js) { js_event(t->js, n, "input"); js_after_event(t); }
        caret_on = 1;
        caret_time = c_millis();
        dirty_page = 1;
        return;
    }
    if (k == K_ESC) { command(M_STOP); return; }
    if (!t) return;
    int vh = view_h();
    switch (k) {
    case K_DOWN: scroll_smooth(glide_target(t) + 48, 110); break;
    case K_UP: scroll_smooth(glide_target(t) - 48, 110); break;
    case K_PAGE_DOWN: scroll_smooth(glide_target(t) + vh - 48, 180); break;
    case K_PAGE_UP: scroll_smooth(glide_target(t) - vh + 48, 180); break;
    case ' ': scroll_smooth(glide_target(t) + (shift ? -(vh - 48) : vh - 48), 180); break;
    case K_HOME: scroll_smooth(0, 260); break;
    case K_END: scroll_smooth(t->laid ? t->lay.height : 0, 260); break;
    case K_BACKSPACE: go_back(); break;
    }
}

/* --- Main -------------------------------------------------------------------------------------------- */
static void resized(void) {
    pg_alloc();
    Tab *t = T();
    if (t && t->doc) { t->restyle = 1; do_layout(t); }   /* the other tabs: when they are selected */
    dirty_all = 1;
}

static void setup_fonts(void) {
    f_tab = c_font("Inter-Regular", 13);
    f_url = c_font("Inter-Regular", 14);
    f_small = c_font("Inter-Regular", 12);
    f_bubble = c_font("Inter-Regular", 12);
    f_letter = c_font("Inter-SemiBold", 10);
    f_icon = c_font("DejaVuSans", 18);
    f_icon_small = c_font("DejaVuSans", 13);
    if (f_tab < 0) f_tab = C_FONT_NORMAL;
    if (f_url < 0) f_url = C_FONT_NORMAL;
    if (f_small < 0) f_small = C_FONT_NORMAL;
    if (f_bubble < 0) f_bubble = C_FONT_NORMAL;
    if (f_letter < 0) f_letter = C_FONT_BOLD;
    if (f_icon < 0) f_icon = C_FONT_NORMAL;
    if (f_icon_small < 0) f_icon_small = C_FONT_NORMAL;
}

int main(int argc, char **argv) {
    /* as big as fits (the system refuses windows taller than the screen allows) */
    static const int sizes[][2] = {{1180, 720}, {1100, 680}, {1000, 640}, {900, 580}, {760, 480}};
    int opened = 0;
    for (int i = 0; i < 5 && !opened; i++) opened = c_window_open(&win, sizes[i][0], sizes[i][1], "Browser", WINDOW_RESIZABLE) >= 0;
    if (!opened) return 1;
    c_fetch_identity(NET_USER_AGENT, NET_ACCEPT, NET_LANGUAGE);
    setup_fonts();
    load_colors();
    show_bookbar = (int)c_pref_int("bookmarks_bar", 1);
    load_bookmarks();
    set_menus();
    pg_alloc();
    if (argc > 1 && argv[1][0]) {
        char url[2048];
        if (argv[1][0] == '/') snprintf(url, sizeof(url), "file://%s", argv[1]);
        else address_to_url(argv[1], url, sizeof(url));
        new_tab(url, 1);
        addr_focus = 0;
    } else new_tab(0, 1);
    frame();
    CEvent e;
    for (;;) {
        int busy = any_work() || glide.dur;
        int wait = glide.dur ? 4 : busy ? 15 : (addr_focus || (T() && T()->focus)) ? 530 : -1;
        int jw = js_wait();
        if (jw >= 0 && (wait < 0 || jw < wait)) wait = jw;
        int got = c_event(&e, wait);
        uint64_t round0 = c_millis();
        int scroll_acc = 0;
        while (got) {
            switch (e.type) {
            case EV_CLOSE: return 0;
            case EV_RESIZE: c_window_resize(&win, e.x, e.y); resized(); break;
            case EV_REDRAW: load_colors(); dirty_all = 1; break;
            case EV_MENU: command(e.x); break;
            case EV_KEY: key(e.key, e.mods); break;
            case EV_MOUSE_MOVE: mouse_move(e.x, e.y); break;
            case EV_MOUSE_DOWN: mouse_down(e.x, e.y, e.buttons); break;
            case EV_MOUSE_UP: mouse_up(e.x, e.y); break;
            case EV_RIGHT_CLICK: right_click(e.x, e.y); break;
            case EV_WHEEL:
                if (pop.open) { pop.open = 0; dirty_all = 1; }
                scroll_acc -= e.wheel * 80;
                break;
            case EV_FOCUS: if (!e.x) { caret_on = 0; dirty_chrome = 1; } break;
            }
            got = c_event(&e, 0);
        }
        if (scroll_acc && T()) scroll_smooth(glide_target(T()) + scroll_acc, 150);
        glide_step();
        pump();
        if (busy && !any_work()) dirty_chrome = 1;      /* loading just ended: the spinner goes away */
        /* caret blinks */
        if ((addr_focus || (T() && T()->focus)) && c_millis() - caret_time >= 530) {
            caret_on = !caret_on;
            caret_time = c_millis();
            if (addr_focus) dirty_chrome = 1;
            else refresh_overlays(0, pg.h);
        }
        /* the spinner turns */
        static uint64_t last_spin;
        if (busy && c_millis() - last_spin > 90) {
            last_spin = c_millis();
            for (int i = 0; i < ntabs; i++) if (loading(tabs[i])) dirty_chrome = 1;
        }
        /* the status bubble changed */
        static char last_bubble[600];
        char bt[600];
        bubble_text(bt, sizeof(bt));
        if (strcmp(bt, last_bubble)) { copy_str(last_bubble, bt, sizeof(last_bubble)); refresh_overlays(pg.h - 30, pg.h); }
        frame();
        /* how long this round took; now and then a line in the system log if it was slow */
        uint64_t took = c_millis() - round0, now = c_millis();
        perf.rounds++;
        if (took > 50) perf.slow++;
        if (took > perf.worst) perf.worst = took;
        if (!perf.since) perf.since = now;
        if (now - perf.since >= 10000) {
            if (perf.slow)
                fprintf(stderr, "slow: %d of %d rounds over 50 ms (worst %d ms) in %d s; scripts %d ms, layout %d ms, pictures %d ms, "
                        "drawing %d ms; window %dx%d px\n", perf.slow, perf.rounds, (int)perf.worst, (int)((now - perf.since) / 1000),
                        (int)perf.js, (int)perf.lay, (int)perf.img, (int)perf.draw, win.pw, win.ph);
            memset(&perf, 0, sizeof(perf));
            perf.since = now;
        }
    }
}
