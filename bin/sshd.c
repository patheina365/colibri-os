/* sshd -- the SSH service: sign in to this PC from another computer (from Colibri Lite).

   The kernel starts it while "Remote Login" is switched on in Settings
   (kernel/ssh.c; off from the start), and again if it ends. Port 22.

   Who may sign in: the person who is signed in at this PC right now, and only with a key.
   There is no signing in with the password. The keys stand in C_SSH_LIST_FILE, a line each
   ("user<tab>ssh-ed25519 AAAA... note"); no other program can write there. Settings shows
   them and can take one out (kernel/ssh.c, ssh_forget): its sessions end at once.
   A new computer gets in once with the code from Settings: it signs in the normal way
   (ssh NAME@address), types the code where ssh asks for a password, and the key it offered
   before is remembered. From then on the key is enough.
   This PC's own key is made on the first start: /system/ssh/host.key (no other program may
   read it); its fingerprint stands in Settings, compare it with what ssh shows the first time.

   What a signed-in person gets: the shell (bin/sh.c) or one command, with the rights of the
   person at the PC, never more: sudo asks for the password like there. Files: SFTP (bin/sftp-server.c)
   and the old scp way (scp -t / -f, bin/ssh.c). No port forwarding, no agent, no X11.
   Every sign-in shows a notice on the screen. */
#include "sshproto.h"
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>

#define MAX_CONN     4
#define AUTH_SECONDS 60
#define HELLO_SECONDS 15                   /* versions and key exchange */
#define AUTH_TRIES   6
#define PORT         22
#define UPLOAD_MAX   (SSH_WINDOW + SSH_MAX)     /* what may wait for a program that reads slowly */

typedef struct {
    Ssh *s;
    int used, hello_done, authed, tries;
    int offered;                                /* a key was offered that is not known here yet ... */
    uint8_t offered_key[32];                    /* ... the first one: with the right code it is remembered */
    uint8_t key[32]; long key_checked;          /* what it signed in with: still in the list? */
    int saw_key, told_code;                     /* (told the same way for a wrong name: it is not given away) */
    char name[40];
    unsigned ip;
    long started;
    unsigned long long refuse_at;               /* a wrong code: the answer comes only then (ms), no fast guessing */
    /* the one session (channel) */
    int ch_open, ch_peer, started_shell, pty;
    struct winsize size;                        /* the other side's window (with a pty) */
    uint32_t peer_window, peer_max, my_used;
    int pid, fd_in, fd_out, fd_err, out_done, err_done, exited, code, closing;
    uint8_t *wait; int wait_n, in_end;          /* for the program, not taken by it yet; then: no more comes */
    CLineEdit edit;                             /* with a terminal: the line being typed */
} Conn;

static Conn conns[MAX_CONN];
static uint8_t host_secret[64], host_pub[32];


static void host_key(void) {
    char fp[64];
    FILE *f;
    mkdir("/system/ssh", 0755);
    if (!ssh_load_secret(C_SSH_KEY_FILE, host_secret, host_pub) &&
        (!ssh_make_secret(C_SSH_KEY_FILE, 0, 0, 0) || !ssh_load_secret(C_SSH_KEY_FILE, host_secret, host_pub))) {
        fail("cannot make this PC's key -- not starting");
        exit(1);
    }
    ssh_fingerprint(host_pub, fp);
    if ((f = fopen(C_SSH_PRINT_FILE, "w"))) { fprintf(f, "%s\n", fp); fclose(f); }
}

/* --- the person's program ---------------------------------------------------------------------- */
/* Ctrl+C: end the commands the shell has started. 1 = there were some */
static int stop_running(Conn *c) {
    static CProcess list[64];
    int n = c_processes(list, 64), hit = 0;
    for (int i = 0; i < n && i < 64; i++) if (c->pid > 0 && list[i].parent == c->pid) { c_kill(list[i].pid); hit = 1; }
    return hit;
}

