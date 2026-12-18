/* Browser -- HTTP/1.1 client.

   A Fetch goes step by step (fetch_pump), so the window stays usable while
   pages and pictures load: name lookup, connect, (TLS handshake), send the
   request, read the answer. Redirects are followed, chunked answers joined
   and gzip/deflate unpacked. Connections are kept open and used again for
   the next file from the same server (much faster with HTTPS).

   Name lookup and connect wait a moment inside the system (it has no "try
   again later" for those), everything else never blocks. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "browser.h"
#include "net.h"
#include <time.h>

#define MAX_BODY (48 * 1024 * 1024)
#define IDLE_TIMEOUT 25000

/* --- Connections (plain or TLS) ---------------------------------------------- */
typedef struct Conn {
    int sock;
    Tls *tls;
    char key[300];                  /* "https://host:port" */
    int busy;
    uint64_t idle_since;
} Conn;

#define POOL 8
static Conn *pool[POOL];

static void conn_close(Conn *c) {
    if (!c) return;
    if (c->tls) tls_free(c->tls);
    if (c->sock >= 0) c_tcp_close(c->sock);
    free(c);
}

static Conn *pool_take(const char *key) {
    for (int i = 0; i < POOL; i++)
        if (pool[i] && !strcmp(pool[i]->key, key)) {
            Conn *c = pool[i];
            pool[i] = 0;
            /* the server may have closed it meanwhile: peek */
            if (!c->tls) {
                char tmp[1];
                int r = c_tcp_recv(c->sock, tmp, 0, 0);
                if (r < 0) { conn_close(c); return 0; }
            }
            if (c_millis() - c->idle_since > 30000) { conn_close(c); return 0; }
            return c;
        }
    return 0;
}

static void pool_put(Conn *c) {
    c->idle_since = c_millis();
    for (int i = 0; i < POOL; i++) if (!pool[i]) { pool[i] = c; return; }
    /* full: replace the oldest */
    int o = 0;
    for (int i = 1; i < POOL; i++) if (pool[i]->idle_since < pool[o]->idle_since) o = i;
    conn_close(pool[o]);
    pool[o] = c;
}

void net_close_idle(void) {
    for (int i = 0; i < POOL; i++) if (pool[i]) { conn_close(pool[i]); pool[i] = 0; }
}

/* >0 bytes, 0 nothing yet, -1 closed, <-1 error */
static int conn_recv(Conn *c, void *buf, int max) {
    if (c->tls) return tls_recv(c->tls, buf, max);
    return c_tcp_recv(c->sock, buf, max, 0);
}

/* --- Cookies (only while the browser runs) ---------------------------------------- */
typedef struct Cookie {
    char *domain;                   /* host, or ".example.com" for subdomains too */
    char *path;
    char *name, *value;
    int secure;
    int http_only;                  /* not for scripts (document.cookie) */
    struct Cookie *next;
} Cookie;
static Cookie *cookies;
static int ncookies;

static int domain_match(const char *host, const char *dom) {
    if (dom[0] == '.') {
        size_t hl = strlen(host), dl = strlen(dom + 1);
        if (str_ieq(host, dom + 1)) return 1;
        return hl > dl && str_ieq(host + hl - dl, dom + 1) && host[hl - dl - 1] == '.';
    }
    return str_ieq(host, dom);
}

