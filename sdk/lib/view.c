/* Colibri SDK -- a view of a file inside any window, and what shows it.

   The host's side (c_view_...): a rectangle of your window shows a file. The
   work is done by a viewer, a small program of its own that may do nothing
   but read the file and draw (C_SPAWN_CONFINED). If a broken file makes it
   crash, only the view says so.
   The viewer's side (c_viewer_main): a viewer is a few functions (CViewer);
   the conversation with the host is here.

   They talk through two pipes; the pictures lie in shared memory, two of them:
   the viewer draws one while the host shows the other. docs/PREVIEW.md tells
   the whole story. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "colibri.h"
#include "dialog.h"

/* --- The conversation ---------------------------------------------------------- */
enum { M_SIZE = 1,      /* host: int w, h (points) */
       M_EVENT,         /* host: CEvent, x and y inside the view */
       M_DO,            /* host: int what, number; text */
       M_SHOWN,         /* host: int n: picture n is on the screen, the other one is free */
       M_FRAME,         /* viewer: int n, w, h (real pixels): picture n is ready */
       M_INFO,          /* viewer: CViewInfo */
       M_TEXT,          /* viewer: a piece of the marked text */
       M_TEXT_END };
typedef struct { uint32_t kind, len; } Head;
#define PACKET_MAX 8192                 /* the longest message without its head */
typedef struct { unsigned char b[sizeof(Head) + PACKET_MAX]; int n; } Inbox;

/* The next whole message: 1 = there (head and data in box), 0 = not yet, -1 = the other side is gone or talks nonsense */
static int packet_read(int fd, Inbox *box, Head *h) {
    for (;;) {
        int want = (int)sizeof(Head);
        long r;
        if (box->n >= want) {
            memcpy(h, box->b, sizeof(*h));
            if (h->len > PACKET_MAX) return -1;
            want += (int)h->len;
            if (box->n == want) { box->n = 0; return 1; }
        }
        r = read(fd, box->b + box->n, (size_t)(want - box->n));
        if (r == 0) return -1;
        if (r < 0) return errno == EAGAIN ? 0 : -1;
        box->n += (int)r;
    }
}

/* --- Which viewer -------------------------------------------------------------- */
/* a folder with a viewer, its views.txt: how well does it fit this type (t may be 0)? 0 = not, 3 = names
   it exactly. *folders: the word "+folders" is there: the viewer may also read the folders below the
   file -- everything below it (a glTF model's pictures in "textures/" ...); otherwise only the files right next to it */
static int viewer_fits(const char *folder, const CFileType *t, int *folders) {
    char p[320], line[512], *w;
    FILE *f;
    int best = 0;
    *folders = 0;
    snprintf(p, sizeof(p), "%s/views.txt", folder);
    if (!(f = fopen(p, "r"))) return 0;
    while (fgets(line, sizeof(line), f))
        for (w = strtok(line, " ,\r\n\t"); w; w = strtok(0, " ,\r\n\t")) {
            int k = !t ? 0 : !strcasecmp(w, t->id) ? 3 : !strcasecmp(w, c_type_group(t->group)) ? 2 : !strcmp(w, "*") ? 1 : 0;
            if (k > best) best = k;
            if (!strcmp(w, "+folders")) *folders = 1;
        }
    fclose(f);
    return best;
}

static int viewer_program(const char *folder, int in_app, char *out, int max) {
    struct stat st;
    if (!in_app) return c_app_program(folder, out, max);
    snprintf(out, (size_t)max, "%s/viewer.app", folder);
    return stat(out, &st) == 0 && S_ISREG(st.st_mode);
}

static int viewer_choose(const CFileType *t, char *path, int max, int *folders) {
    static const char *const places[] = {"/system/viewers", "/apps"};
    int best = 0;
    for (int k = 0; k < 2; k++) {
        DIR *d = opendir(places[k]);
        struct dirent *de;
        while (d && (de = readdir(d))) {
            char folder[300], p[320];
            int fit, more;
            if (de->d_name[0] == '.') continue;
            snprintf(folder, sizeof(folder), "%s/%s", places[k], de->d_name);
            fit = viewer_fits(folder, t, &more);
            if (fit > best && viewer_program(folder, k == 1, p, sizeof(p))) { best = fit; *folders = more; snprintf(path, (size_t)max, "%s", p); }
        }
        if (d) closedir(d);
    }
    return best;
}
int c_viewer_for(const CFileType *t, char *path, int max) { int folders; return viewer_choose(t, path, max, &folders); }

