/* Colibri SDK -- JSON (glTF models, settings of programs, answers of web services) and reading numbers
   out of text that has no 0 at its end.

   The whole text becomes a tree in one piece of memory: c_json_free frees it all. Asking for something
   that is not there gives an empty node (C_JSON_NONE), never 0, so questions can be chained:
   c_json_num(c_json_at(c_json_get(root, "scale"), 1), 1) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"

#define DEEPEST 256                     /* lists in lists ...: more is surely broken (or meant to break us) */

/* --- Numbers ---------------------------------------------------------------------------------------- */
double c_number_read(const char *s, const char *end, const char **after) {
    const char *p = s, *digits;
    double v = 0, f = 1;
    int neg = 0, ex = 0, exneg = 0;
    if (p < end && (*p == '-' || *p == '+')) neg = *p++ == '-';
    digits = p;
    while (p < end && *p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    if (p < end && *p == '.') { p++; while (p < end && *p >= '0' && *p <= '9') { f /= 10; v += (*p++ - '0') * f; } }
    if (p == digits || (p == digits + 1 && *digits == '.')) { if (after) *after = s; return 0; }
    if (p < end && (*p == 'e' || *p == 'E')) {
        const char *e = p + 1;
        if (e < end && (*e == '-' || *e == '+')) exneg = *e++ == '-';
        if (e < end && *e >= '0' && *e <= '9') {
            while (e < end && *e >= '0' && *e <= '9') { if (ex < 400) ex = ex * 10 + (*e - '0'); e++; }
            p = e;
            if (ex > 400) ex = 400;
            for (double m = 10; ex; ex >>= 1, m *= m) if (ex & 1) v = exneg ? v / m : v * m;
        }
    }
    if (after) *after = p;
    return neg ? -v : v;
}

/* --- The tree --------------------------------------------------------------------------------------- */
typedef struct Block { struct Block *next; size_t used, size; } Block;
struct CJsonDoc { Block *blocks; };

static const CJson none = {C_JSON_NONE, 0, 0, "", 0, 0};

typedef struct { const char *s, *e; Block *b; int deep; const char *why; } P;

static void *take(P *p, size_t n) {
    Block *b = p->b;
    n = (n + 15) & ~(size_t)15;
    if (!b || b->used + n > b->size) {
        size_t size = n > 65536 ? n : 65536;
        Block *k = malloc(sizeof(Block) + size);
        if (!k) { p->why = "There is not enough memory for it."; return 0; }
        k->next = b; k->used = 0; k->size = size;
        p->b = b = k;
    }
    b->used += n;
    return (char *)(b + 1) + b->used - n;
}

static void space(P *p) { while (p->s < p->e && (*p->s == ' ' || *p->s == '\t' || *p->s == '\n' || *p->s == '\r')) p->s++; }

static int hex4(const char *s, const char *e) {
    int v = 0;
    if (e - s < 4) return -1;
    for (int i = 0; i < 4; i++) {
        int c = s[i], d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
        if (d < 0) return -1;
        v = v << 4 | d;
    }
    return v;
}

static const char *text(P *p, int *len) {          /* p->s at the opening " */
    const char *a = ++p->s;
    char *out, *o;
    while (p->s < p->e && *p->s != '"') p->s += *p->s == '\\' ? 2 : 1;
    if (p->s >= p->e) { p->why = "A text has no end."; return 0; }
    if (!(o = out = take(p, (size_t)(p->s - a) + 1))) return 0;
    for (const char *c = a; c < p->s; c++) {
        if (*c != '\\') { *o++ = *c; continue; }
        switch (*++c) {
        case 'n': *o++ = '\n'; break;
        case 't': *o++ = '\t'; break;
        case 'r': *o++ = '\r'; break;
        case 'b': *o++ = '\b'; break;
        case 'f': *o++ = '\f'; break;
        case 'u': {
            int u = hex4(c + 1, p->s);
            if (u < 0) { p->why = "A text has a broken \\u."; return 0; }
            c += 4;
            if (u >= 0xD800 && u < 0xDC00 && p->s - c > 6 && c[1] == '\\' && c[2] == 'u') {     /* two halves of one character */
                int low = hex4(c + 3, p->s);
                if (low >= 0xDC00 && low < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00); c += 6; }
            }
            if (u >= 0xD800 && u < 0xE000) u = 0xFFFD;
            o += c_utf8_encode(o, u ? u : 0xFFFD);                     /* (a 0 inside would end the text early) */
            break;
        }
        default: *o++ = *c;                                 /* \" \\ \/ */
        }
    }
    *o = 0;
    p->s++;
    *len = (int)(o - out);
    return out;
}

static int value(P *p, CJson *v);