static void cookie_set2(const Url *u, const char *line, int from_script) {
    /* name=value; Domain=...; Path=...; Secure; Max-Age=0 */
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", line);
    char *semi = strchr(buf, ';');
    if (semi) *semi++ = 0;
    char *eq = strchr(buf, '=');
    if (!eq) return;
    *eq = 0;
    char *name = str_trim(buf), *value = str_trim(eq + 1);
    if (!name[0]) return;
    char domain[256], path[512] = "/";
    snprintf(domain, sizeof(domain), "%s", u->host);
    int secure = 0, remove = 0, http_only = 0;
    while (semi && *semi) {
        char *next = strchr(semi, ';');
        if (next) *next++ = 0;
        char *a = str_trim(semi);
        if (str_ieqn(a, "domain=", 7)) {
            const char *d = a + 7;
            if (*d == '.') d++;
            /* only the server's own domain or a parent of it (not a top-level like ".com") */
            char dd[260];
            snprintf(dd, sizeof(dd), ".%s", d);
            if (d[0] && strchr(d, '.') && domain_match(u->host, dd)) snprintf(domain, sizeof(domain), "%s", dd);
        } else if (str_ieqn(a, "path=", 5) && a[5] == '/') snprintf(path, sizeof(path), "%s", a + 5);
        else if (str_ieq(a, "secure")) secure = 1;
        else if (str_ieq(a, "httponly")) http_only = 1;
        else if (str_ieqn(a, "max-age=", 8) && atol(a + 8) <= 0) remove = 1;
        semi = next;
    }
    Cookie **pp = &cookies;
    while (*pp) {
        Cookie *c = *pp;
        if (!strcmp(c->name, name) && str_ieq(c->domain, domain) && !strcmp(c->path, path)) {
            if (from_script && c->http_only) return;       /* a script cannot replace those */
            *pp = c->next;
            free(c->domain); free(c->path); free(c->name); free(c->value); free(c);
            ncookies--;
            break;
        }
        pp = &c->next;
    }
    if (remove || ncookies > 600) return;
    Cookie *c = calloc(1, sizeof(Cookie));
    if (!c) return;
    c->domain = strdup(domain);
    c->path = strdup(path);
    c->name = strdup(name);
    c->value = strdup(value);
    c->secure = secure;
    c->http_only = http_only && !from_script;
    c->next = cookies;
    cookies = c;
    ncookies++;
}

static void cookie_set(const Url *u, const char *line) { cookie_set2(u, line, 0); }

/* document.cookie: the cookies for url without the http-only ones ("a=1; b=2") */
void net_cookies_for_script(const char *url, char *out, int max) {
    Url u;
    out[0] = 0;
    if (url_parse(url, &u)) return;
    int o = 0;
    for (Cookie *c = cookies; c; c = c->next) {
        if (c->http_only || !domain_match(u.host, c->domain)) continue;
        if (strncmp(u.path, c->path, strlen(c->path))) continue;
        if (c->secure && strcmp(u.scheme, "https")) continue;
        int w = snprintf(out + o, max - o, "%s%s=%s", o ? "; " : "", c->name, c->value);
        if (w < 0 || o + w >= max) break;
        o += w;
    }
}

void net_cookie_from_script(const char *url, const char *line) {
    Url u;
    if (!url_parse(url, &u) && u.host[0]) cookie_set2(&u, line, 1);
}

static void cookie_header(const Url *u, Buf *out) {
    int first = 1;
    for (Cookie *c = cookies; c; c = c->next) {
        if (!domain_match(u->host, c->domain)) continue;
        if (strncmp(u->path, c->path, strlen(c->path))) continue;
        if (c->secure && strcmp(u->scheme, "https")) continue;
        buf_adds(out, first ? "Cookie: " : "; ");
        buf_adds(out, c->name);
        buf_addc(out, '=');
        buf_adds(out, c->value);
        first = 0;
    }
    if (!first) buf_adds(out, "\r\n");
}

/* --- Fetch ------------------------------------------------------------------ */
enum { F_START, F_DNS, F_CONNECT, F_HANDSHAKE, F_SEND, F_HEAD, F_BODY, F_DONE, F_ERROR };

