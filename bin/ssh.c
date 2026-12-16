/* ssh [-p PORT] [-i KEYFILE] USER@HOST [COMMAND ...] -- sign in to another computer.

     ssh admin@192.168.1.20            a shell there (type exit to come back)
     ssh admin@server uptime           run one command there and show what it says
   Keys: /documents/.ssh/id_ed25519 (make one with ssh-keygen) is tried first, then the password.
   The first time, the other computer's key is shown: compare it, then it is remembered in
   /documents/.ssh/known_hosts. If it ever changes, ssh refuses (someone may be in between).
   Speaks only modern SSH (curve25519, ed25519, chacha20-poly1305 -- OpenSSH from 2014 on). */
#include "sshproto.h"
#include <sys/wait.h>

#define KNOWN "/documents/.ssh/known_hosts"

static Ssh *s;
static int ch_peer = -1;
static uint32_t peer_window, peer_max = SSH_CHUNK, my_used;

/* a name or an address -> address; 0 = could not (message printed) */
static int net_resolve(const char *host, unsigned *ip) {
    CNetInfo ni;
    int r;
    if (c_net_info(&ni) == 0 && ni.state != 3) {
        fail("%s: no network (%s)", host, ni.state == 0 ? "no network card" : ni.state == 1 ? "not connected" : "still getting an address");
        return 0;
    }
    if ((r = c_dns_lookup(host, ip, 5000)) == 0) return 1;
    fail("%s: %s", host, r == -C_ENOENT ? "no such name" : "no answer from the name server");
    return 0;
}

static int die(const char *reason) { fail("%s", reason); if (s) { ssh_disconnect(s, 11, "bye"); c_tcp_close(s->h); } return 255; }

/* wait for a message of one of these types (others the connection itself answers) */
static int wait_for(int a, int b, int c, int timeout_ms) {
    for (;;) {
        int r = ssh_read(s, timeout_ms), t;
        if (r <= 0) return r < 0 ? -1 : 0;
        t = s->msg[0];
        if (t == a || t == b || t == c) return t;
        if (t == SSH_MSG_GLOBAL_REQUEST) {
            SshIn i = si_of(s->msg + 1, s->msg_n - 1);
            int l;
            si_string(&i, &l);
            if (si_u8(&i)) { uint8_t m = SSH_MSG_REQUEST_FAILURE; ssh_send_raw(s, &m, 1); }
        }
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
    if (port == 22) snprintf(name, sizeof(name), "%s", host); else snprintf(name, sizeof(name), "[%s]:%d", host, port);
    if ((f = fopen(KNOWN, "r"))) {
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
                        "Its key now: %s\nNot connecting. If the change is right, remove its line in %s.\n",
                col(C_WARN), name, col(C_OFF), fp, KNOWN);
        return 0;
    }
    fprintf(stderr, "%s is new to this PC. Its key: %s\n"
                    "Compare that with the key the computer itself shows (there: ssh-keygen -l on its host key).\n", name, fp);
    if (!ask_yes("Trust it and remember it?")) return 0;
    mkdir("/documents/.ssh", 0700);
    ssh_pub_line(s->host_pub, 0, want, sizeof(want));
    if ((f = fopen(KNOWN, "a"))) { fprintf(f, "%s %s\n", name, want); fclose(f); }
    return 1;
}

static int auth_key(const char *user, const char *keyfile) {
    uint8_t secret[64], pub[32], blob[64], sig[64], sigblob[100];
    SshOut *o;
    int bn, r, sn;
    if (!ssh_load_secret(keyfile, secret, pub)) return 0;
    bn = ssh_key_blob(pub, blob);
    o = malloc(sizeof(SshOut));
    ssh_auth_data(s, user, blob, bn, o);
    crypto_ed25519_sign(sig, secret, o->b, (size_t)o->n);
    crypto_wipe(secret, sizeof(secret));
    {   SshOut g; g.n = 0; g.full = 0; so_cstr(&g, "ssh-ed25519"); so_string(&g, sig, 64); memcpy(sigblob, g.b, (size_t)g.n); sn = g.n; }
    so_start(o, SSH_MSG_USERAUTH_REQUEST);
    so_cstr(o, user); so_cstr(o, "ssh-connection"); so_cstr(o, "publickey");
    so_u8(o, 1); so_cstr(o, "ssh-ed25519"); so_string(o, blob, bn); so_string(o, sigblob, sn);
    ssh_send(s, o);
    free(o);
    r = wait_for(SSH_MSG_USERAUTH_SUCCESS, SSH_MSG_USERAUTH_FAILURE, -1, 15000);
    return r == SSH_MSG_USERAUTH_SUCCESS;
}

