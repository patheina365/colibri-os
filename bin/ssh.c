/* ssh [-p PORT] [-i KEYFILE] [-t] [USER@]HOST [COMMAND ...] -- sign in to another computer.

     ssh admin@192.168.1.20            a shell there (exit, or Enter ~ . ends it)
     ssh admin@server uptime           run one command there and show what it says (-t: with a terminal,
                                       for programs like nano)
     ssh --save pi admin@192.168.1.20  remember it: from now on just "ssh pi"   (--forget pi)
     ssh                               the computers you have saved
   The same program is also:
     scp FILE [USER@]HOST:[PATH]       copy a file there;  scp HOST:PATH [FILE]  copy one here
     ssh-copy-id [USER@]HOST           sign in there without the password from now on
   Keys: /documents/.ssh/id_ed25519 (made the first time) is tried first, then the password.
   The first time, the other computer's key is shown: compare it, then it is remembered in
   /documents/.ssh/known_hosts. If it ever changes, ssh refuses (someone may be in between).
   Speaks only modern SSH (curve25519, ed25519, chacha20-poly1305 -- OpenSSH from 2014 on). */
#include "sshproto.h"
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>

static Ssh *s;
static int ch_peer = -1;
static uint32_t peer_window, peer_max = SSH_CHUNK, my_used;
static CSshHost to;                             /* where we go */
static struct termios usual;                    /* the keyboard as it was */
static int raw;                                 /* every key goes there at once (a shell with a terminal) */

static void raw_off(void) { if (raw) tcsetattr(0, TCSANOW, &usual); raw = 0; }

static int die(const char *reason) { raw_off(); fail("%s", reason); if (s) { ssh_disconnect(s, 11, "bye"); c_tcp_close(s->h); } return 255; }

/* wait for a message of one of these types (others the connection itself answers) */
static int wait_for(int a, int b, int c, int timeout_ms) {
    for (;;) {
        int r = ssh_read(s, timeout_ms), t;
        if (r <= 0) return r < 0 ? -1 : 0;
        t = s->msg[0];
        if (t == a || t == b || t == c) return t;
        if (t == SSH_MSG_GLOBAL_REQUEST) ssh_refuse_global(s);
        if (t == SSH_MSG_CHANNEL_WINDOW_ADJUST) {       /* OpenSSH lets us send only now, not when the session opens */
            SshIn i = si_of(s->msg + 1, s->msg_n - 1);
            si_u32(&i);
            peer_window += si_u32(&i);
        }
        /* USERAUTH_BANNER and others: shown or let go */
        if (t == SSH_MSG_USERAUTH_BANNER) {
            SshIn i = si_of(s->msg + 1, s->msg_n - 1);
            int l;
            const uint8_t *txt = si_string(&i, &l);
            fwrite(txt, 1, (size_t)l, stderr);
        }
    }
}

/* the server's key: known, new (ask), or changed (refuse). 1 = go on */
static int check_host(const char *host, int port) {
    char want[300], line[600], fp[64], name[280];
    uint8_t k[32];
    FILE *f;
    int found = 0, same = 0;
    ssh_known_name(host, port, name, sizeof(name));
    if ((f = fopen(SSH_KNOWN, "r"))) {
        while (fgets(line, sizeof(line), f)) {
            char h[280];
            if (sscanf(line, "%279s", h) != 1 || strcmp(h, name)) continue;
            found = 1;
            if (ssh_parse_pub_line(line + strlen(h), k) && !crypto_verify32(k, s->host_pub)) same = 1;
        }
        fclose(f);
    }
    ssh_fingerprint(s->host_pub, fp);
    if (same) return 1;
    if (found) {
        fprintf(stderr, "%s!!! The key of %s has CHANGED.%s\n"
                        "Someone may be listening in between -- or the computer was set up again.\n"
                        "Its key now: %s\nNot connecting. If the change is right: ssh-keygen -R %s\n",
                col(C_WARN), name, col(C_OFF), fp, name);
        return 0;
    }
    fprintf(stderr, "%s is new to this PC. Its key: %s\n"
                    "Compare that with the key the computer itself shows (there: ssh-keygen -l on its host key).\n", name, fp);
    if (!isatty(0)) { fail("type ssh %s@%s once yourself, to say that this is right", to.user, host); return 0; }
    if (!ask_yes("Trust it and remember it? (y/n): ")) return 0;
    mkdir(SSH_DIR, 0700);
    ssh_pub_line(s->host_pub, 0, want, sizeof(want));
    if ((f = fopen(SSH_KNOWN, "a"))) { fprintf(f, "%s %s\n", name, want); fclose(f); }
    return 1;
}

