/* Browser -- JavaScript: QuickJS-ng (js_engine.c) and the page.

   Scripts never get pointers. Every node they see has a number (Node.js_id, an index into
   JsPage.nodes); the natives below ("N" in js_prelude.js) take and give those numbers.
   js_prelude.js builds the DOM objects (Element, document, window, events, timers, fetch)
   on top of them. Nodes stay in the document's arena until the page goes, so a number
   stays valid even after its node was removed from the tree. */
#include "js.h"
#include "../../extern.nosync/quickjs-ng/quickjs.h"
#include <colibri.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma clang diagnostic ignored "-Wc23-extensions"
static const char prelude_src[] = {
#embed "js_prelude.js"
    , 0
};

#define NF_JS_SEEN 8                /* a <script> that is queued or has run */
#define MEM_LIMIT (96u << 20)
/* how long JavaScript may run before it is stopped (a stopped script breaks its page, so not too short:
   on a slow machine big pages need a while to start; a page that runs too long only freezes us that long) */
#define SLICE_SCRIPT 4000           /* ms for a page script, DOMContentLoaded / load, a fetch result */
#define SLICE_EVENT 1000            /* ms for one event handler, one timer, one animation frame */

enum { S_WAIT, S_LOADING, S_READY, S_DONE };
typedef struct {
    Node *n;
    CFetch *f;
    char *src;
    size_t len;
    int state;
    int dynamic;                    /* added by a script: runs when loaded, not in page order */
    char url[1024];
} Script;

typedef struct { int id; CFetch *f; } Req;

struct JsPage {
    JSRuntime *rt;
    JSContext *ctx;
    JSValue ctl;                    /* what the prelude gives back: tick, dispatch, httpDone, ... */
    Document *d;
    char url[2048];
    Node **nodes;
    int nnodes, cap;
    Script *scripts;
    int nscripts, scap;
    Node *current_script;
    int phase;                      /* 0 page scripts, 1 DOMContentLoaded fired, 2 load fired */
    uint64_t load_at;
    Req reqs[16];
    int next_req;
    uint64_t deadline, t0;
    int view_w, view_h, scroll;
    int changes;
    int nav;
    char nav_url[2048];
    Node *submit;
    int scroll_req, scroll_y;
    int wrote;                      /* document.write during the page scripts */
    int depth;                      /* calls into JavaScript in progress */
    int tick_failed;                /* the time limit stopped a timer */
    void (*lay_fn)(void *);         /* lays the page out again now (scripts asking for sizes) */
    void *lay_arg;
    int lay_dirty;                  /* the page changed since the last layout */
    uint64_t lay_spent, lay_window; /* time spent on such layouts in the current second */
};

/* --- Small helpers ------------------------------------------------------------------- */
static JsPage *page(JSContext *ctx) { return JS_GetContextOpaque(ctx); }

static int interrupt(JSContext *ctx, void *opaque) {
    (void)ctx;
    JsPage *p = opaque;
    return c_millis() > p->deadline;
}

static int nid(JsPage *p, Node *n) {
    while (n && (n->flags & NF_PSEUDO)) n = n->parent;   /* ::before / ::after: scripts see the element */
    if (!n) return 0;
    if (n->js_id > 0 && n->js_id <= p->nnodes && p->nodes[n->js_id - 1] == n) return n->js_id;
    if (p->nnodes == p->cap) {
        int nc = p->cap ? p->cap * 2 : 1024;
        Node **nn = realloc(p->nodes, sizeof(Node *) * nc);
        if (!nn) return 0;
        p->nodes = nn;
        p->cap = nc;
    }
    p->nodes[p->nnodes++] = n;
    n->js_id = p->nnodes;
    return n->js_id;
}

static Node *arg_node(JsPage *p, JSContext *ctx, JSValueConst v) {
    int id = 0;
    if (JS_ToInt32(ctx, &id, v) || id < 1 || id > p->nnodes) return 0;
    return p->nodes[id - 1];
}

static JSValue id_val(JsPage *p, JSContext *ctx, Node *n) { return JS_NewInt32(ctx, nid(p, n)); }

static int connected(JsPage *p, Node *n);
/* something changed at n: only a change in the document itself needs a new layout
   (pages build big parts away from the document first, and that is free) */
static void dom_changed(JsPage *p, Node *n) {
    if (n && !connected(p, n)) return;
    p->changes |= JS_CH_DOM;
    p->lay_dirty = 1;
}

/* a script asks for a size or a computed style: like a real browser, lay the page out first
   (at most about a quarter of every second, so a script that keeps changing and measuring cannot freeze us;
   past that it gets the sizes of the last layout) */
static void need_layout(JsPage *p) {
    if (!p->lay_dirty || !p->lay_fn) return;
    uint64_t now = c_millis();
    if (now - p->lay_window > 1000) { p->lay_window = now; p->lay_spent = 0; }
    if (p->lay_spent > 250) return;
    p->lay_dirty = 0;
    p->lay_fn(p->lay_arg);
    uint64_t dt = c_millis() - now;
    p->lay_spent += dt;
    p->deadline += dt;                                  /* the layout is not the script's time */
}

void js_set_layout_hook(JsPage *p, void (*fn)(void *), void *arg) { if (p) { p->lay_fn = fn; p->lay_arg = arg; } }
void js_layout_done(JsPage *p) { if (p) p->lay_dirty = 0; }

static int connected(JsPage *p, Node *n) {
    while (n && n->parent) n = n->parent;
    return n == p->d->root;
}

static int is_comment(const Node *n) { return n->type == N_COMMENT; }
static int is_fragment(const Node *n) { return n->type == N_ELEMENT && n->name && !strcmp(n->name, "#fragment"); }

/* the text of every text node below n (textContent) */
static void all_text(const Node *n, CBuf *b) {
    for (const Node *c = dom_first(n); c; c = dom_next(c)) {
        if (c->type == N_TEXT) c_buf_add(b, c->text, c->text_len);
        else if (c->type == N_ELEMENT && !is_comment(c)) all_text(c, b);
    }
}

static void report(JsPage *p, const char *where) {
    JSValue e = JS_GetException(p->ctx);
    const char *msg = JS_ToCString(p->ctx, e);
    const char *stack = 0;
    if (JS_IsError(e)) {
        JSValue st = JS_GetPropertyStr(p->ctx, e, "stack");
        if (!JS_IsUndefined(st)) stack = JS_ToCString(p->ctx, st);
        JS_FreeValue(p->ctx, st);
    }
    fprintf(stderr, "[js] %s: %.300s\n", where, msg ? msg : "error");
    if (stack && stack[0]) fprintf(stderr, "[js]   %.400s\n", stack);
    if (msg) JS_FreeCString(p->ctx, msg);
    if (stack) JS_FreeCString(p->ctx, stack);
    JS_FreeValue(p->ctx, e);
}