struct Fetch {
    int state;
    char url[2048];
    Url u;
    unsigned ip;
    Conn *conn;
    int reused;                     /* the connection was from the pool (may be stale: retry once) */
    Buf in;                         /* bytes not handled yet */
    uint64_t last_activity;
    int redirects;
    /* the answer */
    int status;
    long content_length;
    int chunked, gzip, deflate, close_after;
    long chunk_left;                /* chunked: bytes left in this chunk; -1 = read size line; -2 = CRLF after data */
    Buf body;
    char content_type[128];
    char location[2048];
    char error[256];
    char detail[600];               /* for the error page: step, server, time, network, clock */
    uint64_t started, step_started;
    int last_state;
    int done_ok;
    /* POST */
    char *post;
    size_t post_len;
    char post_type[96];
    /* scripts (fetch / XMLHttpRequest): another method, more headers, all answer headers */
    char method[16];
    char *extra_headers;            /* "Name: value\r\n..." */
    Buf resp_headers;               /* "name: value\r\n..." of the last answer */
    int no_cookies;                 /* a script asking another site: no cookies either way */
};

static const char *step_name(int st) {
    switch (st) {
    case F_DNS: return "looking up the name (DNS)";
    case F_CONNECT: return "connecting (TCP)";
    case F_HANDSHAKE: return "secure handshake (TLS)";
    case F_SEND: return "sending the request";
    case F_HEAD: return "waiting for the answer";
    case F_BODY: return "receiving the page";
    default: return "starting";
    }
}

static const char *errno_text(int e) {
    if (e < 0) e = -e;
    switch (e) {
    case C_ENETUNREACH: return "no network";
    case C_ECONNREFUSED: return "refused";
    case C_ECONNRESET: return "reset by the other side";
    case C_ETIMEDOUT: return "no answer in time";
    case C_ENOTCONN: return "not connected";
    case C_ENOENT: return "not found";
    case C_EMFILE: return "too many connections open";
    case C_ENOMEM: return "out of memory";
    case C_EINVAL: return "invalid";
    default: return "error";
    }
}

/* the facts behind an error, so a photo of the error page tells what went wrong */
static void make_detail(Fetch *f) {
    char *d = f->detail;
    int max = sizeof(f->detail), n = 0;
    uint64_t now = c_millis();
    if (!f->started) f->started = f->step_started = now;
    n += snprintf(d + n, max - n, c_tr("Failed while %s, after %.1f s (%.1f s in total).\n"), c_tr(step_name(f->state)),
                  (now - f->step_started) / 1000.0, (now - f->started) / 1000.0);
    n += snprintf(d + n, max - n, c_tr("Server: %s"), f->u.host);
    if (f->ip) n += snprintf(d + n, max - n, " = %s", c_ip_text(f->ip));
    n += snprintf(d + n, max - n, c_tr(", port %d.\n"), f->u.port);
#ifndef HOST_TEST
    CNetInfo ni;
    if (c_net_info(&ni) == 0) {
        static const char *st[] = {"no network card", "no cable / not connected", "getting an address", "connected"};
        n += snprintf(d + n, max - n, c_tr("Network: %s%s"), ni.state >= 0 && ni.state <= 3 ? c_tr(st[ni.state]) : "?", ni.wifi ? c_tr(" over WiFi") : "");
        if (ni.ip) {
            n += snprintf(d + n, max - n, c_tr(", this PC %s"), c_ip_text(ni.ip));
            n += snprintf(d + n, max - n, ", router %s", c_ip_text(ni.gateway));
            n += snprintf(d + n, max - n, ", DNS %s", c_ip_text(ni.dns));
        }
        n += snprintf(d + n, max - n, c_tr(" (%llu packets in, %llu out).\n"), ni.rx, ni.tx);
    }
#endif
    time_t t = time(0);
    struct tm *tm = gmtime(&t);
    if (tm) n += snprintf(d + n, max - n, c_tr("Colibri's clock: %04d-%02d-%02d %02d:%02d UTC."), tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min);
}

static void fail(Fetch *f, const char *fmt, const char *arg) {      /* fmt: for the error page, translated (c_tr) */
    snprintf(f->error, sizeof(f->error), fmt, arg ? arg : "");
    make_detail(f);
    f->state = F_ERROR;
    if (f->conn) { conn_close(f->conn); f->conn = 0; }
}