static int auth_key(const char *user, const char *keyfile) {
    uint8_t secret[64], pub[32], blob[64], sig[64], sigblob[100];
    SshOut *o;
    int bn, r, sn;
    if (!ssh_load_secret(keyfile, secret, pub)) return 0;
    bn = ssh_key_blob(pub, blob);
    if (!(o = malloc(sizeof(SshOut)))) { crypto_wipe(secret, sizeof(secret)); return 0; }
    ssh_auth_data(s, user, blob, bn, o);
    crypto_ed25519_sign(sig, secret, o->b, (size_t)o->n);
    crypto_wipe(secret, sizeof(secret));
    sn = ssh_sig_blob(sig, sigblob);
    so_start(o, SSH_MSG_USERAUTH_REQUEST);
    so_cstr(o, user); so_cstr(o, "ssh-connection"); so_cstr(o, "publickey");
    so_u8(o, 1); so_cstr(o, "ssh-ed25519"); so_string(o, blob, bn); so_string(o, sigblob, sn);
    ssh_send(s, o);
    free(o);
    r = wait_for(SSH_MSG_USERAUTH_SUCCESS, SSH_MSG_USERAUTH_FAILURE, -1, 15000);
    return r == SSH_MSG_USERAUTH_SUCCESS;
}

/* the server said no: which other ways does it offer? (the message is the last one) */
static int offers(const char *way) {
    SshIn i = si_of(s->msg + 1, s->msg_n - 1);
    int n;
    const uint8_t *list = si_string(&i, &n);
    return s->msg[0] == SSH_MSG_USERAUTH_FAILURE && !i.bad && ssh_list_has(list, n, way);
}

/* the server asks its questions itself ("Password: ", a code from your phone ...). 1 = in */
static int auth_questions(const char *user) {
    SshOut o;
    int r;
    so_start(&o, SSH_MSG_USERAUTH_REQUEST);
    so_cstr(&o, user); so_cstr(&o, "ssh-connection"); so_cstr(&o, "keyboard-interactive"); so_cstr(&o, ""); so_cstr(&o, "");
    ssh_send(s, &o);
    while ((r = wait_for(SSH_MSG_USERAUTH_SUCCESS, SSH_MSG_USERAUTH_FAILURE, SSH_MSG_USERAUTH_INFO_REQUEST, 60000)) == SSH_MSG_USERAUTH_INFO_REQUEST) {
        SshIn i = si_of(s->msg + 1, s->msg_n - 1);
        char text[300], answer[130];
        uint32_t n;
        si_text(&i, text, sizeof(text)); if (text[0]) fprintf(stderr, "%s\n", text);
        si_text(&i, text, sizeof(text)); if (text[0]) fprintf(stderr, "%s\n", text);
        si_text(&i, text, sizeof(text));                /* (language) */
        n = si_u32(&i);
        if (i.bad || n > 8) return 0;
        so_start(&o, SSH_MSG_USERAUTH_INFO_RESPONSE);
        so_u32(&o, n);
        for (uint32_t k = 0; k < n; k++) {
            si_text(&i, text, sizeof(text));
            si_u8(&i);                                  /* (may the answer be seen? we never show it) */
            if (i.bad || read_secret(text, answer, sizeof(answer)) < 0) return 0;
            so_cstr(&o, answer);
            crypto_wipe(answer, sizeof(answer));
        }
        ssh_send(s, &o);
        crypto_wipe(o.b, (size_t)o.n);
    }
    return r == SSH_MSG_USERAUTH_SUCCESS;
}

static int auth_password(const char *user, const char *host) {
    int password = offers("password"), questions = offers("keyboard-interactive");
    if (!password && !questions) { fail("%s lets nobody in with a password, and it does not know your key", host); return 0; }
    if (!isatty(0)) { fail("%s wants your password: start ssh where you can type it (or ssh-copy-id first)", host); return 0; }
    for (int t = 0; t < 3; t++) {
        char pw[130], prompt[300];
        SshOut o;
        int r;
        if (!password) {
            if (auth_questions(user)) return 1;
            if (s->err[0]) return 0;
            fprintf(stderr, "Wrong.\n");
            continue;
        }
        snprintf(prompt, sizeof(prompt), "%s@%s's password: ", user, host);
        if (read_secret(prompt, pw, sizeof(pw))) return 0;
        so_start(&o, SSH_MSG_USERAUTH_REQUEST);
        so_cstr(&o, user); so_cstr(&o, "ssh-connection"); so_cstr(&o, "password"); so_u8(&o, 0); so_cstr(&o, pw);
        crypto_wipe(pw, sizeof(pw));
        ssh_send(s, &o);
        crypto_wipe(o.b, (size_t)o.n);
        r = wait_for(SSH_MSG_USERAUTH_SUCCESS, SSH_MSG_USERAUTH_FAILURE, -1, 30000);
        if (r == SSH_MSG_USERAUTH_SUCCESS) return 1;
        if (r <= 0) return 0;
        fprintf(stderr, "Wrong.\n");
    }
    return 0;
}

static void send_window(void) {
    SshOut o;
    if (my_used < SSH_WINDOW / 2) return;
    so_start(&o, SSH_MSG_CHANNEL_WINDOW_ADJUST); so_u32(&o, (uint32_t)ch_peer); so_u32(&o, my_used);
    ssh_send(s, &o);
    my_used = 0;
}

