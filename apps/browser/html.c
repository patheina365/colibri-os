/* Browser -- HTML parser.

   Real web pages are full of mistakes: tags that are never closed, closing
   tags without an opening one, tables without <tbody>, quotes missing ...
   Like real browsers, this parser never gives up. It follows the most
   important rules of the HTML5 standard (implicit </p>, </li>, </td>, ...)
   and simply ignores what makes no sense. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "browser.h"

/* --- Tag names ---------------------------------------------------------------- */
static const char *tag_names[T_COUNT] = {
    "", "html", "head", "body", "title", "meta", "link", "style", "script", "noscript",
    "base", "div", "p", "span", "a", "img", "br", "hr", "h1", "h2", "h3", "h4", "h5", "h6",
    "ul", "ol", "li", "dl", "dt", "dd", "table", "caption", "thead", "tbody", "tfoot", "tr", "td", "th",
    "col", "colgroup", "pre", "code", "blockquote", "form", "input", "button", "select", "option",
    "textarea", "label", "iframe", "svg", "canvas", "video", "audio", "template", "object", "embed",
    "source", "picture", "area", "wbr", "nav", "header", "footer", "main", "section", "article", "aside",
    "figure", "figcaption", "center", "font", "b", "strong", "i", "em", "u", "s", "small", "big", "sub", "sup",
    "tt", "kbd", "samp", "mark", "abbr", "address", "details", "summary", "fieldset", "legend", "optgroup",
    "param", "track", "math", "dialog", "menu", "del", "ins", "q", "cite", "var", "dfn", "time", "bdi",
};

int tag_lookup(const char *name) {
    for (int i = 1; i < T_COUNT; i++) if (!strcmp(tag_names[i], name)) return i;
    return T_UNKNOWN;
}

static int is_void(int t) {
    switch (t) {
    case T_BR: case T_IMG: case T_HR: case T_INPUT: case T_META: case T_LINK: case T_BASE: case T_COL:
    case T_AREA: case T_EMBED: case T_PARAM: case T_SOURCE: case T_TRACK: case T_WBR: return 1;
    }
    return 0;
}

/* elements that close an open <p> */
static int closes_p(int t) {
    switch (t) {
    case T_ADDRESS: case T_ARTICLE: case T_ASIDE: case T_BLOCKQUOTE: case T_CENTER: case T_DETAILS:
    case T_DIALOG: case T_DIV: case T_DL: case T_FIELDSET: case T_FIGCAPTION: case T_FIGURE: case T_FOOTER:
    case T_FORM: case T_H1: case T_H2: case T_H3: case T_H4: case T_H5: case T_H6: case T_HEADER: case T_HR:
    case T_MAIN: case T_MENU: case T_NAV: case T_OL: case T_P: case T_PRE: case T_SECTION: case T_TABLE:
    case T_UL: case T_LI: case T_DD: case T_DT: case T_SUMMARY: return 1;
    }
    return 0;
}

static int is_heading(int t) { return t >= T_H1 && t <= T_H6; }

