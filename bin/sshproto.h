/* SSH version 2 -- what the SSH service (sshd) and the ssh command share (from Colibri Lite).

   One way of doing each thing, the strong one, nothing to choose wrongly:
     key exchange   curve25519-sha256 (X25519 + SHA-256), with OpenSSH's "strict" mode
                    (kex-strict-*-v00@openssh.com: no "Terrapin" message tricks)
     host key       ssh-ed25519
     encryption     chacha20-poly1305@openssh.com (encrypted and checked in one)
     compression    none
   Every modern OpenSSH (from 6.5, 2014) speaks this. Old devices that only know
   RSA/AES-CBC do not connect -- on purpose.

   The cryptography: Monocypher (X25519, Ed25519, ChaCha20, Poly1305) and BearSSL (SHA-256).

   How it is used:
     Ssh *s = ssh_new(handle_from_tcp, is_server);
     ssh_hello(s, ms) / _start + _step    versions + key exchange (the server goes in steps)
     ssh_read(s, ms) -> 1: a message in s->msg / s->msg_n (s->msg[0] = its type)
     ssh_send(s, &out)                    an SshOut made with so_start/so_u32/so_cstr ...
   Key exchanges the other side starts later (OpenSSH renews keys after much data) are
   answered inside ssh_read. */
#pragma once
#include "common.h"
#include "b64.h"
#include <time.h>
#include <monocypher.h>
#include <monocypher-ed25519.h>
#include <bearssl_hash.h>

enum {
    SSH_MSG_DISCONNECT = 1, SSH_MSG_IGNORE = 2, SSH_MSG_UNIMPLEMENTED = 3, SSH_MSG_DEBUG = 4,
    SSH_MSG_SERVICE_REQUEST = 5, SSH_MSG_SERVICE_ACCEPT = 6, SSH_MSG_EXT_INFO = 7,
    SSH_MSG_KEXINIT = 20, SSH_MSG_NEWKEYS = 21, SSH_MSG_KEX_ECDH_INIT = 30, SSH_MSG_KEX_ECDH_REPLY = 31,
    SSH_MSG_USERAUTH_REQUEST = 50, SSH_MSG_USERAUTH_FAILURE = 51, SSH_MSG_USERAUTH_SUCCESS = 52,
    SSH_MSG_USERAUTH_BANNER = 53, SSH_MSG_USERAUTH_PK_OK = 60,
    SSH_MSG_USERAUTH_INFO_REQUEST = 60, SSH_MSG_USERAUTH_INFO_RESPONSE = 61,       /* (60 again: it depends on the method) */
    SSH_MSG_GLOBAL_REQUEST = 80, SSH_MSG_REQUEST_SUCCESS = 81, SSH_MSG_REQUEST_FAILURE = 82,
    SSH_MSG_CHANNEL_OPEN = 90, SSH_MSG_CHANNEL_OPEN_CONFIRMATION = 91, SSH_MSG_CHANNEL_OPEN_FAILURE = 92,
    SSH_MSG_CHANNEL_WINDOW_ADJUST = 93, SSH_MSG_CHANNEL_DATA = 94, SSH_MSG_CHANNEL_EXTENDED_DATA = 95,
    SSH_MSG_CHANNEL_EOF = 96, SSH_MSG_CHANNEL_CLOSE = 97, SSH_MSG_CHANNEL_REQUEST = 98,
    SSH_MSG_CHANNEL_SUCCESS = 99, SSH_MSG_CHANNEL_FAILURE = 100,
};

#define SSH_VERSION   "SSH-2.0-Colibri_1.0"
#define SSH_MAX       35000               /* the largest message either side may send */
#define SSH_CHUNK     16384               /* data per message we send */
#define SSH_WINDOW    (1u << 20)          /* how much the other side may send before we say "more" */
/* the person's own folder for it */
#define SSH_DIR       "/documents/.ssh"
#define SSH_ID        C_SSH_USER_KEY                 /* their key (secret), and .pub (in SSH_DIR) */
#define SSH_KNOWN     SSH_DIR "/known_hosts"         /* keys of computers they signed in to */
#define SSH_OUT_MAX   (256 * 1024)                   /* server: what may wait to be sent */