/* promise callbacks after each call into JavaScript */
static void run_jobs(JsPage *p) {
    JSContext *c;
    for (int i = 0; i < 10000; i++) {
        int r = JS_ExecutePendingJob(p->rt, &c);
        if (r == 0) break;
        if (r < 0) report(p, "promise");
        if (c_millis() > p->deadline) break;
    }
}

static void enter(JsPage *p, int ms) {
    if (!p->depth++) {
        p->deadline = c_millis() + ms;
        JS_UpdateStackTop(p->rt);
    }
}

static void leave(JsPage *p) {
    if (!--p->depth) run_jobs(p);
}

/* call ctl.name(args...); returns the result (free it) */
static JSValue call_ctl(JsPage *p, const char *name, int argc, JSValue *argv, int ms) {
    JSValue fn = JS_GetPropertyStr(p->ctx, p->ctl, name);
    enter(p, ms);
    JSValue r = JS_Call(p->ctx, fn, JS_UNDEFINED, argc, argv);
    if (JS_IsException(r)) { report(p, name); r = JS_UNDEFINED; if (!strcmp(name, "tick")) p->tick_failed = 1; }
    leave(p);
    JS_FreeValue(p->ctx, fn);
    for (int i = 0; i < argc; i++) JS_FreeValue(p->ctx, argv[i]);
    return r;
}

/* --- Running scripts ----------------------------------------------------------------- */
static int runnable(const Node *n) {
    const char *type = node_attr(n, "type");
    if (!type || !type[0]) return 1;
    return str_istr(type, "javascript") || str_istr(type, "ecmascript") || str_ieq(type, "text/jscript");
}

static void run_source(JsPage *p, Node *script, const char *src, size_t len, const char *name) {
    if (!src || !len) return;
    char *copy = 0;
    if (src[len]) {                                       /* JS_Eval wants a 0 at the end */
        copy = malloc(len + 1);
        if (!copy) return;
        memcpy(copy, src, len);
        copy[len] = 0;
        src = copy;
    }
    Node *saved = p->current_script;
    p->current_script = script;
    enter(p, SLICE_SCRIPT);
    JSValue r = JS_Eval(p->ctx, src, len, name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) report(p, name);
    JS_FreeValue(p->ctx, r);
    leave(p);
    p->current_script = saved;
    free(copy);
}

static void run_inline(JsPage *p, Node *n) {
    CBuf b = {0};
    for (Node *c = dom_first(n); c; c = dom_next(c)) if (c->type == N_TEXT) c_buf_add(&b, c->text, c->text_len);
    char name[160];
    snprintf(name, sizeof(name), "%.120s (inline)", p->url);
    if (b.len) { c_buf_addc(&b, 0); run_source(p, n, b.data, b.len - 1, name); }
    c_buf_free(&b);
}

static char *read_local(const char *url, size_t *n) {
    CUrl u;
    if (c_url_parse(url, &u)) return 0;
    FILE *f = fopen(u.path, "rb");
    if (!f) return 0;
    CBuf b = {0};
    char tmp[4096];
    size_t k;
    while ((k = fread(tmp, 1, sizeof(tmp), f)) > 0) c_buf_add(&b, tmp, k);
    fclose(f);
    c_buf_addc(&b, 0);
    *n = b.len - 1;
    return b.data;
}

static void add_script(JsPage *p, Node *n, int dynamic, int at) {
    if (p->nscripts == p->scap) {
        int nc = p->scap ? p->scap * 2 : 64;
        Script *ns = realloc(p->scripts, sizeof(Script) * nc);
        if (!ns) return;
        p->scripts = ns;
        p->scap = nc;
    }
    if (at < 0 || at > p->nscripts) at = p->nscripts;
    memmove(&p->scripts[at + 1], &p->scripts[at], sizeof(Script) * (p->nscripts - at));
    p->nscripts++;
    Script *s = &p->scripts[at];
    memset(s, 0, sizeof(*s));
    s->n = n;
    s->dynamic = dynamic;
    n->flags |= NF_JS_SEEN;
    const char *src = node_attr(n, "src");
    if (src && src[0]) {
        c_url_resolve(p->d->base_url, src, s->url, sizeof(s->url));
        if (!strncmp(s->url, "file:", 5)) {
            s->src = read_local(s->url, &s->len);
            s->state = s->src ? S_READY : S_DONE;
        } else if (strncmp(s->url, "http", 4)) s->state = S_DONE;
        else s->state = S_WAIT;
    } else s->state = S_READY;                           /* inline: the text is in the tree */
}

static void find_scripts(JsPage *p, Node *n, int dynamic, int *at) {
    for (Node *c = dom_first(n); c; c = dom_next(c)) {
        if (c->type != N_ELEMENT) continue;
        if (c->tag == T_SCRIPT && !(c->flags & NF_JS_SEEN) && runnable(c)) {
            add_script(p, c, dynamic, *at);
            if (*at >= 0) (*at)++;
        } else if (c->tag == T_SCRIPT) c->flags |= NF_JS_SEEN;
        if (c->tag != T_TEMPLATE && c->tag != T_SVG) find_scripts(p, c, dynamic, at);
    }
}

static void mark_seen(Node *n) {
    for (Node *c = dom_first(n); c; c = dom_next(c)) {
        if (c->type != N_ELEMENT) continue;
        if (c->tag == T_SCRIPT) c->flags |= NF_JS_SEEN;
        mark_seen(c);
    }
}

static void fire_node(JsPage *p, Node *n, const char *type) {
    JSValue a[2] = {JS_NewInt32(p->ctx, nid(p, n)), JS_NewString(p->ctx, type)};
    JS_FreeValue(p->ctx, call_ctl(p, "dispatch", 2, a, SLICE_EVENT));
}

static void run_script(JsPage *p, Script *s) {
    s->state = S_DONE;
    int external = s->url[0] != 0;
    if (!external) run_inline(p, s->n);
    else if (s->src) run_source(p, s->n, s->src, s->len, s->url);
    free(s->src);
    s->src = 0;
    if (external) fire_node(p, s->n, s->len ? "load" : "error");
}

/* a script element was put into the page by a script: an inline one runs now, one with src when loaded */
static void inserted(JsPage *p, Node *n) {
    if (n->type != N_ELEMENT || !connected(p, n)) return;
    int at = -1, before = p->nscripts;
    if (n->tag == T_SCRIPT) {
        /* an empty <script> gets its src or text later: it runs when it has one */
        if (!(n->flags & NF_JS_SEEN) && runnable(n) && (node_attr(n, "src") || n->first)) add_script(p, n, 1, -1);
    } else find_scripts(p, n, 1, &at);
    for (int i = before; i < p->nscripts; i++)
        if (p->scripts[i].dynamic && p->scripts[i].state == S_READY && !p->scripts[i].url[0]) run_script(p, &p->scripts[i]);
}