/* --- The host's side ------------------------------------------------------------ */
#define OUTBOX (64 * 1024)              /* what the viewer has not taken yet */
struct CView {
    CViewInfo info;
    char path[512];
    const CFileType *type;
    int pid, in, out;                   /* the viewer; our ends of the pipes */
    uint32_t *pixels;                   /* the shared memory: two pictures ... */
    size_t each;                        /* ... of so many pixels */
    int front, fw, fh;                  /* the one to show (-1 = none yet) and its size in real pixels */
    int w, h;                           /* the size the viewer knows, in points */
    int x, y;                           /* where it was drawn last */
    int held;                           /* the mouse button went down in the view: it gets the moves outside too */
    uint64_t asked;                     /* something was sent at that time and no picture came since (0 = all answered) */
    uint64_t started, heard;            /* ... the viewer said something */
    Inbox box;
    unsigned char outbox[OUTBOX];
    int out_n;
    int copying;                        /* C_VIEW_COPY was sent: one text may come for the clipboard (a viewer taken over by a
                                           file must not fill it whenever it likes) */
    char *text;                         /* ... on its way */
    size_t text_n;
};

static void push(CView *v) {
    while (v->out_n > 0 && v->out >= 0) {
        long r = c_syscall(SYS_WRITE, v->out, (long)v->outbox, v->out_n > 4096 ? 4096 : v->out_n, 0, 0);   /* (write() would want all of it) */
        if (r <= 0) return;                                 /* full: later. Gone: packet_read notices */
        memmove(v->outbox, v->outbox + r, (size_t)(v->out_n - r));
        v->out_n -= (int)r;
    }
}

static void tell(CView *v, int kind, const void *data, int n, const char *text) {
    int t = text ? (int)strlen(text) + 1 : 0;
    Head h = {(uint32_t)kind, (uint32_t)(n + t)};
    int room = kind == M_EVENT ? OUTBOX - 16384 : OUTBOX;           /* it does not listen: events get lost, never a size or "shown" */
    if (v->out < 0 || n + t > PACKET_MAX || v->out_n + (int)sizeof(h) + n + t > room) return;
    memcpy(v->outbox + v->out_n, &h, sizeof(h));
    memcpy(v->outbox + v->out_n + sizeof(h), data, (size_t)n);
    if (t) memcpy(v->outbox + v->out_n + sizeof(h) + n, text, (size_t)t);
    v->out_n += (int)sizeof(h) + n + t;
    push(v);
}

static void stop(CView *v) {
    if (v->pid > 0) { c_kill(v->pid); waitpid(v->pid, 0, 0); }
    v->pid = 0;
    if (v->in >= 0) close(v->in);
    if (v->out >= 0) close(v->out);
    v->in = v->out = -1;
    v->asked = 0;
}

static void failed(CView *v, const char *why) {
    v->info.state = C_VIEW_FAILED;
    v->info.can = v->info.pages = 0;
    if (!v->info.why[0]) snprintf(v->info.why, sizeof(v->info.why), "%s", why);
    stop(v);
}