static int auth_password(const char *user, const char *host) {
    for (int t = 0; t < 3; t++) {
        char pw[130], prompt[200];
        SshOut o;
        int r;
        snprintf(prompt, sizeof(prompt), "%s@%s's password: ", user, host);
        if (read_secret(prompt, pw, sizeof(pw))) return 0;
        so_start(&o, SSH_MSG_USERAUTH_REQUEST);
        so_cstr(&o, user); so_cstr(&o, "ssh-connection"); so_cstr(&o, "password"); so_u8(&o, 0); so_cstr(&o, pw);
        memset(pw, 0, sizeof(pw));
        ssh_send(s, &o);
        crypto_wipe(o.b, (size_t)o.n);
        r = wait_for(SSH_MSG_USERAUTH_SUCCESS, SSH_MSG_USERAUTH_FAILURE, -1, 30000);
        if (r == SSH_MSG_USERAUTH_SUCCESS) return 1;
        if (r < 0) return 0;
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

int main(int argc, char **argv) {
    const char *keyfile = "/documents/.ssh/id_ed25519", *target = 0;
    char user[64], host[200], cmd[1024] = "";
    int port = 22, h, code = 0, stdin_open = 1;
    unsigned ip;
    SshOut o;
    char *at;
    cmd_start(argc, argv);
    int i = 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-i") && i + 1 < argc) keyfile = argv[++i];
        else if (argv[i][0] == '-') { fail("not understood: %s", argv[i]); return 2; }
        else { target = argv[i++]; break; }
    }
    for (; i < argc; i++) { if (cmd[0]) strncat(cmd, " ", sizeof(cmd) - strlen(cmd) - 1); strncat(cmd, argv[i], sizeof(cmd) - strlen(cmd) - 1); }
    if (!target || !(at = strchr(target, '@'))) { fail("whom? e.g. ssh admin@192.168.1.20"); return 2; }
    snprintf(user, sizeof(user), "%.*s", (int)(at - target), target);
    snprintf(host, sizeof(host), "%s", at + 1);
    if (!net_resolve(host, &ip)) return 255;
    if ((h = c_tcp_connect(ip, port, 10000)) < 0) { fail("%s port %d: %s", host, port, h == -C_ECONNREFUSED ? "refused (is remote login switched on there?)" : "no answer"); return 255; }
    s = ssh_new(h, 0);
    if (!s) return die("no memory");
    if (ssh_hello(s, 15000) < 0) return die(s->err);
    if (!check_host(host, port)) return die("not trusted");
    so_start(&o, SSH_MSG_SERVICE_REQUEST); so_cstr(&o, "ssh-userauth"); ssh_send(s, &o);
    if (wait_for(SSH_MSG_SERVICE_ACCEPT, -1, -1, 15000) != SSH_MSG_SERVICE_ACCEPT) return die(s->err[0] ? s->err : "the server does not let us sign in");
    if (!auth_key(user, keyfile) && !auth_password(user, host)) return die(s->err[0] ? s->err : "could not sign in");
    so_start(&o, SSH_MSG_CHANNEL_OPEN); so_cstr(&o, "session"); so_u32(&o, 0); so_u32(&o, SSH_WINDOW); so_u32(&o, SSH_CHUNK * 2);
    ssh_send(s, &o);
    if (wait_for(SSH_MSG_CHANNEL_OPEN_CONFIRMATION, SSH_MSG_CHANNEL_OPEN_FAILURE, -1, 15000) != SSH_MSG_CHANNEL_OPEN_CONFIRMATION)
        return die("the server opened no session");
    {
        SshIn in = si_of(s->msg + 1, s->msg_n - 1);
        si_u32(&in);
        ch_peer = (int)si_u32(&in); peer_window = si_u32(&in); peer_max = si_u32(&in);
        if (peer_max > SSH_CHUNK) peer_max = SSH_CHUNK;
    }
    so_start(&o, SSH_MSG_CHANNEL_REQUEST); so_u32(&o, (uint32_t)ch_peer);
    if (cmd[0]) { so_cstr(&o, "exec"); so_u8(&o, 1); so_cstr(&o, cmd); }
    else { so_cstr(&o, "shell"); so_u8(&o, 1); }        /* no terminal asked for: this console edits the lines */
    ssh_send(s, &o);
    if (wait_for(SSH_MSG_CHANNEL_SUCCESS, SSH_MSG_CHANNEL_FAILURE, -1, 15000) != SSH_MSG_CHANNEL_SUCCESS) return die("the server refused to start it");
    fcntl(0, F_SETFL, O_NONBLOCK);
    for (;;) {
        int r = ssh_read(s, 20), t;
        if (r < 0) { fail("%s", s->err); return 255; }
        if (r > 0) {
            SshIn in = si_of(s->msg + 1, s->msg_n - 1);
            t = s->msg[0];
            if (t == SSH_MSG_CHANNEL_DATA || t == SSH_MSG_CHANNEL_EXTENDED_DATA) {
                int n, ext;
                const uint8_t *p;
                si_u32(&in);
                ext = t == SSH_MSG_CHANNEL_EXTENDED_DATA ? (int)si_u32(&in) : 0;
                p = si_string(&in, &n);
                if (in.bad) continue;
                fwrite(p, 1, (size_t)n, ext ? stderr : stdout);
                fflush(ext ? stderr : stdout);
                my_used += (uint32_t)n;
                send_window();
            } else if (t == SSH_MSG_CHANNEL_WINDOW_ADJUST) { si_u32(&in); peer_window += si_u32(&in); }
            else if (t == SSH_MSG_CHANNEL_REQUEST) {
                char type[40];
                int want;
                si_u32(&in); si_text(&in, type, sizeof(type)); want = si_u8(&in);
                if (!strcmp(type, "exit-status")) code = (int)si_u32(&in);
                if (want) { so_start(&o, SSH_MSG_CHANNEL_FAILURE); so_u32(&o, (uint32_t)ch_peer); ssh_send(s, &o); }
            } else if (t == SSH_MSG_CHANNEL_CLOSE) {
                so_start(&o, SSH_MSG_CHANNEL_CLOSE); so_u32(&o, (uint32_t)ch_peer); ssh_send(s, &o);
                ssh_disconnect(s, 11, "bye");
                c_tcp_close(s->h);
                return code;
            } else if (t == SSH_MSG_GLOBAL_REQUEST) {
                int l;
                si_string(&in, &l);
                if (si_u8(&in)) { uint8_t m = SSH_MSG_REQUEST_FAILURE; ssh_send_raw(s, &m, 1); }
            }
            continue;
        }
        if (stdin_open && peer_window > 0) {
            uint8_t buf[SSH_CHUNK];
            int room = (int)(peer_window < peer_max ? peer_window : peer_max), n = (int)read(0, buf, (size_t)room);
            if (n > 0) {
                so_start(&o, SSH_MSG_CHANNEL_DATA); so_u32(&o, (uint32_t)ch_peer); so_string(&o, buf, n);
                ssh_send(s, &o);
                peer_window -= (uint32_t)n;
            } else if (n == 0) {
                stdin_open = 0;
                so_start(&o, SSH_MSG_CHANNEL_EOF); so_u32(&o, (uint32_t)ch_peer); ssh_send(s, &o);
            }
        }
    }
}