static void ssh_put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t ssh_get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* --- writing a message ------------------------------------------------------------- */
typedef struct { uint8_t b[SSH_MAX]; int n, full; } SshOut;
static void so_start(SshOut *o, int type) { o->n = 0; o->full = 0; o->b[o->n++] = (uint8_t)type; }
static void so_bytes(SshOut *o, const void *p, int n) {
    if (n <= 0) return;
    if (o->n + n > SSH_MAX) { o->full = 1; return; }
    memcpy(o->b + o->n, p, (size_t)n);
    o->n += n;
}
static void so_u8(SshOut *o, int v) { uint8_t b = (uint8_t)v; so_bytes(o, &b, 1); }
static void so_u32(SshOut *o, uint32_t v) { uint8_t b[4]; ssh_put32(b, v); so_bytes(o, b, 4); }
static void so_string(SshOut *o, const void *p, int n) { so_u32(o, (uint32_t)n); so_bytes(o, p, n); }
static void so_cstr(SshOut *o, const char *s) { so_string(o, s, (int)strlen(s)); }
/* a 32-byte number (big-endian) as an SSH "mpint": how many bytes (at most 37) */
static int ssh_mpint32(const uint8_t k[32], uint8_t out[40]) {
    int i = 0, n = 4;
    while (i < 32 && !k[i]) i++;
    if (i < 32 && (k[i] & 0x80)) out[n++] = 0;
    memcpy(out + n, k + i, (size_t)(32 - i));
    n += 32 - i;
    ssh_put32(out, (uint32_t)(n - 4));
    return n;
}

/* --- reading a message: any slip marks it bad, nothing reads past the end ------------ */
typedef struct { const uint8_t *p; int n, at, bad; } SshIn;
static SshIn si_of(const uint8_t *p, int n) { SshIn i = {p, n, 0, 0}; return i; }
static int si_u8(SshIn *i) { if (i->at + 1 > i->n) { i->bad = 1; return 0; } return i->p[i->at++]; }
static uint32_t si_u32(SshIn *i) {
    uint32_t v;
    if (i->at + 4 > i->n) { i->bad = 1; return 0; }
    v = ssh_get32(i->p + i->at);
    i->at += 4;
    return v;
}
static const uint8_t *si_string(SshIn *i, int *len) {
    uint32_t l = si_u32(i);
    const uint8_t *s;
    if (i->bad || l > (uint32_t)(i->n - i->at)) { i->bad = 1; *len = 0; return (const uint8_t *)""; }
    s = i->p + i->at;
    i->at += (int)l;
    *len = (int)l;
    return s;
}
/* a string as C text; longer than max-1 or with a 0 inside: bad */
static void si_text(SshIn *i, char *out, int max) {
    int l;
    const uint8_t *s = si_string(i, &l);
    if (l >= max || memchr(s, 0, (size_t)l)) { i->bad = 1; l = 0; }
    memcpy(out, s, (size_t)l);
    out[l] = 0;
}
static int ssh_is(const uint8_t *s, int len, const char *word) { return len == (int)strlen(word) && !memcmp(s, word, (size_t)len); }
/* a comma list (from a KEXINIT) has this name */
static int ssh_list_has(const uint8_t *s, int len, const char *word) {
    int wl = (int)strlen(word), i = 0;
    while (i <= len) {
        int j = i;
        while (j < len && s[j] != ',') j++;
        if (j - i == wl && !memcmp(s + i, word, (size_t)wl)) return 1;
        i = j + 1;
    }
    return 0;
}

/* --- keys and their names -------------------------------------------------------------- */
/* "ssh-ed25519" key as SSH writes it (51 bytes) */
static int ssh_key_blob(const uint8_t pub[32], uint8_t out[64]) {
    SshOut o;
    o.n = 0; o.full = 0;
    so_cstr(&o, "ssh-ed25519");
    so_string(&o, pub, 32);
    memcpy(out, o.b, (size_t)o.n);
    return o.n;
}
/* ... and a signature (83 bytes) */
static int ssh_sig_blob(const uint8_t sig[64], uint8_t out[100]) {
    SshOut o;
    o.n = 0; o.full = 0;
    so_cstr(&o, "ssh-ed25519");
    so_string(&o, sig, 64);
    memcpy(out, o.b, (size_t)o.n);
    return o.n;
}
/* the other way: 1 = it is an ssh-ed25519 key */
static int ssh_blob_key(const uint8_t *blob, int n, uint8_t pub[32]) {
    SshIn i = si_of(blob, n);
    int l, kl;
    const uint8_t *alg = si_string(&i, &l), *k = si_string(&i, &kl);
    if (i.bad || i.at != n || !ssh_is(alg, l, "ssh-ed25519") || kl != 32) return 0;
    memcpy(pub, k, 32);
    return 1;
}
/* "SHA256:..." -- what OpenSSH shows for a key; compare it with what the other side shows */
static void ssh_fingerprint(const uint8_t pub[32], char out[64]) {
    uint8_t blob[64], h[32];
    char b[48];
    br_sha256_context c;
    int n = ssh_key_blob(pub, blob), l;
    br_sha256_init(&c);
    br_sha256_update(&c, blob, (size_t)n);
    br_sha256_out(&c, h);
    b64_encode(h, 32, b);
    l = (int)strlen(b);
    while (l && b[l - 1] == '=') b[--l] = 0;
    snprintf(out, 64, "SHA256:%s", b);
}
/* "ssh-ed25519 AAAA... comment" -> the key; 1 = understood */
static int ssh_parse_pub_line(const char *line, uint8_t pub[32]) {
    uint8_t blob[128];
    int n;
    while (*line == ' ' || *line == '\t') line++;
    if (strncmp(line, C_SSH_KEY_TYPE, C_SSH_TYPE_LEN)) return 0;
    line += C_SSH_TYPE_LEN;
    while (*line == ' ') line++;
    n = b64_decode(line, blob, sizeof(blob));
    return n > 0 && ssh_blob_key(blob, n, pub);
}
static void ssh_pub_line(const uint8_t pub[32], const char *comment, char *out, int max) {
    uint8_t blob[64];
    char b[100];
    b64_encode(blob, ssh_key_blob(pub, blob), b);
    snprintf(out, (size_t)max, C_SSH_KEY_TYPE "%s%s%s", b, comment && *comment ? " " : "", comment ? comment : "");
}

