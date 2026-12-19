/* Host test: the SDK's c_fetch functions (sdk/lib/fetch.c) done with curl (blocking), for js.c on the Mac. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../browser.h"

struct CFetch {
    char url[2048], method[16];
    char *headers, *body;
    size_t body_len;
    CBuf out, head;
    int status, done;
};

CFetch *c_fetch_request(const char *method, const char *url, const char *headers, const char *body, size_t len, const char *type) {
    CFetch *f = calloc(1, sizeof(CFetch));
    snprintf(f->url, sizeof(f->url), "%s", url);
    snprintf(f->method, sizeof(f->method), "%s", method ? method : "GET");
    f->headers = strdup(headers ? headers : "");
    if (body) { f->body = malloc(len + 1); memcpy(f->body, body, len); f->body_len = len; }
    (void)type;
    return f;
}
CFetch *c_fetch_start(const char *url) { return c_fetch_request("GET", url, 0, 0, 0, 0); }
void c_fetch_no_cookies(CFetch *f) { (void)f; }

int c_fetch_pump(CFetch *f) {
    if (f->done) return 1;
    f->done = 1;
    if (getenv("NONET")) { f->status = 0; return 1; }
    char hf[64], bf[64];
    snprintf(hf, sizeof(hf), "/tmp/bt/fh_%p", (void *)f);
    snprintf(bf, sizeof(bf), "/tmp/bt/fb_%p", (void *)f);
    if (f->body) { FILE *o = fopen(bf, "wb"); fwrite(f->body, 1, f->body_len, o); fclose(o); }
    CBuf cmd = {0};
    char tmp[4096];
    snprintf(tmp, sizeof(tmp), "mkdir -p /tmp/bt; curl -sL --compressed --max-time 20 -A 'Mozilla/5.0' -X %s -D %s %s%s ", f->method, hf, f->body ? "--data-binary @" : "", f->body ? bf : "");
    c_buf_adds(&cmd, tmp);
    char *h = f->headers;
    while (h && *h) {
        char *e = strstr(h, "\r\n");
        if (!e) break;
        c_buf_adds(&cmd, "-H '");
        c_buf_add(&cmd, h, e - h);
        c_buf_adds(&cmd, "' ");
        h = e + 2;
    }
    c_buf_adds(&cmd, "'");
    c_buf_adds(&cmd, f->url);
    c_buf_adds(&cmd, "'");
    c_buf_addc(&cmd, 0);
    FILE *p = popen(cmd.data, "r");
    c_buf_free(&cmd);
    size_t k;
    while (p && (k = fread(tmp, 1, sizeof(tmp), p)) > 0) c_buf_add(&f->out, tmp, k);
    if (p) pclose(p);
    FILE *hd = fopen(hf, "rb");
    while (hd && (k = fread(tmp, 1, sizeof(tmp), hd)) > 0) c_buf_add(&f->head, tmp, k);
    if (hd) fclose(hd);
    c_buf_addc(&f->head, 0);
    /* the last status line (after redirects) */
    char *last = f->head.data, *s = f->head.data;
    while ((s = strstr(s, "HTTP/"))) { last = s; s += 5; }
    if (last && !strncmp(last, "HTTP/", 5)) { char *sp = strchr(last, ' '); f->status = sp ? atoi(sp + 1) : 0; }
    memmove(f->head.data, last, strlen(last) + 1);
    char *nl = strstr(f->head.data, "\r\n");
    if (nl) memmove(f->head.data, nl + 2, strlen(nl + 2) + 1);
    for (char *c = f->head.data; *c && *c != '\n'; ) {     /* names to small letters */
        char *colon = strchr(c, ':'), *eol = strchr(c, '\n');
        if (colon && (!eol || colon < eol)) for (char *x = c; x < colon; x++) *x = (char)tolower((unsigned char)*x);
        c = eol ? eol + 1 : c + strlen(c);
    }
    c_buf_addc(&f->out, 0);
    f->out.len--;
    remove(hf);
    remove(bf);
    return 1;
}
int c_fetch_done(const CFetch *f) { return f->done; }
int c_fetch_ok(const CFetch *f) { return f->status > 0; }
int c_fetch_status(const CFetch *f) { return f->status; }
const char *c_fetch_error(const CFetch *f) { (void)f; return "network error"; }
const char *c_fetch_url(const CFetch *f) { return f->url; }
const char *c_fetch_headers(const CFetch *f) { return f->head.data ? f->head.data : ""; }
char *c_fetch_body(CFetch *f, size_t *len) { *len = f->out.len; return f->out.data; }
char *c_fetch_take_body(CFetch *f, size_t *len) { char *d = f->out.data; *len = f->out.len; f->out.data = 0; f->out.len = 0; return d; }
void c_fetch_free(CFetch *f) { if (!f) return; free(f->headers); free(f->body); c_buf_free(&f->out); c_buf_free(&f->head); free(f); }
void c_fetch_cookies_for(const char *url, char *out, int max) { (void)url; snprintf(out, max, "%s", getenv("COOKIE") ? getenv("COOKIE") : ""); }
void c_fetch_cookie_set(const char *url, const char *line) { (void)url; fprintf(stderr, "[set-cookie] %s\n", line); }