static void pump_scripts(JsPage *p) {
    int busy = 0;
    for (int i = 0; i < p->nscripts; i++) if (p->scripts[i].f) busy++;
    for (int i = 0; i < p->nscripts; i++) {
        Script *s = &p->scripts[i];
        if (s->state == S_WAIT && busy < 6) {
            s->f = c_fetch_start(s->url);
            s->state = s->f ? S_LOADING : S_DONE;
            if (s->f) busy++;
        }
        if (s->state == S_LOADING && s->f && c_fetch_pump(s->f)) {
            size_t n = 0;
            s->src = c_fetch_ok(s->f) && c_fetch_status(s->f) < 400 ? c_fetch_take_body(s->f, &n) : 0;
            s->len = s->src ? n : 0;
            if (!s->src) fprintf(stderr, "[js] could not load %s\n", s->url);
            c_fetch_free(s->f);
            s->f = 0;
            s->state = S_READY;
        }
    }
}

/* --- The natives ("N" in the prelude) ------------------------------------------------- */
#define NATIVE(name) static JSValue name(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
#define P JsPage *p = page(ctx); (void)this_val; (void)argc
#define NODE(i) Node *n = arg_node(p, ctx, argv[i]); if (!n) return JS_NULL

static const char *str_arg(JSContext *ctx, JSValueConst v, size_t *len) {
    if (JS_IsNull(v) || JS_IsUndefined(v)) { if (len) *len = 0; return 0; }
    return JS_ToCStringLen(ctx, len, v);
}

NATIVE(n_type) {
    P; NODE(0);
    if (n->type == N_DOCUMENT) return JS_NewInt32(ctx, 9);
    if (n->type == N_TEXT) return JS_NewInt32(ctx, 3);
    if (is_comment(n)) return JS_NewInt32(ctx, 8);
    if (is_fragment(n)) return JS_NewInt32(ctx, 11);
    return JS_NewInt32(ctx, 1);
}

NATIVE(n_name) {
    P; NODE(0);
    if (n->type == N_DOCUMENT) return JS_NewString(ctx, "#document");
    if (n->type == N_TEXT) return JS_NewString(ctx, "#text");
    if (n->type == N_COMMENT) return JS_NewString(ctx, "#comment");
    return JS_NewString(ctx, n->name ? n->name : "");
}

NATIVE(n_parent) { P; NODE(0); return id_val(p, ctx, n->parent); }
NATIVE(n_first) { P; NODE(0); return id_val(p, ctx, dom_first(n)); }
NATIVE(n_last) { P; NODE(0); return id_val(p, ctx, dom_last(n)); }
NATIVE(n_next) { P; NODE(0); return id_val(p, ctx, dom_next(n)); }
NATIVE(n_prev) { P; NODE(0); return id_val(p, ctx, dom_prev(n)); }

NATIVE(n_kids) {                                      /* childNodes / children in one go */
    P; NODE(0);
    int elements = argc > 1 && JS_ToBool(ctx, argv[1]);
    JSValue a = JS_NewArray(ctx);
    uint32_t i = 0;
    for (Node *c = dom_first(n); c; c = dom_next(c)) {
        if (elements && (c->type != N_ELEMENT || is_comment(c))) continue;
        JS_SetPropertyUint32(ctx, a, i++, JS_NewInt32(ctx, nid(p, c)));
    }
    return a;
}

NATIVE(n_text) {
    P; NODE(0);
    if (n->type == N_TEXT || n->type == N_COMMENT) return JS_NewStringLen(ctx, n->text ? n->text : "", n->text_len);
    if (n->type == N_DOCUMENT) return JS_NULL;
    CBuf b = {0};
    all_text(n, &b);
    JSValue r = JS_NewStringLen(ctx, b.data ? b.data : "", b.len);
    c_buf_free(&b);
    return r;
}

NATIVE(n_set_text) {
    P; NODE(0);
    size_t len;
    const char *s = str_arg(ctx, argv[1], &len);
    dom_set_text(p->d, n, s ? s : "", len);
    if (s) JS_FreeCString(ctx, s);
    dom_changed(p, n);
    return JS_UNDEFINED;
}

NATIVE(n_attr) {
    P; NODE(0);
    const char *name = JS_ToCString(ctx, argv[1]);
    if (!name) return JS_EXCEPTION;
    char low[128];
    snprintf(low, sizeof(low), "%s", name);
    JS_FreeCString(ctx, name);
    for (char *q = low; *q; q++) *q = (char)tolower((unsigned char)*q);
    const char *v = node_attr(n, low);
    return v ? JS_NewString(ctx, v) : JS_NULL;
}

static void title_from_tree(JsPage *p) {
    for (Node *c = p->d->html ? p->d->html->first : 0; c; c = c->next)
        if (c->type == N_ELEMENT && c->tag == T_HEAD)
            for (Node *k = dom_first(c); k; k = dom_next(k))
                if (k->type == N_ELEMENT && k->tag == T_TITLE) {
                    node_text(k, p->d->title, sizeof(p->d->title));
                    p->changes |= JS_CH_TITLE;
                    return;
                }
}

NATIVE(n_set_attr) {
    P; NODE(0);
    const char *name = JS_ToCString(ctx, argv[1]);
    const char *v = JS_ToCString(ctx, argv[2]);
    if (name && v && n->type == N_ELEMENT) {
        const char *old = node_attr(n, name);
        int same = old && !strcmp(old, v);              /* the same value again: nothing changes */
        dom_set_attr(p->d, n, name, v);
        if (!same) dom_changed(p, n);
        if (n->tag == T_IMG && (str_ieq(name, "src") || str_ieq(name, "srcset"))) n->img = 0;
    }
    if (name) JS_FreeCString(ctx, name);
    if (v) JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}

NATIVE(n_rm_attr) {
    P; NODE(0);
    const char *name = JS_ToCString(ctx, argv[1]);
    if (name) {
        char low[128];
        snprintf(low, sizeof(low), "%s", name);
        for (char *q = low; *q; q++) *q = (char)tolower((unsigned char)*q);
        int had = node_attr(n, low) != 0;
        dom_remove_attr(n, low);
        JS_FreeCString(ctx, name);
        if (had) dom_changed(p, n);
    }
    return JS_UNDEFINED;
}

NATIVE(n_attrs) {
    P; NODE(0);
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; n->type == N_ELEMENT && i < n->nattrs; i++) {
        JS_SetPropertyUint32(ctx, a, i * 2, JS_NewString(ctx, n->attrs[i].name));
        JS_SetPropertyUint32(ctx, a, i * 2 + 1, JS_NewString(ctx, n->attrs[i].value));
    }
    return a;
}