/* --- what to do there ----------------------------------------------------------------- */
/* "pi", "admin@pi", "admin@10.0.0.2" -> to; a saved name fills in the rest */
static int where(const char *text, int port) {
    static CSshHost list[64];
    const char *at = strrchr(text, '@');
    int n = c_ssh_hosts(list, 64);
    memset(&to, 0, sizeof(to));
    to.port = 22;
    snprintf(to.host, sizeof(to.host), "%s", at ? at + 1 : text);
    for (int i = 0; i < n; i++) if (!strcmp(list[i].name, to.host)) { to = list[i]; break; }
    if (at) snprintf(to.user, sizeof(to.user), "%.*s", (int)(at - text), text);
    if (!to.user[0]) c_whoami(to.user, sizeof(to.user));                  /* the same name as here */
    if (port) to.port = port;
    return to.host[0] && to.host[0] != '-' && to.port > 0 && to.port < 65536;
}

static int show_saved(void) {
    static CSshHost list[64];
    int n = c_ssh_hosts(list, 64);
    for (int i = 0; i < n; i++) {
        printf("%s%-16s%s %s@%s", col(C_OK), list[i].name, col(C_OFF), list[i].user, list[i].host);
        if (list[i].port != 22) printf(" port %d", list[i].port);
        printf("\n");
    }
    if (!n) printf("No computers saved yet.\n");
    printf("%sssh USER@ADDRESS             sign in          ssh --save NAME USER@ADDRESS   remember it\n"
           "ssh NAME                     a saved one      ssh --forget NAME\n"
           "scp FILE NAME:               copy a file there   scp NAME:FILE   copy one here\n"
           "ssh-copy-id NAME             from then on without the password\n"
           "remote                       let others sign in to this PC%s\n", col(C_DIM), col(C_OFF));
    return 0;
}

static int save_host(int argc, char **argv, int port) {
    CSshHost h;
    char *colon;
    if (!strcmp(argv[0], "--forget")) {
        static CSshHost list[64];
        int n = c_ssh_hosts(list, 64);
        for (int i = 0; argc > 1 && i < n; i++)
            if (!strcmp(list[i].name, argv[1])) { if (c_ssh_host_delete(argv[1]) == 0) { printf("%s is no longer saved.\n", argv[1]); return 0; } }
        fail("there is no saved computer %s", argc > 1 ? argv[1] : "(which one?)");
        return 1;
    }
    if (argc < 3) { fail("e.g. ssh --save pi admin@192.168.1.20"); return 2; }
    if (!c_ssh_name_ok(argv[1])) { fail("a name has only letters, digits and - _ ."); return 2; }
    if ((colon = strrchr(argv[2], ':'))) { *colon = 0; port = atoi(colon + 1); if (!port) port = -1; }
    if (!where(argv[2], port)) { fail("not understood: %s", argv[2]); return 2; }
    h = to;
    snprintf(h.name, sizeof(h.name), "%s", argv[1]);
    if (c_ssh_host_save(0, &h) < 0) { fail("could not save it"); return 1; }
    printf("Saved. From now on: ssh %s\n", h.name);
    return 0;
}

/* text as one word for the shell there */
static void quoted(const char *t, char *out, int max) {
    int k = 0;
    out[k++] = '\'';
    for (; *t && k < max - 7; t++) {
        if (*t == '\'') k += snprintf(out + k, (size_t)(max - k), "'\\''");
        else out[k++] = *t;
    }
    out[k++] = '\'';
    out[k] = 0;
}

/* Sign in: connected, the other computer known, the person let in. 0 = yes, else the exit code */
static int sign_in(const char *keyfile) {
    unsigned ip;
    SshOut o;
    int h;
    if (!net_resolve(to.host, &ip)) return 255;
    if ((h = c_tcp_connect(ip, to.port, 10000)) < 0) {
        fail("%s port %d: %s", to.host, to.port, h == -C_ECONNREFUSED ? "refused (is remote login switched on there?)" : "no answer");
        return 255;
    }
    s = ssh_new(h, 0);
    if (!s) { c_tcp_close(h); return die("no memory"); }
    if (ssh_hello(s, 15000) < 0) return die(s->err);
    if (!check_host(to.host, to.port)) return die("not trusted");
    so_start(&o, SSH_MSG_SERVICE_REQUEST); so_cstr(&o, "ssh-userauth"); ssh_send(s, &o);
    if (wait_for(SSH_MSG_SERVICE_ACCEPT, -1, -1, 15000) != SSH_MSG_SERVICE_ACCEPT) return die(s->err[0] ? s->err : "the server does not let us sign in");
    if (!keyfile) {                                     /* the person's own key; made the first time */
        keyfile = SSH_ID;
        mkdir(SSH_DIR, 0700);
        if (!exists(SSH_ID)) {
            char me[40] = "colibri", note[80];
            c_whoami(me, sizeof(me));
            snprintf(note, sizeof(note), "%s@colibri", me);
            if (ssh_make_secret(SSH_ID, SSH_ID ".pub", note, 0)) fprintf(stderr, "Your own SSH key is made (%s).\n", SSH_ID);
        }
    }
    if (auth_key(to.user, keyfile)) return 0;
    if (s->err[0]) return die(s->err);
    if (s->msg[0] != SSH_MSG_USERAUTH_FAILURE) {        /* no key at all: ask what it offers */
        so_start(&o, SSH_MSG_USERAUTH_REQUEST); so_cstr(&o, to.user); so_cstr(&o, "ssh-connection"); so_cstr(&o, "none");
        ssh_send(s, &o);
        if (wait_for(SSH_MSG_USERAUTH_SUCCESS, SSH_MSG_USERAUTH_FAILURE, -1, 15000) == SSH_MSG_USERAUTH_SUCCESS) return 0;
    }
    if (!auth_password(to.user, to.host)) return die(s->err[0] ? s->err : "could not sign in");
    return 0;
}