/* --- Character references (&amp; &#228; ...) ---------------------------------- */
static const struct { const char *name; int code; } entities[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", 0xA0},
    {"copy", 0xA9}, {"reg", 0xAE}, {"trade", 0x2122}, {"hellip", 0x2026}, {"mdash", 0x2014},
    {"ndash", 0x2013}, {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"sbquo", 0x201A}, {"ldquo", 0x201C},
    {"rdquo", 0x201D}, {"bdquo", 0x201E}, {"laquo", 0xAB}, {"raquo", 0xBB}, {"lsaquo", 0x2039},
    {"rsaquo", 0x203A}, {"bull", 0x2022}, {"middot", 0xB7}, {"deg", 0xB0}, {"plusmn", 0xB1},
    {"times", 0xD7}, {"divide", 0xF7}, {"euro", 0x20AC}, {"pound", 0xA3}, {"yen", 0xA5}, {"cent", 0xA2},
    {"sect", 0xA7}, {"para", 0xB6}, {"auml", 0xE4}, {"ouml", 0xF6}, {"uuml", 0xFC}, {"Auml", 0xC4},
    {"Ouml", 0xD6}, {"Uuml", 0xDC}, {"szlig", 0xDF}, {"eacute", 0xE9}, {"egrave", 0xE8}, {"ecirc", 0xEA},
    {"euml", 0xEB}, {"Eacute", 0xC9}, {"Egrave", 0xC8}, {"agrave", 0xE0}, {"aacute", 0xE1},
    {"acirc", 0xE2}, {"atilde", 0xE3}, {"aring", 0xE5}, {"aelig", 0xE6}, {"Agrave", 0xC0},
    {"Aacute", 0xC1}, {"Aring", 0xC5}, {"AElig", 0xC6}, {"ccedil", 0xE7}, {"Ccedil", 0xC7},
    {"iacute", 0xED}, {"igrave", 0xEC}, {"icirc", 0xEE}, {"iuml", 0xEF}, {"oacute", 0xF3},
    {"ograve", 0xF2}, {"ocirc", 0xF4}, {"otilde", 0xF5}, {"oslash", 0xF8}, {"Oslash", 0xD8},
    {"uacute", 0xFA}, {"ugrave", 0xF9}, {"ucirc", 0xFB}, {"ntilde", 0xF1}, {"Ntilde", 0xD1},
    {"yacute", 0xFD}, {"yuml", 0xFF}, {"iexcl", 0xA1}, {"iquest", 0xBF}, {"shy", 0xAD},
    {"larr", 0x2190}, {"uarr", 0x2191}, {"rarr", 0x2192}, {"darr", 0x2193}, {"harr", 0x2194},
    {"lArr", 0x21D0}, {"rArr", 0x21D2}, {"hearts", 0x2665}, {"spades", 0x2660}, {"clubs", 0x2663},
    {"diams", 0x2666}, {"thinsp", 0x2009}, {"ensp", 0x2002}, {"emsp", 0x2003}, {"zwj", 0x200D},
    {"zwnj", 0x200C}, {"lrm", 0x200E}, {"rlm", 0x200F}, {"frac12", 0xBD}, {"frac14", 0xBC},
    {"frac34", 0xBE}, {"sup1", 0xB9}, {"sup2", 0xB2}, {"sup3", 0xB3}, {"micro", 0xB5},
    {"alpha", 0x3B1}, {"beta", 0x3B2}, {"gamma", 0x3B3}, {"delta", 0x3B4}, {"epsilon", 0x3B5},
    {"lambda", 0x3BB}, {"mu", 0x3BC}, {"pi", 0x3C0}, {"sigma", 0x3C3}, {"omega", 0x3C9},
    {"Delta", 0x394}, {"Omega", 0x3A9}, {"Sigma", 0x3A3}, {"infin", 0x221E}, {"ne", 0x2260},
    {"le", 0x2264}, {"ge", 0x2265}, {"asymp", 0x2248}, {"minus", 0x2212}, {"prime", 0x2032},
    {"Prime", 0x2033}, {"dagger", 0x2020}, {"Dagger", 0x2021}, {"permil", 0x2030}, {"loz", 0x25CA},
    {"check", 0x2713}, {"star", 0x2606}, {"curren", 0xA4}, {"brvbar", 0xA6}, {"uml", 0xA8},
    {"ordf", 0xAA}, {"ordm", 0xBA}, {"not", 0xAC}, {"macr", 0xAF}, {"acute", 0xB4}, {"cedil", 0xB8},
    {"oelig", 0x153}, {"OElig", 0x152}, {"scaron", 0x161}, {"Scaron", 0x160}, {"circ", 0x2C6},
    {"tilde", 0x2DC}, {"NewLine", '\n'}, {"Tab", '\t'}, {"colon", ':'}, {"comma", ','}, {"period", '.'},
    {"excl", '!'}, {"quest", '?'}, {"num", '#'}, {"dollar", '$'}, {"percnt", '%'}, {"lpar", '('},
    {"rpar", ')'}, {"ast", '*'}, {"plus", '+'}, {"sol", '/'}, {"semi", ';'}, {"equals", '='},
    {"lsqb", '['}, {"rsqb", ']'}, {"lowbar", '_'}, {"verbar", '|'}, {"lcub", '{'}, {"rcub", '}'},
    {"bsol", '\\'}, {"grave", '`'}, {"commat", '@'}, {"Hat", '^'},
};

/* windows-1252 bytes 0x80..0x9F */
static const unsigned short cp1252[32] = {
    0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D,
    0x17D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161,
    0x203A, 0x153, 0x9D, 0x17E, 0x178,
};