static void fail_code(Fetch *f, const char *what, int code) {      /* what: translated already */
    char msg[200];
    snprintf(msg, sizeof(msg), c_tr("%s: %s (code %d)"), what, c_tr(errno_text(code)), code);
    fail(f, "%s", msg);
}

static void conn_key(const Url *u, char *out, int max) {
    snprintf(out, max, "%s://%s:%d", u->scheme, u->host, u->port);
}

static int begin(Fetch *f, const char *url) {
    snprintf(f->url, sizeof(f->url), "%s", url);
    if (url_parse(url, &f->u) || !f->u.host[0]) { fail(f, c_tr("That is not a web address"), 0); return -1; }
    if (strcmp(f->u.scheme, "http") && strcmp(f->u.scheme, "https")) { fail(f, c_tr("Unsupported address type: %s"), f->u.scheme); return -1; }
    f->status = 0;
    f->content_length = -1;
    f->chunked = f->gzip = f->deflate = f->close_after = 0;
    f->chunk_left = -1;
    f->in.len = 0;
    f->body.len = 0;
    f->content_type[0] = f->location[0] = 0;
    f->last_activity = c_millis();
    char key[300];
    conn_key(&f->u, key, sizeof(key));
    f->conn = pool_take(key);
    f->reused = f->conn != 0;
    f->state = f->conn ? F_SEND : F_DNS;
    return 0;
}

Fetch *fetch_start(const char *url) {
    Fetch *f = calloc(1, sizeof(Fetch));
    if (!f) return 0;
    begin(f, url);
    return f;
}

Fetch *fetch_post(const char *url, const char *body, size_t len, const char *type) {
    Fetch *f = calloc(1, sizeof(Fetch));
    if (!f) return 0;
    f->post = malloc(len + 1);
    if (f->post) { memcpy(f->post, body, len); f->post_len = len; }
    snprintf(f->post_type, sizeof(f->post_type), "%s", type ? type : "application/x-www-form-urlencoded");
    begin(f, url);
    return f;
}

/* any method with extra headers (scripts); body may be 0 */
Fetch *fetch_request(const char *method, const char *url, const char *headers, const char *body, size_t len, const char *type) {
    Fetch *f = calloc(1, sizeof(Fetch));
    if (!f) return 0;
    snprintf(f->method, sizeof(f->method), "%s", method && method[0] ? method : "GET");
    for (char *m = f->method; *m; m++) if (*m >= 'a' && *m <= 'z') *m -= 32;
    if (headers && headers[0]) f->extra_headers = strdup(headers);
    if (body && strcmp(f->method, "GET") && strcmp(f->method, "HEAD")) {
        f->post = malloc(len + 1);
        if (f->post) { memcpy(f->post, body, len); f->post_len = len; }
        snprintf(f->post_type, sizeof(f->post_type), "%s", type ? type : "text/plain;charset=UTF-8");   /* "": the script's own header */
    }
    begin(f, url);
    return f;
}

void fetch_no_cookies(Fetch *f) { if (f) f->no_cookies = 1; }

const char *fetch_headers(const Fetch *f) { return f->resp_headers.data ? f->resp_headers.data : ""; }

void fetch_free(Fetch *f) {
    if (!f) return;
    if (f->conn) conn_close(f->conn);
    buf_free(&f->in);
    buf_free(&f->body);
    buf_free(&f->resp_headers);
    free(f->post);
    free(f->extra_headers);
    free(f);
}

/* path with spaces and non-ASCII bytes escaped */
static void add_path(Buf *b, const char *p) {
    static const char hex[] = "0123456789ABCDEF";
    for (; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch <= 32 || ch >= 127 || ch == '"' || ch == '<' || ch == '>' || ch == '`' || ch == '{' || ch == '}' || ch == '|' || ch == '\\' || ch == '^') {
            buf_addc(b, '%'); buf_addc(b, hex[ch >> 4]); buf_addc(b, hex[ch & 15]);
        } else buf_addc(b, (char)ch);
    }
}