/* how known_hosts names a computer */
static void ssh_known_name(const char *host, int port, char *out, int max) {
    if (port == 22) snprintf(out, (size_t)max, "%s", host);
    else snprintf(out, (size_t)max, "[%s]:%d", host, port);
}

/* A private key file of ours: "colibri-ssh-key 1" and the 32-byte seed in hex.
   -> 1 = loaded (secret 64 bytes for signing, pub 32) */
static int ssh_load_secret(const char *path, uint8_t secret[64], uint8_t pub[32]) {
    FILE *f = fopen(path, "r");
    char line[200];
    uint8_t seed[32];
    int ok = 0;
    if (!f) return 0;
    if (fgets(line, sizeof(line), f) && !strncmp(line, "colibri-ssh-key 1", 17) && fgets(line, sizeof(line), f)) {
        ok = 1;
        for (int i = 0; i < 32 && ok; i++) {
            unsigned v;
            if (sscanf(line + 2 * i, "%2x", &v) != 1) ok = 0;
            seed[i] = (uint8_t)v;
        }
    }
    fclose(f);
    memset(line, 0, sizeof(line));
    if (ok) crypto_ed25519_key_pair(secret, pub, seed);   /* wipes the seed */
    crypto_wipe(seed, sizeof(seed));
    return ok;
}
/* a new key: the secret file (only the seed) and, if pub_path, the public line. 1 = both are
   written; 0 = not (a key that was there before is still whole) */
static int ssh_make_secret(const char *path, const char *pub_path, const char *comment, uint8_t pub_out[32]) {
    uint8_t seed[32], secret[64], pub[32];
    char text[120], line[200];
    int n = snprintf(text, sizeof(text), "colibri-ssh-key 1\n"), ok;
    c_random_bytes(seed, 32);
    for (int i = 0; i < 32; i++) n += snprintf(text + n, sizeof(text) - (size_t)n, "%02x", seed[i]);
    text[n++] = '\n';
    crypto_ed25519_key_pair(secret, pub, seed);              /* wipes the seed */
    crypto_wipe(secret, sizeof(secret));
    ok = c_save_file(path, text, (size_t)n) == 0;
    crypto_wipe(text, sizeof(text));
    if (ok && pub_path) {
        ssh_pub_line(pub, comment, line, sizeof(line) - 1);
        strcat(line, "\n");
        ok = c_save_file(pub_path, line, strlen(line)) == 0;
    }
    if (pub_out) memcpy(pub_out, pub, 32);
    return ok;
}

/* --- one connection -------------------------------------------------------------------- */
typedef struct {
    int h, server;
    uint8_t in[SSH_MAX + 64];  int in_n;       /* from the wire, not yet a whole message */
    uint8_t msg[SSH_MAX];      int msg_n;      /* the message ssh_read handed over */
    uint32_t seq_in, seq_out;
    int keys_in, keys_out;                     /* encryption on, each way */
    uint8_t key_in[64], key_out[64], next_in[64], next_out[64];
    uint8_t sid[32];           int have_sid;   /* the first exchange hash: names this connection */
    char v_peer[256];
    uint8_t kex_mine[600];     int kex_mine_n;
    uint8_t kex_peer[4096];    int kex_peer_n;
    int strict, in_kex, sent_kexinit;
    char vline[300];           int vline_n, got_version;   /* the other side's version line, while it comes in */
    uint8_t eph_secret[32], eph_public[32];
    uint8_t host_secret[64], host_pub[32];     /* server: its own key; client: the server's key */
    uint8_t *out; int out_n;                   /* server: to be sent (ssh_flush), so a slow reader never holds it up */
    char err[160];
} Ssh;

