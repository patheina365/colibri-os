/* SSH -- other computers in a window (a package: it has to be installed).
     left    the computers you saved (/documents/.ssh/config, the same list "ssh" in the Terminal uses)
     right   one of them: its address, files there and back -- or, while it is connected, its terminal
   The connection itself is Colibri's own ssh, scp and ssh-copy-id, running in a terminal screen
   (c_term_start): this app never sees a password or your secret key. Several can run at once. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <colibri.h>

#define W 900
#define H 576
#define CX (C_SIDEBAR_W + 24)
#define MARGIN 12
#define MANY 48
#define FIRST 48                            /* the list begins here (under its heading) */

static CWindow win;
static CUi ui;
static const CColor term_text = C_RGB(228, 232, 240), term_ground = C_RGB(22, 24, 30);

static CSshHost hosts[MANY];
static int nhosts, chosen = -1, first;      /* chosen: -1 = a new computer; first: scrolled so far */

/* what runs: one program for each computer, by name (the list may change meanwhile) */
typedef struct { char name[48]; CTerm *t; int running, shell; } Session;
static Session sessions[MANY];

static CSshHost form;                       /* the fields on the right */
static char form_port[8], get_path[200];
static char message[120];
static int message_bad;
static enum { ASK_NONE, ASK_DELETE, ASK_CLOSE } asking;

static Session *session_of(const char *name) {
    for (int i = 0; i < MANY; i++) if (sessions[i].t && !strcmp(sessions[i].name, name)) return &sessions[i];
    return 0;
}
static Session *shown(void) { return chosen >= 0 ? session_of(hosts[chosen].name) : 0; }
static int running(void) { int n = 0; for (int i = 0; i < MANY; i++) n += sessions[i].t && sessions[i].running; return n; }

static void say(int bad, const char *text) { snprintf(message, sizeof(message), "%s", text); message_bad = bad; }

static void choose(int i) {
    chosen = i;
    ui.focus = 0;
    message[0] = get_path[0] = 0;
    memset(&form, 0, sizeof(form));
    if (i >= 0) form = hosts[i];
    else { form.port = 22; ui.focus = 1; }
    snprintf(form_port, sizeof(form_port), "%d", form.port);
}
static void load_list(const char *name) {
    nhosts = c_ssh_hosts(hosts, MANY);
    for (int i = 0; name && i < nhosts; i++) if (!strcmp(hosts[i].name, name)) { choose(i); return; }
    choose(nhosts && name ? 0 : -1);
}

/* --- The terminal ------------------------------------------------------------------------ */
static void term_size(int *cols, int *rows) {
    int cw, ch;
    c_term_cell(&cw, &ch);
    *cols = (win.w - C_SIDEBAR_W - 2 * MARGIN) / cw;
    *rows = (win.h - C_TOOLBAR_H - 2 * MARGIN) / ch;
}

static void start(const char *program, const char *a, const char *b, int shell) {
    const char *argv[4] = {program, a, b, 0}, *name = hosts[chosen].name;
    char path[64];
    Session *s = session_of(name);
    int cols, rows;
    if (s) { if (s->running) return; c_term_free(s->t); s->t = 0; }
    for (int i = 0; i < MANY && !s; i++) if (!sessions[i].t) s = &sessions[i];
    term_size(&cols, &rows);
    if (!s || !(s->t = c_term_new(cols, rows))) { say(1, "Not enough memory."); return; }
    snprintf(s->name, sizeof(s->name), "%s", name);
    snprintf(path, sizeof(path), "/system/bin/%s", program);
    s->shell = shell;
    s->running = c_term_start(s->t, path, argv, b ? 3 : 2) > 0;
    if (!s->running) { c_term_free(s->t); s->t = 0; say(1, "It could not be started."); }
    ui.focus = 0;
}
static void end_session(Session *s) {
    c_term_free(s->t);
    s->t = 0;
    s->running = 0;
}