static void add_code(CBuf *b, int c) {
    char t[5];
    if (c <= 0 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
    if (c >= 0x80 && c < 0xA0) c = cp1252[c - 0x80];
    if (c < 0x10000) { c_buf_add(b, t, c_utf8_encode(t, c)); return; }
    t[0] = (char)(0xF0 | (c >> 18)); t[1] = (char)(0x80 | ((c >> 12) & 63));
    t[2] = (char)(0x80 | ((c >> 6) & 63)); t[3] = (char)(0x80 | (c & 63));
    c_buf_add(b, t, 4);
}

/* decode text with entities from s[0..n) into b */
static void decode_text(CBuf *b, const char *s, size_t n, int in_attr) {
    size_t i = 0;
    while (i < n) {
        if (s[i] != '&') {
            size_t j = i;
            while (j < n && s[j] != '&') j++;
            c_buf_add(b, s + i, j - i);
            i = j;
            continue;
        }
        size_t j = i + 1;
        if (j < n && s[j] == '#') {
            j++;
            int hex = 0, c = 0, digits = 0;
            if (j < n && (s[j] == 'x' || s[j] == 'X')) { hex = 1; j++; }
            while (j < n && (hex ? isxdigit((unsigned char)s[j]) : isdigit((unsigned char)s[j]))) {
                int d = isdigit((unsigned char)s[j]) ? s[j] - '0' : (tolower((unsigned char)s[j]) - 'a' + 10);
                if (c < 0x110000) c = c * (hex ? 16 : 10) + d;
                j++; digits++;
            }
            if (!digits) { c_buf_addc(b, '&'); i++; continue; }
            if (j < n && s[j] == ';') j++;
            add_code(b, c);
            i = j;
            continue;
        }
        while (j < n && j - i < 12 && isalnum((unsigned char)s[j])) j++;
        size_t nl = j - i - 1;
        size_t best = 0;
        int code = 0;
        for (size_t k = 0; k < sizeof(entities) / sizeof(entities[0]); k++) {
            const char *e = entities[k].name;
            size_t el = strlen(e);
            if (el <= nl && el > best && !memcmp(e, s + i + 1, el)) { best = el; code = entities[k].code; }
        }
        if (best) {
            size_t after = i + 1 + best;
            int semi = after < n && s[after] == ';';
            /* in links "?a=1&copy=2" must stay as it is */
            if (!semi && in_attr && after < n && (isalnum((unsigned char)s[after]) || s[after] == '='))
                best = 0;
            else {
                add_code(b, code);
                i = after + semi;
            }
        }
        if (!best) { c_buf_addc(b, '&'); i++; }
    }
}

/* --- Tree building -------------------------------------------------------------- */
typedef struct {
    Document *d;
    Node *stack[512];
    int sp;
    int in_svg;
} Builder;

static Node *new_node(Document *d, int type) {
    Node *n = arena_alloc(&d->arena, sizeof(Node));
    n->type = (unsigned char)type;
    n->min_w = -1;
    return n;
}

static void append(Node *parent, Node *n) {
    n->parent = parent;
    n->prev = parent->last;
    if (parent->last) parent->last->next = n; else parent->first = n;
    parent->last = n;
}

static Node *current(Builder *b) { return b->stack[b->sp - 1]; }

static void pop_to(Builder *b, int index) {            /* close stack[index] and everything above */
    if (index < 1) index = 1;                             /* never the document */
    b->sp = index;
}

/* find an open element with tag t, not looking past one of the 'stop' tags */
static int find_open(Builder *b, int t, const int *stops) {
    for (int i = b->sp - 1; i >= 1; i--) {
        int tag = b->stack[i]->tag;
        if (tag == t) return i;
        for (const int *s = stops; s && *s; s++) if (tag == *s) return -1;
    }
    return -1;
}

static const int stop_scope[] = {T_TABLE, T_TD, T_TH, T_CAPTION, T_HTML, T_BUTTON, T_OBJECT, T_TEMPLATE, 0};
static const int stop_list[] = {T_UL, T_OL, T_TABLE, T_TD, T_TH, T_HTML, T_TEMPLATE, 0};
static const int stop_dl[] = {T_DL, T_TABLE, T_TD, T_TH, T_HTML, 0};
static const int stop_table[] = {T_TABLE, T_HTML, T_TEMPLATE, 0};
static const int stop_row[] = {T_TR, T_TABLE, T_HTML, 0};
static const int stop_select[] = {T_SELECT, T_HTML, 0};

static void close_if_open(Builder *b, int t, const int *stops) {
    int i = find_open(b, t, stops);
    if (i > 0) pop_to(b, i);
}

static void start_tag(Builder *b, const char *name, Attr *attrs, int nattrs, int self_closing) {
    Document *d = b->d;
    int t = tag_lookup(name);
    if (t == T_HTML && d->html) {                          /* a second <html>: add its attributes */
        return;
    }
    if (t == T_BODY && d->body) return;
    if (t == T_HEAD && find_open(b, T_HEAD, 0) > 0) return;
    if (!b->in_svg) {
        if (closes_p(t)) close_if_open(b, T_P, stop_scope);
        if (t == T_LI) close_if_open(b, T_LI, stop_list);
        if (t == T_DT || t == T_DD) { close_if_open(b, T_DT, stop_dl); close_if_open(b, T_DD, stop_dl); }
        if (is_heading(t) && is_heading(current(b)->tag)) pop_to(b, b->sp - 1);
        if (t == T_TR) { close_if_open(b, T_TR, stop_table); }
        if (t == T_TD || t == T_TH) { close_if_open(b, T_TD, stop_row); close_if_open(b, T_TH, stop_row); }
        if (t == T_THEAD || t == T_TBODY || t == T_TFOOT) {
            close_if_open(b, T_THEAD, stop_table); close_if_open(b, T_TBODY, stop_table);
            close_if_open(b, T_TFOOT, stop_table);
        }
        if (t == T_OPTION) close_if_open(b, T_OPTION, stop_select);
        if (t == T_OPTGROUP) { close_if_open(b, T_OPTION, stop_select); close_if_open(b, T_OPTGROUP, stop_select); }
        if (t == T_A) close_if_open(b, T_A, stop_table);
        if (t == T_TABLE) close_if_open(b, T_P, stop_scope);
        if (t == T_BUTTON) close_if_open(b, T_BUTTON, stop_scope);
        if (t == T_FORM) { }
    }
    /* table parts outside a table are ignored */
    if ((t == T_TR || t == T_TD || t == T_TH || t == T_TBODY || t == T_THEAD || t == T_TFOOT) &&
        find_open(b, T_TABLE, 0) < 0) {
        return;
    }
    Node *n = new_node(d, N_ELEMENT);
    n->tag = (short)t;
    n->name = arena_strdup(&d->arena, name);
    n->attrs = attrs;
    n->nattrs = nattrs;
    append(current(b), n);
    if (t == T_HTML && !d->html) d->html = n;
    if (t == T_BODY && !d->body) d->body = n;
    if (t == T_SVG || t == T_MATH) b->in_svg++;
    if (is_void(t) || (self_closing && (b->in_svg || t == T_UNKNOWN))) {
        if (t == T_SVG || t == T_MATH) b->in_svg--;
        return;
    }
    if (b->sp < (int)(sizeof(b->stack) / sizeof(b->stack[0]))) b->stack[b->sp++] = n;
}

static void end_tag(Builder *b, const char *name) {
    int t = tag_lookup(name);
    if (t == T_BR) { start_tag(b, "br", 0, 0, 0); return; }
    if (t == T_HTML || t == T_BODY) return;                  /* keep everything after it in the body */
    for (int i = b->sp - 1; i >= 1; i--) {
        Node *n = b->stack[i];
        if (!strcmp(n->name, name)) {
            for (int k = i; k < b->sp; k++) if (b->stack[k]->tag == T_SVG || b->stack[k]->tag == T_MATH) b->in_svg--;
            if (b->in_svg < 0) b->in_svg = 0;
            pop_to(b, i);
            return;
        }
        /* a stray </div> must not close a table cell or the table itself */
        if (!b->in_svg && (n->tag == T_TD || n->tag == T_TH || n->tag == T_TABLE) &&
            t != T_TD && t != T_TH && t != T_TR && t != T_TABLE && t != T_TBODY && t != T_THEAD && t != T_TFOOT)
            return;
    }
}

static void add_text(Builder *b, const char *s, size_t n, int raw) {
    if (!n) return;
    Document *d = b->d;
    Node *parent = current(b);
    CBuf t = {0};
    if (raw) c_buf_add(&t, s, n); else decode_text(&t, s, n, 0);
    if (!t.len) { c_buf_free(&t); return; }
    Node *last = parent->last;
    if (last && last->type == N_TEXT) {                    /* join with the text before */
        char *joined = arena_alloc(&d->arena, last->text_len + t.len + 1);
        memcpy(joined, last->text, last->text_len);
        memcpy(joined + last->text_len, t.data, t.len);
        last->text = joined;
        last->text_len += (int)t.len;
    } else {
        Node *tn = new_node(d, N_TEXT);
        tn->text = arena_strndup(&d->arena, t.data, t.len);
        tn->text_len = (int)t.len;
        append(parent, tn);
    }
    c_buf_free(&t);
}

/* --- Tokenizer ----------------------------------------------------------------- */
static int raw_text_tag(const char *name) {
    return !strcmp(name, "script") || !strcmp(name, "style") || !strcmp(name, "textarea") ||
           !strcmp(name, "title") || !strcmp(name, "xmp") || !strcmp(name, "iframe") ||
           !strcmp(name, "noembed") || !strcmp(name, "noframes");
}

/* convert windows-1252 / latin1 to UTF-8 */
static char *latin1_to_utf8(const char *s, size_t n, size_t *out_n) {
    CBuf b = {0};
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) c_buf_addc(&b, (char)c);
        else add_code(&b, c);
    }
    *out_n = b.len;
    return b.data;
}