static void end_child(Conn *c) {
    if (c->pid > 0 && !c->exited) { stop_running(c); c_kill(c->pid); }
    if (c->fd_in >= 0) close(c->fd_in);
    if (c->fd_out >= 0) close(c->fd_out);
    if (c->fd_err >= 0) close(c->fd_err);
    c->fd_in = c->fd_out = c->fd_err = -1;
    free(c->wait);
    c->wait = 0;
}

static void drop(Conn *c, const char *why) {
    if (!c->used) return;
    if (c->s) {
        if (why) ssh_disconnect(c->s, 11, why);
        c_tcp_close(c->s->h);
        ssh_free(c->s);
    }
    end_child(c);
    if (c->authed) fprintf(stderr, "SSH: %s from %s signed out\n", c->name, c_ip_text(c->ip));
    memset(c, 0, sizeof(*c));
    c->fd_in = c->fd_out = c->fd_err = -1;
}

static void set_winsize(Conn *c) {
    if (!c->pty || !c->size.ws_col) return;
    if (c->fd_in >= 0) ioctl(c->fd_in, TIOCSWINSZ, &c->size);
    if (c->fd_out >= 0) ioctl(c->fd_out, TIOCSWINSZ, &c->size);
}

static int start_child(Conn *c, const char *cmd) {
    int in[2], out[2], err[2];
    const char *argv[3] = {"/system/bin/sh", "-c", cmd};
    CSpawn sp;
    if (pipe(in) < 0 || pipe(out) < 0 || pipe(err) < 0) return -1;
    if (c->pty) {                                   /* the programs see a terminal (and can hide what is typed: passwords) */
        ioctl(in[1], TIOC_COLIBRI_TTY, 0);
        ioctl(out[0], TIOC_COLIBRI_TTY, 0);
    }
    memset(&sp, 0, sizeof(sp));
    sp.path = argv[0];
    sp.argv = argv;
    sp.argc = cmd ? 3 : 1;
    sp.fd_in = in[0];
    sp.fd_out = out[1];
    sp.fd_err = c->pty ? out[1] : err[1];          /* a terminal shows both together */
    sp.cwd = "/documents";
    c->pid = c_spawn_ex(&sp);
    close(in[0]); close(out[1]); close(err[1]);
    if (c->pid < 0) { close(in[1]); close(out[0]); close(err[0]); return -1; }
    c->fd_in = in[1]; c->fd_out = out[0]; c->fd_err = err[0];
    set_winsize(c);
    if (c->pty) { close(c->fd_err); c->fd_err = -1; c->err_done = 1; }
    fcntl(c->fd_in, F_SETFL, O_NONBLOCK);
    fcntl(c->fd_out, F_SETFL, O_NONBLOCK);
    if (c->fd_err >= 0) fcntl(c->fd_err, F_SETFL, O_NONBLOCK);
    return 0;
}

static void send_data(Conn *c, int ext, const uint8_t *p, int n) {
    SshOut o;
    so_start(&o, ext ? SSH_MSG_CHANNEL_EXTENDED_DATA : SSH_MSG_CHANNEL_DATA);
    so_u32(&o, (uint32_t)c->ch_peer);
    if (ext) so_u32(&o, 1);
    so_string(&o, p, n);
    ssh_send(c->s, &o);
    c->peer_window -= (uint32_t)n;
}
/* may what is typed be seen? Not while a program asks for a password (it switched ECHO off) */
static int echo_on(Conn *c) {
    struct termios t;
    return tcgetattr(c->fd_in, &t) < 0 || (t.c_lflag & ECHO);
}
static void show(void *who, const char *t, int n) { if (n > 0) send_data(who, 0, (const uint8_t *)t, n); }
static void say(Conn *c, const char *t) { send_data(c, 0, (const uint8_t *)t, (int)strlen(t)); }