static int send_request(Fetch *f) {
    Buf r = {0};
    if (f->method[0]) { buf_adds(&r, f->method); buf_addc(&r, ' '); }
    else buf_adds(&r, f->post ? "POST " : "GET ");
    add_path(&r, f->u.path[0] ? f->u.path : "/");
    buf_adds(&r, " HTTP/1.1\r\nHost: ");
    buf_adds(&r, f->u.host);
    if (!((!strcmp(f->u.scheme, "http") && f->u.port == 80) || (!strcmp(f->u.scheme, "https") && f->u.port == 443))) {
        char p[16];
        snprintf(p, sizeof(p), ":%d", f->u.port);
        buf_adds(&r, p);
    }
    buf_adds(&r, "\r\nUser-Agent: " NET_USER_AGENT "\r\n"
                 "Accept: text/html,application/xhtml+xml,image/png,image/jpeg,image/gif,text/css,*/*;q=0.5\r\n"
                 "Accept-Language: de-DE,de;q=0.9,en;q=0.8\r\n"
                 "Accept-Encoding: gzip, deflate\r\n"
                 "Connection: keep-alive\r\n");
    if (!f->no_cookies) cookie_header(&f->u, &r);
    if (f->extra_headers) buf_adds(&r, f->extra_headers);
    if (f->post) {
        char h[160];
        if (f->post_type[0]) snprintf(h, sizeof(h), "Content-Type: %s\r\nContent-Length: %zu\r\n", f->post_type, f->post_len);
        else snprintf(h, sizeof(h), "Content-Length: %zu\r\n", f->post_len);
        buf_adds(&r, h);
    }
    buf_adds(&r, "\r\n");
    if (f->post && f->post_len) buf_add(&r, f->post, f->post_len);
    int e = f->conn->tls ? tls_send(f->conn->tls, r.data, (int)r.len) : c_tcp_send(f->conn->sock, r.data, (int)r.len);
    buf_free(&r);
    return e;
}

static const char *hdr_value(const char *line, const char *name) {
    size_t n = strlen(name);
    if (!str_ieqn(line, name, n) || line[n] != ':') return 0;
    line += n + 1;
    while (*line == ' ' || *line == '\t') line++;
    return line;
}

/* parse the status line and headers in f->in[0..end) */
static int parse_head(Fetch *f, size_t end) {
    char *h = malloc(end + 1);
    if (!h) return -1;
    memcpy(h, f->in.data, end);
    h[end] = 0;
    char *line = h, *next;
    int first = 1;
    f->resp_headers.len = 0;
    for (; line && *line; line = next) {
        next = strstr(line, "\r\n");
        if (next) { *next = 0; next += 2; }
        if (first) {
            first = 0;
            if (strncmp(line, "HTTP/", 5)) { free(h); return -1; }
            const char *sp = strchr(line, ' ');
            f->status = sp ? atoi(sp + 1) : 0;
            if (!strncmp(line, "HTTP/1.0", 8)) f->close_after = 1;
            continue;
        }
        const char *v;
        if (f->method[0]) {
            /* kept for the script, the name in small letters like browsers give it */
            const char *colon = strchr(line, ':');
            if (colon) {
                for (const char *k = line; k < colon; k++) buf_addc(&f->resp_headers, (char)tolower((unsigned char)*k));
                buf_adds(&f->resp_headers, colon);
                buf_adds(&f->resp_headers, "\r\n");
            }
        }
        if ((v = hdr_value(line, "Content-Length"))) f->content_length = atol(v);
        else if ((v = hdr_value(line, "Transfer-Encoding"))) { if (str_istr(v, "chunked")) f->chunked = 1; }
        else if ((v = hdr_value(line, "Content-Encoding"))) {
            if (str_istr(v, "gzip")) f->gzip = 1;
            else if (str_istr(v, "deflate")) f->deflate = 1;
        } else if ((v = hdr_value(line, "Content-Type"))) snprintf(f->content_type, sizeof(f->content_type), "%s", v);
        else if ((v = hdr_value(line, "Location"))) snprintf(f->location, sizeof(f->location), "%s", v);
        else if ((v = hdr_value(line, "Connection"))) { if (str_istr(v, "close")) f->close_after = 1; }
        else if ((v = hdr_value(line, "Set-Cookie"))) { if (!f->no_cookies) cookie_set(&f->u, v); }
    }
    free(h);
    if (f->method[0]) { buf_addc(&f->resp_headers, 0); f->resp_headers.len--; }
    if (f->chunked) f->content_length = -1;
    /* answers without a body */
    if (f->status == 204 || f->status == 304 || (f->status >= 100 && f->status < 200)) f->content_length = 0;
    return 0;
}