static struct winsize size_now(void) {
    struct winsize w = {24, 80, 0, 0};
    ioctl(0, TIOCGWINSZ, &w);
    return w;
}

/* how far a copy is, in the same line */
static void progress(long long done, long long all, uint64_t since, int end) {
    static uint64_t last;
    uint64_t now = c_millis(), ms = now - since;
    char a[24], b[24];
    if (!isatty(2) || (!end && now - last < 250)) return;
    last = now;
    c_size_text(a, sizeof(a), (unsigned long long)done);
    c_size_text(b, sizeof(b), ms ? (unsigned long long)done * 1000 / ms : 0);
    if (all > 0) fprintf(stderr, "\r%3d %%  %s  %s/s    ", (int)(done * 100 / all), a, b);
    else fprintf(stderr, "\r%s  %s/s    ", a, b);
    if (end) fprintf(stderr, "\n");
    fflush(stderr);
}

/* A running session: where its bytes come from and go to, how far a copy is, and the state of the line */
typedef struct {
    int code, in, out, in_open, busy, tilde, closed, copying;
    long long done, all;
    uint64_t since, alive, looked;
    struct winsize size;
} Session;

/* Open the channel, ask for a terminal (term), start cmd ("" = a shell). 0 = running, else the exit code */
static int session_open(const char *cmd, int term, struct winsize size) {
    SshOut o;
    so_start(&o, SSH_MSG_CHANNEL_OPEN); so_cstr(&o, "session"); so_u32(&o, 0); so_u32(&o, SSH_WINDOW); so_u32(&o, SSH_CHUNK * 2);
    ssh_send(s, &o);
    if (wait_for(SSH_MSG_CHANNEL_OPEN_CONFIRMATION, SSH_MSG_CHANNEL_OPEN_FAILURE, -1, 15000) != SSH_MSG_CHANNEL_OPEN_CONFIRMATION)
        return die("the server opened no session");
    {
        SshIn i = si_of(s->msg + 1, s->msg_n - 1);
        si_u32(&i);
        ch_peer = (int)si_u32(&i); peer_window = si_u32(&i); peer_max = si_u32(&i);
        if (peer_max > SSH_CHUNK) peer_max = SSH_CHUNK;
    }
    if (term && tcgetattr(0, &usual) == 0) {            /* from now on every key goes there as it is */
        struct termios t = usual;
        t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
        raw = tcsetattr(0, TCSANOW, &t) == 0;
        so_start(&o, SSH_MSG_CHANNEL_REQUEST); so_u32(&o, (uint32_t)ch_peer); so_cstr(&o, "pty-req"); so_u8(&o, 1);
        so_cstr(&o, "xterm-256color"); so_u32(&o, size.ws_col); so_u32(&o, size.ws_row); so_u32(&o, 0); so_u32(&o, 0);
        so_string(&o, "", 1);                           /* no special modes */
        ssh_send(s, &o);
        if (wait_for(SSH_MSG_CHANNEL_SUCCESS, SSH_MSG_CHANNEL_FAILURE, -1, 15000) != SSH_MSG_CHANNEL_SUCCESS) raw_off();
    }
    so_start(&o, SSH_MSG_CHANNEL_REQUEST); so_u32(&o, (uint32_t)ch_peer);
    so_cstr(&o, cmd[0] ? "exec" : "shell"); so_u8(&o, 1);
    if (cmd[0]) so_cstr(&o, cmd);
    ssh_send(s, &o);
    if (wait_for(SSH_MSG_CHANNEL_SUCCESS, SSH_MSG_CHANNEL_FAILURE, -1, 15000) != SSH_MSG_CHANNEL_SUCCESS) return die("the server refused to start it");
    return 0;
}

/* The message that came: bytes to write here, more room, the exit code, the end.
   0 = go on, -1 = it did not read right (skip the rest of this round), else the exit code */