NATIVE(n_create) {
    P;
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_EXCEPTION;
    Node *n = dom_create_element(p->d, name);
    JS_FreeCString(ctx, name);
    return id_val(p, ctx, n);
}

NATIVE(n_create_text) {
    P;
    size_t len;
    const char *s = str_arg(ctx, argv[0], &len);
    Node *n = dom_create_text(p->d, s ? s : "", len);
    if (s) JS_FreeCString(ctx, s);
    return id_val(p, ctx, n);
}

NATIVE(n_create_comment) {
    P;
    const char *s = str_arg(ctx, argv[0], 0);
    Node *n = dom_create_text(p->d, s ? s : "", s ? strlen(s) : 0);
    n->type = N_COMMENT;
    if (s) JS_FreeCString(ctx, s);
    return id_val(p, ctx, n);
}

NATIVE(n_create_frag) {
    P;
    Node *n = dom_create_element(p->d, "#fragment");
    n->tag = T_TEMPLATE;
    return id_val(p, ctx, n);
}

NATIVE(n_insert) {
    P;
    Node *parent = arg_node(p, ctx, argv[0]), *child = arg_node(p, ctx, argv[1]);
    Node *before = argc > 2 ? arg_node(p, ctx, argv[2]) : 0;
    if (!parent || !child) return JS_FALSE;
    int was_in = child->parent && connected(p, child);   /* moved away from the page counts too */
    if (parent->type == N_TEXT || parent->type == N_COMMENT || dom_insert(parent, child, before)) return JS_FALSE;
    dom_changed(p, was_in ? 0 : parent);
    if (child->type == N_ELEMENT && (child->tag == T_TITLE || parent->tag == T_TITLE)) title_from_tree(p);
    inserted(p, child);
    return JS_TRUE;
}

NATIVE(n_remove) {
    P; NODE(0);
    if (n->parent) { int was_in = connected(p, n); dom_remove(n); if (was_in) dom_changed(p, 0); }
    return JS_UNDEFINED;
}

NATIVE(n_set_html) {
    P; NODE(0);
    size_t len;
    const char *s = str_arg(ctx, argv[1], &len);
    if (n->type == N_ELEMENT || n->type == N_DOCUMENT) {
        while (dom_first(n)) dom_remove(dom_first(n));
        if (s && len) html_parse_fragment(p->d, n, 0, s, len);
        mark_seen(n);                                     /* scripts from innerHTML do not run */
        dom_changed(p, n);
    }
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

NATIVE(n_insert_html) {                               /* insertAdjacentHTML: 0 beforebegin .. 3 afterend */
    P; NODE(0);
    int where = 0;
    JS_ToInt32(ctx, &where, argv[1]);
    size_t len;
    const char *s = str_arg(ctx, argv[2], &len);
    Node *parent = n, *before = 0;
    if (where == 0) { parent = n->parent; before = n; }
    else if (where == 1) before = dom_first(n);
    else if (where == 3) { parent = n->parent; before = dom_next(n); }
    if (s && len && parent) {
        html_parse_fragment(p->d, parent, before, s, len);
        mark_seen(parent);
        dom_changed(p, parent);
    }
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

NATIVE(n_html) {
    P; NODE(0);
    int outer = argc > 1 && JS_ToBool(ctx, argv[1]);
    CBuf b = {0};
    html_serialize(n, &b, outer);
    JSValue r = JS_NewStringLen(ctx, b.data ? b.data : "", b.len);
    c_buf_free(&b);
    return r;
}

NATIVE(n_by_id) {
    P;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    Node *n = s[0] ? doc_find_id(p->d->root, s) : 0;
    JS_FreeCString(ctx, s);
    if (n && n->tag == T_A && !node_attr(n, "id")) n = 0;       /* <a name> is not an id */
    return id_val(p, ctx, n);
}

#define QMAX 20000
NATIVE(n_query) {
    P; NODE(0);
    const char *sel = JS_ToCString(ctx, argv[1]);
    if (!sel) return JS_EXCEPTION;
    int all = argc > 2 && JS_ToBool(ctx, argv[2]);
    static Node *found[QMAX];
    int k = css_query(n, sel, found, all ? QMAX : 1);
    JS_FreeCString(ctx, sel);
    if (!all) return k > 0 ? id_val(p, ctx, found[0]) : JS_NULL;
    JSValue a = JS_NewArray(ctx);
    for (int i = 0; i < k; i++) JS_SetPropertyUint32(ctx, a, i, JS_NewInt32(ctx, nid(p, found[i])));
    return a;
}

NATIVE(n_matches) {
    P; NODE(0);
    const char *sel = JS_ToCString(ctx, argv[1]);
    if (!sel) return JS_EXCEPTION;
    int r = css_matches(n, sel);
    JS_FreeCString(ctx, sel);
    return JS_NewBool(ctx, r == 1);
}

NATIVE(n_value) {
    P; NODE(0);
    if (n->form_value) return JS_NewString(ctx, n->form_value);
    if (n->tag == T_TEXTAREA) {
        CBuf b = {0};
        all_text(n, &b);
        JSValue r = JS_NewStringLen(ctx, b.data ? b.data : "", b.len);
        c_buf_free(&b);
        return r;
    }
    if (n->tag == T_SELECT) {
        Node *first = 0, *sel = 0;
        Node *opts[512];
        int k = css_query(n, "option", opts, 512);
        for (int i = 0; i < k; i++) {
            if (!first) first = opts[i];
            if (opts[i]->flags & NF_CHECKED) { sel = opts[i]; break; }
        }
        if (!sel) sel = first;
        if (!sel) return JS_NewString(ctx, "");
        const char *v = node_attr(sel, "value");
        if (v) return JS_NewString(ctx, v);
        char t[512];
        node_text(sel, t, sizeof(t));
        return JS_NewString(ctx, t);
    }
    const char *v = node_attr(n, "value");
    if (!v && n->tag == T_OPTION) {
        char t[512];
        node_text(n, t, sizeof(t));
        return JS_NewString(ctx, t);
    }
    if (!v && n->tag == T_INPUT) {
        const char *type = node_attr(n, "type");
        if (type && (str_ieq(type, "checkbox") || str_ieq(type, "radio"))) return JS_NewString(ctx, "on");
    }
    return JS_NewString(ctx, v ? v : "");
}

NATIVE(n_set_value) {
    P; NODE(0);
    const char *v = JS_ToCString(ctx, argv[1]);
    if (!v) return JS_EXCEPTION;
    if (n->tag == T_SELECT) {
        Node *opts[512];
        int k = css_query(n, "option", opts, 512);
        for (int i = 0; i < k; i++) {
            const char *ov = node_attr(opts[i], "value");
            char t[512];
            if (!ov) { node_text(opts[i], t, sizeof(t)); ov = t; }
            if (!strcmp(ov, v)) opts[i]->flags |= NF_CHECKED; else opts[i]->flags &= ~NF_CHECKED;
        }
    } else {
        n->form_value = arena_strdup(&p->d->arena, v);      /* like ui.c: in the document's arena */
    }
    JS_FreeCString(ctx, v);
    dom_changed(p, n);
    return JS_UNDEFINED;
}

NATIVE(n_checked) { P; NODE(0); return JS_NewBool(ctx, (n->flags & NF_CHECKED) != 0); }

NATIVE(n_set_checked) {
    P; NODE(0);
    int on = JS_ToBool(ctx, argv[1]);
    if (on) {
        const char *type = node_attr(n, "type"), *name = node_attr(n, "name");
        if (type && str_ieq(type, "radio") && name) {           /* the others in the group go off */
            Node *all[512];
            int k = css_query(p->d->root, "input[type=radio]", all, 512);
            for (int i = 0; i < k; i++) {
                const char *nm = node_attr(all[i], "name");
                if (all[i] != n && nm && !strcmp(nm, name)) all[i]->flags &= ~NF_CHECKED;
            }
        }
        if (n->tag == T_OPTION && n->parent) {
            Node *sel = n->parent;
            while (sel && sel->tag != T_SELECT) sel = sel->parent;
            if (sel && !node_attr(sel, "multiple")) {
                Node *opts[512];
                int k = css_query(sel, "option", opts, 512);
                for (int i = 0; i < k; i++) opts[i]->flags &= ~NF_CHECKED;
            }
        }
        n->flags |= NF_CHECKED;
    } else n->flags &= ~NF_CHECKED;
    dom_changed(p, n);
    return JS_UNDEFINED;
}

NATIVE(n_rect) {                                      /* [x, y, width, height] on the page */
    P; NODE(0);
    if (argc < 2 || !JS_ToBool(ctx, argv[1])) need_layout(p);     /* rect(id, 1): the last layout will do */
    while (n && n->type != N_ELEMENT) n = n->parent;
    JSValue a = JS_NewArray(ctx);
    int x = 0, y = 0, w = 0, h = 0;
    if (n && connected(p, n) && n->style && n->style->display != D_NONE) {
        if (n->tag == T_HTML || n->tag == T_BODY) { w = p->view_w; h = n->lh > 0 ? n->lh : p->view_h; }
        else { x = n->lx; y = n->y; w = n->lw; h = n->lh; }
    }
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, x));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, y));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, w));
    JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, h));
    return a;
}