/* move the received body bytes from f->in into f->body; returns 1 when the body is complete */
static int take_body(Fetch *f) {
    if (!f->chunked) {
        if (f->in.len) {
            if (f->body.len + f->in.len > MAX_BODY) return -1;
            buf_add(&f->body, f->in.data, f->in.len);
            f->in.len = 0;
        }
        return f->content_length >= 0 && (long)f->body.len >= f->content_length;
    }
    size_t pos = 0;
    int complete = 0;
    for (;;) {
        if (f->chunk_left == -1) {                       /* size line */
            char *nl = memchr(f->in.data + pos, '\n', f->in.len - pos);
            if (!nl) break;
            long size = strtol(f->in.data + pos, 0, 16);
            pos = nl - f->in.data + 1;
            if (size <= 0) { complete = 1; break; }      /* last chunk (trailers are ignored) */
            f->chunk_left = size;
        } else if (f->chunk_left == -2) {                /* CRLF after the data */
            char *nl = memchr(f->in.data + pos, '\n', f->in.len - pos);
            if (!nl) break;
            pos = nl - f->in.data + 1;
            f->chunk_left = -1;
        } else {
            size_t have = f->in.len - pos;
            if (!have) break;
            size_t take = have < (size_t)f->chunk_left ? have : (size_t)f->chunk_left;
            if (f->body.len + take > MAX_BODY) return -1;
            buf_add(&f->body, f->in.data + pos, take);
            pos += take;
            f->chunk_left -= (long)take;
            if (!f->chunk_left) f->chunk_left = -2;
        }
    }
    if (pos) {
        memmove(f->in.data, f->in.data + pos, f->in.len - pos);
        f->in.len -= pos;
    }
    return complete;
}

static void finish(Fetch *f, int conn_reusable) {
    /* redirect? */
    if (f->status >= 300 && f->status < 400 && f->status != 304 && f->location[0]) {
        if (conn_reusable && !f->close_after) pool_put(f->conn); else conn_close(f->conn);
        f->conn = 0;
        if (++f->redirects > 10) { fail(f, c_tr("Too many redirects"), 0); return; }
        char next[2048];
        url_resolve(f->url, f->location, next, sizeof(next));
        if (f->method[0]) {                              /* a script's request sent to another site: no cookies there */
            Url nu;
            if (url_parse(next, &nu) || strcmp(nu.host, f->u.host) || strcmp(nu.scheme, f->u.scheme)) f->no_cookies = 1;
        }
        if (f->status == 303 || ((f->status == 301 || f->status == 302) && f->post)) {
            free(f->post); f->post = 0;
            if (f->method[0]) snprintf(f->method, sizeof(f->method), "GET");
        }
        begin(f, next);
        return;
    }
    if (conn_reusable && !f->close_after) pool_put(f->conn);
    else conn_close(f->conn);
    f->conn = 0;
    if (f->gzip || f->deflate) {
        size_t n = 0;
        unsigned char *d = f->gzip ? c_inflate_gzip((unsigned char *)f->body.data, f->body.len, &n)
                                   : c_inflate_zlib((unsigned char *)f->body.data, f->body.len, &n);
        if (d) {
            buf_free(&f->body);
            f->body.data = (char *)d;
            f->body.len = f->body.cap = n;
        }
    }
    buf_addc(&f->body, 0);                              /* NUL at the end (not counted) */
    f->body.len--;
    f->state = F_DONE;
    f->done_ok = 1;
}