static void send_file(const char *path) {
    char to[60];
    snprintf(to, sizeof(to), "%s:", hosts[chosen].name);
    start("scp", path, to, 0);
}
static void get_file(void) {
    static char from[260];
    if (!get_path[0]) { say(1, "Which file? Type its path on the other computer."); ui.focus = 5; return; }
    snprintf(from, sizeof(from), "%s:%s", hosts[chosen].name, get_path);
    start("scp", from, "/downloads/", 0);
}

/* --- The form --------------------------------------------------------------------------------- */
static int changed(void) {
    if (chosen < 0) return form.name[0] || form.host[0] || form.user[0];
    return strcmp(form.name, hosts[chosen].name) || strcmp(form.host, hosts[chosen].host) ||
           strcmp(form.user, hosts[chosen].user) || atoi(form_port) != hosts[chosen].port;
}
static int save(void) {                     /* 1 = it is in the list now */
    char name[48];
    if (!form.name[0]) snprintf(form.name, sizeof(form.name), "%s", form.host);      /* no name: the address is one */
    form.port = atoi(form_port);
    if (!c_ssh_name_ok(form.name)) { say(1, "The name: only letters, digits and - _ . (no spaces)"); ui.focus = 1; return 0; }
    if (!form.host[0]) { say(1, "The address is missing, e.g. 192.168.1.20"); ui.focus = 2; return 0; }
    if (!form.user[0]) { say(1, "Who are you there? The user name is missing."); ui.focus = 3; return 0; }
    if (form.port < 1 || form.port > 65535) { say(1, "The port is a number, usually 22."); ui.focus = 4; return 0; }
    for (int i = 0; i < nhosts; i++)
        if (i != chosen && !strcmp(hosts[i].name, form.name)) { say(1, "There is a computer of that name already."); ui.focus = 1; return 0; }
    if (nhosts == MANY && chosen < 0) { say(1, "The list is full."); return 0; }
    if (c_ssh_host_save(chosen >= 0 ? hosts[chosen].name : 0, &form) < 0) { say(1, "That could not be saved (see the address and the user name)."); return 0; }
    if (chosen >= 0) { Session *s = session_of(hosts[chosen].name); if (s) snprintf(s->name, sizeof(s->name), "%s", form.name); }
    snprintf(name, sizeof(name), "%s", form.name);
    load_list(name);
    say(0, "Saved.");
    return 1;
}
static void connect(void) {
    if (changed() && !save()) return;
    if (chosen >= 0) start("ssh", hosts[chosen].name, 0, 1);
    else { say(1, "First the address, e.g. 192.168.1.20"); ui.focus = 2; }
}

static int field(int id, int y, int row, const char *label, char *text, int max, const char *hint, int w) {
    int full = win.w - CX - 24;
    c_group_row(&win, CX, y, full, row, label, 0);
    return c_textfield(&win, &ui, id, CX + full - 16 - w, y + (C_ROW_H - 36) / 2, w, text, max, hint);
}