/* getComputedStyle(el)[prop] for the few things scripts usually ask */
NATIVE(n_style) {
    P; NODE(0);
    need_layout(p);
    const char *prop = JS_ToCString(ctx, argv[1]);
    if (!prop) return JS_EXCEPTION;
    const Style *s = connected(p, n) ? n->style : 0;
    char out[64] = "";
    if (s) {
        static const char *disp[] = {"none", "inline", "block", "inline-block", "list-item", "table", "inline-table",
                                     "table-row", "table-cell", "table-row-group", "table-caption", "table-column",
                                     "flex", "inline-flex", "grid", "contents"};
        static const char *pos[] = {"static", "relative", "absolute", "fixed", "sticky"};
        if (!strcmp(prop, "display")) snprintf(out, sizeof(out), "%s", s->display < 16 ? disp[s->display] : "block");
        else if (!strcmp(prop, "position")) snprintf(out, sizeof(out), "%s", s->position < 5 ? pos[s->position] : "static");
        else if (!strcmp(prop, "visibility")) snprintf(out, sizeof(out), "%s", s->visibility ? "hidden" : "visible");
        else if (!strcmp(prop, "opacity")) snprintf(out, sizeof(out), "%s", s->transparent ? "0" : "1");
        else if (!strcmp(prop, "width")) snprintf(out, sizeof(out), "%dpx", n->lw);
        else if (!strcmp(prop, "height")) snprintf(out, sizeof(out), "%dpx", n->lh);
        else if (!strcmp(prop, "font-size")) snprintf(out, sizeof(out), "%dpx", s->font_size);
        else if (!strcmp(prop, "box-sizing")) snprintf(out, sizeof(out), "%s", s->border_box ? "border-box" : "content-box");
        else if (!strcmp(prop, "overflow") || !strcmp(prop, "overflow-x") || !strcmp(prop, "overflow-y")) {
            int c = prop[8] == 'y' ? s->clip_y : prop[8] == 'x' ? s->clip_x : s->overflow_hidden;
            snprintf(out, sizeof(out), "%s", c ? "hidden" : "visible");
        }
        else if (!strcmp(prop, "line-height")) {
            if (s->line_height) snprintf(out, sizeof(out), "%dpx", s->line_height);
            else snprintf(out, sizeof(out), "normal");
        }
        else if (!strcmp(prop, "color") || !strcmp(prop, "background-color")) {
            uint32_t c = !strcmp(prop, "color") ? s->color : s->bg;
            unsigned a = c >> 24;
            if (a == 255) snprintf(out, sizeof(out), "rgb(%u, %u, %u)", (c >> 16) & 255, (c >> 8) & 255, c & 255);
            else snprintf(out, sizeof(out), "rgba(%u, %u, %u, %g)", (c >> 16) & 255, (c >> 8) & 255, c & 255, a / 255.0);
        }
        else {
            /* margins, paddings and border widths: always a length (scripts do parseFloat on them) */
            static const char *side[] = {"top", "right", "bottom", "left"};
            for (int i = 0; i < 4 && !out[0]; i++) {
                char a[40];
                int cw = n->parent && n->parent->lw > 0 ? n->parent->lw : 0;
                snprintf(a, sizeof(a), "margin-%s", side[i]);
                if (!strcmp(prop, a)) { const Len *l = &s->margin[i]; snprintf(out, sizeof(out), "%dpx", l->u == U_PX ? (int)l->v : l->u == U_PCT ? (int)(l->v * cw / 100) : 0); }
                snprintf(a, sizeof(a), "padding-%s", side[i]);
                if (!strcmp(prop, a)) { const Len *l = &s->padding[i]; snprintf(out, sizeof(out), "%dpx", l->u == U_PX ? (int)l->v : l->u == U_PCT ? (int)(l->v * cw / 100) : 0); }
                snprintf(a, sizeof(a), "border-%s-width", side[i]);
                if (!strcmp(prop, a)) snprintf(out, sizeof(out), "%dpx", s->border_s[i] ? s->border_w[i] : 0);
            }
        }
    }
    JS_FreeCString(ctx, prop);
    return JS_NewString(ctx, out);
}

