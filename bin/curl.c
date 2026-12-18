/* curl -- fetch a page or a file (http)
   (it was part of the Terminal; now its own program, so it works over SSH and in pipes too) */
#include "common.h"
#include <time.h>
#include <ctype.h>
#include <strings.h>

static int argc_;
static char **argv_;

static void b_curl(void) {
    char host[128], path[512], req[800], save[300] = "";
    const char *u = 0;
    unsigned ip;
    int port = 80, h, n, total = 0, body = 0, i, ll = 0, hl = 0, status = 0;
    long long got = 0;
    FILE *fp = 0;
    static char buf[16384], line[1024], hdr[4096];
    for (i = 1; i < argc_; i++) {
        if (!strcmp(argv_[i], "-o") && i + 1 < argc_) full_path(argv_[++i], save, sizeof(save));
        else if (!strcmp(argv_[i], "-O")) save[0] = 1;
        else u = argv_[i];
    }
    if (!u) { out(COL_ERROR, "curl: which address? e.g. curl http://example.com  (save: curl -o name http://...)"); return; }
    if (!strncmp(u, "https://", 8)) { out(COL_ERROR, "https needs encryption: that comes with the browser"); return; }
    if (!strncmp(u, "http://", 7)) u += 7;
    for (i = 0; *u && *u != '/' && *u != ':' && i < 127; u++) host[i++] = *u;
    host[i] = 0;
    if (*u == ':') { port = atoi(u + 1); while (*u && *u != '/') u++; }
    snprintf(path, sizeof(path), "%s", *u ? u : "/");
    if (save[0] == 1) {                                  /* -O: name from the address */
        const char *nm = strrchr(path, '/');
        nm = nm && nm[1] ? nm + 1 : "download";
        full_path(nm, save, sizeof(save));
    }
    if (!net_resolve(host, &ip)) return;
    fflush(stdout);
    h = c_tcp_connect(ip, port, 8000);
    if (h < 0) { out(COL_ERROR, "could not connect to %s:%d (%s)", host, port, h == -C_ECONNREFUSED ? "refused" : "no answer"); return; }
    snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: Colibri-curl/1.0\r\nAccept: */*\r\nConnection: close\r\n\r\n", path, host);
    if (c_tcp_send(h, req, (int)strlen(req)) < 0) { out(COL_ERROR, "the connection broke"); c_tcp_close(h); return; }
    while ((n = c_tcp_recv(h, buf, sizeof(buf), 8000)) > 0) {
        int start = 0;
        total += n;
        if (!body) {                                    /* the head: up to the empty line */
            for (i = 0; i < n && !body; i++) {
                if (hl < (int)sizeof(hdr) - 1) hdr[hl++] = buf[i];
                if (hl >= 4 && !memcmp(hdr + hl - 4, "\r\n\r\n", 4)) { body = 1; start = i + 1; }
                else if (hl >= 2 && !memcmp(hdr + hl - 2, "\n\n", 2)) { body = 1; start = i + 1; }
            }
            if (!body) continue;
            hdr[hl] = 0;
            { const char *sp = strchr(hdr, ' '); status = sp ? atoi(sp + 1) : 0; }
            if (status >= 300 && status < 400) {
                char *loc = strstr(hdr, "\nLocation:");
                if (!loc) loc = strstr(hdr, "\nlocation:");
                if (loc) { char *e = strchr(loc + 1, '\r'); if (e) *e = 0; out(COL_YELLOW, "moved to:%s", loc + 10); }
            } else if (status != 200) out(COL_ERROR, "the server says: %d", status);
            if (save[0]) {
                if (status != 200) break;
                fp = fopen(save, "wb");
                if (!fp) { out(COL_ERROR, "cannot write %s", save); break; }
            }
        }
        if (fp) { fwrite(buf + start, 1, n - start, fp); got += n - start; continue; }
        for (i = start; i < n; i++) {
            char ch = buf[i];
            if (ch == '\r') continue;
            if (ch == '\n' || ll >= (int)sizeof(line) - 1) {
                line[ll] = 0;
                out(COL_TEXT, "%s", line);
                ll = 0;
                continue;
            }
            if (ch == '\t') ch = ' ';
            line[ll++] = ch;
        }
    }
    if (ll && !fp) { line[ll] = 0; out(COL_TEXT, "%s", line); }
    c_tcp_close(h);
    if (n == 0) out(COL_ERROR, "(the server stopped answering)");
    if (fp) {
        fclose(fp);
        out(COL_GREEN, "saved %s (%lld bytes)", save, got);
        if (strlen(save) > 8 && !strcasecmp(save + strlen(save) - 8, ".colibri")) out(COL_DIM, "install it: start %s", save);
    } else out(COL_DIM, "%d bytes received", total);
}

int main(int argc, char **argv) {
    cmd_start(argc, argv);
    argc_ = argc;
    argv_ = argv;
    b_curl();
    return out_failed;
}
