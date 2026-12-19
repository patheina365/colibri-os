/* curl -- fetch a page or a file (http and https, through the SDK's c_fetch)
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void print_lines(const char *p, size_t n) {    /* the body as text, line by line */
    static char line[1024];
    int ll = 0;
    for (size_t i = 0; i < n; i++) {
        char ch = p[i];
        if (ch == '\r') continue;
        if (ch == '\n' || ll >= (int)sizeof(line) - 1) {
            line[ll] = 0;
            out(COL_TEXT, "%s", line);
            ll = 0;
            if (ch == '\n') continue;
        }
        line[ll++] = ch == '\t' ? ' ' : ch;
    }
    if (ll) { line[ll] = 0; out(COL_TEXT, "%s", line); }
}

static void b_curl(void) {
    char url[2048], save[300] = "";
    const char *u = 0;
    CFetch *f;
    size_t n;
    char *body;
    int i;
    for (i = 1; i < argc_; i++) {
        if (!strcmp(argv_[i], "-o") && i + 1 < argc_) full_path(argv_[++i], save, sizeof(save));
        else if (!strcmp(argv_[i], "-O")) save[0] = 1;
        else u = argv_[i];
    }
    if (!u) { out(COL_ERROR, "curl: which address? e.g. curl https://example.com  (save: curl -o name https://...)"); return; }
    if (!strstr(u, "://")) snprintf(url, sizeof(url), "http://%s", u);     /* (like curl: no scheme = http) */
    else snprintf(url, sizeof(url), "%s", u);
    fflush(stdout);
    c_fetch_identity("Colibri-curl/2.0", "*/*", 0);
    f = c_fetch_start(url);
    if (!f) { out(COL_ERROR, "curl: out of memory"); return; }
    while (!c_fetch_pump(f)) usleep(5000);            /* redirects are followed, HTTPS checked */
    if (!c_fetch_ok(f)) {
        out(COL_ERROR, "curl: %s", c_fetch_error(f));
        out(COL_DIM, "%s", c_fetch_detail(f));
        c_fetch_free(f);
        return;
    }
    if (c_fetch_status(f) != 200) out(COL_ERROR, "the server says: %d", c_fetch_status(f));
    body = c_fetch_body(f, &n);
    if (save[0] == 1) {                                  /* -O: name from the address (after redirects) */
        CUrl cu;
        const char *nm = 0;
        if (!c_url_parse(c_fetch_url(f), &cu)) {
            char *q = strchr(cu.path, '?');
            if (q) *q = 0;
            nm = strrchr(cu.path, '/');
        }
        full_path(nm && nm[1] ? nm + 1 : "download", save, sizeof(save));
    }
    if (save[0]) {
        FILE *fp;
        if (c_fetch_status(f) != 200) { c_fetch_free(f); return; }
        if (!(fp = fopen(save, "wb"))) { out(COL_ERROR, "cannot write %s", save); c_fetch_free(f); return; }
        fwrite(body, 1, n, fp);
        fclose(fp);
        out(COL_GREEN, "saved %s (%zu bytes)", save, n);
        if (strlen(save) > 8 && !strcasecmp(save + strlen(save) - 8, ".colibri")) out(COL_DIM, "install it: start %s", save);
    } else {
        print_lines(body, n);
        out(COL_DIM, "%zu bytes received", n);
    }
    c_fetch_free(f);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_curl();
    return out_failed;
}