static void give_window(Conn *c, int n) {           /* so much more may come */
    SshOut o;
    c->my_used += (uint32_t)n;
    if (c->my_used <= SSH_WINDOW / 2) return;
    so_start(&o, SSH_MSG_CHANNEL_WINDOW_ADJUST); so_u32(&o, (uint32_t)c->ch_peer); so_u32(&o, c->my_used);
    ssh_send(c->s, &o);
    c->my_used = 0;
}
/* what waits for the program goes to it, as much as it takes right now */
static void to_program(Conn *c) {
    if (c->wait_n && c->fd_in >= 0) {
        int n = (int)write(c->fd_in, c->wait, (size_t)(c->wait_n > 65536 ? 65536 : c->wait_n));
        if (n > 0) {
            memmove(c->wait, c->wait + n, (size_t)(c->wait_n - n));
            c->wait_n -= n;
            give_window(c, n);
        }
    }
    if (c->in_end && !c->wait_n && c->fd_in >= 0) { close(c->fd_in); c->fd_in = -1; }
}

/* what the person typed: with a terminal (pty) this service is the line editor, like the console */
static void typed(Conn *c, const uint8_t *p, int n) {
    if (c->fd_in < 0) return;
    if (!c->pty) {                                  /* a file comes in: as fast as the program takes it (to_program) */
        if (!c->wait && !(c->wait = malloc(UPLOAD_MAX))) { drop(c, "no memory"); return; }
        if (c->wait_n + n > UPLOAD_MAX) { drop(c, "more data than asked for"); return; }
        memcpy(c->wait + c->wait_n, p, (size_t)n);
        c->wait_n += n;
        return;
    }
    if (c_term_raw(c->fd_in)) { write(c->fd_in, p, (size_t)n); return; }     /* (ssh from here to a third computer) */
    for (int i = 0; i < n && c->fd_in >= 0; i++)
        switch (c_line_type(&c->edit, p[i], echo_on(c), show, c)) {
        case C_LINE_READY: write(c->fd_in, c->edit.line, (size_t)c->edit.n); break;
        case C_LINE_STOP:
            say(c, "^C\r\n");
            if (!stop_running(c)) write(c->fd_in, "\n", 1);              /* nothing running: a new prompt */
            break;
        case C_LINE_END: close(c->fd_in); c->fd_in = -1; break;
        }
}

/* the program's output -> the other side, as far as its window allows */
static void pump(Conn *c, int *fd, int *done, int ext) {
    static uint8_t buf[SSH_CHUNK], crlf[SSH_CHUNK * 2];
    int room, n;
    if (*fd < 0 || *done || c->s->out_n > SSH_OUT_MAX / 2) return;      /* (the line is full: the program waits) */
    room = (int)(c->peer_window < c->peer_max ? c->peer_window : c->peer_max);
    if (room > SSH_CHUNK) room = SSH_CHUNK;
    if (c->pty) room /= 2;                              /* each \n may become \r\n */
    if (room < 1) return;
    n = (int)read(*fd, buf, (size_t)room);
    if (n == 0) { *done = 1; return; }
    if (n < 0) return;                                  /* nothing now */
    if (c->pty) {
        int m = 0;
        int raw = c_term_raw(c->fd_in);              /* (then it says itself where the line begins) */
        for (int i = 0; i < n; i++) { if (buf[i] == '\n' && !raw) crlf[m++] = '\r'; crlf[m++] = buf[i]; }
        send_data(c, ext, crlf, m);
    } else send_data(c, ext, buf, n);
}

static void read_size(Conn *c, SshIn *i) {          /* columns, rows (and both in pixels: not needed) */
    uint32_t cols = si_u32(i), rows = si_u32(i);
    if (i->bad || !cols || cols > 1000 || rows > 1000) return;
    c->size.ws_col = (unsigned short)cols;
    c->size.ws_row = (unsigned short)rows;
}

static void channel_reply(Conn *c, int want, int ok) {
    SshOut o;
    if (!want) return;
    so_start(&o, ok ? SSH_MSG_CHANNEL_SUCCESS : SSH_MSG_CHANNEL_FAILURE);
    so_u32(&o, (uint32_t)c->ch_peer);
    ssh_send(c->s, &o);
}