static Ssh *ssh_new(int handle, int server) {
    Ssh *s = calloc(1, sizeof(Ssh));
    if (!s) return 0;
    s->h = handle;
    s->server = server;
    if (server && !(s->out = malloc(SSH_OUT_MAX))) { free(s); return 0; }
    return s;
}
static void ssh_free(Ssh *s) {
    if (!s) return;
    free(s->out);
    crypto_wipe(s, sizeof(*s));
    free(s);
}

static int ssh_fail(Ssh *s, const char *why) {
    if (!s->err[0]) snprintf(s->err, sizeof(s->err), "%s", why);
    return -1;
}

/* server: send what waits, as much as goes right now */
static int ssh_flush(Ssh *s) {
    int n;
    if (!s->out_n) return 0;
    n = c_tcp_send_some(s->h, s->out, s->out_n);
    if (n < 0) return ssh_fail(s, "the connection broke");
    memmove(s->out, s->out + n, (size_t)(s->out_n - n));
    s->out_n -= n;
    return 0;
}
/* the client waits until it is sent, the server never does */
static int ssh_wire(Ssh *s, const void *p, int n) {
    if (!s->server) return c_tcp_send(s->h, p, n) < 0 ? ssh_fail(s, "the connection broke") : 0;
    if (s->out_n + n > SSH_OUT_MAX) return ssh_fail(s, "the other side takes nothing any more");
    memcpy(s->out + s->out_n, p, (size_t)n);
    s->out_n += n;
    return ssh_flush(s);
}

static int ssh_send_raw(Ssh *s, const uint8_t *payload, int n) {
    static uint8_t pk[SSH_MAX + 64];
    int enc = s->keys_out, pad, len, total;
    if (n < 1 || n > SSH_MAX - 64) return ssh_fail(s, "a message too large");
    pad = 8 - (enc ? 1 + n : 5 + n) % 8;        /* encrypted: the length is not counted */
    if (pad < 4) pad += 8;
    len = 1 + n + pad;
    ssh_put32(pk, (uint32_t)len);
    pk[4] = (uint8_t)pad;
    memcpy(pk + 5, payload, (size_t)n);
    c_random_bytes(pk + 5 + n, pad);
    total = 4 + len;
    if (enc) {
        uint8_t nonce[8] = {0}, poly[32] = {0};
        for (int i = 0; i < 4; i++) nonce[4 + i] = (uint8_t)(s->seq_out >> (24 - 8 * i));
        crypto_chacha20_djb(pk, pk, 4, s->key_out + 32, nonce, 0);           /* the length: its own key */
        crypto_chacha20_djb(poly, poly, 32, s->key_out, nonce, 0);           /* the Poly1305 key */
        crypto_chacha20_djb(pk + 4, pk + 4, (size_t)len, s->key_out, nonce, 1);
        crypto_poly1305(pk + total, pk, (size_t)total, poly);
        crypto_wipe(poly, sizeof(poly));
        total += 16;
    }
    s->seq_out++;
    return ssh_wire(s, pk, total);
}
static int ssh_send(Ssh *s, const SshOut *o) { return o->full ? ssh_fail(s, "a message too large") : ssh_send_raw(s, o->b, o->n); }

/* a whole message in s->in? -> 1 (in s->msg), 0 not yet, -1 broken */
static int ssh_take(Ssh *s) {
    uint32_t len;
    int need, pad, n;
    if (s->in_n < 4) return 0;
    if (s->keys_in) {
        uint8_t nonce[8] = {0}, l[4], poly[32] = {0}, tag[16];
        for (int i = 0; i < 4; i++) nonce[4 + i] = (uint8_t)(s->seq_in >> (24 - 8 * i));
        crypto_chacha20_djb(l, s->in, 4, s->key_in + 32, nonce, 0);
        len = ssh_get32(l);
        if (len < 8 || len > SSH_MAX) return ssh_fail(s, "a broken message (length)");
        need = 4 + (int)len + 16;
        if (s->in_n < need) return 0;
        crypto_chacha20_djb(poly, poly, 32, s->key_in, nonce, 0);
        crypto_poly1305(tag, s->in, 4 + len, poly);
        crypto_wipe(poly, sizeof(poly));
        if (crypto_verify16(tag, s->in + 4 + len)) return ssh_fail(s, "a message was changed on the way (or broken)");
        crypto_chacha20_djb(s->in + 4, s->in + 4, len, s->key_in, nonce, 1);
    } else {
        len = ssh_get32(s->in);
        if (len < 8 || len > SSH_MAX) return ssh_fail(s, "a broken message (length)");
        need = 4 + (int)len;
        if (s->in_n < need) return 0;
    }
    pad = s->in[4];
    n = (int)len - 1 - pad;
    if (pad < 4 || n < 1) return ssh_fail(s, "a broken message (padding)");
    memcpy(s->msg, s->in + 5, (size_t)n);
    s->msg_n = n;
    memmove(s->in, s->in + need, (size_t)(s->in_n - need));
    s->in_n -= need;
    s->seq_in++;
    if (!s->seq_in && s->strict) return ssh_fail(s, "too many messages");
    return 1;
}