/* does the text look like UTF-8? (counts broken sequences) */
static int looks_utf8(const char *s, size_t n) {
    size_t bad = 0, good = 0;
    for (size_t i = 0; i < n && i < 200000; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) continue;
        int len = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : -1;
        if (len < 0 || i + len >= n) { bad++; continue; }
        int ok = 1;
        for (int k = 1; k <= len; k++) if ((s[i + k] & 0xC0) != 0x80) ok = 0;
        if (ok) { good++; i += len; } else bad++;
    }
    return bad == 0 || good > bad * 4;
}

static int detect_latin1(const char *s, size_t n) {
    size_t scan = n < 4096 ? n : 4096;
    char head[4097];
    memcpy(head, s, scan);
    head[scan] = 0;
    for (size_t i = 0; i < scan; i++) if (!head[i]) head[i] = ' ';
    const char *cs = str_istr(head, "charset=");
    if (cs) {
        cs += 8;
        while (*cs == '"' || *cs == '\'' || *cs == ' ') cs++;
        if (str_ieqn(cs, "iso-8859", 8) || str_ieqn(cs, "windows-125", 11) || str_ieqn(cs, "latin", 5) ||
            str_ieqn(cs, "us-ascii", 8))
            return 1;
        if (str_ieqn(cs, "utf-8", 5) || str_ieqn(cs, "utf8", 4)) return !looks_utf8(s, n);
    }
    return !looks_utf8(s, n);
}