/* a reused connection that turned out to be closed: try again on a new one */
static int retry_fresh(Fetch *f) {
    if (!f->reused || f->status) return 0;
    conn_close(f->conn);
    f->conn = 0;
    f->reused = 0;
    f->in.len = 0;
    f->state = F_DNS;
    return 1;
}

/* the steps of fetch_pump, one per state: each returns PUMP_ON to go on with the next step at once,
   else what fetch_pump returns (0 = ask again later, 1 = done) */
#define PUMP_ON (-1)

static int pump_dns(Fetch *f, uint64_t now) {
    int r = c_dns_lookup(f->u.host, &f->ip, 1);
    if (r == 0) { f->state = F_CONNECT; return PUMP_ON; }
    if (r == -C_ENOENT) { fail(f, c_tr("The name %s does not exist (the DNS server said no, or did not answer 4 times)"), f->u.host); return 1; }
    if (r == -C_ENETUNREACH) { fail(f, c_tr("There is no network connection (DNS for %s)"), f->u.host); return 1; }
    if (r != -C_ETIMEDOUT && r < 0) { fail_code(f, c_tr("Looking up the name failed"), r); return 1; }
    if (now - f->last_activity > 12000) { fail(f, c_tr("The DNS server did not answer for %s within 12 seconds"), f->u.host); return 1; }
    return 0;                                   /* the answer is on its way: ask again later */
}

static int pump_connect(Fetch *f, uint64_t now) {
    int s = c_tcp_connect(f->ip, f->u.port, 10000);
    if (s < 0) {
        char what[300];
        snprintf(what, sizeof(what), c_tr("Could not connect to %s"), f->u.host);
        fail_code(f, what, s);
        return 1;
    }
    Conn *c = calloc(1, sizeof(Conn));
    if (!c) { c_tcp_close(s); fail(f, c_tr("Out of memory"), 0); return 1; }
    c->sock = s;
    conn_key(&f->u, c->key, sizeof(c->key));
    f->conn = c;
    f->last_activity = now;
    if (!strcmp(f->u.scheme, "https")) {
        c->tls = tls_new(s, f->u.host);
        if (!c->tls) { fail(f, c_tr("Secure connection (HTTPS) is not available"), 0); return 1; }
        f->state = F_HANDSHAKE;
    } else f->state = F_SEND;
    return PUMP_ON;
}

static int pump_handshake(Fetch *f, uint64_t now) {
    int r = tls_handshake(f->conn->tls);
    if (r > 0) { f->state = F_SEND; f->last_activity = now; return PUMP_ON; }
    if (r < 0) { fail(f, "%s", tls_error(f->conn->tls)); return 1; }
    if (now - f->last_activity > IDLE_TIMEOUT) { fail(f, c_tr("TLS handshake with %s: no answer for 25 seconds"), f->u.host); return 1; }
    return 0;
}

static int pump_send(Fetch *f, uint64_t now) {
    if (send_request(f) < 0) {
        if (retry_fresh(f)) return PUMP_ON;
        fail(f, c_tr("Could not send the request to %s"), f->u.host);
        return 1;
    }
    f->state = F_HEAD;
    f->last_activity = now;
    return PUMP_ON;
}