static int ssh_recv_wire(Ssh *s, int timeout_ms) {
    int got;
    if (s->in_n >= (int)sizeof(s->in)) return ssh_fail(s, "a broken message");
    got = c_tcp_recv(s->h, s->in + s->in_n, (int)sizeof(s->in) - s->in_n, timeout_ms);
    if (got == 0) return 0;
    if (got < 0) return ssh_fail(s, "the other side closed the connection");
    s->in_n += got;
    return 1;
}

/* --- key exchange -------------------------------------------------------------------------- */
static void ssh_hash_string(br_sha256_context *c, const void *p, int n) {
    uint8_t l[4];
    ssh_put32(l, (uint32_t)n);
    br_sha256_update(c, l, 4);
    br_sha256_update(c, p, (size_t)n);
}
/* the 64-byte key for one direction: letter C (client to server) or D (server to client) */
static void ssh_derive(const uint8_t *k, int kn, const uint8_t h[32], char letter, const uint8_t sid[32], uint8_t out[64]) {
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, k, (size_t)kn); br_sha256_update(&c, h, 32); br_sha256_update(&c, &letter, 1); br_sha256_update(&c, sid, 32);
    br_sha256_out(&c, out);
    br_sha256_init(&c);
    br_sha256_update(&c, k, (size_t)kn); br_sha256_update(&c, h, 32); br_sha256_update(&c, out, 32);
    br_sha256_out(&c, out + 32);
}

static int ssh_send_kexinit(Ssh *s) {
    SshOut *o = malloc(sizeof(SshOut));
    uint8_t cookie[16];
    int r;
    if (!o) return ssh_fail(s, "no memory");
    so_start(o, SSH_MSG_KEXINIT);
    c_random_bytes(cookie, 16);
    so_bytes(o, cookie, 16);
    so_cstr(o, s->server ? "curve25519-sha256,curve25519-sha256@libssh.org,kex-strict-s-v00@openssh.com"
                         : "curve25519-sha256,curve25519-sha256@libssh.org,kex-strict-c-v00@openssh.com");
    so_cstr(o, "ssh-ed25519");
    so_cstr(o, "chacha20-poly1305@openssh.com"); so_cstr(o, "chacha20-poly1305@openssh.com");
    so_cstr(o, "hmac-sha2-256"); so_cstr(o, "hmac-sha2-256");     /* not used: chacha20-poly1305 checks itself */
    so_cstr(o, "none"); so_cstr(o, "none");
    so_cstr(o, ""); so_cstr(o, "");
    so_u8(o, 0);
    so_u32(o, 0);
    memcpy(s->kex_mine, o->b, (size_t)o->n);
    s->kex_mine_n = o->n;
    s->sent_kexinit = 1;
    r = ssh_send(s, o);
    free(o);
    return r;
}

/* the other side's KEXINIT: does it speak our one way? */
static int ssh_got_kexinit(Ssh *s) {
    SshIn i = si_of(s->msg, s->msg_n);
    const uint8_t *l[10];
    int ln[10];
    if (s->msg_n > (int)sizeof(s->kex_peer)) return ssh_fail(s, "the key exchange offer is too long");
    memcpy(s->kex_peer, s->msg, (size_t)s->msg_n);
    s->kex_peer_n = s->msg_n;
    si_u8(&i);
    i.at += 16;
    for (int k = 0; k < 10; k++) l[k] = si_string(&i, &ln[k]);
    if (si_u8(&i)) return ssh_fail(s, "the other side guesses the key exchange (not supported)");
    if (i.bad) return ssh_fail(s, "a broken key exchange offer");
    if (!ssh_list_has(l[0], ln[0], "curve25519-sha256") && !ssh_list_has(l[0], ln[0], "curve25519-sha256@libssh.org"))
        return ssh_fail(s, "no common key exchange (we need curve25519-sha256)");
    if (!ssh_list_has(l[1], ln[1], "ssh-ed25519")) return ssh_fail(s, "no common host key type (we need ssh-ed25519)");
    if (!ssh_list_has(l[2], ln[2], "chacha20-poly1305@openssh.com") || !ssh_list_has(l[3], ln[3], "chacha20-poly1305@openssh.com"))
        return ssh_fail(s, "no common encryption (we need chacha20-poly1305@openssh.com)");
    if (!ssh_list_has(l[6], ln[6], "none") || !ssh_list_has(l[7], ln[7], "none")) return ssh_fail(s, "the other side wants compression");
    if (!s->have_sid)   /* "strict" is agreed once, in the first exchange */
        s->strict = ssh_list_has(l[0], ln[0], s->server ? "kex-strict-c-v00@openssh.com" : "kex-strict-s-v00@openssh.com");
    s->in_kex = 1;
    return 0;
}