static int start(CView *v, const char *viewer, int folders) {
    char number[24], folder[512];
    const char *argv[3] = {viewer, v->path, number};
    int in[2], out[2], shared;
    CSysInfo si;
    CSpawn s;
    if (c_sysinfo(&si) < 0 || si.screen_w <= 0) { si.screen_w = 1920; si.screen_h = 1200; }
    v->each = (size_t)si.screen_w * si.screen_h * c_scale() * c_scale();
    snprintf(number, sizeof(number), "%zu", v->each);
    shared = c_shared_make(v->each * 8);
    if (shared < 0) return -1;
    v->pixels = c_shared_map(shared, v->each * 8);
    if (!v->pixels) { close(shared); return -1; }
    if (pipe(in) < 0) { close(shared); return -1; }
    if (pipe(out) < 0) { close(shared); close(in[0]); close(in[1]); return -1; }
    c_path_folder(v->path, folder, sizeof(folder));
    memset(&s, 0, sizeof(s));
    s.path = viewer;
    s.argv = argv;
    s.argc = 3;
    s.fd_in = in[0];
    s.fd_out = out[1];
    s.fd_err = shared;                                      /* (the viewer's third file is not for errors: the pictures) */
    s.flags = C_SPAWN_CONFINED | (folders ? C_SPAWN_FOLDERS : 0);
    s.cwd = folder;
    s.memory_mb = C_VIEWER_MEMORY;
    v->pid = c_spawn_ex(&s);
    close(in[0]);
    close(out[1]);
    close(shared);
    v->out = in[1];
    v->in = out[0];
    if (v->pid < 0) { v->pid = 0; return -1; }
    c_keep_on_broken_pipe();                                /* (the viewer may crash at any time) */
    fcntl(v->in, F_SETFL, O_NONBLOCK);
    fcntl(v->out, F_SETFL, O_NONBLOCK);
    return 0;
}

CView *c_view_open(const char *path, const char *viewer) {
    static const CFileType any = {"data", C_TYPE_DATA, "File"};
    CView *v = calloc(1, sizeof(CView));
    char program[320];
    int folders = 0;
    if (!v) return 0;
    v->in = v->out = v->front = -1;
    snprintf(v->path, sizeof(v->path), "%s", path);
    v->type = c_file_type(path);
    v->started = c_millis();
    if (!v->type) { failed(v, "This file cannot be read."); v->type = &any; return v; }
    snprintf(v->info.kind, sizeof(v->info.kind), "%s", v->type->name);
    if (viewer) {
        char folder[200];
        snprintf(folder, sizeof(folder), "/system/viewers/%s", viewer);
        if (!c_app_program(folder, program, sizeof(program))) { failed(v, "That viewer is not on this PC."); return v; }
        viewer_fits(folder, 0, &folders);
    } else if (!viewer_choose(v->type, program, sizeof(program), &folders)) { failed(v, "There is no viewer for this kind of file yet."); return v; }
    if (start(v, program, folders) < 0) failed(v, "The viewer could not be started.");
    return v;
}

void c_view_close(CView *v) {
    if (!v) return;
    stop(v);
    c_shared_unmap(v->pixels, v->each * 8);
    free(v->text);
    free(v);
}

const CViewInfo *c_view_info(CView *v) { return &v->info; }
const CFileType *c_view_type(CView *v) { return v->type; }

/* what the viewer says about itself: nothing in it is believed */
static void take_info(CView *v, const unsigned char *data, uint32_t len) {
    CViewInfo n;
    if (len != sizeof(n)) return;
    memcpy(&n, data, sizeof(n));
    n.why[sizeof(n.why) - 1] = n.kind[sizeof(n.kind) - 1] = n.facts[sizeof(n.facts) - 1] = 0;
    if (n.state != C_VIEW_READY && n.state != C_VIEW_FAILED) n.state = C_VIEW_LOADING;
    if (!n.kind[0]) snprintf(n.kind, sizeof(n.kind), "%s", v->type->name);
    if (n.pages < 0 || n.pages > 1000000) n.pages = 0;
    if (n.page < 0 || n.page > n.pages) n.page = 0;
    if (n.zoom < 0 || n.zoom > 100000) n.zoom = 0;
    if (n.found < 0) n.found = 0;
    if (n.found_at < 0 || n.found_at > n.found) n.found_at = 0;
    v->info = n;
    if (n.state == C_VIEW_FAILED) failed(v, "This file cannot be shown.");
}