static int session_message(Session *ss) {
    SshIn i = si_of(s->msg + 1, s->msg_n - 1);
    SshOut o;
    int t = s->msg[0];
    if (t == SSH_MSG_CHANNEL_DATA || t == SSH_MSG_CHANNEL_EXTENDED_DATA) {
        int n, ext;
        const uint8_t *p;
        si_u32(&i);
        ext = t == SSH_MSG_CHANNEL_EXTENDED_DATA ? (int)si_u32(&i) : 0;
        p = si_string(&i, &n);
        if (i.bad) return -1;
        for (int k = 0; k < n; ) {
            int w = (int)write(ext ? 2 : ss->out, p + k, (size_t)(n - k));
            if (w <= 0) return die("could not write here (is the disk full?)");
            k += w;
        }
        if (ss->copying && !ext && ss->out != 1) { ss->done += n; progress(ss->done, ss->all, ss->since, 0); }
        my_used += (uint32_t)n;
        send_window();
    } else if (t == SSH_MSG_CHANNEL_WINDOW_ADJUST) { si_u32(&i); peer_window += si_u32(&i); }
    else if (t == SSH_MSG_CHANNEL_REQUEST) {
        char type[40];
        int want;
        si_u32(&i); si_text(&i, type, sizeof(type)); want = si_u8(&i);
        if (!strcmp(type, "exit-status")) ss->code = (int)si_u32(&i);
        if (want) { so_start(&o, SSH_MSG_CHANNEL_FAILURE); so_u32(&o, (uint32_t)ch_peer); ssh_send(s, &o); }
    } else if (t == SSH_MSG_CHANNEL_CLOSE) {
        so_start(&o, SSH_MSG_CHANNEL_CLOSE); so_u32(&o, (uint32_t)ch_peer); ssh_send(s, &o);
        ss->closed = 1;
    } else if (t == SSH_MSG_GLOBAL_REQUEST) ssh_refuse_global(s);
    return 0;
}

/* Send what can be read from in (as much as the other side has room for). 0 = go on, else the exit code */
static int session_send(Session *ss) {
    SshOut o;
    uint8_t buf[SSH_CHUNK];
    int room = (int)(peer_window < peer_max ? peer_window : peer_max), n = (int)read(ss->in, buf, (size_t)room);
    if (raw) for (int k = 0; k < n; k++) {      /* Enter ~ . : away, also when nothing answers any more */
        if (ss->tilde == 2 && buf[k] == '.') { raw_off(); fprintf(stderr, "\nLeft.\n"); ssh_disconnect(s, 11, "bye"); c_tcp_close(s->h); return 255; }
        ss->tilde = buf[k] == '\r' ? 1 : ss->tilde == 1 && buf[k] == '~' ? 2 : 0;
    }
    if (n > 0) {
        ss->busy = 1;
        so_start(&o, SSH_MSG_CHANNEL_DATA); so_u32(&o, (uint32_t)ch_peer); so_string(&o, buf, n);
        ssh_send(s, &o);
        peer_window -= (uint32_t)n;
        if (ss->copying) { ss->done += n; progress(ss->done, ss->all, ss->since, 0); }
    } else if (n == 0 || (ss->copying && n < 0)) {
        ss->in_open = 0;
        so_start(&o, SSH_MSG_CHANNEL_EOF); so_u32(&o, (uint32_t)ch_peer); ssh_send(s, &o);
    }
    return 0;
}

/* Now and then: tell a new window size, keep the line alive. 0 = go on, else the exit code */
static int session_tick(Session *ss) {
    SshOut o;
    struct winsize w;
    if (c_millis() - ss->looked <= 200) return 0;     /* the window has another size? */
    w = size_now();
    ss->looked = c_millis();
    if (raw && (w.ws_col != ss->size.ws_col || w.ws_row != ss->size.ws_row)) {
        ss->size = w;
        so_start(&o, SSH_MSG_CHANNEL_REQUEST); so_u32(&o, (uint32_t)ch_peer); so_cstr(&o, "window-change"); so_u8(&o, 0);
        so_u32(&o, w.ws_col); so_u32(&o, w.ws_row); so_u32(&o, 0); so_u32(&o, 0);
        ssh_send(s, &o);
    }
    if (ss->looked - ss->alive > 30000) {               /* routers forget a line nobody uses */
        ss->alive = ss->looked;
        so_start(&o, SSH_MSG_IGNORE); so_cstr(&o, "");
        if (ssh_send(s, &o) < 0) return die("the connection is gone");
    }
    return 0;
}

/* Start cmd there ("" = a shell; term: with a terminal) and carry its bytes: from in, to out.
   all: the size of the file that is sent or fetched (copying), else -1. -> its exit code */
static int session(const char *cmd, int term, int in, int out, int copying, long long all) {
    Session ss;
    int back;
    memset(&ss, 0, sizeof(ss));
    ss.code = 255; ss.in = in; ss.out = out; ss.in_open = in >= 0; ss.busy = 1; ss.tilde = term ? 1 : 0;
    ss.copying = copying; ss.all = all;
    ss.since = ss.alive = ss.looked = c_millis();
    ss.size = size_now();
    if ((back = session_open(cmd, term, ss.size))) return back;
    if (in == 0) fcntl(0, F_SETFL, O_NONBLOCK);
    while (!ss.closed) {
        int r = ssh_read(s, ss.busy ? 0 : 10);
        ss.busy = 0;
        if (r < 0) return die(s->err[0] ? s->err : "the connection is gone");
        if (r > 0) {
            ss.busy = 1;
            back = session_message(&ss);
            if (back < 0) continue;
            if (back) return back;
        }
        if (ss.in_open && peer_window > 0 && !ss.closed && (back = session_send(&ss))) return back;
        if ((back = session_tick(&ss))) return back;
    }
    raw_off();
    if (copying) progress(ss.done, all, ss.since, 1);
    ssh_disconnect(s, 11, "bye");
    c_tcp_close(s->h);
    if (copying && all >= 0 && ss.done != all && !ss.code) { fail("only %lld of %lld bytes", ss.done, all); return 1; }
    return ss.code;
}