/* H for this exchange; K is the shared secret; key_s = the server's key blob */
static void ssh_exchange_hash(Ssh *s, const uint8_t *key_s, int key_s_n, const uint8_t q_c[32], const uint8_t q_s[32],
                              const uint8_t k[32], uint8_t h[32]) {
    br_sha256_context c;
    uint8_t m[40];
    const char *vc = s->server ? s->v_peer : SSH_VERSION, *vs = s->server ? SSH_VERSION : s->v_peer;
    br_sha256_init(&c);
    ssh_hash_string(&c, vc, (int)strlen(vc));
    ssh_hash_string(&c, vs, (int)strlen(vs));
    if (s->server) { ssh_hash_string(&c, s->kex_peer, s->kex_peer_n); ssh_hash_string(&c, s->kex_mine, s->kex_mine_n); }
    else { ssh_hash_string(&c, s->kex_mine, s->kex_mine_n); ssh_hash_string(&c, s->kex_peer, s->kex_peer_n); }
    ssh_hash_string(&c, key_s, key_s_n);
    ssh_hash_string(&c, q_c, 32);
    ssh_hash_string(&c, q_s, 32);
    br_sha256_update(&c, m, (size_t)ssh_mpint32(k, m));
    br_sha256_out(&c, h);
    crypto_wipe(m, sizeof(m));
}

/* both sides, after H: the next keys (they start with NEWKEYS) */
static void ssh_next_keys(Ssh *s, const uint8_t k[32], const uint8_t h[32]) {
    uint8_t m[40];
    int n = ssh_mpint32(k, m);
    if (!s->have_sid) { memcpy(s->sid, h, 32); s->have_sid = 1; }
    ssh_derive(m, n, h, s->server ? 'C' : 'D', s->sid, s->next_in);
    ssh_derive(m, n, h, s->server ? 'D' : 'C', s->sid, s->next_out);
    crypto_wipe(m, sizeof(m));
}

static int ssh_send_newkeys(Ssh *s) {
    uint8_t b = SSH_MSG_NEWKEYS;
    if (ssh_send_raw(s, &b, 1) < 0) return -1;
    memcpy(s->key_out, s->next_out, 64);
    crypto_wipe(s->next_out, 64);
    s->keys_out = 1;
    if (s->strict) s->seq_out = 0;
    return 0;
}

/* server: the client's X25519 key came -> answer, signed with the host key */
static int ssh_server_ecdh(Ssh *s) {
    SshIn i = si_of(s->msg + 1, s->msg_n - 1);
    int ql;
    const uint8_t *q_c = si_string(&i, &ql);
    uint8_t k[32], h[32], blob[64], sig[64], sigblob[100], zero[32] = {0};
    int bn;
    SshOut *o;
    if (i.bad || ql != 32) return ssh_fail(s, "a broken key exchange message");
    c_random_bytes(s->eph_secret, 32);
    crypto_x25519_public_key(s->eph_public, s->eph_secret);
    crypto_x25519(k, s->eph_secret, q_c);
    crypto_wipe(s->eph_secret, 32);
    if (!crypto_verify32(k, zero)) return ssh_fail(s, "a bad key from the other side");
    bn = ssh_key_blob(s->host_pub, blob);
    ssh_exchange_hash(s, blob, bn, q_c, s->eph_public, k, h);
    crypto_ed25519_sign(sig, s->host_secret, h, 32);
    if (!(o = malloc(sizeof(SshOut)))) return ssh_fail(s, "no memory");
    so_start(o, SSH_MSG_KEX_ECDH_REPLY);
    so_string(o, blob, bn);
    so_string(o, s->eph_public, 32);
    so_string(o, sigblob, ssh_sig_blob(sig, sigblob));
    ssh_next_keys(s, k, h);
    crypto_wipe(k, 32);
    if (ssh_send(s, o) < 0) { free(o); return -1; }
    free(o);
    return ssh_send_newkeys(s);
}