int c_view_run(CView *v) {
    int changed = 0, r = 0;
    Head h;
    push(v);
    for (int i = 0; i < 64 && v->in >= 0 && (r = packet_read(v->in, &v->box, &h)) == 1; i++) {
        unsigned char *d = v->box.b + sizeof(Head);
        v->heard = c_millis();
        if (h.kind == M_FRAME && h.len == 12) {
            int f[3];
            memcpy(f, d, 12);
            if (f[0] < 0 || f[0] > 1 || f[1] <= 0 || f[2] <= 0 || f[1] > 32767 || f[2] > 32767 || (size_t)f[1] * f[2] > v->each) { r = -1; break; }
            v->front = f[0]; v->fw = f[1]; v->fh = f[2];
            v->asked = 0;
            tell(v, M_SHOWN, f, 4, 0);
            changed = 1;
        } else if (h.kind == M_INFO) { take_info(v, d, h.len); changed = 1; }
        else if (h.kind == M_TEXT) {
            char *t = v->copying && v->text_n + h.len <= C_CLIPBOARD_MAX ? realloc(v->text, v->text_n + h.len + 1) : 0;
            if (t) { v->text = t; memcpy(t + v->text_n, d, h.len); v->text_n += h.len; }
        } else if (h.kind == M_TEXT_END) {
            if (v->copying && v->text_n) c_copy_text(v->text, v->text_n);
            free(v->text);
            v->text = 0;
            v->text_n = 0;
            v->copying = 0;
        }
    }
    if (v->in >= 0 && r < 0) {
        failed(v, "The viewer stopped: the file may be damaged, or too big.");
        changed = 1;
    }
    return changed;
}

int c_view_wait(CView *v, int most) {
    uint64_t now = c_millis();
    int ms;
    if (v->in < 0) return most;
    ms = v->asked && now - v->asked < 400 ? 4 : v->info.state == C_VIEW_LOADING ? 15 : now - v->heard < 3000 ? 40 : 250;
    return most >= 0 && most < ms ? most : ms;
}

static void blit(CWindow *win, int x, int y, const uint32_t *p, int w, int h) {    /* real pixels, inside the clip */
    for (int j = 0; j < h; j++) {
        int x0 = win->cx0 > x ? win->cx0 : x, x1 = win->cx1 < x + w ? win->cx1 : x + w;
        uint32_t *d;
        const uint32_t *s;
        if (y + j < win->cy0 || y + j >= win->cy1 || x1 <= x0) continue;
        d = win->pixels + (size_t)(y + j) * win->pw;
        s = p + (size_t)j * w - x;
        for (int i = x0; i < x1; i++) d[i] = s[i] >> 24 == 255 ? s[i] : c_mix(d[i], s[i], 255);
    }
}

void c_view_draw(CView *v, CWindow *win, int x, int y, int w, int h) {
    int S = win->scale, old[4] = {win->cx0, win->cy0, win->cx1, win->cy1};
    if (w < 1 || h < 1) return;
    while (v->each && (size_t)w * h * S * S > v->each) h -= h / 8 + 1;     /* (0: it failed before there were pictures) */
    v->x = x;
    v->y = y;
    if (w != v->w || h != v->h) {
        int size[2] = {w, h};
        v->w = w;
        v->h = h;
        tell(v, M_SIZE, size, 8, 0);
        v->asked = c_millis();
    }
    c_clip(win, x, y, w, h);
    if (win->cx0 < old[0]) win->cx0 = old[0];
    if (win->cy0 < old[1]) win->cy0 = old[1];
    if (win->cx1 > old[2]) win->cx1 = old[2];
    if (win->cy1 > old[3]) win->cy1 = old[3];
    if (v->info.state == C_VIEW_FAILED) {
        const char *why = c_tr(v->info.why);
        int hh = c_text_wrap(win, 0, -2000, w - 80 < 400 ? w - 80 : 400, why, C_FONT_NORMAL, 0), tw = w - 80 < 400 ? w - 80 : 400;
        int ty = y + (h - hh) / 2 - 30;
        c_draw_file_icon(win, x + w / 2 - 24, ty - 40, 48, v->path);
        c_text_wrap(win, x + (w - tw) / 2, ty + 26, tw, why, C_FONT_NORMAL, c_theme.text_dim);
    } else if (v->front >= 0) blit(win, x * S, y * S, v->pixels + v->front * v->each, v->fw, v->fh);
    else if (c_millis() - v->started > 400) {
        const char *t = c_tr(c_millis() - v->started > 15000 ? "This takes unusually long ..." : "Loading ...");
        c_text(win, x + (w - c_text_width(t, C_FONT_NORMAL)) / 2, y + h / 2 - 10, t, C_FONT_NORMAL, c_theme.text_dim);
    }
    win->cx0 = old[0]; win->cy0 = old[1]; win->cx1 = old[2]; win->cy1 = old[3];
}