static void computer_page(void) {
    int w = win.w - CX - 24, right = win.w, y, enter = 0, fw = w - 190 < 340 ? w - 190 : 340;
    if (ui.key == K_TAB) { ui.focus = ui.focus >= 1 && ui.focus < 4 ? ui.focus + 1 : 1; ui.key = 0; }
    y = c_toolbar(&win, C_SIDEBAR_W, chosen >= 0 ? hosts[chosen].name : "New Computer") + 20;
    if (c_toolbar_button(&win, &ui, &right, 100, "Connect", 1)) { connect(); return; }
    if (changed() && c_toolbar_button(&win, &ui, &right, 80, "Save", 0)) { save(); return; }
    y = c_group(&win, CX, y, w, "COMPUTER", 4);
    enter |= field(1, y, 0, "Name", form.name, sizeof(form.name), "pi", fw);
    enter |= field(2, y + C_ROW_H, 1, "Address", form.host, sizeof(form.host), "192.168.1.20", fw);
    enter |= field(3, y + 2 * C_ROW_H, 2, "User name there", form.user, sizeof(form.user), "admin", fw);
    enter |= field(4, y + 3 * C_ROW_H, 3, "Port", form_port, sizeof(form_port), "22", 90);
    y += 4 * C_ROW_H + 10;
    if (message[0]) c_text(&win, CX + 4, y, message, C_FONT_NORMAL, message_bad ? C_COLOR_BAD : c_theme.text_dim);
    y += 28;
    if (enter) { connect(); return; }
    if (chosen < 0) {
        c_text_wrap(&win, CX + 4, y, w - 8, "The other computer must allow signing in with SSH. On a Mac: System Settings, General, Sharing, Remote Login. "
                    "On a Raspberry Pi or another Linux: the ssh service. On Colibri: Settings, Remote Login.", C_FONT_NORMAL, c_theme.text_dim);
        return;
    }
    y = c_group(&win, CX, y, w, "FILES", 2);
    c_group_row(&win, CX, y, w, 0, "Copy a file there (or drop it here)", 0);
    if (c_button(&win, &ui, CX + w - 16 - 100, y + 7, 100, 30, "Choose...", 0)) {
        static char path[400];
        if (c_open_dialog(&win, "Copy to the other computer", 0, path, sizeof(path))) { send_file(path); return; }
    }
    enter = field(5, y + C_ROW_H, 1, "Copy a file here", get_path, sizeof(get_path), "its path there", fw - 80);
    /* (field puts itself at the right edge: the button stands before it) */
    if (c_button(&win, &ui, CX + w - 16 - (fw - 80) - 74, y + C_ROW_H + 7, 64, 30, "Get", 0) || enter) { get_file(); return; }
    y += 2 * C_ROW_H + 18;
    y = c_group(&win, CX, y, w, "SIGNING IN", 2);
    c_group_row(&win, CX, y, w, 0, "Without the password from now on", 0);
    if (c_button(&win, &ui, CX + w - 16 - 100, y + 7, 100, 30, "Set Up", 0)) { start("ssh-copy-id", hosts[chosen].name, 0, 0); return; }
    c_group_row(&win, CX, y + C_ROW_H, w, 1, "Take it out of this list", 0);
    if (c_button(&win, &ui, CX + w - 16 - 100, y + C_ROW_H + 7, 100, 30, "Delete...", 0)) asking = ASK_DELETE;
}

static void terminal_page(Session *s) {
    int right = win.w, cols, rows;
    char t[100];
    snprintf(t, sizeof(t), s->running ? "%s" : s->shell || c_term_code(s->t) ? "%s (ended)" : "%s (done)", s->name);
    c_toolbar(&win, C_SIDEBAR_W, t);
    if (c_toolbar_button(&win, &ui, &right, s->running ? 110 : 80, s->running ? (s->shell ? "Disconnect" : "Stop") : "Close", 0)) {
        end_session(s);
        return;
    }
    if (!s->running && s->shell && c_toolbar_button(&win, &ui, &right, 130, "Connect Again", 1)) { start("ssh", s->name, 0, 1); return; }
    term_size(&cols, &rows);
    c_term_resize(s->t, cols, rows);
    c_fill(&win, C_SIDEBAR_W, C_TOOLBAR_H, win.w - C_SIDEBAR_W, win.h - C_TOOLBAR_H, term_ground);
    c_term_draw(s->t, &win, C_SIDEBAR_W + MARGIN, C_TOOLBAR_H + MARGIN, term_text, term_ground, s->running);
}