/* client: the server's answer -> check its signature, then the keys */
static int ssh_client_ecdh(Ssh *s) {
    SshIn i = si_of(s->msg + 1, s->msg_n - 1);
    int bn, qn, sn, an, gn;
    const uint8_t *blob = si_string(&i, &bn), *q_s = si_string(&i, &qn), *sigblob = si_string(&i, &sn);
    uint8_t k[32], h[32], pub[32], zero[32] = {0};
    SshIn g;
    const uint8_t *alg, *sig;
    if (i.bad || qn != 32 || !ssh_blob_key(blob, bn, pub)) return ssh_fail(s, "the server's answer is broken (or its key is not ssh-ed25519)");
    if (s->have_sid && memcmp(pub, s->host_pub, 32)) return ssh_fail(s, "the server's key changed in the middle of the connection");
    crypto_x25519(k, s->eph_secret, q_s);
    crypto_wipe(s->eph_secret, 32);
    if (!crypto_verify32(k, zero)) return ssh_fail(s, "a bad key from the server");
    ssh_exchange_hash(s, blob, bn, s->eph_public, q_s, k, h);
    g = si_of(sigblob, sn);
    alg = si_string(&g, &an);
    sig = si_string(&g, &gn);
    if (g.bad || !ssh_is(alg, an, "ssh-ed25519") || gn != 64 || crypto_ed25519_check(sig, pub, h, 32))
        return ssh_fail(s, "the server's signature is wrong -- someone may be in between");
    memcpy(s->host_pub, pub, 32);
    ssh_next_keys(s, k, h);
    crypto_wipe(k, 32);
    return ssh_send_newkeys(s);
}

static int ssh_client_start_ecdh(Ssh *s) {
    SshOut o;
    c_random_bytes(s->eph_secret, 32);
    crypto_x25519_public_key(s->eph_public, s->eph_secret);
    so_start(&o, SSH_MSG_KEX_ECDH_INIT);
    so_string(&o, s->eph_public, 32);
    return ssh_send(s, &o);
}

/* the transport's own messages: handled here. 1 handled, 0 for the caller, -1 broken */
static int ssh_transport(Ssh *s) {
    int t = s->msg[0];
    if (!s->have_sid && !s->in_kex && t != SSH_MSG_KEXINIT) return ssh_fail(s, "the key exchange did not come first");
    if (s->strict && !s->have_sid && t != SSH_MSG_KEXINIT && t != SSH_MSG_KEX_ECDH_INIT && t != SSH_MSG_KEX_ECDH_REPLY && t != SSH_MSG_NEWKEYS)
        return ssh_fail(s, "an unexpected message during the first key exchange");
    switch (t) {
    case SSH_MSG_KEXINIT:
        if (!s->sent_kexinit && ssh_send_kexinit(s) < 0) return -1;
        if (ssh_got_kexinit(s) < 0) return -1;
        if (!s->server && ssh_client_start_ecdh(s) < 0) return -1;
        return 1;
    case SSH_MSG_KEX_ECDH_INIT:
        if (!s->server || !s->in_kex) return ssh_fail(s, "an unexpected key exchange message");
        return ssh_server_ecdh(s) < 0 ? -1 : 1;
    case SSH_MSG_KEX_ECDH_REPLY:
        if (s->server || !s->in_kex) return ssh_fail(s, "an unexpected key exchange message");
        return ssh_client_ecdh(s) < 0 ? -1 : 1;
    case SSH_MSG_NEWKEYS:
        if (!s->in_kex || !s->keys_out) return ssh_fail(s, "an unexpected NEWKEYS");
        memcpy(s->key_in, s->next_in, 64);
        crypto_wipe(s->next_in, 64);
        s->keys_in = 1;
        if (s->strict) s->seq_in = 0;
        s->in_kex = 0;
        s->sent_kexinit = 0;
        return 1;
    case SSH_MSG_IGNORE: case SSH_MSG_DEBUG: case SSH_MSG_UNIMPLEMENTED: case SSH_MSG_EXT_INFO:
        return 1;
    case SSH_MSG_DISCONNECT: {
        SshIn i = si_of(s->msg + 1, s->msg_n - 1);
        char why[120];
        si_u32(&i);
        si_text(&i, why, sizeof(why));
        snprintf(s->err, sizeof(s->err), "the other side ended the connection%s%s", why[0] ? ": " : "", why);
        return -1;
    }
    }
    if (s->in_kex && t >= 1 && t <= 49) return ssh_fail(s, "an unexpected message during a key exchange");
    return 0;
}

