/* Browser -- small helpers: memory arenas, strings.
   (Buffers and URLs are the SDK's now: c_buf_*, c_url_* in sdk/lib/url.c.) */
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