NATIVE(n_log) {
    P;
    int level = 0;
    JS_ToInt32(ctx, &level, argv[0]);
    const char *s = JS_ToCString(ctx, argv[1]);
    static const char *lv[] = {"log", "warn", "error"};
    fprintf(stderr, "[js %s] %.500s\n", lv[level > 2 || level < 0 ? 0 : level], s ? s : "");
    if (s) JS_FreeCString(ctx, s);
    (void)p;
    return JS_UNDEFINED;
}

NATIVE(n_now) { P; return JS_NewFloat64(ctx, (double)(c_millis() - p->t0)); }

/* the prelude starts each timer callback with a fresh time limit */
NATIVE(n_slice) {
    P;
    int ms = SLICE_EVENT;
    JS_ToInt32(ctx, &ms, argv[0]);
    if (ms < 1 || ms > SLICE_EVENT) ms = SLICE_EVENT;
    p->deadline = c_millis() + ms;
    return JS_UNDEFINED;
}

NATIVE(n_url) { P; return JS_NewString(ctx, p->url); }

NATIVE(n_set_url) {                                   /* history.pushState: the address changes, no loading */
    P;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    char abs[2048];
    c_url_resolve(p->url, s, abs, sizeof(abs));
    JS_FreeCString(ctx, s);
    CUrl a, b;
    if (!c_url_parse(abs, &a) && !c_url_parse(p->url, &b) && !strcmp(a.host, b.host) && !strcmp(a.scheme, b.scheme)) {
        snprintf(p->url, sizeof(p->url), "%s", abs);
        p->changes |= JS_CH_URL;
    }
    return JS_NewString(ctx, p->url);
}

NATIVE(n_nav) {
    P;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    c_url_resolve(p->url, s, p->nav_url, sizeof(p->nav_url));
    JS_FreeCString(ctx, s);
    p->nav = argc > 1 && JS_ToBool(ctx, argv[1]) ? 2 : 1;
    if (!strncmp(p->nav_url, "javascript:", 11)) p->nav = 0;
    return JS_UNDEFINED;
}

NATIVE(n_resolve) {
    P;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    const char *base = argc > 1 && JS_IsString(argv[1]) ? JS_ToCString(ctx, argv[1]) : 0;
    char out[2048];
    c_url_resolve(base ? base : p->d->base_url, s, out, sizeof(out));
    JS_FreeCString(ctx, s);
    if (base) JS_FreeCString(ctx, base);
    return JS_NewString(ctx, out);
}

NATIVE(n_title) { P; return JS_NewString(ctx, p->d->title); }

NATIVE(n_set_title) {
    P;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    snprintf(p->d->title, sizeof(p->d->title), "%s", s);
    JS_FreeCString(ctx, s);
    p->changes |= JS_CH_TITLE;
    return JS_UNDEFINED;
}

NATIVE(n_view) {
    P;
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, p->view_w));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, p->view_h));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, p->scroll));
    return a;
}

NATIVE(n_scroll_to) {
    P;
    double y = 0;
    JS_ToFloat64(ctx, &y, argv[0]);
    p->scroll_req = 1;
    p->scroll_y = y < 0 ? 0 : (int)y;
    p->scroll = p->scroll_y;
    return JS_UNDEFINED;
}

NATIVE(n_cookie) {
    P;
    char out[4096];
    c_fetch_cookies_for(p->url, out, sizeof(out));
    return JS_NewString(ctx, out);
}