static void finish_channel(Conn *c) {
    SshOut o;
    if (c->closing) return;
    so_start(&o, SSH_MSG_CHANNEL_REQUEST);
    so_u32(&o, (uint32_t)c->ch_peer); so_cstr(&o, "exit-status"); so_u8(&o, 0); so_u32(&o, (uint32_t)c->code);
    ssh_send(c->s, &o);
    so_start(&o, SSH_MSG_CHANNEL_EOF); so_u32(&o, (uint32_t)c->ch_peer); ssh_send(c->s, &o);
    so_start(&o, SSH_MSG_CHANNEL_CLOSE); so_u32(&o, (uint32_t)c->ch_peer); ssh_send(c->s, &o);
    c->closing = 1;
}

/* --- signing in ---------------------------------------------------------------------------------- */
static int key_allowed(const char *user, const uint8_t pub[32]) {
    char line[600];
    uint8_t k[32];
    size_t ul = strlen(user);
    FILE *f = fopen(C_SSH_LIST_FILE, "r");
    int ok = 0;
    if (!f) return 0;
    while (!ok && fgets(line, sizeof(line), f))
        if (!strncmp(line, user, ul) && line[ul] == '\t' && ssh_parse_pub_line(line + ul + 1, k) && !crypto_verify32(k, pub)) ok = 1;
    fclose(f);
    return ok;
}
static int key_remember(const char *user, const uint8_t pub[32], unsigned ip) {
    char line[200], note[60], day[24];
    time_t now = time(0);
    FILE *f;
    if (!(f = fopen(C_SSH_LIST_FILE, "a"))) return 0;
    strftime(day, sizeof(day), "%d.%m.%Y", localtime(&now));
    snprintf(note, sizeof(note), "added %s from %s", day, c_ip_text(ip));
    ssh_pub_line(pub, note, line, sizeof(line));
    fprintf(f, "%s\t%s\n", user, line);
    return fclose(f) == 0;
}

static int code_there(void) { CSsh i; return c_ssh(C_SSH_INFO, &i) == 0 && i.code_seconds > 0; }

static void banner(Conn *c, const char *text) {
    SshOut o;
    so_start(&o, SSH_MSG_USERAUTH_BANNER);
    so_cstr(&o, text);
    so_cstr(&o, "");
    ssh_send(c->s, &o);
}

static void auth_fail(Conn *c) {
    int code = code_there();
    SshOut o;
    if (!c->told_code && c->saw_key) {
        c->told_code = 1;
        banner(c, code ? "This computer is new to the Colibri PC. Type the code that its Settings show (Remote Login) as the password.\r\n"
                         "Use the name of the person signed in at the PC right now (ssh NAME@...): only they can add a computer.\r\n"
                       : "This computer is new to the Colibri PC. On that PC: Settings > Remote Login > Show Code, then try again.\r\n");
    }
    so_start(&o, SSH_MSG_USERAUTH_FAILURE);
    so_cstr(&o, code ? "publickey,password" : "publickey");
    so_u8(&o, 0);
    ssh_send(c->s, &o);
}

/* One note on the screen per computer, not one per connection: a program on the Mac (the Streamer's,
   scp ...) signs in again and again. Said again only after 10 minutes without it. */
#define TOLD_FOR_MS (10 * 60 * 1000)
static struct { uint8_t key[32]; uint64_t last; } told[8];
static int tell_again(const uint8_t key[32]) {
    uint64_t now = c_millis();
    int oldest = 0;
    for (int i = 0; i < 8; i++) {
        if (!memcmp(told[i].key, key, 32) && told[i].last) {
            int again = now - told[i].last > TOLD_FOR_MS;
            told[i].last = now;
            return again;
        }
        if (told[i].last < told[oldest].last) oldest = i;
    }
    memcpy(told[oldest].key, key, 32);
    told[oldest].last = now;
    return 1;
}

