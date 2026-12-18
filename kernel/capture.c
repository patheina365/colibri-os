/* Colibri OS -- seeing the screen: screenshots, recording, streaming (SYS_CAPTURE).

   Every program may ask, none may just look: the question appears in a small window of
   /system/core/capture (the program that is also the bar of Win+I), and only that program can
   pass on the person's answer, yes or no. After a yes the program sees the whole screen and may
   narrow it to a part itself (C_CAP_AREA); a click on its sign in the menu bar shows what it
   sees. The dock stays where it is, it only makes room for the bar of Win+I. While someone sees the screen the menu
   bar shows it, and a click there ends it. The lock screen is never handed out: the picture
   stands still until the person is back.

   A program gets copies of the finished picture (gfx_back) and, each time, only the parts
   that changed since its last one: what gfx_present brings to the screen is noted here. */

#define CAPTURE_DIR "/system/core/capture"
#define CAPTURE_ASK_MS 120000                   /* nobody answers: no */

static struct {
    int id, pid, state;                         /* id 0: free */
    u64 since;
    char what[48];
    CRect area;                                 /* points */
    int x, y, w, h;                             /* real pixels */
    int n;                                      /* changed parts not fetched yet (in the picture's pixels) */
    CRect r[C_CAPTURE_RECTS];
} captures[C_CAPTURES];
static int capture_ids, capture_bar_pid = -1, capture_bar_key;     /* key: the bar was opened by Win+I */
static char capture_path[128];

int capture_bar(void) { return capture_bar_pid > 0 && process_path_is(capture_bar_pid, capture_path) ? capture_bar_pid : -1; }
int capture_bar_slides(void) { return capture_bar_key ? capture_bar() : -1; }     /* the dock makes room for it */

/* Win+I, or a program asks: the bar comes; when it is there already, it hears about it */
void capture_bar_open(int toggle) {
    if (capture_bar() > 0) {
        CEvent e;
        memset(&e, 0, sizeof(e));
        e.type = EV_KEY;
        e.window = -1;
        e.key = K_CAPTURE_BAR;
        e.mods = toggle ? 0 : MOD_CTRL;         /* (0: away again; MOD_CTRL: there is a new question) */
        process_post_event(capture_bar_pid, &e);
        return;
    }
    if (!app_program(CAPTURE_DIR, capture_path, sizeof(capture_path))) { toast("Screen photos do not work right now: a part of Colibri is missing. Hold F8 for 5 seconds to repair it."); return; }
    capture_bar_pid = process_start(capture_path);
    capture_bar_key = toggle;
}
/* the bar's work is done, it only records on: the next Win+I starts another one */
static void capture_bar_done(int pid) { if (pid == capture_bar_pid) capture_bar_pid = -1; }

static void capture_changed(void) { windows_changed = 1; kernel_wake(); }       /* the menu bar looks again */

static void capture_note(int i, int x0, int y0, int x1, int y1) {
    CRect *r = captures[i].r;
    int k, best = 0, n = captures[i].n;
    u64 grow = ~0ull;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > captures[i].w) x1 = captures[i].w;
    if (y1 > captures[i].h) y1 = captures[i].h;
    if (x1 <= x0 || y1 <= y0) return;
    for (k = 0; k < n; k++) {                   /* join it with the part that grows least */
        int a = x0 < r[k].x ? x0 : r[k].x, b = y0 < r[k].y ? y0 : r[k].y;
        int c = x1 > r[k].x + r[k].w ? x1 : r[k].x + r[k].w, d = y1 > r[k].y + r[k].h ? y1 : r[k].y + r[k].h;
        u64 g = (u64)(c - a) * (d - b) - (u64)r[k].w * r[k].h;
        if (g < grow) { grow = g; best = k; }
    }
    if (n < C_CAPTURE_RECTS && (!n || grow > 2 * (u64)(x1 - x0) * (y1 - y0))) {
        r[captures[i].n++] = (CRect){x0, y0, x1 - x0, y1 - y0};
        return;
    }
    {
        int a = x0 < r[best].x ? x0 : r[best].x, b = y0 < r[best].y ? y0 : r[best].y;
        int c = x1 > r[best].x + r[best].w ? x1 : r[best].x + r[best].w, d = y1 > r[best].y + r[best].h ? y1 : r[best].y + r[best].h;
        r[best] = (CRect){a, b, c - a, d - b};
    }
}
/* from gfx_present: this part of the screen (real pixels) is new */
void capture_damage(int x0, int y0, int x1, int y1) {
    if (screen_locked()) return;
    for (int i = 0; i < C_CAPTURES; i++)
        if (captures[i].id && captures[i].state == C_CAPTURE_ON)
            capture_note(i, x0 - captures[i].x, y0 - captures[i].y, x1 - captures[i].x, y1 - captures[i].y);
}
void capture_unlocked(void) { capture_damage(0, 0, screen_w * gfx_scale, screen_h * gfx_scale); }