NATIVE(n_set_cookie) {
    P;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    c_fetch_cookie_set(p->url, s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

NATIVE(n_media) {
    P;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    int r = css_media_query(s, p->view_w);
    JS_FreeCString(ctx, s);
    return JS_NewBool(ctx, r);
}

NATIVE(n_http) {                                      /* (method, url, headers, body) -> request number */
    P;
    const char *method = JS_ToCString(ctx, argv[0]);
    const char *url = JS_ToCString(ctx, argv[1]);
    const char *headers = str_arg(ctx, argv[2], 0);
    size_t blen = 0;
    const char *body = str_arg(ctx, argv[3], &blen);
    int id = 0;
    if (method && url) {
        char abs[2048];
        c_url_resolve(p->d->base_url, url, abs, sizeof(abs));
        for (int i = 0; i < 16; i++)
            if (!p->reqs[i].f) {
                /* the Content-Type the page gave goes in the headers; ours only if there is none */
                const char *type = headers && str_istr(headers, "content-type:") ? "" : "application/octet-stream";
                CFetch *f = c_fetch_request(method, abs, headers, body, blen, type);
                if (f && !(argc > 4 && JS_ToBool(ctx, argv[4]))) c_fetch_no_cookies(f);   /* another site */
                if (f) {
                    id = ++p->next_req;
                    p->reqs[i].id = id;
                    p->reqs[i].f = f;
                }
                break;
            }
    }
    if (method) JS_FreeCString(ctx, method);
    if (url) JS_FreeCString(ctx, url);
    if (headers) JS_FreeCString(ctx, headers);
    if (body) JS_FreeCString(ctx, body);
    return JS_NewInt32(ctx, id);
}

NATIVE(n_abort) {
    P;
    int id = 0;
    JS_ToInt32(ctx, &id, argv[0]);
    for (int i = 0; i < 16; i++)
        if (p->reqs[i].f && p->reqs[i].id == id) { c_fetch_free(p->reqs[i].f); p->reqs[i].f = 0; }
    return JS_UNDEFINED;
}

NATIVE(n_script_added) { P; NODE(0); inserted(p, n); return JS_UNDEFINED; }

NATIVE(n_submit) { P; NODE(0); p->submit = n; return JS_UNDEFINED; }

NATIVE(n_write) {                                     /* document.write while the page's scripts run */
    P;
    size_t len;
    const char *s = str_arg(ctx, argv[0], &len);
    Node *at = p->current_script;
    if (s && len && p->phase == 0 && at && at->parent) {
        Node *before = at->next;
        html_parse_fragment(p->d, at->parent, before, s, len);
        p->wrote = 1;
        dom_changed(p, 0);
    }
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

NATIVE(n_current_script) { P; return id_val(p, ctx, p->current_script); }

static Node *clone(JsPage *p, Node *n, int deep) {
    Node *c;
    if (n->type == N_TEXT || n->type == N_COMMENT) {
        c = dom_create_text(p->d, n->text, n->text_len);
        c->type = n->type;
        return c;
    }
    if (n->type != N_ELEMENT) return 0;
    c = dom_create_element(p->d, n->name);
    c->tag = n->tag;
    if (n->text) c->text = arena_strdup(&p->d->arena, n->text);
    for (int i = 0; i < n->nattrs; i++) dom_set_attr(p->d, c, n->attrs[i].name, n->attrs[i].value);
    c->flags = n->flags & (NF_CHECKED | NF_JS_SEEN);
    if (n->form_value) c->form_value = arena_strdup(&p->d->arena, n->form_value);
    if (deep)
        for (Node *k = dom_first(n); k; k = dom_next(k)) {
            Node *ck = clone(p, k, 1);
            if (ck) dom_insert(c, ck, 0);
        }
    return c;
}

NATIVE(n_clone) {
    P; NODE(0);
    int deep = argc > 1 && JS_ToBool(ctx, argv[1]);
    return id_val(p, ctx, clone(p, n, deep));
}

NATIVE(n_special) {                                   /* document, html, head, body */
    P;
    int which = 0;
    JS_ToInt32(ctx, &which, argv[0]);
    Node *n = p->d->root;
    if (which == 1) n = p->d->html;
    else if (which == 2 || which == 3) {
        n = 0;
        for (Node *c = p->d->html ? p->d->html->first : 0; c; c = c->next)
            if (c->type == N_ELEMENT && c->tag == (which == 2 ? T_HEAD : T_BODY)) { n = c; break; }
        if (which == 3 && !n && p->d->body != p->d->html) n = p->d->body;
    }
    return id_val(p, ctx, n);
}

static const JSCFunctionListEntry natives[] = {
    JS_CFUNC_DEF("type", 1, n_type), JS_CFUNC_DEF("name", 1, n_name), JS_CFUNC_DEF("parent", 1, n_parent),
    JS_CFUNC_DEF("first", 1, n_first), JS_CFUNC_DEF("last", 1, n_last), JS_CFUNC_DEF("next", 1, n_next),
    JS_CFUNC_DEF("prev", 1, n_prev), JS_CFUNC_DEF("kids", 2, n_kids), JS_CFUNC_DEF("text", 1, n_text),
    JS_CFUNC_DEF("setText", 2, n_set_text), JS_CFUNC_DEF("attr", 2, n_attr), JS_CFUNC_DEF("setAttr", 3, n_set_attr),
    JS_CFUNC_DEF("rmAttr", 2, n_rm_attr), JS_CFUNC_DEF("attrs", 1, n_attrs), JS_CFUNC_DEF("create", 1, n_create),
    JS_CFUNC_DEF("createText", 1, n_create_text), JS_CFUNC_DEF("createComment", 1, n_create_comment),
    JS_CFUNC_DEF("createFrag", 0, n_create_frag), JS_CFUNC_DEF("insert", 3, n_insert),
    JS_CFUNC_DEF("remove", 1, n_remove), JS_CFUNC_DEF("setHTML", 2, n_set_html),
    JS_CFUNC_DEF("insertHTML", 3, n_insert_html), JS_CFUNC_DEF("html", 2, n_html), JS_CFUNC_DEF("byId", 1, n_by_id),
    JS_CFUNC_DEF("query", 3, n_query), JS_CFUNC_DEF("matches", 2, n_matches), JS_CFUNC_DEF("value", 1, n_value),
    JS_CFUNC_DEF("setValue", 2, n_set_value), JS_CFUNC_DEF("checked", 1, n_checked),
    JS_CFUNC_DEF("setChecked", 2, n_set_checked), JS_CFUNC_DEF("rect", 1, n_rect), JS_CFUNC_DEF("style", 2, n_style),
    JS_CFUNC_DEF("log", 2, n_log), JS_CFUNC_DEF("now", 0, n_now), JS_CFUNC_DEF("slice", 1, n_slice), JS_CFUNC_DEF("url", 0, n_url),
    JS_CFUNC_DEF("setUrl", 1, n_set_url), JS_CFUNC_DEF("nav", 2, n_nav), JS_CFUNC_DEF("resolve", 2, n_resolve),
    JS_CFUNC_DEF("title", 0, n_title), JS_CFUNC_DEF("setTitle", 1, n_set_title), JS_CFUNC_DEF("view", 0, n_view),
    JS_CFUNC_DEF("scrollTo", 1, n_scroll_to), JS_CFUNC_DEF("cookie", 0, n_cookie),
    JS_CFUNC_DEF("setCookie", 1, n_set_cookie), JS_CFUNC_DEF("media", 1, n_media), JS_CFUNC_DEF("http", 5, n_http),
    JS_CFUNC_DEF("abort", 1, n_abort), JS_CFUNC_DEF("submit", 1, n_submit), JS_CFUNC_DEF("write", 1, n_write),
    JS_CFUNC_DEF("currentScript", 0, n_current_script), JS_CFUNC_DEF("clone", 2, n_clone),
    JS_CFUNC_DEF("special", 1, n_special), JS_CFUNC_DEF("scriptAdded", 1, n_script_added),
};

/* --- The page ------------------------------------------------------------------------- */
static int has_inline_handler(const Node *n) {
    for (int i = 0; i < n->nattrs; i++)
        if (n->attrs[i].name[0] == 'o' && n->attrs[i].name[1] == 'n' && n->attrs[i].name[2]) return 1;
    return 0;
}

static int has_scripts(Node *n) {
    for (Node *c = dom_first(n); c; c = dom_next(c)) {
        if (c->type != N_ELEMENT) continue;
        if (c->tag == T_SCRIPT && runnable(c)) return 1;
        if (has_inline_handler(c)) return 1;
        if (has_scripts(c)) return 1;
    }
    return 0;
}

int js_page_has_scripts(Document *d) { return d && has_scripts(d->root); }

JsPage *js_page_new(Document *d, const char *url) {
    JsPage *p = calloc(1, sizeof(JsPage));
    if (!p) return 0;
    p->d = d;
    snprintf(p->url, sizeof(p->url), "%s", url);
    p->t0 = c_millis();
    p->view_w = 1024;
    p->view_h = 700;
    p->rt = JS_NewRuntime();
    if (!p->rt) { free(p); return 0; }
    JS_SetMemoryLimit(p->rt, MEM_LIMIT);
    JS_SetMaxStackSize(p->rt, 400 * 1024);
    JS_SetInterruptHandler(p->rt, interrupt, p);
    p->ctx = JS_NewContext(p->rt);
    if (!p->ctx) { JS_FreeRuntime(p->rt); free(p); return 0; }
    JS_SetContextOpaque(p->ctx, p);
    p->ctl = JS_UNDEFINED;
    /* the prelude is a function (N) => ctl */
    enter(p, 3000);
    JSValue fn = JS_Eval(p->ctx, prelude_src, sizeof(prelude_src) - 1, "prelude.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(fn)) report(p, "prelude");
    else {
        JSValue n = JS_NewObject(p->ctx);
        JS_SetPropertyFunctionList(p->ctx, n, natives, sizeof(natives) / sizeof(natives[0]));
        p->ctl = JS_Call(p->ctx, fn, JS_UNDEFINED, 1, &n);
        if (JS_IsException(p->ctl)) { report(p, "prelude"); p->ctl = JS_UNDEFINED; }
        JS_FreeValue(p->ctx, n);
    }
    JS_FreeValue(p->ctx, fn);
    leave(p);
    if (JS_IsUndefined(p->ctl)) { js_page_free(p); return 0; }
    d->scripting = 1;
    int at = -1;
    find_scripts(p, d->root, 0, &at);
    return p;
}

void js_page_free(JsPage *p) {
    if (!p) return;
    for (int i = 0; i < p->nscripts; i++) { if (p->scripts[i].f) c_fetch_free(p->scripts[i].f); free(p->scripts[i].src); }
    for (int i = 0; i < 16; i++) if (p->reqs[i].f) c_fetch_free(p->reqs[i].f);
    if (p->ctx) {
        JS_FreeValue(p->ctx, p->ctl);
        JS_FreeContext(p->ctx);
    }
    if (p->rt) {
        JS_RunGC(p->rt);
        JS_FreeRuntime(p->rt);
    }
    for (int i = 0; i < p->nnodes; i++) if (p->nodes[i]->js_id == i + 1) p->nodes[i]->js_id = 0;
    free(p->nodes);
    free(p->scripts);
    free(p);
}

void js_set_view(JsPage *p, int w, int h, int scroll) {
    if (!p) return;
    p->view_w = w;
    p->view_h = h;
    p->scroll = scroll;
}

static void http_pump(JsPage *p) {
    for (int i = 0; i < 16; i++) {
        Req *r = &p->reqs[i];
        if (!r->f || !c_fetch_pump(r->f)) continue;
        CFetch *f = r->f;
        r->f = 0;
        size_t n = 0;
        char *body = c_fetch_ok(f) ? c_fetch_body(f, &n) : 0;
        JSValue a[6] = {
            JS_NewInt32(p->ctx, r->id),
            JS_NewInt32(p->ctx, c_fetch_ok(f) ? c_fetch_status(f) : 0),
            JS_NewString(p->ctx, c_fetch_headers(f)),
            body ? JS_NewStringLen(p->ctx, body, n) : JS_NewString(p->ctx, ""),
            JS_NewString(p->ctx, c_fetch_url(f)),
            c_fetch_ok(f) ? JS_NULL : JS_NewString(p->ctx, c_fetch_error(f)),
        };
        c_fetch_free(f);
        JS_FreeValue(p->ctx, call_ctl(p, "httpDone", 6, a, SLICE_SCRIPT));
    }
}

int js_tick(JsPage *p) {
    if (!p) return -1;
    uint64_t start = c_millis();
    pump_scripts(p);
    /* the page's scripts in order; ones added by scripts when they are there */
    int waiting = 0;
    for (int i = 0; i < p->nscripts && c_millis() - start < 60; i++) {
        Script *s = &p->scripts[i];
        if (s->state == S_DONE) continue;
        if (s->dynamic) { if (s->state == S_READY) run_script(p, s); continue; }
        if (waiting || s->state != S_READY) { waiting = 1; continue; }
        Node *n = s->n;
        int index = i;
        run_script(p, s);
        if (p->wrote) {                                   /* scripts written by document.write come next */
            p->wrote = 0;
            int at = index + 1;
            (void)n;
            find_scripts(p, p->d->root, 0, &at);
        }
    }
    int parser_left = 0;
    for (int i = 0; i < p->nscripts; i++) if (!p->scripts[i].dynamic && p->scripts[i].state != S_DONE) parser_left = 1;
    if (!parser_left && p->phase == 0) {
        p->phase = 1;
        JS_FreeValue(p->ctx, call_ctl(p, "ready", 0, 0, SLICE_SCRIPT));
        p->load_at = c_millis() + 150;
    }
    if (p->phase == 1 && c_millis() >= p->load_at) {
        p->phase = 2;
        JS_FreeValue(p->ctx, call_ctl(p, "loaded", 0, 0, SLICE_SCRIPT));
    }
    http_pump(p);
    /* timers and animation frames */
    JSValue a[1] = {JS_NewFloat64(p->ctx, (double)(c_millis() - p->t0))};
    JSValue r = call_ctl(p, "tick", 1, a, SLICE_EVENT);
    if (p->tick_failed) { p->tick_failed = 0; JS_FreeValue(p->ctx, call_ctl(p, "stopRunning", 0, 0, SLICE_EVENT)); }
    int next = -1;
    if (JS_IsNumber(r)) { double d = 0; JS_ToFloat64(p->ctx, &d, r); next = d < 0 ? -1 : d > 60000 ? 60000 : (int)d; }
    JS_FreeValue(p->ctx, r);
    if (parser_left || p->phase < 2) next = next < 0 || next > 20 ? 20 : next;
    for (int i = 0; i < 16; i++) if (p->reqs[i].f) next = next < 0 || next > 20 ? 20 : next;
    for (int i = 0; i < p->nscripts; i++) if (p->scripts[i].state != S_DONE) next = next < 0 || next > 20 ? 20 : next;
    return next;
}

int js_event(JsPage *p, Node *target, const char *type) {
    if (!p || !target) return 0;
    JSValue a[2] = {JS_NewInt32(p->ctx, nid(p, target)), JS_NewString(p->ctx, type)};
    JSValue r = call_ctl(p, "dispatch", 2, a, SLICE_EVENT);
    int prevented = JS_ToBool(p->ctx, r) == 1;
    JS_FreeValue(p->ctx, r);
    return prevented;
}

void js_run_url(JsPage *p, const char *url) {
    if (!p) return;
    JSValue a[1] = {JS_NewString(p->ctx, url)};
    JS_FreeValue(p->ctx, call_ctl(p, "runUrl", 1, a, SLICE_SCRIPT));
}

int js_take_changes(JsPage *p) {
    if (!p) return 0;
    int c = p->changes;
    p->changes = 0;
    return c;
}

const char *js_url(JsPage *p) { return p ? p->url : ""; }

int js_take_nav(JsPage *p, char *url, int max) {
    if (!p || !p->nav) return 0;
    int k = p->nav;
    p->nav = 0;
    snprintf(url, max, "%s", p->nav_url);
    return k;
}

Node *js_take_submit(JsPage *p) {
    if (!p) return 0;
    Node *n = p->submit;
    p->submit = 0;
    return n;
}

int js_take_scroll(JsPage *p, int *y) {
    if (!p || !p->scroll_req) return 0;
    p->scroll_req = 0;
    *y = p->scroll_y;
    return 1;
}