/* a list or an object: first on a list of their own, then into one piece */
typedef struct Item { struct Item *next; CJson v; const char *key; } Item;
static int many(P *p, CJson *v, int object) {
    Item *first = 0, *last = 0;
    int n = 0;
    p->s++;
    if (++p->deep > DEEPEST) { p->why = "It is nested too deeply."; return 0; }
    space(p);
    if (p->s < p->e && *p->s == (object ? '}' : ']')) p->s++;
    else for (;;) {
        Item *it = take(p, sizeof(Item));
        int len;
        if (!it) return 0;
        memset(it, 0, sizeof(*it));
        space(p);
        if (object) {
            if (p->s >= p->e || *p->s != '"') { p->why = "A name is missing in an object."; return 0; }
            if (!(it->key = text(p, &len))) return 0;
            space(p);
            if (p->s >= p->e || *p->s != ':') { p->why = "A : is missing in an object."; return 0; }
            p->s++;
        }
        if (!value(p, &it->v)) return 0;
        if (last) last->next = it; else first = it;
        last = it;
        if (++n > 50000000) { p->why = "It has too many parts."; return 0; }
        space(p);
        if (p->s < p->e && *p->s == ',') { p->s++; continue; }
        if (p->s < p->e && *p->s == (object ? '}' : ']')) { p->s++; break; }
        p->why = object ? "A , or } is missing." : "A , or ] is missing.";
        return 0;
    }
    p->deep--;
    v->type = object ? C_JSON_OBJECT : C_JSON_LIST;
    v->n = n;
    if (n) {
        if (!(v->items = take(p, (size_t)n * sizeof(CJson)))) return 0;
        if (object && !(v->keys = take(p, (size_t)n * sizeof(char *)))) return 0;
        n = 0;
        for (Item *it = first; it; it = it->next, n++) { v->items[n] = it->v; if (object) v->keys[n] = it->key; }
    }
    return 1;
}

static int word(P *p, const char *w) {
    size_t l = strlen(w);
    if ((size_t)(p->e - p->s) < l || memcmp(p->s, w, l)) return 0;
    p->s += l;
    return 1;
}

static int value(P *p, CJson *v) {
    space(p);
    *v = none;
    if (p->s >= p->e) { p->why = "It ends too early."; return 0; }
    switch (*p->s) {
    case '{': return many(p, v, 1);
    case '[': return many(p, v, 0);
    case '"': v->type = C_JSON_TEXT; return (v->text = text(p, &v->n)) != 0;
    case 't': if (word(p, "true")) { v->type = C_JSON_TRUE; v->num = 1; return 1; } break;
    case 'f': if (word(p, "false")) { v->type = C_JSON_FALSE; return 1; } break;
    case 'n': if (word(p, "null")) { v->type = C_JSON_NULL; return 1; } break;
    default: {
        const char *after;
        v->num = c_number_read(p->s, p->e, &after);
        if (after != p->s) { v->type = C_JSON_NUMBER; p->s = after; return 1; }
    }
    }
    p->why = "Something in it is not JSON.";
    return 0;
}

CJson *c_json_parse(const char *s, size_t n, char *why, int max) {
    P p = {s, s + n, 0, 0, 0};
    CJson *root;
    struct CJsonDoc *doc;
    if (n >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) p.s += 3;
    doc = take(&p, sizeof(*doc));
    root = take(&p, sizeof(CJson));
    if (doc && root && value(&p, root)) {
        space(&p);
        if (p.s == p.e) { doc->blocks = p.b; root->doc = doc; return root; }
        p.why = "Something follows after its end.";
    }
    if (why && max > 0) snprintf(why, (size_t)max, "%s", p.why ? p.why : "There is not enough memory for it.");
    while (p.b) { Block *k = p.b->next; free(p.b); p.b = k; }
    return 0;
}

void c_json_free(CJson *root) {
    Block *b;
    if (!root || !root->doc) return;
    b = root->doc->blocks;
    while (b) { Block *k = b->next; free(b); b = k; }
}

const CJson *c_json_get(const CJson *o, const char *key) {
    if (o && o->type == C_JSON_OBJECT)
        for (int i = o->n - 1; i >= 0; i--) if (!strcmp(o->keys[i], key)) return &o->items[i];     /* (the last one counts, as in JavaScript) */
    return &none;
}
const CJson *c_json_at(const CJson *a, int i) { return a && (a->type == C_JSON_LIST || a->type == C_JSON_OBJECT) && i >= 0 && i < a->n ? &a->items[i] : &none; }
int c_json_count(const CJson *a) { return a && (a->type == C_JSON_LIST || a->type == C_JSON_OBJECT) ? a->n : 0; }
double c_json_num(const CJson *o, double otherwise) { return o && (o->type == C_JSON_NUMBER || o->type == C_JSON_TRUE || o->type == C_JSON_FALSE) ? o->num : otherwise; }
const char *c_json_text(const CJson *o) { return o && o->type == C_JSON_TEXT ? o->text : ""; }