/* F_HEAD, F_BODY: what came, the head once it is complete, then the body */
static int pump_receive(Fetch *f, uint64_t now) {
    char tmp[16384];
    int n = conn_recv(f->conn, tmp, sizeof(tmp));
    if (n > 0) {
        buf_add(&f->in, tmp, n);
        f->last_activity = now;
    } else if (n == 0) {
        if (now - f->last_activity > IDLE_TIMEOUT) {
            char what[300];
            snprintf(what, sizeof(what), c_tr("%s stopped sending for 25 seconds (%lu bytes came)"), f->u.host, (unsigned long)(f->body.len + f->in.len));
            fail(f, "%s", what);
            return 1;
        }
        return 0;
    } else {
        /* closed (or error) */
        if (f->state == F_HEAD) {
            if (retry_fresh(f)) return PUMP_ON;
            if (n < -1 && f->conn->tls) { fail(f, "%s", tls_error(f->conn->tls)); return 1; }
            fail(f, c_tr("%s closed the connection without an answer"), f->u.host);
            return 1;
        }
        take_body(f);
        if (f->chunked || (f->content_length >= 0 && (long)f->body.len < f->content_length)) {
            /* cut off: show what came (like browsers do) */
        }
        finish(f, 0);
        return f->state == F_DONE || f->state == F_ERROR;
    }
    if (f->state == F_HEAD) {
        char *end = 0;
        for (size_t i = 3; i < f->in.len; i++)
            if (f->in.data[i] == '\n' && f->in.data[i - 1] == '\r' && f->in.data[i - 2] == '\n' && f->in.data[i - 3] == '\r') { end = f->in.data + i + 1; break; }
        if (!end) {
            if (f->in.len > 256 * 1024) { fail(f, c_tr("The answer from %s is broken"), f->u.host); return 1; }
            return PUMP_ON;
        }
        size_t hl = end - f->in.data;
        if (parse_head(f, hl) < 0) { fail(f, c_tr("The answer from %s is broken"), f->u.host); return 1; }
        memmove(f->in.data, end, f->in.len - hl);
        f->in.len -= hl;
        if (f->status == 100) { f->status = 0; return PUMP_ON; }   /* "Continue": the real answer follows */
        f->state = F_BODY;
    }
    int r = take_body(f);
    if (r < 0) { fail(f, c_tr("The file is too big"), 0); return 1; }
    if (r) { finish(f, 1); if (f->state == F_DONE || f->state == F_ERROR) return 1; }
    return PUMP_ON;
}

int fetch_pump(Fetch *f) {
    if (!f) return 1;
    for (int steps = 0; steps < 64; steps++) {
        uint64_t now = c_millis();
        if (!f->started) f->started = now;
        if (f->state != f->last_state || !f->step_started) { f->last_state = f->state; f->step_started = now; }
        int r = PUMP_ON;
        switch (f->state) {
        case F_DONE: case F_ERROR: return 1;
        case F_DNS: r = pump_dns(f, now); break;
        case F_CONNECT: r = pump_connect(f, now); break;
        case F_HANDSHAKE: r = pump_handshake(f, now); break;
        case F_SEND: r = pump_send(f, now); break;
        case F_HEAD: case F_BODY: r = pump_receive(f, now); break;
        }
        if (r != PUMP_ON) return r;
    }
    return 0;
}

int fetch_done(const Fetch *f) { return f->state == F_DONE || f->state == F_ERROR; }
int fetch_ok(const Fetch *f) { return f->state == F_DONE; }
int fetch_status(const Fetch *f) { return f->status; }
const char *fetch_error(const Fetch *f) { return f->error; }
const char *fetch_detail(const Fetch *f) { return f->detail; }
const char *fetch_url(const Fetch *f) { return f->url; }
const char *fetch_type(const Fetch *f) { return f->content_type; }
const char *fetch_host(const Fetch *f) { return f->u.host; }
int fetch_connecting(const Fetch *f) { return f->state < F_SEND; }
char *fetch_body(Fetch *f, size_t *len) { *len = f->body.len; return f->body.data; }
/* take the body away from the fetch (the caller frees it) */
char *fetch_take_body(Fetch *f, size_t *len) {
    char *d = f->body.data;
    *len = f->body.len;
    f->body.data = 0;
    f->body.len = f->body.cap = 0;
    return d;
}