static void draw(void) {
    static CSidebarItem items[MANY + 1];
    Session *s;
    CUi off = ui;
    int rows = (win.h - FIRST) / 36, i;
    if (asking) { ui.clicked = ui.key = ui.down = ui.wheel = 0; }          /* only the question hears it */
    c_fill(&win, 0, 0, win.w, win.h, c_theme.background);
    if (ui.mx < C_SIDEBAR_W && ui.wheel) first -= ui.wheel;
    if (first > nhosts + 1 - rows) first = nhosts + 1 - rows;
    if (first < 0) first = 0;
    for (i = 0; i < nhosts; i++) {
        Session *x = session_of(hosts[i].name);
        items[i] = (CSidebarItem){hosts[i].name, C_SYM_COMPUTER, x && x->running ? C_COLOR_GOOD : C_RGB(142, 146, 160)};
    }
    items[nhosts] = (CSidebarItem){"New Computer", C_SYM_NETWORK, C_RGB(10, 132, 255)};
    i = c_sidebar(&win, &ui, "COMPUTERS", items + first, nhosts + 1 - first, (chosen < 0 ? nhosts : chosen) - first);
    if (i >= 0) choose(i + first == nhosts ? -1 : i + first);
    if ((s = shown())) terminal_page(s); else computer_page();
    if (asking) {
        char t[120];
        int r;
        ui = off;
        if (asking == ASK_DELETE) snprintf(t, sizeof(t), "Take “%s” out of the list?", hosts[chosen].name);
        else snprintf(t, sizeof(t), running() == 1 ? "Close SSH and end the connection?" : "Close SSH and end %d connections?", running());
        r = c_ask(&win, &ui, t, asking == ASK_DELETE ? "Nothing changes on the other computer." : "What runs there in the terminal ends, too.",
                  asking == ASK_DELETE ? "Delete" : "Close", 0);
        if (r == 1 && asking == ASK_CLOSE) { for (i = 0; i < MANY; i++) if (sessions[i].t) end_session(&sessions[i]); exit(0); }
        if (r == 1) { c_ssh_host_delete(hosts[chosen].name); load_list(chosen ? hosts[chosen - 1].name : 0); }
        if (r) asking = ASK_NONE;
    }
}

static const CMenuItem menus[] = {
    {"Edit", "Copy", "Ctrl+Shift+C", 1}, {"Edit", "Paste", "Ctrl+Shift+V", 2},
};

int main(void) {
    uint64_t blink = 0;
    if (c_window_open(&win, W, H, "SSH", WINDOW_RESIZABLE) < 0) return 1;
    c_window_min_size(&win, 720, 576);
    c_menu_set(&win, menus, 2);
    nhosts = c_ssh_hosts(hosts, MANY);
    choose(nhosts ? 0 : -1);
    for (;;) {
        CEvent e;
        Session *s = shown();
        int dirty = 0, c, got = c_event(&e, running() ? 10 : 530);
        if (got) {
            dirty = 1;
            if (e.type == EV_CLOSE) { if (!running()) return 0; asking = ASK_CLOSE; }
            if (e.type == EV_RESIZE) c_window_resize(&win, e.x, e.y);
            if (e.type == EV_MENU && s) { if (e.x == 1) c_term_copy(s->t); else if (s->running) c_term_paste(s->t); }
            if (e.type == EV_DROP) {
                static char path[C_DRAG_TEXT];
                int kind = 0, ok = !s && chosen >= 0 && !asking && c_drag_get(&kind, path, sizeof(path)) >= 0 && kind == C_DRAG_FILES && !strchr(path, '\n');
                c_drag_accept(0);                        /* (a copy: the file stays where it was) */
                if (ok) send_file(path);
            }
            if (s && !asking && !(e.type == EV_WHEEL && ui.mx < C_SIDEBAR_W))
                c_term_event(s->t, &e, C_SIDEBAR_W + MARGIN, C_TOOLBAR_H + MARGIN);
            c_ui_event(&ui, &e);
            if (s && !asking) ui.key = 0;                /* (typed into the terminal, not into a field) */
        }
        for (int i = 0; i < MANY; i++) {
            if (!sessions[i].t || !sessions[i].running) continue;
            sessions[i].running = c_term_run(sessions[i].t, &c);
            dirty |= c && (&sessions[i] == s || !sessions[i].running);
        }
        if (c_millis() - blink >= 265) { blink = c_millis(); dirty = 1; }
        if (!dirty) continue;
        draw();
        c_ui_end(&ui);
        if (got && (e.type == EV_MOUSE_UP || e.type == EV_KEY)) { draw(); }      /* a button led somewhere else: show that at once */
        c_present_changes(&win);
    }
}