static void parse_attrs(Document *d, const char **pp, const char *end, Attr **out, int *nout, int *self_closing) {
    const char *p = *pp;
    Attr tmp[64];
    int n = 0;
    *self_closing = 0;
    for (;;) {
        while (p < end && (isspace((unsigned char)*p) || *p == '/')) {
            if (*p == '/' && p + 1 < end && p[1] == '>') *self_closing = 1;
            p++;
        }
        if (p >= end || *p == '>') break;
        const char *ns = p;
        while (p < end && !isspace((unsigned char)*p) && *p != '=' && *p != '>' && !(*p == '/' && p + 1 < end && p[1] == '>')) p++;
        size_t nl = p - ns;
        while (p < end && isspace((unsigned char)*p)) p++;
        const char *vs = 0;
        size_t vl = 0;
        if (p < end && *p == '=') {
            p++;
            while (p < end && isspace((unsigned char)*p)) p++;
            if (p < end && (*p == '"' || *p == '\'')) {
                char q = *p++;
                vs = p;
                while (p < end && *p != q) p++;
                vl = p - vs;
                if (p < end) p++;
            } else {
                vs = p;
                while (p < end && !isspace((unsigned char)*p) && *p != '>') p++;
                vl = p - vs;
            }
        }
        if (nl && n < 64) {
            char *name = arena_strndup(&d->arena, ns, nl);
            str_lower(name);
            int dup = 0;
            for (int i = 0; i < n; i++) if (!strcmp(tmp[i].name, name)) dup = 1;
            if (!dup) {
                CBuf v = {0};
                if (vs) decode_text(&v, vs, vl, 1);
                tmp[n].name = name;
                tmp[n].value = arena_strndup(&d->arena, v.data ? v.data : "", v.len);
                c_buf_free(&v);
                n++;
            }
        }
    }
    *pp = p;
    *nout = n;
    *out = n ? arena_alloc(&d->arena, sizeof(Attr) * n) : 0;
    if (n) memcpy(*out, tmp, sizeof(Attr) * n);
}

static void collect(Document *d, Node *n) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type != N_ELEMENT) continue;
        if (c->tag == T_TITLE && !d->title[0]) node_text(c, d->title, sizeof(d->title));
        else if (c->tag == T_BASE) {
            const char *h = node_attr(c, "href");
            if (h && h[0]) {
                char tmp[2048];
                c_url_resolve(d->base_url, h, tmp, sizeof(tmp));
                snprintf(d->base_url, sizeof(d->base_url), "%s", tmp);
            }
        } else if (c->tag == T_STYLE && d->ncss < 64) {
            const char *media = node_attr(c, "media");
            if (!media || !str_istr(media, "print")) {
                CBuf t = {0};
                for (Node *k = c->first; k; k = k->next) if (k->type == N_TEXT) c_buf_add(&t, k->text, k->text_len);
                d->css[d->ncss].url = 0;
                d->css[d->ncss].text = arena_strndup(&d->arena, t.data ? t.data : "", t.len);
                d->ncss++;
                c_buf_free(&t);
            }
            continue;
        } else if (c->tag == T_LINK && d->ncss < 64) {
            const char *rel = node_attr(c, "rel"), *href = node_attr(c, "href"), *media = node_attr(c, "media");
            if (rel && href && href[0] && str_istr(rel, "icon") && !str_istr(rel, "mask")) {
                /* the site's icon: PNG wins (sharp at any size), then .ico; SVG cannot be shown */
                const char *type = node_attr(c, "type"), *sizes = node_attr(c, "sizes");
                char low[256];
                snprintf(low, sizeof(low), "%s", href);
                low[strcspn(low, "?#")] = 0;
                for (char *p = low; *p; p++) *p = (char)tolower((unsigned char)*p);
                int png = (type && str_istr(type, "png")) || strstr(low, ".png");
                int ico = (type && str_istr(type, "icon")) || strstr(low, ".ico");
                int svg = (type && str_istr(type, "svg")) || strstr(low, ".svg");
                int size = sizes ? atoi(sizes) : 0;
                int score = svg ? 0 : png ? (size >= 32 && size <= 256 ? 5 : str_istr(rel, "apple") ? 4 : 3) : ico ? 2 : 1;
                if (score > d->icon_score) {
                    c_url_resolve(d->base_url, href, d->icon_url, sizeof(d->icon_url));
                    d->icon_score = score;
                }
            }
            if (rel && href && href[0] && str_istr(rel, "stylesheet") && !str_istr(rel, "alternate") &&
                (!media || !str_istr(media, "print"))) {
                char tmp[2048];
                c_url_resolve(d->base_url, href, tmp, sizeof(tmp));
                d->css[d->ncss].url = arena_strdup(&d->arena, tmp);
                d->css[d->ncss].text = 0;
                d->ncss++;
            }
        } else if (c->tag == T_META) {
            const char *he = node_attr(c, "http-equiv"), *content = node_attr(c, "content");
            if (he && content && str_ieq(he, "refresh")) {
                const char *u = str_istr(content, "url=");
                d->has_refresh = 1;
                if (u) {
                    u += 4;
                    while (*u == '\'' || *u == '"' || *u == ' ') u++;
                    char tmp[1024];
                    snprintf(tmp, sizeof(tmp), "%s", u);
                    size_t L = strlen(tmp);
                    while (L && (tmp[L - 1] == '\'' || tmp[L - 1] == '"' || tmp[L - 1] == ' ')) tmp[--L] = 0;
                    c_url_resolve(d->base_url, tmp, d->refresh_url, sizeof(d->refresh_url));
                }
            }
        }
        if (c->tag != T_SVG && c->tag != T_TEMPLATE) collect(d, c);
    }
}