void c_view_do(CView *v, int what, int number, const char *text) {
    int d[2] = {what, number};
    if (what == C_VIEW_COPY) v->copying = 1;
    tell(v, M_DO, d, 8, text ? text : "");
    v->asked = c_millis();
}

int c_view_event(CView *v, const CEvent *e) {
    CEvent in = *e;
    int inside = e->x >= v->x && e->y >= v->y && e->x < v->x + v->w && e->y < v->y + v->h;
    in.x -= v->x;
    in.y -= v->y;
    switch (e->type) {
    case EV_MOUSE_DOWN: if (!inside) return 0; v->held = 1; break;
    case EV_MOUSE_UP: if (!v->held) return 0; v->held = 0; break;
    case EV_MOUSE_MOVE:
        if (!inside && !v->held) { if (v->info.state != C_VIEW_READY) return 0; in.x = in.y = C_MOUSE_GONE; }
        if (v->asked && !v->held && v->out_n) return inside;        /* busy: the next one will do */
        break;
    case EV_WHEEL: if (!inside) return 0; break;
    case EV_KEY:
        if (e->mods & MOD_CTRL) {
            switch (e->key | 32) {
            case 'c': c_view_do(v, C_VIEW_COPY, 0, 0); return 1;
            case 'a': c_view_do(v, C_VIEW_SELECT_ALL, 0, 0); return 1;
            }
            if (e->key == '+' || e->key == '=') { c_view_do(v, C_VIEW_ZOOM_IN, 0, 0); return 1; }
            if (e->key == '-') { c_view_do(v, C_VIEW_ZOOM_OUT, 0, 0); return 1; }
            if (e->key == '0') { c_view_do(v, C_VIEW_ZOOM_FIT, 0, 0); return 1; }
        }
        break;
    case EV_KEY_UP: case EV_REDRAW: break;
    default: return 0;
    }
    tell(v, M_EVENT, &in, sizeof(in), 0);
    v->asked = c_millis();
    return inside || e->type == EV_KEY || e->type == EV_MOUSE_UP;
}

/* --- The viewer's side ------------------------------------------------------------ */
static CViewInfo me;
static int me_in, me_out, me_dirty, me_told;

void c_viewer_redraw(void) { me_dirty = 1; }

static void answer(int kind, const void *data, int n) {
    Head h = {(uint32_t)kind, (uint32_t)n};
    unsigned char b[sizeof(Head) + PACKET_MAX];
    memcpy(b, &h, sizeof(h));
    if (n) memcpy(b + sizeof(h), data, (size_t)n);
    write(me_out, b, sizeof(h) + (size_t)n);                /* (nobody reads any more: the kernel ends us) */
}

void c_viewer_give_text(const char *text, size_t n) {
    while (n) {
        int k = n > PACKET_MAX ? PACKET_MAX : (int)n;
        answer(M_TEXT, text, k);
        text += k;
        n -= (size_t)k;
    }
    answer(M_TEXT_END, 0, 0);
}