static void auth_ok(Conn *c, const uint8_t key[32], const char *how) {
    char t[120];
    uint8_t b = SSH_MSG_USERAUTH_SUCCESS;
    c->authed = 1;
    memcpy(c->key, key, 32);
    ssh_send_raw(c->s, &b, 1);
    fprintf(stderr, "SSH: %s signed in from %s (%s)\n", c->name, c_ip_text(c->ip), how);
    if (!tell_again(key)) return;
    snprintf(t, sizeof(t), "%s is signed in from another computer (%s)", c->name, c_ip_text(c->ip));
    c_notify(t);
}

static void userauth(Conn *c) {
    SshIn i = si_of(c->s->msg + 1, c->s->msg_n - 1);
    char user[40], service[40], method[40], me[40];
    int known;
    si_text(&i, user, sizeof(user));
    si_text(&i, service, sizeof(service));
    si_text(&i, method, sizeof(method));
    if (i.bad) { drop(c, "broken sign-in"); return; }
    if (++c->tries > AUTH_TRIES) { drop(c, "too many tries"); return; }
    if (strcmp(service, "ssh-connection")) { auth_fail(c); return; }
    known = c_whoami(me, sizeof(me)) == 0 && !strcasecmp(user, me);      /* only who is signed in at the PC */
    snprintf(c->name, sizeof(c->name), "%s", known ? me : "?");
    if (!strcmp(method, "publickey")) {
        int has_sig = si_u8(&i), an, bn, sn = 0;
        const uint8_t *alg = si_string(&i, &an), *blob = si_string(&i, &bn), *sigblob = has_sig ? si_string(&i, &sn) : 0;
        uint8_t pub[32];
        if (i.bad) { drop(c, "broken sign-in"); return; }
        if (!ssh_is(alg, an, "ssh-ed25519") || !ssh_blob_key(blob, bn, pub)) { c->tries--; auth_fail(c); return; }   /* another kind of key */
        c->saw_key = 1;
        if (!known || !key_allowed(me, pub)) {
            if (known && !c->offered) { c->offered = 1; memcpy(c->offered_key, pub, 32); }
            if (!has_sig) c->tries--;                    /* asking "is this key fine?" is no try */
            auth_fail(c);
            return;
        }
        if (!has_sig) {
            SshOut o;
            c->tries--;
            so_start(&o, SSH_MSG_USERAUTH_PK_OK);
            so_string(&o, alg, an);
            so_string(&o, blob, bn);
            ssh_send(c->s, &o);
            return;
        }
        {
            SshOut *d = malloc(sizeof(SshOut));
            SshIn g = si_of(sigblob, sn);
            int gan, gn;
            const uint8_t *galg = si_string(&g, &gan), *sig = si_string(&g, &gn);
            int ok = d && ssh_auth_data(c->s, user, blob, bn, d) && !g.bad && ssh_is(galg, gan, "ssh-ed25519") && gn == 64 &&
                     !crypto_ed25519_check(sig, pub, d->b, (size_t)d->n);
            free(d);
            if (ok) auth_ok(c, pub, "key");
            else auth_fail(c);
        }
        return;
    }
    if (!strcmp(method, "password")) {                   /* the code from Settings, never the password of the PC */
        char code[40], digits[8];
        int change = si_u8(&i), n = 0, right;
        si_text(&i, code, sizeof(code));
        for (const char *p = code; *p; p++) if (*p != ' ' && n < 7) digits[n++] = *p;     /* "123 456" is fine */
        digits[n] = 0;
        right = !i.bad && !change && known && c->offered && n == 6 && c_ssh_check_code(digits) == 0;
        memset(code, 0, sizeof(code));
        if (right && key_remember(me, c->offered_key, c->ip)) { auth_ok(c, c->offered_key, "code, its key is remembered"); return; }
        if (!c->saw_key) banner(c, "First make a key on your computer: ssh-keygen -t ed25519\r\n");
        c->refuse_at = c_millis() + 1000;                /* (serve() answers then; the others go on meanwhile) */
        return;
    }
    auth_fail(c);
}