/* the next message for the caller: 1 (in s->msg), 0 nothing within timeout_ms, -1 ended (s->err says why) */
static int ssh_read(Ssh *s, int timeout_ms) {
    for (;;) {
        int r = ssh_take(s);
        if (r < 0) return -1;
        if (r == 1) {
            int t = ssh_transport(s);
            if (t < 0) return -1;
            if (t == 0) return 1;
            continue;
        }
        r = ssh_recv_wire(s, timeout_ms);
        if (r <= 0) return r;
    }
}

/* the start: versions, then the first key exchange. 0 = ready, -1 = no (s->err) */
/* The greeting, in steps so a server never waits for one slow client:
   ssh_hello_start sends our version line; ssh_hello_step takes what has come
   (waiting at most wait_ms for the first bytes) -> 1 done, 0 not yet, -1 broken. */
static int ssh_hello_start(Ssh *s) {
    char line[80];
    snprintf(line, sizeof(line), "%s\r\n", SSH_VERSION);
    return ssh_wire(s, line, (int)strlen(line));
}
static int ssh_hello_step(Ssh *s, int wait_ms) {
    /* the other side's version line ("SSH-2.0-..."); a server may send other lines first */
    while (!s->got_version) {
        char c;
        int r = c_tcp_recv(s->h, &c, 1, wait_ms);
        wait_ms = 0;
        if (r < 0) return ssh_fail(s, "the other side closed the connection");
        if (r == 0) return 0;
        if (c == '\n') {
            int n = s->vline_n;
            while (n && s->vline[n - 1] == '\r') n--;
            s->vline[n] = 0;
            s->vline_n = 0;
            if (!strncmp(s->vline, "SSH-2.0-", 8) || !strncmp(s->vline, "SSH-1.99-", 9)) {
                s->got_version = 1;
                snprintf(s->v_peer, sizeof(s->v_peer), "%s", s->vline);
                if (ssh_send_kexinit(s) < 0) return -1;
                break;
            }
            if (s->server || !strncmp(s->vline, "SSH-", 4)) return ssh_fail(s, "the other side does not speak SSH 2");
            continue;
        }
        if (s->vline_n < (int)sizeof(s->vline) - 1) s->vline[s->vline_n++] = c;
        else return ssh_fail(s, "the other side does not speak SSH");
    }
    while (!s->keys_in) {
        int r = ssh_take(s);
        if (r < 0) return -1;
        if (r == 1) {
            int t = ssh_transport(s);
            if (t < 0) return -1;
            if (t == 0) return ssh_fail(s, "an unexpected message during the first key exchange");
            continue;
        }
        r = ssh_recv_wire(s, wait_ms);
        wait_ms = 0;
        if (r < 0) return -1;
        if (r == 0) return 0;
    }
    return 1;
}
/* the whole greeting, waiting (the client side) */
static int ssh_hello(Ssh *s, int timeout_ms) {
    struct timespec t0, now;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    if (ssh_hello_start(s) < 0) return -1;
    for (;;) {
        int r = ssh_hello_step(s, 500);
        if (r != 0) return r < 0 ? -1 : 0;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if ((now.tv_sec - t0.tv_sec) * 1000 > timeout_ms) return ssh_fail(s, "no answer in time");
    }
}

static void ssh_disconnect(Ssh *s, int code, const char *why) {
    SshOut o;
    so_start(&o, SSH_MSG_DISCONNECT);
    so_u32(&o, (uint32_t)code);
    so_cstr(&o, why);
    so_cstr(&o, "");
    ssh_send(s, &o);
}

/* GLOBAL_REQUEST (keep-alives, forwarding ...): we offer none of it */
static void ssh_refuse_global(Ssh *s) {
    SshIn i = si_of(s->msg + 1, s->msg_n - 1);
    uint8_t no = SSH_MSG_REQUEST_FAILURE;
    int l;
    si_string(&i, &l);
    if (si_u8(&i)) ssh_send_raw(s, &no, 1);
}

/* what a user signs to sign in with a key (RFC 4252, 7) */
static int ssh_auth_data(const Ssh *s, const char *user, const uint8_t *blob, int bn, SshOut *o) {
    o->n = 0; o->full = 0;
    so_string(o, s->sid, 32);
    so_u8(o, SSH_MSG_USERAUTH_REQUEST);
    so_cstr(o, user);
    so_cstr(o, "ssh-connection");
    so_cstr(o, "publickey");
    so_u8(o, 1);
    so_cstr(o, "ssh-ed25519");
    so_string(o, blob, bn);
    return !o->full;
}