int c_viewer_main(const CViewer *v, int argc, char **argv) {
    static Inbox box;
    uint32_t *pixels;
    size_t each = argc > 2 ? (size_t)strtoul(argv[2], 0, 10) : 0;
    int w = 0, h = 0, back = 0, free_ = 1, opened = 0, busy = 0;
    CUi ui;
    memset(&ui, 0, sizeof(ui));
    if (each < 1 || each > (1u << 27)) { printf("a viewer: c_view starts it (see docs/PREVIEW.md)\n"); return 1; }
    pixels = c_shared_map(2, each * 8);
    me_in = dup(0);
    me_out = dup(1);
    if (!pixels || me_in < 0 || me_out < 0) return 1;
    close(1);                                               /* from now on nothing lands in the pipe by mistake */
    close(2);
    c_theme_load();
    for (;;) {
        Head m;
        int r;
        /* listen: wait only when there is nothing to do */
        int work = opened && ((me_dirty && free_) || (busy && v->work));
        fcntl(me_in, F_SETFL, work ? O_NONBLOCK : 0);
        r = packet_read(me_in, &box, &m);
        if (r < 0) return 0;
        if (r == 1) {
            unsigned char *d = box.b + sizeof(Head);
            if (m.kind == M_SIZE && m.len == 8) {
                memcpy(&w, d, 4);
                memcpy(&h, d + 4, 4);
                if (w < 1 || h < 1 || w > 32767 || h > 32767 || (size_t)w * h * c_scale() * c_scale() > each) return 1;
                me_dirty = 1;
            } else if (m.kind == M_SHOWN) free_ = 1;
            else if (m.kind == M_EVENT && m.len == sizeof(CEvent)) {
                CEvent e;
                memcpy(&e, d, sizeof(e));
                if (e.type == EV_REDRAW) { c_theme_load(); me_dirty = 1; }
                c_ui_event(&ui, &e);
                if (opened && (v->event ? v->event(&e, &ui) : 1)) me_dirty = 1;
            } else if (m.kind == M_DO && m.len > 8) {
                int what, number;
                memcpy(&what, d, 4);
                memcpy(&number, d + 4, 4);
                d[m.len - 1] = 0;
                if (opened && v->command && v->command(what, number, (const char *)d + 8)) me_dirty = 1;
                else if (what == C_VIEW_COPY) answer(M_TEXT_END, 0, 0);
                me_told = 0;
            }
            if (!opened && w) {                             /* now that the size is known: the file */
                opened = 1;
                me.can = v->can;
                if (v->open(argv[1], w, h, &me) < 0) {
                    me.state = C_VIEW_FAILED;
                    answer(M_INFO, &me, sizeof(me));
                    return 0;
                }
                me.state = C_VIEW_READY;
                busy = 1;
            }
            continue;                                       /* first everything that was said, then one picture */
        }
        if (busy && v->work && !(me_dirty && free_)) {
            busy = v->work();
            if (!busy) me_told = 0;
        }
        if (opened && me_dirty && free_ && w) {
            static CViewInfo last;
            CWindow c;
            int f[3];
            me_dirty = 0;
            memset(&c, 0, sizeof(c));
            c.id = -1;
            c.w = w;
            c.h = h;
            c.scale = c_scale();
            c.pw = w * c.scale;
            c.ph = h * c.scale;
            c.pixels = pixels + back * each;
            c_clip(&c, 0, 0, 0, 0);
            v->draw(&c, &ui);
            c_ui_end(&ui);
            if (v->info) v->info(&me);
            if (!me_told || memcmp(&me, &last, sizeof(me))) { last = me; me_told = 1; answer(M_INFO, &me, sizeof(me)); }
            f[0] = back; f[1] = c.pw; f[2] = c.ph;
            free_ = 0;
            back ^= 1;
            answer(M_FRAME, f, 12);
            if (v->work) busy = 1;
        }
    }
}

