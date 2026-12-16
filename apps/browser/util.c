/* Browser -- small helpers: memory arenas, buffers, strings, URLs. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "browser.h"

/* --- Arena: many small pieces, freed all at once ----------------------------
   (the system malloc walks a list for every request: far too slow for the
   100 000 little things a web page is made of) */
struct ArenaBlock {
    ArenaBlock *next;
    size_t size, used;
    /* data follows */
};

void *arena_alloc(Arena *a, size_t n) {
    ArenaBlock *b = a->head;
    n = (n + 7) & ~(size_t)7;
    if (!b || b->used + n > b->size) {
        size_t size = n > 256 * 1024 ? n : 256 * 1024;
        b = malloc(sizeof(ArenaBlock) + size);
        if (!b) return 0;
        b->size = size;
        b->used = 0;
        b->next = a->head;
        a->head = b;
    }
    void *p = (char *)(b + 1) + b->used;
    b->used += n;
    a->used_total += n;
    memset(p, 0, n);
    return p;
}

char *arena_strndup(Arena *a, const char *s, size_t n) {
    char *p = arena_alloc(a, n + 1);
    if (!p) return 0;
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}
char *arena_strdup(Arena *a, const char *s) { return arena_strndup(a, s, strlen(s)); }

void arena_free(Arena *a) {
    ArenaBlock *b = a->head;
    while (b) {
        ArenaBlock *n = b->next;
        free(b);
        b = n;
    }
    a->head = 0;
    a->used_total = 0;
}

/* --- Growable buffer --------------------------------------------------------- */
void buf_add(Buf *b, const void *p, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 256;
        while (cap < b->len + n + 1) cap *= 2;
        char *d = realloc(b->data, cap);
        if (!d) return;
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
    b->data[b->len] = 0;
}
void buf_addc(Buf *b, char c) { buf_add(b, &c, 1); }
void buf_adds(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
void buf_free(Buf *b) { free(b->data); b->data = 0; b->len = b->cap = 0; }

/* --- Strings ----------------------------------------------------------------- */
int str_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}
int str_ieqn(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!a[i]) return 0;
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    }
    return 1;
}
const char *str_istr(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++) if (str_ieqn(hay, needle, n)) return hay;
    return 0;
}
void str_lower(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }
char *str_trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

/* --- URLs -------------------------------------------------------------------- */
int url_parse(const char *s, Url *u) {
    memset(u, 0, sizeof(*u));
    while (isspace((unsigned char)*s)) s++;
    const char *colon = strchr(s, ':');
    const char *slash = strchr(s, '/');
    if (!colon || (slash && slash < colon)) return -1;
    size_t sl = colon - s;
    if (sl == 0 || sl >= sizeof(u->scheme)) return -1;
    for (size_t i = 0; i < sl; i++) {
        if (!isalnum((unsigned char)s[i]) && s[i] != '+' && s[i] != '-' && s[i] != '.') return -1;
        u->scheme[i] = (char)tolower((unsigned char)s[i]);
    }
    s = colon + 1;
    if (!strcmp(u->scheme, "file") || !strcmp(u->scheme, "about") || !strcmp(u->scheme, "data")) {
        if (!strcmp(u->scheme, "file")) while (s[0] == '/' && s[1] == '/') s++;   /* file:///x -> /x */
        const char *hash = strchr(s, '#');
        size_t pl = hash ? (size_t)(hash - s) : strlen(s);
        if (pl >= sizeof(u->path)) pl = sizeof(u->path) - 1;
        memcpy(u->path, s, pl);
        if (hash) snprintf(u->fragment, sizeof(u->fragment), "%s", hash + 1);
        return 0;
    }
    if (s[0] != '/' || s[1] != '/') return -1;
    s += 2;
    size_t hl = strcspn(s, "/?#");
    const char *at = memchr(s, '@', hl);         /* user:pass@ -- ignored */
    if (at) { hl -= at + 1 - s; s = at + 1; }
    const char *pc = 0;
    if (s[0] == '[') {                            /* [ipv6]:port */
        const char *e = memchr(s, ']', hl);
        if (e && e + 1 < s + hl && e[1] == ':') pc = e + 1;
    } else pc = memchr(s, ':', hl);
    size_t namel = pc ? (size_t)(pc - s) : hl;
    if (namel == 0 || namel >= sizeof(u->host)) return -1;
    for (size_t i = 0; i < namel; i++) u->host[i] = (char)tolower((unsigned char)s[i]);
    u->port = pc ? atoi(pc + 1) : 0;
    if (!u->port) u->port = !strcmp(u->scheme, "https") ? 443 : 80;
    s += hl;
    const char *hash = strchr(s, '#');
    size_t pl = hash ? (size_t)(hash - s) : strlen(s);
    if (pl + 2 >= sizeof(u->path)) pl = sizeof(u->path) - 2;
    if (s[0] != '/') { u->path[0] = '/'; memcpy(u->path + 1, s, pl); }
    else memcpy(u->path, s, pl);
    if (hash) snprintf(u->fragment, sizeof(u->fragment), "%s", hash + 1);
    return 0;
}