/* --- after signing in ------------------------------------------------------------------------------ */
static void connection_msg(Conn *c) {
    SshIn i = si_of(c->s->msg + 1, c->s->msg_n - 1);
    SshOut o;
    int t = c->s->msg[0];
    switch (t) {
    case SSH_MSG_GLOBAL_REQUEST: ssh_refuse_global(c->s); return;
    case SSH_MSG_CHANNEL_OPEN: {
        int l;
        const uint8_t *type = si_string(&i, &l);
        uint32_t peer = si_u32(&i), win = si_u32(&i), maxp = si_u32(&i);
        if (i.bad || c->ch_open || !ssh_is(type, l, "session")) {
            so_start(&o, SSH_MSG_CHANNEL_OPEN_FAILURE);
            so_u32(&o, peer); so_u32(&o, 1); so_cstr(&o, "only one shell session; no forwarding"); so_cstr(&o, "");
            ssh_send(c->s, &o);
            return;
        }
        c->ch_open = 1; c->ch_peer = (int)peer; c->peer_window = win; c->peer_max = maxp > SSH_CHUNK ? SSH_CHUNK : maxp;
        so_start(&o, SSH_MSG_CHANNEL_OPEN_CONFIRMATION);
        so_u32(&o, peer); so_u32(&o, 0); so_u32(&o, SSH_WINDOW); so_u32(&o, SSH_CHUNK * 2);
        ssh_send(c->s, &o);
        return;
    }
    }
    if (!c->ch_open || si_u32(&i) != 0) return;          /* our one channel is number 0 */
    switch (t) {
    case SSH_MSG_CHANNEL_REQUEST: {
        char type[40], cmd[1024];
        int want;
        si_text(&i, type, sizeof(type));
        want = si_u8(&i);
        if (i.bad) { drop(c, "broken request"); return; }
        if (!strcmp(type, "pty-req")) {
            char term[40];
            si_text(&i, term, sizeof(term));
            read_size(c, &i);
            if (i.bad) { drop(c, "broken request"); return; }
            c->pty = !c->started_shell;
            channel_reply(c, want, 1);
        } else if (!strcmp(type, "window-change")) { read_size(c, &i); set_winsize(c); }
        else if (!strcmp(type, "shell") || !strcmp(type, "exec")) {
            cmd[0] = 0;
            if (!strcmp(type, "exec")) si_text(&i, cmd, sizeof(cmd));
            if (c->started_shell || i.bad || start_child(c, cmd[0] ? cmd : 0) < 0) { channel_reply(c, want, 0); return; }
            c->started_shell = 1;
            channel_reply(c, want, 1);
        } else if (!strcmp(type, "subsystem")) {         /* "sftp": files the way today's programs copy (bin/sftp-server.c) */
            char name[40];
            si_text(&i, name, sizeof(name));
            if (c->started_shell || i.bad || strcmp(name, "sftp") || start_child(c, "sftp-server") < 0) { channel_reply(c, want, 0); return; }
            c->started_shell = 1;
            channel_reply(c, want, 1);
        } else channel_reply(c, want, 0);                /* env, x11, agent: no */
        return;
    }
    case SSH_MSG_CHANNEL_DATA: {
        int n;
        const uint8_t *p = si_string(&i, &n);
        if (i.bad) return;
        typed(c, p, n);
        if (c->used && (c->pty || c->fd_in < 0)) give_window(c, n);      /* (else: when the program has taken it) */
        return;
    }
    case SSH_MSG_CHANNEL_WINDOW_ADJUST: c->peer_window += si_u32(&i); return;
    case SSH_MSG_CHANNEL_EOF: c->in_end = 1; return;
    case SSH_MSG_CHANNEL_CLOSE:
        if (!c->closing) { so_start(&o, SSH_MSG_CHANNEL_CLOSE); so_u32(&o, (uint32_t)c->ch_peer); ssh_send(c->s, &o); }
        drop(c, 0);
        return;
    }
}