static void capture_end(int i, int state) {
    char name[32] = "a program";
    process_name(captures[i].pid, name, sizeof(name));
    if (captures[i].state == C_CAPTURE_ON) klog("Screen: %s no longer sees it", name);
    captures[i].state = state;
    captures[i].n = 0;
    capture_changed();
}
void capture_process_gone(int pid) {
    for (int i = 0; i < C_CAPTURES; i++) if (captures[i].id && captures[i].pid == pid) { capture_end(i, C_CAPTURE_ENDED); captures[i].id = 0; }
    if (pid == capture_bar_pid) {               /* closed without an answer: no */
        capture_bar_pid = -1;
        for (int i = 0; i < C_CAPTURES; i++) if (captures[i].id && captures[i].state == C_CAPTURE_ASKING) capture_end(i, C_CAPTURE_REFUSED);
    }
}

static int capture_find(int id) {
    for (int i = 0; i < C_CAPTURES; i++) if (id > 0 && captures[i].id == id) return i;
    return -1;
}
static void capture_tell(int i, CCapture *c) {
    int mx_, my_;
    c->state = captures[i].state;
    c->area = captures[i].area;
    c->w = captures[i].w;
    c->h = captures[i].h;
    c->paused = screen_locked();
    c->mouse_x = c->mouse_y = -1;
    if (c->state == C_CAPTURE_ON && cursor_where(&mx_, &my_)) {
        mx_ -= captures[i].x; my_ -= captures[i].y;
        if (mx_ >= 0 && my_ >= 0 && mx_ < c->w && my_ < c->h) { c->mouse_x = mx_; c->mouse_y = my_; }
    }
}

/* One part -> the program's picture; what really differs there is noted in c->changed: the
   screen is often drawn again where nothing is new. In bands of 16 lines, neighbours joined. */
static void capture_copy(int i, CCapture *c, CRect r) {
    const u32 *from = gfx_buffer();
    int stride = screen_w * gfx_scale, open = -1;
    for (int y0 = r.y; y0 < r.y + r.h; y0 = (y0 | 15) + 1) {
        int y1 = (y0 | 15) + 1, left = r.x + r.w, right = -1;
        if (y1 > r.y + r.h) y1 = r.y + r.h;
        for (int y = y0; y < y1; y++) {
            const u32 *s = from + (u64)(captures[i].y + y) * stride + captures[i].x;
            u32 *d = c->pixels + (u64)y * captures[i].w;
            int a = r.x, b = r.x + r.w;
            if (c->all) { for (int x = a; x < b; x++) d[x] = s[x] | 0xFF000000u; left = a; right = b - 1; continue; }
            while (a < b && d[a] == (s[a] | 0xFF000000u)) a++;
            if (a == b) continue;
            while (d[b - 1] == (s[b - 1] | 0xFF000000u)) b--;
            for (int x = a; x < b; x++) d[x] = s[x] | 0xFF000000u;
            if (a < left) left = a;
            if (b - 1 > right) right = b - 1;
        }
        if (right < 0) { open = -1; continue; }
        if (open < 0 && c->n < C_CAPTURE_RECTS) { open = c->n++; c->changed[open] = (CRect){left, y0, right - left + 1, y1 - y0}; continue; }
        {   /* goes on from the band above (or there is no room for another part) */
            CRect *p = &c->changed[open < 0 ? C_CAPTURE_RECTS - 1 : open];
            int x0 = left < p->x ? left : p->x, x1 = right + 1 > p->x + p->w ? right + 1 : p->x + p->w;
            int t = y0 < p->y ? y0 : p->y, u = y1 > p->y + p->h ? y1 : p->y + p->h;
            *p = (CRect){x0, t, x1 - x0, u - t};
        }
    }
}

/* what changed -> the program's picture */
static int capture_frame(int i, CCapture *c) {
    capture_tell(i, c);
    c->n = 0;
    if (c->state != C_CAPTURE_ON) return -C_EPIPE;
    if (c->paused) return 0;
    if (c->all) { captures[i].n = 0; capture_note(i, 0, 0, captures[i].w, captures[i].h); }
    for (int k = 0; k < captures[i].n; k++) capture_copy(i, c, captures[i].r[k]);
    captures[i].n = 0;
    return c->n;
}