/* --- Quick look: a window that shows a file and closes again ------------------------ */
int c_quick_look(CWindow *parent, const char *const *files, int n, int *at) {
    CWindow win;
    CView *v = 0;
    CEvent e;
    int i = at && *at >= 0 && *at < n ? *at : 0, shown = -1, open_it = 0, done = 0;
    CSysInfo si;
    CUi ui;
    if (n < 1 || c_dialog_open()) return 0;
    if (c_sysinfo(&si) < 0) { si.screen_w = 1280; si.screen_h = 800; }
    if (c_window_open(&win, si.screen_w * 5 / 8, si.screen_h * 5 / 8, c_path_name(files[i]), WINDOW_TRANSPARENT | WINDOW_RESIZABLE) < 0) return 0;
    c_dialog_begin();
    c_window_min_size(&win, 360, 260);
    memset(&ui, 0, sizeof(ui));
    while (!done) {
        const CFileType *t;
        char line[160];
        int got, right;
        if (shown != i) {
            c_view_close(v);
            v = c_view_open(files[i], 0);
            if (!v) break;
            c_window_title(&win, c_path_name(files[i]));
            shown = i;
        }
        t = c_view_type(v);
        c_view_run(v);
        c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
        c_toolbar(&win, 0, 0);
        right = win.w;
        if (c_toolbar_button(&win, &ui, &right, 76, "Open", 1)) open_it = done = 1;
        snprintf(line, sizeof(line), "%s", c_tr(c_view_info(v)->kind[0] ? c_view_info(v)->kind : t->name));
        c_clip(&win, 0, 0, right - 8, C_TOOLBAR_H);
        c_text(&win, 16, (C_TOOLBAR_H - c_font_height(C_FONT_BOLD)) / 2, c_path_name(files[i]), C_FONT_BOLD, c_theme.text);
        c_text(&win, 28 + c_text_width(c_path_name(files[i]), C_FONT_BOLD), (C_TOOLBAR_H - c_font_height(C_FONT_NORMAL)) / 2, line, C_FONT_NORMAL, c_theme.text_dim);
        c_clip(&win, 0, 0, 0, 0);
        c_view_draw(v, &win, 0, C_TOOLBAR_H, win.w, win.h - C_TOOLBAR_H);
        c_ui_end(&ui);
        c_present_changes(&win);
        if (done) break;
        got = c_dialog_event(&win, &e, c_view_wait(v, -1));
        while (got) {
            if (e.type == EV_CLOSE) done = 1;
            else if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            else if (e.type == EV_KEY && (e.key == ' ' || e.key == K_ESC)) done = 1;
            else if (e.type == EV_KEY && e.key == K_ENTER) open_it = done = 1;
            else if (e.type == EV_KEY && n > 1 && ((e.key == K_UP || e.key == K_DOWN) || ((e.key == K_LEFT || e.key == K_RIGHT) && !(c_view_info(v)->can & C_VIEW_CAN_ARROWS))))
                i = (i + (e.key == K_UP || e.key == K_LEFT ? n - 1 : 1)) % n;
            else c_view_event(v, &e);
            c_ui_event(&ui, &e);
            got = !done && c_dialog_event(&win, &e, 0);
        }
    }
    c_view_close(v);
    c_window_close(&win);
    c_dialog_end();
    c_theme_load();
    if (parent) c_present(parent);
    if (at) *at = i;
    if (open_it) c_open_path(files[i]);
    return 1;
}

/* --- A viewer that is one text view ----------------------------------------------- */
static CTextView **tv;

static void tv_draw(CWindow *c, CUi *ui) { c_textview_draw(*tv, c, ui, 0, 0, c->w, c->h); }
static int tv_event(const CEvent *e, CUi *ui) { (void)ui; return c_textview_event(*tv, e); }
static int tv_command(int what, int number, const char *text) {
    size_t n;
    char *t;
    if (what != C_VIEW_COPY) return c_textview_do(*tv, what, number, text);
    t = c_textview_marked(*tv, &n);                 /* (a viewer may not touch the clipboard: its host does) */
    c_viewer_give_text(t, n);
    free(t);
    return 0;
}
static void tv_info(CViewInfo *i) {
    i->zoom = c_textview_font_size(*tv) * 100 / 14;
    c_textview_found(*tv, &i->found, &i->found_at);
}

int c_textview_viewer(int (*open)(const char *path, int w, int h, CViewInfo *info), CTextView **view, int argc, char **argv) {
    static CViewer v = {C_VIEW_CAN_ZOOM | C_VIEW_CAN_FIND | C_VIEW_CAN_COPY, 0, tv_draw, tv_event, tv_command, tv_info, 0};
    tv = view;
    v.open = open;
    return c_viewer_main(&v, argc, argv);
}