static void serve(Conn *c) {
    int r = 0;
    if (ssh_flush(c->s) < 0) { drop(c, 0); return; }
    if (c->refuse_at) {
        if (c_millis() < c->refuse_at) return;
        c->refuse_at = 0;
        auth_fail(c);
    }
    if (!c->hello_done) {                           /* the greeting: never wait for it, the others go on */
        int h = ssh_hello_step(c->s, 0);
        if (h == 0 && now_s() - c->started > HELLO_SECONDS) { ssh_fail(c->s, "no greeting in time"); h = -1; }
        if (h < 0) {
            fprintf(stderr, "SSH: %s: %s\n", c_ip_text(c->ip), c->s->err);
            drop(c, 0);
        }
        if (h <= 0) return;
        c->hello_done = 1;
    }
    while (c->used && !c->refuse_at && (r = ssh_read(c->s, 0)) > 0) {
        int t = c->s->msg[0];
        if (!c->authed) {
            if (t == SSH_MSG_SERVICE_REQUEST) {
                SshIn i = si_of(c->s->msg + 1, c->s->msg_n - 1);
                char name[40];
                SshOut o;
                si_text(&i, name, sizeof(name));
                if (strcmp(name, "ssh-userauth")) { drop(c, "unknown service"); return; }
                so_start(&o, SSH_MSG_SERVICE_ACCEPT); so_cstr(&o, name); ssh_send(c->s, &o);
            } else if (t == SSH_MSG_USERAUTH_REQUEST) userauth(c);
            else { drop(c, "sign in first"); return; }
        } else connection_msg(c);
    }
    if (c->used && r < 0) drop(c, 0);
    if (!c->used) return;
    if (!c->authed && now_s() - c->started > AUTH_SECONDS) { drop(c, "too slow to sign in"); return; }
    if (c->authed && now_s() != c->key_checked) {        /* taken out of the list meanwhile: out */
        c->key_checked = now_s();
        if (!key_allowed(c->name, c->key)) { drop(c, "this computer may no longer sign in here"); return; }
    }
    if (c->started_shell && !c->closing) {
        to_program(c);
        pump(c, &c->fd_out, &c->out_done, 0);
        pump(c, &c->fd_err, &c->err_done, 1);
        if (!c->exited) {
            int st;
            if (waitpid(c->pid, &st, WNOHANG) == c->pid) { c->exited = 1; c->code = (st >> 8) & 255; }
        }
        if (c->exited && c->out_done && c->err_done) finish_channel(c);
    }
}

static void greet(int h, unsigned ip) {              /* someone connected */
    Conn *c = 0;
    for (int i = 0; i < MAX_CONN && !c; i++) if (!conns[i].used) c = &conns[i];
    if (!c) { c_tcp_close(h); return; }                  /* full */
    memset(c, 0, sizeof(*c));
    c->used = 1; c->ip = ip; c->started = now_s(); c->pid = -1;
    c->fd_in = c->fd_out = c->fd_err = -1;
    if (!(c->s = ssh_new(h, 1))) { c_tcp_close(h); c->used = 0; return; }
    memcpy(c->s->host_secret, host_secret, 64);
    memcpy(c->s->host_pub, host_pub, 32);
    if (ssh_hello_start(c->s) < 0) drop(c, 0);           /* the rest comes in serve(), step by step */
}

int main(int argc, char **argv) {
    int l;
    cmd_start(argc, argv);
    if (getppid() > 0) { fail("runs by itself: switch it on in Settings > Remote Login"); return 2; }
    for (int i = 0; i < MAX_CONN; i++) conns[i].fd_in = conns[i].fd_out = conns[i].fd_err = -1;
    host_key();
    if ((l = c_tcp_listen(PORT)) < 0) { fail("cannot listen on port %d", PORT); return 1; }
    for (;;) {
        unsigned ip;
        int port, busy = 0, h = c_tcp_accept(l, &ip, &port);
        if (h >= 0) greet(h, ip);
        for (int i = 0; i < MAX_CONN; i++) if (conns[i].used) { busy = 1; serve(&conns[i]); }
        usleep(busy ? 2000 : 50000);
    }
}