static void capture_old_questions(void) {                       /* nobody answered for long: no */
    for (int k = 0; k < C_CAPTURES; k++)
        if (captures[k].id && captures[k].state == C_CAPTURE_ASKING && ticks - captures[k].since > CAPTURE_ASK_MS) capture_end(k, C_CAPTURE_REFUSED);
}
/* what a capture shows from now on (points); 0 = not on the screen */
static int capture_area(int i, CRect a) {
    if (a.x < 0 || a.y < 0 || a.w < 2 || a.h < 2 || a.x + a.w > screen_w || a.y + a.h > screen_h) return 0;
    captures[i].area = a;
    captures[i].x = a.x * gfx_scale;
    captures[i].y = a.y * gfx_scale;
    captures[i].w = (a.w * gfx_scale) & ~1;
    captures[i].h = (a.h * gfx_scale) & ~1;
    captures[i].n = 0;
    capture_note(i, 0, 0, captures[i].w, captures[i].h);
    return 1;
}
/* A program asks (text: what for, checked by the caller) -> its handle */
i64 capture_ask(int pid, const char *text, int bar) {
    int i;
    capture_old_questions();
    if (screen_locked() || !prefs_get_int("system.setup_done", 0)) return -C_EAGAIN;
    for (i = 0; i < C_CAPTURES; i++) if (captures[i].id && captures[i].pid == pid && captures[i].state == C_CAPTURE_ASKING) return -C_EBUSY;
    for (i = 0; i < C_CAPTURES && captures[i].id; i++) ;
    if (i == C_CAPTURES) return -C_EBUSY;
    memset(&captures[i], 0, sizeof(captures[i]));
    captures[i].id = ++capture_ids;
    captures[i].pid = pid;
    captures[i].state = C_CAPTURE_ASKING;
    captures[i].since = ticks;
    format(captures[i].what, sizeof(captures[i].what), "%s", text);
    if (!bar) capture_bar_open(0);
    capture_changed();
    return captures[i].id;
}
/* text, c and c->pixels are checked by the caller. bar: the caller is /system/core/capture; core: it belongs to the system */
i64 capture_syscall(int pid, int what, int id, const char *text, CCapture *c, int bar, int core) {
    int i = capture_find(id);
    capture_old_questions();
    switch (what) {
    case C_CAP_STATE:
        if (i < 0 || captures[i].pid != pid) return -C_EINVAL;
        capture_tell(i, c);
        return captures[i].state;
    case C_CAP_FRAME:
        if (i < 0 || captures[i].pid != pid) return -C_EINVAL;
        return capture_frame(i, c);
    case C_CAP_END:
        if (i < 0 || captures[i].pid != pid) return -C_EINVAL;
        capture_end(i, C_CAPTURE_ENDED);
        captures[i].id = 0;
        return 0;
    case C_CAP_ANSWER:
        if (!bar) return -C_EPERM;
        if (id == 0) { capture_bar_done(pid); return 0; }
        if (i < 0 || captures[i].state != C_CAPTURE_ASKING) return -C_EINVAL;
        if (c->area.w <= 0) { capture_end(i, C_CAPTURE_REFUSED); return 0; }
        if (!capture_area(i, c->area)) return -C_EINVAL;
        {
            char name[32] = "a program";
            process_name(captures[i].pid, name, sizeof(name));
            captures[i].state = C_CAPTURE_ON;
            captures[i].since = ticks;
            klog("Screen: %s sees %d x %d of it now", name, captures[i].w, captures[i].h);
            capture_changed();
        }
        return 0;
    case C_CAP_AREA:                            /* the program itself narrows (or widens) what it gets */
        if (i < 0 || captures[i].pid != pid || captures[i].state != C_CAPTURE_ON) return -C_EINVAL;
        if (!capture_area(i, c->area)) return -C_EINVAL;
        capture_changed();
        return 0;
    case C_CAP_STOP:
        if (!core) return -C_EPERM;
        if (i < 0) return -C_EINVAL;
        capture_end(i, C_CAPTURE_ENDED);
        return 0;
    }
    return -C_EINVAL;
}
int capture_list(CCaptureUse *u) {
    int n = 0;
    for (int i = 0; i < C_CAPTURES; i++) {
        if (!captures[i].id || captures[i].state > C_CAPTURE_ON) continue;
        memset(&u[n], 0, sizeof(u[n]));
        u[n].handle = captures[i].id;
        u[n].pid = captures[i].pid;
        u[n].state = captures[i].state;
        u[n].seconds = (int)((ticks - captures[i].since) / 1000);
        process_name(captures[i].pid, u[n].program, sizeof(u[n].program));
        u[n].area = captures[i].area;
        memcpy(u[n++].what, captures[i].what, sizeof(captures[i].what));
    }
    return n;
}