/* the tokenizer: bytes -> calls to start_tag / end_tag / add_text */
static void tokenize(Builder *b, const char *p, const char *end) {
    Document *d = b->d;
    while (p < end) {
        if (*p != '<') {
            const char *s = p;
            while (p < end && *p != '<') p++;
            add_text(b, s, p - s, 0);
            continue;
        }
        /* '<' */
        if (p + 4 <= end && !memcmp(p, "<!--", 4)) {
            const char *e = p + 4;
            while (e + 3 <= end && memcmp(e, "-->", 3)) e++;
            /* kept (scripts look for them, e.g. frameworks mark their parts with comments) */
            Node *cm = new_node(d, N_COMMENT);
            size_t cl = (e < end ? e : end) - (p + 4);
            cm->text = arena_strndup(&d->arena, p + 4, cl);
            cm->text_len = (int)cl;
            append(current(b), cm);
            p = e + 3 <= end ? e + 3 : end;
            continue;
        }
        if (p + 1 < end && (p[1] == '!' || p[1] == '?')) {         /* doctype, <![CDATA[, <?xml */
            const char *e = memchr(p, '>', end - p);
            p = e ? e + 1 : end;
            continue;
        }
        if (p + 1 < end && p[1] == '/') {
            const char *ns = p + 2;
            const char *q = ns;
            while (q < end && (isalnum((unsigned char)*q) || *q == '-' || *q == ':' || *q == '_')) q++;
            if (q == ns) {                                       /* "</ >" or "</3": a bogus comment */
                const char *e = memchr(p, '>', end - p);
                p = e ? e + 1 : end;
                continue;
            }
            char name[64];
            size_t nl = q - ns < 63 ? (size_t)(q - ns) : 63;
            memcpy(name, ns, nl);
            name[nl] = 0;
            str_lower(name);
            const char *e = memchr(q, '>', end - q);
            p = e ? e + 1 : end;
            end_tag(b, name);
            continue;
        }
        if (p + 1 < end && isalpha((unsigned char)p[1])) {
            const char *ns = p + 1, *q = ns;
            while (q < end && !isspace((unsigned char)*q) && *q != '>' && *q != '/') q++;
            char name[64];
            size_t nl = q - ns < 63 ? (size_t)(q - ns) : 63;
            memcpy(name, ns, nl);
            name[nl] = 0;
            str_lower(name);
            Attr *attrs;
            int nattrs, self_closing;
            parse_attrs(d, &q, end, &attrs, &nattrs, &self_closing);
            p = q < end ? q + 1 : end;
            start_tag(b, name, attrs, nattrs, self_closing);
            if (raw_text_tag(name) && !self_closing && !b->in_svg) {
                /* everything up to </name> is plain text */
                const char *s = p;
                const char *e = s;
                size_t L = strlen(name);
                while (e < end) {
                    if (e[0] == '<' && e + 2 + L <= end && e[1] == '/' && str_ieqn(e + 2, name, L) &&
                        (e + 2 + L == end || !isalnum((unsigned char)e[2 + L]))) break;
                    e++;
                }
                int t = tag_lookup(name);
                if (t == T_TEXTAREA || t == T_TITLE) add_text(b, s, e - s, 0);
                else add_text(b, s, e - s, 1);
                const char *gt = e < end ? memchr(e, '>', end - e) : 0;
                p = gt ? gt + 1 : end;
                end_tag(b, name);
            }
            continue;
        }
        add_text(b, "<", 1, 1);                                  /* a lone '<' is text */
        p++;
    }
}