void url_format(const Url *u, char *out, int max) {
    if (!strcmp(u->scheme, "file") || !strcmp(u->scheme, "about") || !strcmp(u->scheme, "data"))
        snprintf(out, max, "%s:%s%s%s", u->scheme, !strcmp(u->scheme, "file") ? "//" : "", u->path, "");
    else {
        int def = (!strcmp(u->scheme, "https") && u->port == 443) || (!strcmp(u->scheme, "http") && u->port == 80);
        if (def) snprintf(out, max, "%s://%s%s", u->scheme, u->host, u->path);
        else snprintf(out, max, "%s://%s:%d%s", u->scheme, u->host, u->port, u->path);
    }
    if (u->fragment[0]) {
        int n = (int)strlen(out);
        snprintf(out + n, max - n, "#%s", u->fragment);
    }
}

/* remove "." and ".." from a path (the part before '?') */
static void normalize_path(char *path) {
    char *q = strchr(path, '?');
    char query[2048] = "";
    if (q) { snprintf(query, sizeof(query), "%s", q); *q = 0; }
    char *segs[256];
    int n = 0, trailing = 0;
    char copy[2048];
    snprintf(copy, sizeof(copy), "%s", path);
    size_t L = strlen(copy);
    if (L && copy[L - 1] == '/') trailing = 1;
    for (char *t = strtok(copy, "/"); t && n < 256; t = strtok(0, "/")) {
        if (!strcmp(t, ".")) { trailing = 1; continue; }
        if (!strcmp(t, "..")) { if (n) n--; trailing = 1; continue; }
        segs[n++] = t;
        trailing = 0;
    }
    if (L && copy[0] == 0) { }
    char out[2048];
    int o = 0;
    out[0] = 0;
    for (int i = 0; i < n; i++) o += snprintf(out + o, sizeof(out) - o, "/%s", segs[i]);
    if (!n || trailing || (L && path[L - 1] == '/')) {
        if (o == 0 || out[o - 1] != '/') o += snprintf(out + o, sizeof(out) - o, "/");
    }
    snprintf(path, 2048, "%s%s", out, query);
}

void url_resolve(const char *base, const char *ref, char *out, int max) {
    Url b, r;
    while (isspace((unsigned char)*ref)) ref++;
    char clean[2048];
    {   /* drop tabs/newlines inside, trailing spaces */
        int o = 0;
        for (const char *p = ref; *p && o < (int)sizeof(clean) - 1; p++)
            if (*p != '\n' && *p != '\r' && *p != '\t') clean[o++] = *p;
        while (o && clean[o - 1] == ' ') o--;
        clean[o] = 0;
        ref = clean;
    }
    if (url_parse(ref, &r) == 0) { url_format(&r, out, max); return; }
    if (url_parse(base, &b) != 0) { snprintf(out, max, "%s", ref); return; }
    b.fragment[0] = 0;
    if (ref[0] == '/' && ref[1] == '/') {            /* //host/path */
        char tmp[2300];
        snprintf(tmp, sizeof(tmp), "%s:%s", b.scheme, ref);
        if (url_parse(tmp, &r) == 0) url_format(&r, out, max);
        else snprintf(out, max, "%s", tmp);
        return;
    }
    if (ref[0] == '#') {
        snprintf(b.fragment, sizeof(b.fragment), "%s", ref + 1);
        url_format(&b, out, max);
        return;
    }
    char frag[256] = "";
    char rel[2048];
    snprintf(rel, sizeof(rel), "%s", ref);
    char *h = strchr(rel, '#');
    if (h) { snprintf(frag, sizeof(frag), "%s", h + 1); *h = 0; }
    if (rel[0] == '?') {
        char *q = strchr(b.path, '?');
        if (q) *q = 0;
        size_t L = strlen(b.path);
        snprintf(b.path + L, sizeof(b.path) - L, "%s", rel);
    } else if (rel[0] == '/') {
        snprintf(b.path, sizeof(b.path), "%s", rel);
    } else if (rel[0]) {
        char *q = strchr(b.path, '?');
        if (q) *q = 0;
        char *ls = strrchr(b.path, '/');
        if (ls) ls[1] = 0; else strcpy(b.path, "/");
        size_t L = strlen(b.path);
        snprintf(b.path + L, sizeof(b.path) - L, "%s", rel);
    }
    normalize_path(b.path);
    snprintf(b.fragment, sizeof(b.fragment), "%s", frag);
    url_format(&b, out, max);
}

void url_encode_component(const char *s, Buf *out) {
    static const char hex[] = "0123456789ABCDEF";
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') buf_addc(out, (char)c);
        else if (c == ' ') buf_addc(out, '+');
        else { char t[3] = {'%', hex[c >> 4], hex[c & 15]}; buf_add(out, t, 3); }
    }
}