/* --- scp --------------------------------------------------------------------------------- */
static const char *last_name(const char *p) { const char *e = strrchr(p, '/'); return e ? e + 1 : p; }

/* The secret key is for signing in only. This program may read it (kernel/process.c), so it must
   not carry it anywhere for someone, nor write over it. */
static int is_key(const char *path) {
    const char *name = last_name(path), *mine = last_name(SSH_ID);
    size_t l = strlen(mine), d = strlen("/.ssh/");
    if (strncasecmp(name, mine, l) || !strcmp(name + l, ".pub")) return 0;
    return (size_t)(name - path) >= d && !strncasecmp(name - d, "/.ssh/", d);
}

static int copy_file(const char *from, const char *dest, int port, const char *keyfile) {
    char there[600], cmd[1400], q[1000], path[512], part[520];
    const char *cf = strchr(from, ':'), *cd = strchr(dest, ':'), *remote = cf ? from : dest, *c = cf ? cf : cd;
    struct stat st;
    int r, fd;
    if (!cf == !cd) { fail("one side is here, the other there: scp FILE HOST:  or  scp HOST:FILE"); return 2; }
    snprintf(there, sizeof(there), "%.*s", (int)(c - remote), remote);
    c++;
    if (!strncmp(c, "~/", 2)) c += 2;                   /* (it starts in the home folder anyway) */
    if (!where(there, port)) { fail("not understood: %s", remote); return 2; }
    if (cd) {                                           /* there */
        full_path(from, path, sizeof(path));
        if (is_key(path)) { fail("%s is your secret key: it never leaves this PC", from); return 1; }
        if (!exists(path)) { fail_missing(from); return 1; }
        if (is_dir(path)) { fail("%s is a folder -- scp copies single files", from); return 1; }
        if ((fd = open(path, O_RDONLY)) < 0 || stat(path, &st) < 0) { fail("%s: cannot read it", from); return 1; }
        if ((r = sign_in(keyfile))) return r;
        snprintf(there, sizeof(there), "%s%s", *c ? c : "./", !*c || c[strlen(c) - 1] == '/' ? last_name(path) : "");
        quoted(there, q, sizeof(q));
        if (strstr(s->v_peer, "Colibri")) snprintf(cmd, sizeof(cmd), "cat > %s", q);     /* (a small shell) */
        else {
            char name[300];
            quoted(last_name(path), name, sizeof(name));
            snprintf(cmd, sizeof(cmd), "p=%s; [ -d \"$p\" ] && p=\"$p/\"%s; cat > \"$p\"", q, name);
        }
        r = session(cmd, 0, fd, 1, 1, (long long)st.st_size);
        close(fd);
        if (!r) printf("%s is on %s now.\n", last_name(path), to.host);
        return r;
    }
    if (!*c || c[strlen(c) - 1] == '/') { fail("which file? scp HOST:FILE"); return 2; }       /* here */
    full_path(*dest ? dest : ".", path, sizeof(path));
    if (is_dir(path)) { size_t l = strlen(path); snprintf(path + l, sizeof(path) - l, "%s%s", l > 1 ? "/" : "", last_name(c)); }
    if (is_key(path)) { fail("%s is your secret key -- ssh-keygen -f makes a new one", path); return 1; }
    snprintf(part, sizeof(part), "%s.part", path);
    if ((r = sign_in(keyfile))) return r;
    if ((fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) return die("cannot write there");
    quoted(c, q, sizeof(q));
    snprintf(cmd, sizeof(cmd), "cat %s", q);
    r = session(cmd, 0, -1, fd, 1, -1);
    close(fd);
    if (!r) { unlink(path); if (rename(part, path) < 0) { fail("cannot write %s", path); r = 1; } }
    if (r) unlink(part);                                /* (never half a file under the right name) */
    else printf("%s is here now.\n", path);
    return r;
}

/* --- scp's other side: another computer copies with the old scp way -------------------------------------
   Its scp signs in here and runs "scp -t PLACE" (files come: the sink) or "scp -f FILE..." (files go: the
   source). The talk over input/output: "C0644 SIZE NAME\n", the bytes, a 0; "D0755 0 NAME\n" ... "E\n" for a
   folder (with -r); "T..." times (taken, not used). Each step is answered: 0 = fine, 1/2 + text = not. */
static int ack(void) { char z = 0; return write(1, &z, 1) == 1 ? 0 : -1; }
static void nak(const char *fmt, const char *what) {
    char t[400];
    int n = snprintf(t, sizeof(t), "\001scp: ");
    n += snprintf(t + n, sizeof(t) - n, fmt, what);
    if (n > (int)sizeof(t) - 2) n = (int)sizeof(t) - 2;
    t[n++] = '\n';
    write(1, t, (size_t)n);
}
static int read_line(char *t, int max) {               /* up to \n; 0 = the end */
    int n = 0;
    while (n < max - 1) {
        char ch;
        if (read(0, &ch, 1) != 1) return 0;
        if (ch == '\n') break;
        t[n++] = ch;
    }
    t[n] = 0;
    return 1;
}
static int got_ack(void) {                             /* the other side's answer: 0 = fine */
    char ch, t[300];
    if (read(0, &ch, 1) != 1) return -1;
    if (!ch) return 0;
    read_line(t, sizeof(t));
    fprintf(stderr, "scp: %s\n", t);
    return -1;
}
static int safe_name(const char *n) { return n[0] && strcmp(n, ".") && strcmp(n, "..") && !strchr(n, '/'); }

static int sink(const char *place) {
    char dirs[16][512], line[700];
    int depth = 0, bad = 0;
    full_path(place, dirs[0], sizeof(dirs[0]));
    if (ack() < 0) return 1;
    while (read_line(line, sizeof(line))) {
        char path[600], *name;
        long long size;
        unsigned mode;
        if (line[0] == 'T') { ack(); continue; }        /* times: Colibri sets its own */
        if (line[0] == 'E') { if (depth) depth--; ack(); continue; }
        {                                               /* "C0644 SIZE NAME": the mode in octal, the size, the name */
            char *e;
            mode = (unsigned)strtoul(line + 1, &e, 8);
            size = *e == ' ' ? strtoll(e + 1, &name, 10) : -1;
            if ((line[0] != 'C' && line[0] != 'D') || size < 0 || *name != ' ') { nak("not understood: %s", line); return 1; }
            (void)mode;
        }
        name++;
        if (!safe_name(name)) { nak("bad name %s", name); return 1; }
        if (is_dir(dirs[depth]) || depth) snprintf(path, sizeof(path), "%s/%s", strcmp(dirs[depth], "/") ? dirs[depth] : "", name);
        else snprintf(path, sizeof(path), "%s", dirs[depth]);       /* "scp file pc:/documents/new-name" */
        if (line[0] == 'D') {
            if (depth == 15) { nak("%s", "folders too deep"); return 1; }
            if (!is_dir(path) && mkdir(path, 0755) < 0) { nak("cannot make the folder %s", path); return 1; }
            snprintf(dirs[++depth], sizeof(dirs[0]), "%s", path);
            ack();
            continue;
        }
        {
            static char buf[65536];
            char part[620];
            int fd;
            snprintf(part, sizeof(part), "%s.part", path);
            if ((fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) { nak("cannot write %s", path); bad = 1; }
            else ack();
            for (long long left = size; left > 0;) {    /* the bytes come anyway: read them all */
                int n = (int)read(0, buf, (size_t)(left < (long long)sizeof(buf) ? left : (long long)sizeof(buf)));
                if (n <= 0) { if (fd >= 0) { close(fd); unlink(part); } return 1; }
                if (fd >= 0 && write(fd, buf, (size_t)n) != n) { close(fd); unlink(part); fd = -1; bad = 2; }
                left -= n;
            }
            got_ack();                                  /* the 0 after the bytes */
            if (fd >= 0) {
                close(fd);
                unlink(path);
                if (rename(part, path) < 0) { unlink(part); nak("cannot write %s", path); bad = 1; continue; }
                ack();
            } else if (bad == 2) { nak("%s: the disk is full?", path); bad = 1; }
        }
    }
    return bad;
}

static int send_one(const char *path, int recurse) {
    struct stat st;
    char head[400];
    const char *name = last_name(path);
    if (is_key(path)) { nak("%s is a secret key: it never leaves this PC", path); return 1; }
    if (stat(path, &st) < 0) { nak("%s: no such file", path); return 1; }
    if (S_ISDIR(st.st_mode)) {
        DIR *d;
        struct dirent *e;
        int bad = 0;
        if (!recurse) { nak("%s is a folder (scp -r)", path); return 1; }
        snprintf(head, sizeof(head), "D0755 0 %s\n", *name ? name : "root");
        if (write(1, head, strlen(head)) < 0 || got_ack() < 0) return 1;
        if ((d = opendir(path))) {
            while ((e = readdir(d))) {
                char sub[700];
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                snprintf(sub, sizeof(sub), "%s/%s", strcmp(path, "/") ? path : "", e->d_name);
                bad |= send_one(sub, 1);
            }
            closedir(d);
        }
        if (write(1, "E\n", 2) < 0 || got_ack() < 0) return 1;
        return bad;
    }
    {
        static char buf[65536];
        int fd = open(path, O_RDONLY);
        long long left = st.st_size;
        if (fd < 0) { nak("%s: cannot read it", path); return 1; }
        snprintf(head, sizeof(head), "C0644 %lld %s\n", (long long)st.st_size, name);
        if (write(1, head, strlen(head)) < 0 || got_ack() < 0) { close(fd); return 1; }
        while (left > 0) {
            int n = (int)read(fd, buf, sizeof(buf));
            if (n <= 0) { memset(buf, 0, sizeof(buf)); n = (int)(left < (long long)sizeof(buf) ? left : (long long)sizeof(buf)); }   /* (shrank meanwhile: the size was promised) */
            if (n > left) n = (int)left;
            for (int at = 0; at < n;) { int w = (int)write(1, buf + at, (size_t)(n - at)); if (w <= 0) { close(fd); return 1; } at += w; }
            left -= n;
        }
        close(fd);
        ack();
        return got_ack() < 0;
    }
}

static int source(int argc, char **argv, int first, int recurse) {
    int bad = 0;
    if (got_ack() < 0) return 1;                        /* the other side is ready */
    for (int i = first; i < argc; i++) {
        char path[512];
        full_path(argv[i], path, sizeof(path));
        bad |= send_one(path, recurse);
    }
    return bad;
}

/* --- ssh-copy-id ---------------------------------------------------------------------------- */
static int copy_id(const char *host, int port) {
    char key[300] = "", q[320], cmd[1000];
    FILE *f;
    int r;
    if (!where(host, port)) { fail("not understood: %s", host); return 2; }
    if ((r = sign_in(0))) return r;
    if (strstr(s->v_peer, "Colibri")) {                 /* signing in with the code did it already */
        printf("%s knows your key.\n", to.host);
        ssh_disconnect(s, 11, "bye");
        c_tcp_close(s->h);
        return 0;
    }
    if ((f = fopen(SSH_ID ".pub", "r"))) { if (fgets(key, sizeof(key), f)) key[strcspn(key, "\r\n")] = 0; fclose(f); }
    if (strncmp(key, C_SSH_KEY_TYPE, C_SSH_TYPE_LEN)) return die("your public key is missing: ssh-keygen -f makes a new one");
    quoted(key, q, sizeof(q));
    snprintf(cmd, sizeof(cmd), "umask 077; mkdir -p ~/.ssh && { grep -qxF %s ~/.ssh/authorized_keys 2>/dev/null || echo %s >> ~/.ssh/authorized_keys; }", q, q);
    if (!(r = session(cmd, 0, -1, 1, 0, -1))) printf("Done. %s lets you in without the password now.\n", to.host);
    else fail("the key could not be added there");
    return r;
}

int main(int argc, char **argv) {
    const char *keyfile = 0;
    char cmd[2048] = "";
    int port = 0, term = 0, r, i = 1, is_scp, is_copy;
    cmd_start(argc, argv);
    is_scp = !strcmp(prog, "scp");
    is_copy = !strcmp(prog, "ssh-copy-id");
    if (is_scp) {                                       /* the other side of another computer's scp? (-t / -f, with -r -p -d -v) */
        int to = 0, from = 0, recurse = 0, k = 1;
        for (; k < argc && argv[k][0] == '-' && argv[k][1]; k++)
            for (const char *f = argv[k] + 1; *f; f++) { to |= *f == 't'; from |= *f == 'f'; recurse |= *f == 'r'; }
        if (to && k < argc) return sink(argv[k]);
        if (from) return source(argc, argv, k, recurse);
    }
    for (; i < argc && argv[i][0] == '-'; i++) {
        if ((!strcmp(argv[i], "-p") || !strcmp(argv[i], "-P")) && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-i") && i + 1 < argc) keyfile = argv[++i];
        else if (!strcmp(argv[i], "-t")) term = 1;
        else if (!strcmp(argv[i], "--save") || !strcmp(argv[i], "--forget")) return save_host(argc - i, argv + i, port);
        else { fail("not understood: %s", argv[i]); return 2; }
    }
    if (is_scp) {
        if (argc - i < 1 || argc - i > 2) { fail("scp FILE HOST:  or  scp HOST:FILE"); return 2; }
        return copy_file(argv[i], argc - i > 1 ? argv[i + 1] : "", port, keyfile);
    }
    if (i >= argc) { if (is_copy) { fail("whom? e.g. ssh-copy-id admin@192.168.1.20"); return 2; } return show_saved(); }
    if (is_copy) return copy_id(argv[i], port);
    if (!where(argv[i], port)) { fail("not understood: %s", argv[i]); return 2; }
    for (i++; i < argc; i++) {
        size_t l = strlen(cmd);
        if (l + strlen(argv[i]) + 2 > sizeof(cmd)) { fail("the command is too long"); return 2; }
        snprintf(cmd + l, sizeof(cmd) - l, "%s%s", l ? " " : "", argv[i]);
    }
    if ((r = sign_in(keyfile))) return r;
    return session(cmd, (term || !cmd[0]) && isatty(0) && isatty(1), 0, 1, 0, -1);
}