Document *html_parse(const char *data, size_t len, const char *url) {
    Document *d = calloc(1, sizeof(Document));
    if (!d) return 0;
    snprintf(d->base_url, sizeof(d->base_url), "%s", url ? url : "about:blank");
    char *converted = 0;
    if (len >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF) {
        data += 3; len -= 3;                                  /* UTF-8 byte order mark */
    } else if (detect_latin1(data, len)) {
        size_t n2;
        converted = latin1_to_utf8(data, len, &n2);
        if (converted) { data = converted; len = n2; d->charset_latin1 = 1; }
    }
    Builder b;
    memset(&b, 0, sizeof(b));
    b.d = d;
    d->root = new_node(d, N_DOCUMENT);
    b.stack[0] = d->root;
    b.sp = 1;
    tokenize(&b, data, data + len);
    free(converted);
    if (!d->html) {
        for (Node *c = d->root->first; c; c = c->next) if (c->type == N_ELEMENT && c->tag == T_HTML) d->html = c;
    }
    if (!d->body) d->body = d->html ? d->html : d->root;
    collect(d, d->root);
    return d;
}

void doc_free(Document *d) {
    if (!d) return;
    css_free_sheets(d);
    arena_free(&d->style_arena);
    arena_free(&d->arena);
    free(d);
}

const char *node_attr(const Node *n, const char *name) {
    if (!n || n->type != N_ELEMENT) return 0;
    for (int i = 0; i < n->nattrs; i++) if (!strcmp(n->attrs[i].name, name)) return n->attrs[i].value;
    return 0;
}

Node *doc_find_id(Node *root, const char *id) {
    for (Node *c = root->first; c; c = c->next) {
        if (c->type != N_ELEMENT) continue;
        const char *v = node_attr(c, "id");
        if (v && !strcmp(v, id)) return c;
        if (c->tag == T_A) { v = node_attr(c, "name"); if (v && !strcmp(v, id)) return c; }
        Node *f = doc_find_id(c, id);
        if (f) return f;
    }
    return 0;
}

static void text_rec(const Node *n, CBuf *b) {
    for (const Node *c = n->first; c; c = c->next) {
        if (c->type == N_TEXT) c_buf_add(b, c->text, c->text_len);
        else if (c->type == N_ELEMENT && c->tag != T_SCRIPT && c->tag != T_STYLE) text_rec(c, b);
    }
}

void node_text(const Node *n, char *out, int max) {
    CBuf b = {0};
    text_rec(n, &b);
    int o = 0, space = 0;
    for (size_t i = 0; i < b.len && o < max - 1; i++) {
        char c = b.data[i];
        if (isspace((unsigned char)c)) { space = o > 0; continue; }
        if (space && o < max - 2) out[o++] = ' ';
        space = 0;
        out[o++] = c;
    }
    out[o] = 0;
    c_buf_free(&b);
}

/* --- Changing the tree (for JavaScript, js.c) ----------------------------------------------- */
Node *dom_create_element(Document *d, const char *name) {
    char low[64];
    snprintf(low, sizeof(low), "%s", name);
    str_lower(low);
    Node *n = new_node(d, N_ELEMENT);
    n->tag = (short)tag_lookup(low);
    n->name = arena_strdup(&d->arena, low);
    return n;
}

Node *dom_create_text(Document *d, const char *s, size_t len) {
    Node *n = new_node(d, N_TEXT);
    n->text = arena_strndup(&d->arena, s, len);
    n->text_len = (int)len;
    return n;
}

void dom_remove(Node *n) {
    Node *p = n->parent;
    if (!p) return;
    if (n->prev) n->prev->next = n->next; else p->first = n->next;
    if (n->next) n->next->prev = n->prev; else p->last = n->prev;
    n->parent = n->prev = n->next = 0;
}

/* put child into parent before 'before' (0 = at the end); takes it from where it was */
int dom_insert(Node *parent, Node *child, Node *before) {
    if (!parent || !child || child == parent || (before && before->parent != parent)) return -1;
    for (Node *a = parent; a; a = a->parent) if (a == child) return -1;   /* no loops */
    if (child == before) return 0;
    dom_remove(child);
    child->parent = parent;
    if (!before) {
        child->prev = parent->last;
        child->next = 0;
        if (parent->last) parent->last->next = child; else parent->first = child;
        parent->last = child;
    } else {
        child->next = before;
        child->prev = before->prev;
        if (before->prev) before->prev->next = child; else parent->first = child;
        before->prev = child;
    }
    return 0;
}

void dom_set_attr(Document *d, Node *n, const char *name, const char *value) {
    if (!n || n->type != N_ELEMENT) return;
    char low[128];
    snprintf(low, sizeof(low), "%s", name);
    str_lower(low);
    if (!strcmp(low, "class")) n->cls_ready = 0;          /* the class cache of css.c */
    for (int i = 0; i < n->nattrs; i++)
        if (!strcmp(n->attrs[i].name, low)) { n->attrs[i].value = arena_strdup(&d->arena, value); return; }
    Attr *na = arena_alloc(&d->arena, sizeof(Attr) * (n->nattrs + 1));
    if (n->nattrs) memcpy(na, n->attrs, sizeof(Attr) * n->nattrs);
    na[n->nattrs].name = arena_strdup(&d->arena, low);
    na[n->nattrs].value = arena_strdup(&d->arena, value);
    n->attrs = na;
    n->nattrs++;
}

void dom_remove_attr(Node *n, const char *name) {
    if (!n || n->type != N_ELEMENT) return;
    for (int i = 0; i < n->nattrs; i++)
        if (!strcmp(n->attrs[i].name, name)) {
            memmove(&n->attrs[i], &n->attrs[i + 1], sizeof(Attr) * (n->nattrs - i - 1));
            n->nattrs--;
            if (!strcmp(name, "class")) n->cls_ready = 0;
            return;
        }
}

void dom_set_text(Document *d, Node *n, const char *s, size_t len) {
    if (n->type == N_TEXT || n->type == N_COMMENT) {
        n->text = arena_strndup(&d->arena, s, len);
        n->text_len = (int)len;
        return;
    }
    while (n->first) dom_remove(n->first);
    if (len) dom_insert(n, dom_create_text(d, s, len), 0);
}

/* parse html as the children of parent, before 'before' (innerHTML, insertAdjacentHTML, document.write) */
void html_parse_fragment(Document *d, Node *parent, Node *before, const char *html, size_t len) {
    Node *box = new_node(d, N_ELEMENT);         /* parsed into a box first: the parser keeps its usual rules */
    box->tag = parent->type == N_ELEMENT ? parent->tag : T_DIV;
    box->name = parent->type == N_ELEMENT ? parent->name : (char *)"div";
    Node *top = new_node(d, N_DOCUMENT);
    Builder b;
    memset(&b, 0, sizeof(b));
    b.d = d;
    b.stack[0] = top;
    b.stack[1] = box;
    b.sp = 2;
    /* <html>/<body> inside are ignored like in a page that already has them */
    Node *sh = d->html, *sb = d->body;
    if (!d->html) d->html = box;
    if (!d->body) d->body = box;
    tokenize(&b, html, html + len);
    d->html = sh;
    d->body = sb;
    while (box->first) {
        Node *k = box->first;
        dom_remove(k);
        dom_insert(parent, k, before);
    }
}

/* the tree as HTML again (innerHTML / outerHTML) */
static int raw_tag(const Node *n) { return n->tag == T_SCRIPT || n->tag == T_STYLE; }

static void esc(CBuf *b, const char *s, size_t n, int attr) {
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '&') c_buf_adds(b, "&amp;");
        else if (c == '<' && !attr) c_buf_adds(b, "&lt;");
        else if (c == '>' && !attr) c_buf_adds(b, "&gt;");
        else if (c == '"' && attr) c_buf_adds(b, "&quot;");
        else if ((unsigned char)c == 0xC2 && i + 1 < n && (unsigned char)s[i + 1] == 0xA0) { c_buf_adds(b, "&nbsp;"); i++; }
        else c_buf_addc(b, c);
    }
}

void html_serialize(const Node *n, CBuf *b, int outer) {
    if (n->type == N_TEXT) {
        if (n->parent && n->parent->type == N_ELEMENT && raw_tag(n->parent)) c_buf_add(b, n->text, n->text_len);
        else esc(b, n->text, n->text_len, 0);
        return;
    }
    if (n->type == N_COMMENT) {
        if (outer) { c_buf_adds(b, "<!--"); c_buf_add(b, n->text, n->text_len); c_buf_adds(b, "-->"); }
        return;
    }
    if (n->type == N_ELEMENT && n->name[0] == '#') outer = 0;  /* a script's fragment: only its children */
    if (outer && n->type == N_ELEMENT) {
        c_buf_addc(b, '<');
        c_buf_adds(b, n->name);
        for (int i = 0; i < n->nattrs; i++) {
            c_buf_addc(b, ' ');
            c_buf_adds(b, n->attrs[i].name);
            c_buf_adds(b, "=\"");
            esc(b, n->attrs[i].value, strlen(n->attrs[i].value), 1);
            c_buf_addc(b, '"');
        }
        c_buf_addc(b, '>');
        if (is_void(n->tag)) return;
    }
    for (const Node *c = dom_first(n); c; c = dom_next(c)) html_serialize(c, b, 1);
    if (outer && n->type == N_ELEMENT) {
        c_buf_adds(b, "</");
        c_buf_adds(b, n->name);
        c_buf_addc(b, '>');
    }
}
