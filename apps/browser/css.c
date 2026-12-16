/* Browser -- CSS: style sheets, selectors and the cascade.

   1. css_parse_sheet: text -> rules (selectors + declarations)
   2. css_compute: for every element, find the rules that match it (fast,
      through an index by id / class / tag), sort them by importance,
      specificity and order, and turn the winning values into a Style.
   Supported: tag, .class, #id, [attr], [attr=v] (also ^= $= *= ~= |=), *,
   descendant / child / + / ~ combinators, :first-child, :last-child,
   :nth-child(), :not(), :is(), :root, :link ...; @media with width queries;
   custom properties with var(); calc()/min()/max()/clamp() (simple cases). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include "browser.h"

/* --- Properties ---------------------------------------------------------------- */
enum {
    P_DISPLAY, P_POSITION, P_FLOAT, P_CLEAR, P_WHITE_SPACE, P_TEXT_ALIGN, P_FONT_FAMILY, P_FONT_WEIGHT,
    P_FONT_STYLE, P_FONT_SIZE, P_LINE_HEIGHT, P_TEXT_DECORATION, P_LIST_STYLE_TYPE, P_LIST_STYLE_POSITION,
    P_VISIBILITY, P_TEXT_TRANSFORM, P_BOX_SIZING, P_FLEX_DIRECTION, P_FLEX_WRAP, P_JUSTIFY_CONTENT,
    P_ALIGN_ITEMS, P_ALIGN_SELF, P_VERTICAL_ALIGN, P_OVERFLOW, P_BORDER_COLLAPSE, P_TABLE_LAYOUT, P_COLOR,
    P_BACKGROUND_COLOR, P_BACKGROUND_IMAGE, P_WIDTH, P_HEIGHT, P_MIN_WIDTH, P_MAX_WIDTH, P_MIN_HEIGHT,
    P_MAX_HEIGHT, P_MARGIN_TOP, P_MARGIN_RIGHT, P_MARGIN_BOTTOM, P_MARGIN_LEFT, P_PADDING_TOP,
    P_PADDING_RIGHT, P_PADDING_BOTTOM, P_PADDING_LEFT, P_BTW, P_BRW, P_BBW, P_BLW, P_BTS, P_BRS, P_BBS,
    P_BLS, P_BTC, P_BRC, P_BBC, P_BLC, P_BORDER_RADIUS, P_ROW_GAP, P_COLUMN_GAP, P_LETTER_SPACING,
    P_TEXT_INDENT, P_BORDER_SPACING, P_ORDER, P_FLEX_GROW, P_FLEX_SHRINK, P_FLEX_BASIS, P_TOP, P_RIGHT,
    P_BOTTOM, P_LEFT, P_GRID_COLUMNS, P_WHITE_SPACE_COLLAPSE, P_TEXT_WRAP,
    P_Z_INDEX, P_OPACITY, P_CLIP, P_CLIP_PATH, P_TRANSFORM, P_GCS, P_GCE, P_GRS, P_GRE, P_GRID_AREAS,
    P_GRID_ROWS, P_GRID_AUTO_FLOW, P_JUSTIFY_SELF, P_JUSTIFY_ITEMS, P_ASPECT_RATIO, P_OVERFLOW_X, P_OVERFLOW_Y, P_CONTENT,
    P_LONGHANDS,
    /* shorthands */
    P_MARGIN = P_LONGHANDS, P_PADDING, P_BORDER, P_BORDER_TOP, P_BORDER_RIGHT, P_BORDER_BOTTOM, P_BORDER_LEFT,
    P_BORDER_WIDTH, P_BORDER_STYLE, P_BORDER_COLOR, P_BACKGROUND, P_FONT, P_LIST_STYLE, P_FLEX, P_FLEX_FLOW,
    P_GAP, P_INSET, P_PLACE_ITEMS, P_MARGIN_INLINE, P_MARGIN_BLOCK, P_PADDING_INLINE, P_PADDING_BLOCK,
    P_GRID_COLUMN, P_GRID_ROW, P_GRID_AREA, P_GRID_TEMPLATE, P_PLACE_SELF,
    P_COUNT
};

static const char *prop_names[P_COUNT] = {
    "display", "position", "float", "clear", "white-space", "text-align", "font-family", "font-weight",
    "font-style", "font-size", "line-height", "text-decoration", "list-style-type", "list-style-position",
    "visibility", "text-transform", "box-sizing", "flex-direction", "flex-wrap", "justify-content",
    "align-items", "align-self", "vertical-align", "overflow", "border-collapse", "table-layout", "color",
    "background-color", "background-image", "width", "height", "min-width", "max-width", "min-height",
    "max-height", "margin-top", "margin-right", "margin-bottom", "margin-left", "padding-top",
    "padding-right", "padding-bottom", "padding-left", "border-top-width", "border-right-width",
    "border-bottom-width", "border-left-width", "border-top-style", "border-right-style",
    "border-bottom-style", "border-left-style", "border-top-color", "border-right-color",
    "border-bottom-color", "border-left-color", "border-radius", "row-gap", "column-gap", "letter-spacing",
    "text-indent", "border-spacing", "order", "flex-grow", "flex-shrink", "flex-basis", "top", "right",
    "bottom", "left", "grid-template-columns", "white-space-collapse", "text-wrap-mode",
    "z-index", "opacity", "clip", "clip-path", "transform", "grid-column-start", "grid-column-end",
    "grid-row-start", "grid-row-end", "grid-template-areas", "grid-template-rows", "grid-auto-flow",
    "justify-self", "justify-items", "aspect-ratio", "overflow-x", "overflow-y", "content",
    "margin", "padding", "border", "border-top", "border-right", "border-bottom", "border-left",
    "border-width", "border-style", "border-color", "background", "font", "list-style", "flex", "flex-flow",
    "gap", "inset", "place-items", "margin-inline", "margin-block", "padding-inline", "padding-block",
    "grid-column", "grid-row", "grid-area", "grid-template", "place-self",
};

static int inherited(int p) {
    switch (p) {
    case P_WHITE_SPACE: case P_TEXT_ALIGN: case P_FONT_FAMILY: case P_FONT_WEIGHT: case P_FONT_STYLE:
    case P_FONT_SIZE: case P_LINE_HEIGHT: case P_LIST_STYLE_TYPE: case P_LIST_STYLE_POSITION:
    case P_VISIBILITY: case P_TEXT_TRANSFORM: case P_BORDER_COLLAPSE: case P_COLOR: case P_LETTER_SPACING:
    case P_TEXT_INDENT: case P_BORDER_SPACING: case P_TEXT_DECORATION: case P_WHITE_SPACE_COLLAPSE:
    case P_TEXT_WRAP: return 1;
    }
    return 0;
}

/* name -> property (a small hash so that thousands of declarations parse fast) */
static int prop_hash[512];
static int prop_hash_ready;
static unsigned hash_str(const char *s, size_t n) {
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)tolower((unsigned char)s[i])) * 16777619u;
    return h;
}
static int prop_lookup(const char *s, size_t n) {
    if (!prop_hash_ready) {
        for (int i = 0; i < 512; i++) prop_hash[i] = -1;
        for (int p = 0; p < P_COUNT; p++) {
            unsigned h = hash_str(prop_names[p], strlen(prop_names[p])) & 511;
            while (prop_hash[h] >= 0) h = (h + 1) & 511;
            prop_hash[h] = p;
        }
        prop_hash_ready = 1;
    }
    unsigned h = hash_str(s, n) & 511;
    while (prop_hash[h] >= 0) {
        const char *name = prop_names[prop_hash[h]];
        if (strlen(name) == n && str_ieqn(s, name, n)) return prop_hash[h];
        h = (h + 1) & 511;
    }
    if (n == 20 && str_ieqn(s, "text-decoration-line", 20)) return P_TEXT_DECORATION;
    if (n == 8 && str_ieqn(s, "grid-gap", 8)) return P_GAP;
    if (n == 12 && str_ieqn(s, "grid-row-gap", 12)) return P_ROW_GAP;
    if (n == 15 && str_ieqn(s, "grid-column-gap", 15)) return P_COLUMN_GAP;
    if (n == 19 && str_ieqn(s, "margin-inline-start", 19)) return P_MARGIN_LEFT;
    if (n == 17 && str_ieqn(s, "margin-inline-end", 17)) return P_MARGIN_RIGHT;
    if (n == 20 && str_ieqn(s, "padding-inline-start", 20)) return P_PADDING_LEFT;
    if (n == 18 && str_ieqn(s, "padding-inline-end", 18)) return P_PADDING_RIGHT;
    if (n == 18 && str_ieqn(s, "margin-block-start", 18)) return P_MARGIN_TOP;
    if (n == 16 && str_ieqn(s, "margin-block-end", 16)) return P_MARGIN_BOTTOM;
    if (n == 11 && str_ieqn(s, "inline-size", 11)) return P_WIDTH;
    if (n == 15 && str_ieqn(s, "max-inline-size", 15)) return P_MAX_WIDTH;
    return -1;
}

/* --- Sheets -------------------------------------------------------------------- */
#define PS_FIRST_CHILD   0x001
#define PS_LAST_CHILD    0x002
#define PS_ONLY_CHILD    0x004
#define PS_LINK          0x008
#define PS_ROOT          0x010
#define PS_EMPTY         0x020
#define PS_NEVER         0x040
#define PS_FIRST_TYPE    0x080
#define PS_LAST_TYPE     0x100
#define PS_CHECKED       0x200
#define PS_DISABLED      0x400

typedef struct AttrSel {
    const char *name, *value;
    char op;                        /* 0 exists, '=', '~', '|', '^', '$', '*' */
    char icase;
} AttrSel;

typedef struct Compound Compound;
typedef struct {
    Compound *alts;                 /* :not(a, b) / :is(...): compounds */
    int nalts;
    char is_not;
} SubSel;

struct Compound {
    const char *tag;                /* 0 = any */
    const char *id;
    unsigned *class_hash;
    const char **classes;
    int nclasses;
    AttrSel *attrs;
    int nattrs;
    unsigned pseudo;
    short nth_a, nth_b;             /* :nth-child(an+b); nth_set */
    char nth_set, nth_type, nth_last;
    SubSel *subs;
    int nsubs;
    char comb;                      /* combinator to the compound on the LEFT: ' ', '>', '+', '~' (0: none) */
    char pseudo_el;                 /* ::before (1) / ::after (2) */
};

typedef struct {
    Compound *parts;                /* left to right */
    int n;
    int spec;
    unsigned anc[4];                /* hashes some ancestor must have (quick "no" via the ancestor filter) */
    int nanc;
    char pseudo_el;                 /* the rule styles the element's ::before (1) / ::after (2) box */
} Selector;

typedef struct {
    short prop;                     /* P_..., or -1 = custom property (--name) */
    char important;
    const char *name;               /* custom property name */
    const char *value;
} Decl;

typedef struct {
    Selector *sels;
    int nsels;
    Decl *decls;
    int ndecls;
    int order;
    int origin;                     /* 0 = browser, 1 = page */
} Rule;

struct Sheet {
    Rule *rules;
    int n, cap;
    int origin;
};

/* the viewport width @media is evaluated against */
static int media_width = 1024;
static int rule_counter;

static const char *skip_ws(const char *p) {
    for (;;) {
        while (isspace((unsigned char)*p)) p++;
        if (p[0] == '/' && p[1] == '*') {
            const char *e = strstr(p + 2, "*/");
            p = e ? e + 2 : p + strlen(p);
            continue;
        }
        if (p[0] == '<' && !strncmp(p, "<!--", 4)) { p += 4; continue; }
        if (p[0] == '-' && !strncmp(p, "-->", 3)) { p += 3; continue; }
        return p;
    }
}

/* end of a block: matching '}' (respects nesting, strings, comments) */
static const char *block_end(const char *p) {
    int depth = 0;
    while (*p) {
        if (*p == '"' || *p == '\'') {
            char q = *p++;
            while (*p && *p != q) { if (*p == '\\' && p[1]) p++; p++; }
            if (*p) p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            const char *e = strstr(p + 2, "*/");
            p = e ? e + 2 : p + strlen(p);
            continue;
        }
        if (*p == '{') depth++;
        else if (*p == '}') { if (depth == 0) return p; depth--; }
        p++;
    }
    return p;
}

static int ident_char(char c) { return isalnum((unsigned char)c) || c == '-' || c == '_' || (unsigned char)c >= 0x80 || c == '\\'; }

static const char *read_ident(Arena *a, const char *p, const char **out) {
    const char *s = p;
    char tmp[256];
    int n = 0;
    while (ident_char(*p)) {
        if (*p == '\\' && p[1]) {           /* escapes: \: \. \3A etc. */
            p++;
            if (isxdigit((unsigned char)*p)) {
                int c = 0, k = 0;
                while (k < 6 && isxdigit((unsigned char)*p)) { c = c * 16 + (isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10)); p++; k++; }
                if (*p == ' ') p++;
                if (n < 250) n += c_utf8_encode(tmp + n, c);
                continue;
            }
        }
        if (n < 250) tmp[n++] = *p;
        p++;
    }
    (void)s;
    tmp[n] = 0;
    *out = arena_strndup(a, tmp, n);
    return p;
}

static int parse_nth(const char *s, short *a, short *b) {
    while (isspace((unsigned char)*s)) s++;
    if (str_ieqn(s, "odd", 3)) { *a = 2; *b = 1; return 1; }
    if (str_ieqn(s, "even", 4)) { *a = 2; *b = 0; return 1; }
    int sign = 1, A = 0, B = 0, hasn = 0;
    const char *p = s;
    if (*p == '+') p++;
    else if (*p == '-') { sign = -1; p++; }
    if (isdigit((unsigned char)*p)) { A = strtol(p, (char **)&p, 10); }
    else A = 1;
    if (*p == 'n' || *p == 'N') {
        hasn = 1;
        p++;
        A *= sign;
        while (isspace((unsigned char)*p)) p++;
        if (*p == '+' || *p == '-') {
            int s2 = *p == '-' ? -1 : 1;
            p++;
            while (isspace((unsigned char)*p)) p++;
            B = s2 * strtol(p, (char **)&p, 10);
        }
    } else { B = sign * A; A = 0; }
    if (!hasn && A) return 0;
    *a = (short)A;
    *b = (short)B;
    return 1;
}

static int parse_compound_list(Arena *a, const char *s, const char *e, Compound **out, int *n, int *spec);

/* one compound selector, e.g. div.note#x[lang]:first-child. Returns 0 if not understood */
static const char *parse_compound(Arena *a, const char *p, Compound *c, int *spec, int *ok) {
    const char *classes[32];
    AttrSel attrs[16];
    SubSel subs[8];
    int nc = 0, na = 0, ns = 0;
    *ok = 1;
    if (*p == '*') p++;
    else if (ident_char(*p)) {
        const char *t;
        p = read_ident(a, p, &t);
        char *l = (char *)t;
        str_lower(l);
        c->tag = t;
        *spec += 1;
    }
    for (;;) {
        if (*p == '.') {
            const char *cl;
            p = read_ident(a, p + 1, &cl);
            if (nc < 32) classes[nc++] = cl;
            *spec += 256;
        } else if (*p == '#') {
            p = read_ident(a, p + 1, &c->id);
            *spec += 65536;
        } else if (*p == '[') {
            p++;
            while (isspace((unsigned char)*p)) p++;
            AttrSel as = {0};
            const char *nm;
            p = read_ident(a, p, &nm);
            str_lower((char *)nm);
            as.name = nm;
            while (isspace((unsigned char)*p)) p++;
            if (*p == '=' || ((*p == '~' || *p == '|' || *p == '^' || *p == '$' || *p == '*') && p[1] == '=')) {
                as.op = *p;
                p += *p == '=' ? 1 : 2;
                while (isspace((unsigned char)*p)) p++;
                if (*p == '"' || *p == '\'') {
                    char q = *p++;
                    const char *vs = p;
                    while (*p && *p != q) p++;
                    as.value = arena_strndup(a, vs, p - vs);
                    if (*p) p++;
                } else {
                    const char *v;
                    p = read_ident(a, p, &v);
                    as.value = v;
                }
                while (isspace((unsigned char)*p)) p++;
                if (*p == 'i' || *p == 'I') { as.icase = 1; p++; }
                else if (*p == 's' || *p == 'S') p++;
            }
            while (*p && *p != ']') p++;
            if (*p == ']') p++;
            if (na < 16) attrs[na++] = as;
            *spec += 256;
        } else if (*p == ':') {
            p++;
            if (*p == ':') {                             /* ::before, ::after (others: never) */
                p++;
                const char *nm;
                p = read_ident(a, p, &nm);
                if (*p == '(') { int d = 0; while (*p) { if (*p == '(') d++; if (*p == ')' && --d == 0) { p++; break; } p++; } }
                if (str_ieq(nm, "before") && !c->pseudo_el) { c->pseudo_el = 1; *spec += 1; }
                else if (str_ieq(nm, "after") && !c->pseudo_el) { c->pseudo_el = 2; *spec += 1; }
                else c->pseudo |= PS_NEVER;
                continue;
            }
            const char *nm;
            p = read_ident(a, p, &nm);
            if ((str_ieq(nm, "before") || str_ieq(nm, "after")) && *p != '(') {   /* the old one-colon spelling */
                if (!c->pseudo_el) { c->pseudo_el = str_ieq(nm, "before") ? 1 : 2; *spec += 1; }
                else c->pseudo |= PS_NEVER;
                continue;
            }
            const char *arg = 0, *arge = 0;
            if (*p == '(') {
                int d = 0;
                arg = p + 1;
                while (*p) {
                    if (*p == '(') d++;
                    if (*p == ')' && --d == 0) { arge = p; p++; break; }
                    p++;
                }
                if (!arge) arge = p;
            }
            if (str_ieq(nm, "first-child")) { c->pseudo |= PS_FIRST_CHILD; *spec += 256; }
            else if (str_ieq(nm, "last-child")) { c->pseudo |= PS_LAST_CHILD; *spec += 256; }
            else if (str_ieq(nm, "only-child")) { c->pseudo |= PS_ONLY_CHILD; *spec += 256; }
            else if (str_ieq(nm, "first-of-type")) { c->pseudo |= PS_FIRST_TYPE; *spec += 256; }
            else if (str_ieq(nm, "last-of-type")) { c->pseudo |= PS_LAST_TYPE; *spec += 256; }
            else if (str_ieq(nm, "link") || str_ieq(nm, "any-link")) { c->pseudo |= PS_LINK; *spec += 256; }
            else if (str_ieq(nm, "root")) { c->pseudo |= PS_ROOT; *spec += 256; }
            else if (str_ieq(nm, "empty")) { c->pseudo |= PS_EMPTY; *spec += 256; }
            else if (str_ieq(nm, "checked")) { c->pseudo |= PS_CHECKED; *spec += 256; }
            else if (str_ieq(nm, "disabled")) { c->pseudo |= PS_DISABLED; *spec += 256; }
            else if (str_ieq(nm, "enabled") || str_ieq(nm, "defined") || str_ieq(nm, "scope")) { *spec += 256; }
            else if ((str_ieq(nm, "nth-child") || str_ieq(nm, "nth-of-type") || str_ieq(nm, "nth-last-child") ||
                      str_ieq(nm, "nth-last-of-type")) && arg) {
                char tmp[64];
                size_t L = arge - arg < 63 ? (size_t)(arge - arg) : 63;
                memcpy(tmp, arg, L);
                tmp[L] = 0;
                if (strstr(tmp, " of ")) *ok = 0;
                if (!parse_nth(tmp, &c->nth_a, &c->nth_b)) *ok = 0;
                c->nth_set = 1;
                c->nth_type = str_istr(nm, "of-type") != 0;
                c->nth_last = str_istr(nm, "last") != 0;
                *spec += 256;
            } else if ((str_ieq(nm, "not") || str_ieq(nm, "is") || str_ieq(nm, "where") || str_ieq(nm, "matches") ||
                        str_ieq(nm, "-webkit-any")) && arg) {
                SubSel ss = {0};
                int sp = 0;
                ss.is_not = str_ieq(nm, "not");
                if (!parse_compound_list(a, arg, arge, &ss.alts, &ss.nalts, &sp)) *ok = 0;
                if (ns < 8) subs[ns++] = ss;
                if (!str_ieq(nm, "where")) *spec += sp;
            } else {
                /* :hover, :focus, :visited, :has() ... never true here (no mouse states, no JS) */
                c->pseudo |= PS_NEVER;
            }
        } else break;
    }
    if (nc) {
        c->classes = arena_alloc(a, sizeof(char *) * nc);
        memcpy(c->classes, classes, sizeof(char *) * nc);
        c->class_hash = arena_alloc(a, sizeof(unsigned) * nc);
        for (int i = 0; i < nc; i++) c->class_hash[i] = hash_str(classes[i], strlen(classes[i]));
    }
    c->nclasses = nc;
    if (na) { c->attrs = arena_alloc(a, sizeof(AttrSel) * na); memcpy(c->attrs, attrs, sizeof(AttrSel) * na); }
    c->nattrs = na;
    if (ns) { c->subs = arena_alloc(a, sizeof(SubSel) * ns); memcpy(c->subs, subs, sizeof(SubSel) * ns); }
    c->nsubs = ns;
    return p;
}

/* "a, .b, c:first-child" (no combinators) for :not()/:is() */
static int parse_compound_list(Arena *a, const char *s, const char *e, Compound **out, int *n, int *spec) {
    char tmp[512];
    size_t L = e - s < 511 ? (size_t)(e - s) : 511;
    memcpy(tmp, s, L);
    tmp[L] = 0;
    Compound list[16];
    int cnt = 0, best = 0;
    const char *p = tmp;
    while (*p) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        Compound c;
        memset(&c, 0, sizeof(c));
        int sp = 0, ok;
        const char *q = parse_compound(a, p, &c, &sp, &ok);
        while (isspace((unsigned char)*q)) q++;
        if (!ok || q == p || (*q && *q != ',')) return 0;    /* combinators inside: not supported */
        if (cnt < 16) list[cnt++] = c;
        if (sp > best) best = sp;
        p = *q == ',' ? q + 1 : q;
    }
    *out = arena_alloc(a, sizeof(Compound) * (cnt ? cnt : 1));
    memcpy(*out, list, sizeof(Compound) * cnt);
    *n = cnt;
    *spec += best;
    return 1;
}

/* a full selector "div > p.x a" into sel; 0 = not understood (the rule is dropped) */
static int parse_selector(Arena *a, const char *s, const char *e, Selector *sel) {
    char tmp[1024];
    size_t L = e - s < 1023 ? (size_t)(e - s) : 1023;
    memcpy(tmp, s, L);
    tmp[L] = 0;
    Compound parts[32];
    int n = 0, spec = 0;
    const char *p = tmp;
    char comb = 0;
    while (isspace((unsigned char)*p)) p++;
    while (*p) {
        Compound c;
        memset(&c, 0, sizeof(c));
        int ok;
        const char *q = parse_compound(a, p, &c, &spec, &ok);
        if (!ok || q == p) return 0;
        if (n && parts[n - 1].pseudo_el) return 0;       /* "a::before b": nothing */
        c.comb = n ? comb : 0;
        if (n < 32) parts[n++] = c;
        p = q;
        int ws = 0;
        while (isspace((unsigned char)*p)) { p++; ws = 1; }
        if (*p == '>' || *p == '+' || *p == '~') {
            comb = *p++;
            while (isspace((unsigned char)*p)) p++;
        } else if (ws && *p) comb = ' ';
        else if (*p) return 0;
    }
    if (!n) return 0;
    sel->parts = arena_alloc(a, sizeof(Compound) * n);
    memcpy(sel->parts, parts, sizeof(Compound) * n);
    sel->n = n;
    sel->spec = spec;
    sel->nanc = 0;
    sel->pseudo_el = parts[n - 1].pseudo_el;
    /* compound k is an ancestor of the subject if the combinator after it is ' ' or '>' */
    for (int k = n - 2; k >= 0 && sel->nanc < 4; k--) {
        char cb = parts[k + 1].comb;
        if (cb != ' ' && cb != '>') continue;
        const Compound *c = &parts[k];
        if (c->id && sel->nanc < 4) sel->anc[sel->nanc++] = hash_str(c->id, strlen(c->id)) * 3 + 1;
        for (int i = 0; i < c->nclasses && sel->nanc < 4; i++) sel->anc[sel->nanc++] = c->class_hash[i] * 3 + 2;
        if (c->tag && sel->nanc < 4) sel->anc[sel->nanc++] = hash_str(c->tag, strlen(c->tag)) * 3;
    }
    return 1;
}

static void parse_decls(Arena *a, const char *s, const char *e, Decl **out, int *nout) {
    Decl tmp[256];
    int n = 0;
    const char *p = s;
    while (p < e) {
        while (p < e && (isspace((unsigned char)*p) || *p == ';')) p++;
        if (p >= e) break;
        if (p[0] == '/' && p + 1 < e && p[1] == '*') {
            const char *c = strstr(p + 2, "*/");
            p = c && c < e ? c + 2 : e;
            continue;
        }
        const char *ns = p;
        while (p < e && *p != ':' && *p != ';') p++;
        if (p >= e || *p == ';') continue;
        const char *ne = p;
        while (ne > ns && isspace((unsigned char)ne[-1])) ne--;
        p++;
        const char *vs = p;
        int depth = 0;
        while (p < e) {
            if (*p == '"' || *p == '\'') {
                char q = *p++;
                while (p < e && *p != q) { if (*p == '\\') p++; p++; }
                if (p < e) p++;
                continue;
            }
            if (*p == '(') depth++;
            else if (*p == ')') depth--;
            else if (*p == '{') depth++;
            else if (*p == '}') depth--;
            else if (*p == ';' && depth <= 0) break;
            p++;
        }
        const char *ve = p;
        while (ve > vs && isspace((unsigned char)ve[-1])) ve--;
        while (vs < ve && isspace((unsigned char)*vs)) vs++;
        Decl d = {0};
        /* !important */
        const char *bang = ve;
        while (bang > vs && bang[-1] != '!') bang--;
        if (bang > vs && str_ieqn(bang, "important", 9)) {
            d.important = 1;
            ve = bang - 1;
            while (ve > vs && isspace((unsigned char)ve[-1])) ve--;
        }
        if (ne - ns > 2 && ns[0] == '-' && ns[1] == '-') {
            d.prop = -1;
            d.name = arena_strndup(a, ns, ne - ns);
        } else {
            int pr = prop_lookup(ns, ne - ns);
            if (pr < 0) continue;
            d.prop = (short)pr;
        }
        d.value = arena_strndup(a, vs, ve - vs);
        if (n < 256) tmp[n++] = d;
    }
    *out = n ? arena_alloc(a, sizeof(Decl) * n) : 0;
    if (n) memcpy(*out, tmp, sizeof(Decl) * n);
    *nout = n;
}

/* --- @media ------------------------------------------------------------------------ */
static float media_len(const char *s) {
    float v = strtof(s, (char **)&s);
    while (isspace((unsigned char)*s)) s++;
    if (str_ieqn(s, "em", 2) || str_ieqn(s, "rem", 3)) v *= 16;
    return v;
}

static int media_one(const char *q) {
    char t[256];
    snprintf(t, sizeof(t), "%s", q);
    char *p = str_trim(t);
    int neg = 0;
    if (str_ieqn(p, "only ", 5)) p += 5;
    if (str_ieqn(p, "not ", 4)) { neg = 1; p += 4; }
    int result = 1;
    while (*p) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (str_ieqn(p, "and", 3) && !ident_char(p[3])) { p += 3; continue; }
        if (*p == '(') {
            char *e = strchr(p, ')');
            if (!e) break;
            *e = 0;
            char *f = str_trim(p + 1);
            char *colon = strchr(f, ':');
            int ok = 0;
            if (colon) {
                *colon = 0;
                char *name = str_trim(f), *val = str_trim(colon + 1);
                if (str_ieq(name, "min-width")) ok = media_width >= media_len(val);
                else if (str_ieq(name, "max-width")) ok = media_width <= media_len(val);
                else if (str_ieq(name, "min-device-width")) ok = 1;
                else if (str_ieq(name, "max-device-width")) ok = media_len(val) >= 1280;
                else if (str_ieq(name, "prefers-color-scheme")) ok = str_ieq(val, "light");
                else if (str_ieq(name, "prefers-reduced-motion")) ok = str_ieq(val, "reduce");
                else if (str_ieq(name, "orientation")) ok = str_ieq(val, "landscape");
                else if (str_ieq(name, "hover") || str_ieq(name, "any-hover")) ok = str_ieq(val, "hover");
                else if (str_ieq(name, "pointer") || str_ieq(name, "any-pointer")) ok = str_ieq(val, "fine");
                else if (str_ieq(name, "min-resolution") || str_ieq(name, "-webkit-min-device-pixel-ratio")) ok = 0;
                else if (str_ieq(name, "max-resolution") || str_ieq(name, "-webkit-max-device-pixel-ratio")) ok = 1;
                else if (str_ieq(name, "min-height")) ok = 600 >= media_len(val);
                else if (str_ieq(name, "max-height")) ok = 600 <= media_len(val);
                else ok = 0;
            } else {
                /* (width >= 600px), (400px <= width <= 700px), (hover) ... */
                char *w = str_istr(f, "width") ? (char *)str_istr(f, "width") : 0;
                if (w && !str_istr(f, "device")) {
                    ok = 1;
                    char *op = w + 5;
                    while (isspace((unsigned char)*op)) op++;
                    if (*op == '<' || *op == '>') {
                        int ge = *op == '>', eq = op[1] == '=';
                        float v = media_len(op + 1 + eq);
                        ok = ge ? (eq ? media_width >= v : media_width > v) : (eq ? media_width <= v : media_width < v);
                    }
                    if (w > f) {          /* "400px <= width" */
                        char *q2 = w - 1;
                        while (q2 > f && isspace((unsigned char)*q2)) q2--;
                        int eq = *q2 == '=';
                        if (eq) q2--;
                        int lt = *q2 == '<';
                        float v = media_len(f);
                        ok = ok && (lt ? (eq ? v <= media_width : v < media_width) : (eq ? v >= media_width : v > media_width));
                    }
                } else ok = str_ieq(f, "hover") || str_ieq(f, "color") || str_ieq(f, "pointer");
            }
            if (!ok) result = 0;
            p = e + 1;
            continue;
        }
        /* a media type */
        char word[32];
        int n = 0;
        while (*p && !isspace((unsigned char)*p) && *p != '(' && n < 31) word[n++] = *p++;
        word[n] = 0;
        if (!str_ieq(word, "screen") && !str_ieq(word, "all")) result = 0;
        if (!n) p++;
    }
    return neg ? !result : result;
}

static int media_matches(const char *s, const char *e) {
    char q[512];
    size_t L = e - s < 511 ? (size_t)(e - s) : 511;
    memcpy(q, s, L);
    q[L] = 0;
    if (!*str_trim(q)) return 1;
    char *save = q;
    for (;;) {
        char *c = strchr(save, ',');
        if (c) *c = 0;
        if (media_one(save)) return 1;
        if (!c) break;
        save = c + 1;
    }
    return 0;
}

/* window.matchMedia */
int css_media_query(const char *q, int width) {
    int saved = media_width;
    media_width = width;
    int r = media_matches(q, q + strlen(q));
    media_width = saved;
    return r;
}

static void add_rule(Sheet *sh, Rule r) {
    if (sh->n == sh->cap) {
        int cap = sh->cap ? sh->cap * 2 : 256;
        Rule *nr = realloc(sh->rules, sizeof(Rule) * cap);
        if (!nr) return;
        sh->rules = nr;
        sh->cap = cap;
    }
    sh->rules[sh->n++] = r;
}

static void parse_block(Arena *a, Sheet *sh, const char *p, const char *end) {
    while (p < end) {
        p = skip_ws(p);
        if (p >= end || !*p) break;
        if (*p == '}') { p++; continue; }
        if (*p == '@') {
            const char *name = p + 1;
            const char *q = name;
            while (ident_char(*q)) q++;
            size_t nl = q - name;
            const char *brace = q, *semi = q;
            while (brace < end && *brace != '{' && *brace != ';') brace++;
            semi = brace;
            if (brace >= end || *semi == ';') { p = semi + 1; continue; }        /* @import, @charset ... */
            const char *be = block_end(brace + 1);
            if ((nl == 5 && str_ieqn(name, "media", 5))) {
                if (media_matches(q, brace)) parse_block(a, sh, brace + 1, be);
            } else if ((nl == 8 && str_ieqn(name, "supports", 8)) || (nl == 5 && str_ieqn(name, "layer", 5)) ||
                       (nl == 9 && str_ieqn(name, "container", 9)) || (nl == 8 && str_ieqn(name, "document", 8)) ||
                       (nl == 5 && str_ieqn(name, "scope", 5))) {
                char cond[256];
                size_t L = brace - q < 255 ? (size_t)(brace - q) : 255;
                memcpy(cond, q, L);
                cond[L] = 0;
                /* @supports not (...) : assume what we skip is "supported", so "not" is false */
                if (!(nl == 8 && str_istr(cond, "not ")) && !(nl == 9)) parse_block(a, sh, brace + 1, be);
            }
            p = *be ? be + 1 : be;
            continue;
        }
        const char *brace = p;
        while (brace < end && *brace != '{') {
            if (*brace == '"' || *brace == '\'') { char qq = *brace++; while (brace < end && *brace != qq) brace++; }
            if (brace < end) brace++;
        }
        if (brace >= end) break;
        const char *be = block_end(brace + 1);
        Rule r;
        memset(&r, 0, sizeof(r));
        Selector sels[64];
        int ns = 0;
        const char *s = p;
        int depth = 0;
        for (const char *c = p; c <= brace; c++) {
            if (*c == '(') depth++;
            else if (*c == ')') depth--;
            if ((*c == ',' && depth == 0) || c == brace) {
                Selector sel;
                if (parse_selector(a, s, c, &sel) && ns < 64) sels[ns++] = sel;
                s = c + 1;
            }
        }
        if (ns) {
            /* nested rules inside (CSS nesting) are skipped: only plain declarations */
            parse_decls(a, brace + 1, be, &r.decls, &r.ndecls);
            if (r.ndecls) {
                r.sels = arena_alloc(a, sizeof(Selector) * ns);
                memcpy(r.sels, sels, sizeof(Selector) * ns);
                r.nsels = ns;
                r.order = rule_counter++;
                r.origin = sh->origin;
                add_rule(sh, r);
            }
        }
        p = *be ? be + 1 : be;
    }
}

Sheet *css_parse_sheet(Arena *a, const char *text, int origin, const char *base_url) {
    (void)base_url;
    Sheet *sh = arena_alloc(a, sizeof(Sheet));
    sh->origin = origin;
    if (text) parse_block(a, sh, text, text + strlen(text));
    return sh;
}

/* --- Matching ---------------------------------------------------------------------- */
static void node_classes(Node *n) {
    if (n->cls_ready) return;
    n->cls_ready = 1;
    free(n->cls);                       /* the class changed (a script) */
    free(n->cls_hash);
    n->cls = 0;
    n->cls_hash = 0;
    n->ncls = 0;
    const char *v = node_attr(n, "class");
    if (!v || !v[0]) return;
    const char *tmp[64];
    unsigned th[64];
    int k = 0;
    const char *p = v;
    while (*p && k < 64) {
        while (*p && isspace((unsigned char)*p)) p++;
        const char *s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (p > s) {
            th[k] = hash_str(s, p - s);
            tmp[k++] = s;
        }
    }
    /* tokens point into the attribute; they end at a space or the end */
    n->cls = malloc(sizeof(char *) * k);
    n->cls_hash = malloc(sizeof(unsigned) * k);
    if (!n->cls || !n->cls_hash) { free(n->cls); free(n->cls_hash); n->cls = 0; n->cls_hash = 0; return; }
    memcpy(n->cls, tmp, sizeof(char *) * k);
    memcpy(n->cls_hash, th, sizeof(unsigned) * k);
    n->ncls = (short)k;
}

static int has_class_h(const Node *n, const char *cl, unsigned h) {
    size_t L = strlen(cl);
    for (int i = 0; i < n->ncls; i++)
        if (n->cls_hash[i] == h && !strncmp(n->cls[i], cl, L) && (n->cls[i][L] == 0 || isspace((unsigned char)n->cls[i][L]))) return 1;
    return 0;
}

static Node *prev_el(const Node *n) { for (Node *p = n->prev; p; p = p->prev) if (p->type == N_ELEMENT && !(p->flags & NF_PSEUDO)) return p; return 0; }
static Node *next_el(const Node *n) { for (Node *p = n->next; p; p = p->next) if (p->type == N_ELEMENT && !(p->flags & NF_PSEUDO)) return p; return 0; }

static int attr_match(const Node *n, const AttrSel *as) {
    const char *v = node_attr(n, as->name);
    if (!v) return 0;
    if (!as->op) return 1;
    const char *w = as->value ? as->value : "";
    size_t wl = strlen(w), vl = strlen(v);
    int (*cmp)(const char *, const char *, size_t) = as->icase ? (int (*)(const char *, const char *, size_t))strncasecmp : strncmp;
    switch (as->op) {
    case '=': return vl == wl && !cmp(v, w, wl);
    case '^': return wl && vl >= wl && !cmp(v, w, wl);
    case '$': return wl && vl >= wl && !cmp(v + vl - wl, w, wl);
    case '*': {
        if (!wl) return 0;
        for (size_t i = 0; i + wl <= vl; i++) if (!cmp(v + i, w, wl)) return 1;
        return 0;
    }
    case '~': {
        const char *p = v;
        while (*p) {
            while (*p && isspace((unsigned char)*p)) p++;
            const char *s = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            if ((size_t)(p - s) == wl && !cmp(s, w, wl)) return 1;
        }
        return 0;
    }
    case '|': return (vl == wl && !cmp(v, w, wl)) || (vl > wl && !cmp(v, w, wl) && v[wl] == '-');
    }
    return 0;
}

static int match_compound(const Node *n, const Compound *c);

static int nth_ok(int a, int b, int index) {          /* index counts from 1 */
    if (a == 0) return index == b;
    int k = index - b;
    return k % a == 0 && k / a >= 0;
}

static int match_compound(const Node *n, const Compound *c) {
    if (n->type != N_ELEMENT || (n->flags & NF_PSEUDO)) return 0;
    if (c->pseudo & PS_NEVER) return 0;
    if (c->tag && strcmp(c->tag, n->name)) return 0;
    if (c->id) { const char *v = node_attr(n, "id"); if (!v || strcmp(v, c->id)) return 0; }
    if (c->nclasses) {
        node_classes((Node *)n);
        for (int i = 0; i < c->nclasses; i++) if (!has_class_h(n, c->classes[i], c->class_hash[i])) return 0;
    }
    for (int i = 0; i < c->nattrs; i++) if (!attr_match(n, &c->attrs[i])) return 0;
    if (c->pseudo) {
        if ((c->pseudo & (PS_FIRST_CHILD | PS_ONLY_CHILD)) && prev_el(n)) return 0;
        if ((c->pseudo & (PS_LAST_CHILD | PS_ONLY_CHILD)) && next_el(n)) return 0;
        if (c->pseudo & PS_FIRST_TYPE) for (Node *p = prev_el(n); p; p = prev_el(p)) if (!strcmp(p->name, n->name)) return 0;
        if (c->pseudo & PS_LAST_TYPE) for (Node *p = next_el(n); p; p = next_el(p)) if (!strcmp(p->name, n->name)) return 0;
        if ((c->pseudo & PS_LINK) && !((n->tag == T_A || n->tag == T_AREA) && node_attr(n, "href"))) return 0;
        if ((c->pseudo & PS_ROOT) && n->tag != T_HTML) return 0;
        if (c->pseudo & PS_EMPTY) for (Node *k = n->first; k; k = k->next) if (!(k->flags & NF_PSEUDO) && (k->type == N_ELEMENT || k->text_len)) return 0;
        if ((c->pseudo & PS_CHECKED) && !(n->flags & NF_CHECKED)) return 0;
        if ((c->pseudo & PS_DISABLED) && !node_attr(n, "disabled")) return 0;
    }
    if (c->nth_set) {
        int idx = 1;
        if (c->nth_last) { for (Node *p = next_el(n); p; p = next_el(p)) if (!c->nth_type || !strcmp(p->name, n->name)) idx++; }
        else for (Node *p = prev_el(n); p; p = prev_el(p)) if (!c->nth_type || !strcmp(p->name, n->name)) idx++;
        if (!nth_ok(c->nth_a, c->nth_b, idx)) return 0;
    }
    for (int i = 0; i < c->nsubs; i++) {
        const SubSel *s = &c->subs[i];
        int any = 0;
        for (int k = 0; k < s->nalts && !any; k++) if (match_compound(n, &s->alts[k])) any = 1;
        if (s->is_not ? any : !any) return 0;
    }
    return 1;
}

/* match parts[0..i] with parts[i] on n */
static int match_from(const Node *n, const Selector *s, int i) {
    if (!match_compound(n, &s->parts[i])) return 0;
    if (i == 0) return 1;
    char comb = s->parts[i].comb;
    if (comb == '>') return n->parent && match_from(n->parent, s, i - 1);
    if (comb == ' ') {
        for (const Node *p = n->parent; p && p->type == N_ELEMENT; p = p->parent)
            if (match_from(p, s, i - 1)) return 1;
        return 0;
    }
    if (comb == '+') { const Node *p = prev_el(n); return p && match_from(p, s, i - 1); }
    if (comb == '~') {
        for (const Node *p = prev_el(n); p; p = prev_el(p)) if (match_from(p, s, i - 1)) return 1;
        return 0;
    }
    return 0;
}

/* --- Rule index: candidates by id / class / tag ------------------------------------- */
typedef struct IndexEntry {
    const Rule *rule;
    int sel;
    struct IndexEntry *next;
} IndexEntry;

#define INDEX_SIZE 8192
typedef struct {
    struct { char kind; const char *key; IndexEntry *list; } slots[INDEX_SIZE];
    IndexEntry *universal;
} RuleIndex;

static IndexEntry **index_slot(RuleIndex *ix, char kind, const char *key, int create) {
    unsigned h = (hash_str(key, strlen(key)) * 31 + (unsigned)kind) & (INDEX_SIZE - 1);
    for (int tries = 0; tries < INDEX_SIZE; tries++) {
        if (!ix->slots[h].key) {
            if (!create) return 0;
            ix->slots[h].kind = kind;
            ix->slots[h].key = key;
            return &ix->slots[h].list;
        }
        if (ix->slots[h].kind == kind && !strcmp(ix->slots[h].key, key)) return &ix->slots[h].list;
        h = (h + 1) & (INDEX_SIZE - 1);
    }
    return 0;
}

static void index_add(RuleIndex *ix, Arena *a, const Rule *r, int si) {
    const Compound *c = &r->sels[si].parts[r->sels[si].n - 1];
    IndexEntry *e = arena_alloc(a, sizeof(IndexEntry));
    e->rule = r;
    e->sel = si;
    IndexEntry **slot = 0;
    if (c->id) slot = index_slot(ix, 'i', c->id, 1);
    else if (c->nclasses) slot = index_slot(ix, 'c', c->classes[0], 1);
    else if (c->tag) slot = index_slot(ix, 't', c->tag, 1);
    if (!slot) slot = &ix->universal;
    e->next = *slot;
    *slot = e;
}

/* --- Values -------------------------------------------------------------------------- */
static const struct { const char *name; uint32_t rgb; } named_colors[] = {
    {"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"blue", 0x0000ff},
    {"yellow", 0xffff00}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xc0c0c0}, {"maroon", 0x800000},
    {"purple", 0x800080}, {"fuchsia", 0xff00ff}, {"magenta", 0xff00ff}, {"lime", 0x00ff00}, {"olive", 0x808000},
    {"navy", 0x000080}, {"teal", 0x008080}, {"aqua", 0x00ffff}, {"cyan", 0x00ffff}, {"orange", 0xffa500},
    {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff},
    {"beige", 0xf5f5dc}, {"bisque", 0xffe4c4}, {"blanchedalmond", 0xffebcd}, {"blueviolet", 0x8a2be2},
    {"brown", 0xa52a2a}, {"burlywood", 0xdeb887}, {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00},
    {"chocolate", 0xd2691e}, {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed}, {"cornsilk", 0xfff8dc},
    {"crimson", 0xdc143c}, {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b}, {"darkgoldenrod", 0xb8860b},
    {"darkgray", 0xa9a9a9}, {"darkgrey", 0xa9a9a9}, {"darkgreen", 0x006400}, {"darkkhaki", 0xbdb76b},
    {"darkmagenta", 0x8b008b}, {"darkolivegreen", 0x556b2f}, {"darkorange", 0xff8c00}, {"darkorchid", 0x9932cc},
    {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f}, {"darkslateblue", 0x483d8b},
    {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f}, {"darkturquoise", 0x00ced1},
    {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493}, {"deepskyblue", 0x00bfff}, {"dimgray", 0x696969},
    {"dimgrey", 0x696969}, {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222}, {"floralwhite", 0xfffaf0},
    {"forestgreen", 0x228b22}, {"gainsboro", 0xdcdcdc}, {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700},
    {"goldenrod", 0xdaa520}, {"greenyellow", 0xadff2f}, {"honeydew", 0xf0fff0}, {"hotpink", 0xff69b4},
    {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082}, {"ivory", 0xfffff0}, {"khaki", 0xf0e68c},
    {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5}, {"lawngreen", 0x7cfc00}, {"lemonchiffon", 0xfffacd},
    {"lightblue", 0xadd8e6}, {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff},
    {"lightgoldenrodyellow", 0xfafad2}, {"lightgray", 0xd3d3d3}, {"lightgrey", 0xd3d3d3},
    {"lightgreen", 0x90ee90}, {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a}, {"lightseagreen", 0x20b2aa},
    {"lightskyblue", 0x87cefa}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0}, {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6},
    {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd}, {"mediumorchid", 0xba55d3},
    {"mediumpurple", 0x9370db}, {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc}, {"mediumvioletred", 0xc71585},
    {"midnightblue", 0x191970}, {"mintcream", 0xf5fffa}, {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5},
    {"navajowhite", 0xffdead}, {"oldlace", 0xfdf5e6}, {"olivedrab", 0x6b8e23}, {"orangered", 0xff4500},
    {"orchid", 0xda70d6}, {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98}, {"paleturquoise", 0xafeeee},
    {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9}, {"peru", 0xcd853f},
    {"pink", 0xffc0cb}, {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6}, {"rebeccapurple", 0x663399},
    {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1}, {"saddlebrown", 0x8b4513}, {"salmon", 0xfa8072},
    {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57}, {"seashell", 0xfff5ee}, {"sienna", 0xa0522d},
    {"skyblue", 0x87ceeb}, {"slateblue", 0x6a5acd}, {"slategray", 0x708090}, {"slategrey", 0x708090},
    {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4}, {"tan", 0xd2b48c},
    {"thistle", 0xd8bfd8}, {"tomato", 0xff6347}, {"turquoise", 0x40e0d0}, {"violet", 0xee82ee},
    {"wheat", 0xf5deb3}, {"whitesmoke", 0xf5f5f5}, {"yellowgreen", 0x9acd32},
    /* system colours */
    {"canvas", 0xffffff}, {"canvastext", 0x000000}, {"linktext", 0x0000ee}, {"buttonface", 0xefefef},
    {"buttontext", 0x000000}, {"field", 0xffffff}, {"fieldtext", 0x000000}, {"graytext", 0x6d6d6d},
    {"highlight", 0xb5d5ff}, {"window", 0xffffff}, {"windowtext", 0x000000},
};

static int hexv(char c) { return isdigit((unsigned char)c) ? c - '0' : tolower((unsigned char)c) - 'a' + 10; }

/* numbers inside rgb()/hsl(): "10, 20, 30" or "10 20 30 / 50%" */
static int func_numbers(const char *s, float *v, int *pct, int max) {
    int n = 0;
    while (*s && *s != ')' && n < max) {
        while (*s && (isspace((unsigned char)*s) || *s == ',' || *s == '/')) s++;
        if (!*s || *s == ')') break;
        char *e;
        float f = strtof(s, &e);
        if (e == s) { if (str_ieqn(s, "none", 4)) { f = 0; e = (char *)s + 4; } else return n; }
        s = e;
        pct[n] = 0;
        if (*s == '%') { pct[n] = 1; s++; }
        else if (str_ieqn(s, "deg", 3)) s += 3;
        else if (str_ieqn(s, "turn", 4)) { f *= 360; s += 4; }
        else if (str_ieqn(s, "rad", 3)) { f *= 57.29578f; s += 3; }
        v[n++] = f;
    }
    return n;
}

static float hue2rgb(float p, float q, float t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.f / 6) return p + (q - p) * 6 * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6;
    return p;
}

static int clamp255(float f) { return f < 0 ? 0 : f > 255 ? 255 : (int)(f + 0.5f); }

uint32_t css_parse_color(const char *s, int *ok) {
    *ok = 1;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '#') {
        s++;
        int n = 0;
        while (isxdigit((unsigned char)s[n])) n++;
        if (n == 3 || n == 4) {
            int r = hexv(s[0]) * 17, g = hexv(s[1]) * 17, b = hexv(s[2]) * 17, a = n == 4 ? hexv(s[3]) * 17 : 255;
            return C_RGBA(r, g, b, a);
        }
        if (n == 6 || n == 8) {
            int r = hexv(s[0]) * 16 + hexv(s[1]), g = hexv(s[2]) * 16 + hexv(s[3]), b = hexv(s[4]) * 16 + hexv(s[5]);
            int a = n == 8 ? hexv(s[6]) * 16 + hexv(s[7]) : 255;
            return C_RGBA(r, g, b, a);
        }
        *ok = 0;
        return 0;
    }
    if (str_ieqn(s, "rgb", 3)) {
        const char *p = strchr(s, '(');
        if (!p) { *ok = 0; return 0; }
        float v[4]; int pct[4];
        int n = func_numbers(p + 1, v, pct, 4);
        if (n < 3) { *ok = 0; return 0; }
        for (int i = 0; i < 3; i++) if (pct[i]) v[i] = v[i] * 2.55f;
        float a = n >= 4 ? (pct[3] ? v[3] / 100 : v[3]) : 1;
        return C_RGBA(clamp255(v[0]), clamp255(v[1]), clamp255(v[2]), clamp255(a * 255));
    }
    if (str_ieqn(s, "hsl", 3)) {
        const char *p = strchr(s, '(');
        if (!p) { *ok = 0; return 0; }
        float v[4]; int pct[4];
        int n = func_numbers(p + 1, v, pct, 4);
        if (n < 3) { *ok = 0; return 0; }
        float h = (float)fmod(v[0], 360) / 360, sat = v[1] / 100, l = v[2] / 100;
        if (h < 0) h += 1;
        float r, g, b;
        if (sat == 0) r = g = b = l;
        else {
            float q = l < 0.5f ? l * (1 + sat) : l + sat - l * sat, pp = 2 * l - q;
            r = hue2rgb(pp, q, h + 1.f / 3); g = hue2rgb(pp, q, h); b = hue2rgb(pp, q, h - 1.f / 3);
        }
        float a = n >= 4 ? (pct[3] ? v[3] / 100 : v[3]) : 1;
        return C_RGBA(clamp255(r * 255), clamp255(g * 255), clamp255(b * 255), clamp255(a * 255));
    }
    if (str_ieqn(s, "transparent", 11)) return 0;
    char word[32];
    int n = 0;
    while (isalpha((unsigned char)s[n]) && n < 31) { word[n] = (char)tolower((unsigned char)s[n]); n++; }
    word[n] = 0;
    for (size_t i = 0; i < sizeof(named_colors) / sizeof(named_colors[0]); i++)
        if (!strcmp(named_colors[i].name, word)) return 0xFF000000u | named_colors[i].rgb;
    *ok = 0;
    return 0;
}

/* --- Computing one element -------------------------------------------------------------- */
typedef struct {
    float font_size;                /* of this element (for em) */
    float root_size;                /* rem */
    int view_w, view_h;
} LenCtx;

/* a length or percentage; returns 0 if not a length. Handles calc/min/max/clamp simply */
static int parse_len_ex(const char *s, const LenCtx *c, Len *out, const char **endp);

static int parse_len(const char *s, const LenCtx *c, Len *out) {
    const char *e;
    if (!parse_len_ex(s, c, out, &e)) return 0;
    return 1;
}

static const char *calc_expr(const char *s, const LenCtx *c, float *pct, float *px, int *ok);

static const char *calc_term(const char *s, const LenCtx *c, float *pct, float *px, int *ok) {
    while (isspace((unsigned char)*s)) s++;
    float p1 = 0, x1 = 0;
    int plain = 0;                  /* the term so far is a plain number */
    if (*s == '(') {
        s = calc_expr(s + 1, c, &p1, &x1, ok);
        while (isspace((unsigned char)*s)) s++;
        if (*s == ')') s++;
    } else if (str_ieqn(s, "calc(", 5)) {
        s = calc_expr(s + 5, c, &p1, &x1, ok);
        while (isspace((unsigned char)*s)) s++;
        if (*s == ')') s++;
    } else if (str_ieqn(s, "var(", 4)) {
        *ok = 0;
        return s + 4;
    } else {
        Len l;
        const char *e;
        char *ne;
        float f = strtof(s, &ne);
        if (ne != s && !isalpha((unsigned char)*ne) && *ne != '%') {
            /* a plain number (a factor) */
            x1 = f;
            plain = 1;
            s = ne;
        } else if (!parse_len_ex(s, c, &l, &e)) {
            if (ne == s) { *ok = 0; return s + 1; }
            x1 = f;
            s = ne;
        } else {
            if (l.u == U_PCT) { p1 = l.v; x1 = l.add; } else { x1 = l.v + l.add; }
            s = e;
        }
    }
    for (;;) {
        while (isspace((unsigned char)*s)) s++;
        if (*s == '*' || *s == '/') {
            char op = *s++;
            float p2 = 0, x2 = 0;
            while (isspace((unsigned char)*s)) s++;
            char *ne;
            float f = strtof(s, &ne);
            if (ne != s && !isalpha((unsigned char)*ne) && *ne != '%') s = ne;      /* times a number */
            else {
                s = calc_term(s, c, &p2, &x2, ok);
                if (op == '*' && plain) {
                    /* number * length */
                    float k = x1;
                    p1 = p2 * k; x1 = x2 * k;
                    plain = 0;
                    continue;
                }
                f = x2;
            }
            if (op == '*') { p1 *= f; x1 *= f; }
            else if (f != 0) { p1 /= f; x1 /= f; }
        } else break;
    }
    *pct = p1;
    *px = x1;
    return s;
}

static const char *calc_expr(const char *s, const LenCtx *c, float *pct, float *px, int *ok) {
    float p = 0, x = 0;
    s = calc_term(s, c, &p, &x, ok);
    for (;;) {
        while (isspace((unsigned char)*s)) s++;
        if ((*s == '+' || *s == '-') && *ok) {
            char op = *s++;
            float p2, x2;
            s = calc_term(s, c, &p2, &x2, ok);
            if (op == '+') { p += p2; x += x2; } else { p -= p2; x -= x2; }
        } else break;
    }
    *pct = p;
    *px = x;
    return s;
}

static int parse_len_ex(const char *s, const LenCtx *c, Len *out, const char **endp) {
    while (isspace((unsigned char)*s)) s++;
    out->add = 0;
    if (str_ieqn(s, "calc(", 5) || str_ieqn(s, "-webkit-calc(", 13)) {
        int ok = 1;
        float pct, px;
        const char *e = calc_expr(strchr(s, '(') + 1, c, &pct, &px, &ok);
        while (isspace((unsigned char)*e)) e++;
        if (*e == ')') e++;
        if (!ok) return 0;
        if (pct != 0) { out->u = U_PCT; out->v = pct; out->add = px; }
        else { out->u = U_PX; out->v = px; }
        *endp = e;
        return 1;
    }
    if (str_ieqn(s, "min(", 4) || str_ieqn(s, "max(", 4) || str_ieqn(s, "clamp(", 6)) {
        int is_min = str_ieqn(s, "min(", 4), is_clamp = str_ieqn(s, "clamp(", 6);
        const char *p = strchr(s, '(') + 1;
        float pc[3] = {0}, px[3] = {0};
        int n = 0, ok = 1;
        while (*p && *p != ')' && n < 3) {
            p = calc_expr(p, c, &pc[n], &px[n], &ok);
            if (!ok) return 0;
            n++;
            while (isspace((unsigned char)*p)) p++;
            if (*p == ',') p++;
        }
        if (*p == ')') p++;
        if (!n) return 0;
        int pick = 0;
        if (is_clamp && n == 3) {
            /* clamp(min, val, max): with only px values compute it, else take val */
            if (!pc[0] && !pc[1] && !pc[2]) {
                float v = px[1] < px[0] ? px[0] : px[1];
                if (v > px[2]) v = px[2];
                out->u = U_PX; out->v = v;
                *endp = p;
                return 1;
            }
            pick = pc[1] ? (pc[2] ? 1 : 2) : 1;
        } else {
            int all_px = 1;
            for (int i = 0; i < n; i++) if (pc[i]) all_px = 0;
            if (all_px) {
                float v = px[0];
                for (int i = 1; i < n; i++) v = is_min ? (px[i] < v ? px[i] : v) : (px[i] > v ? px[i] : v);
                out->u = U_PX; out->v = v;
                *endp = p;
                return 1;
            }
            /* min(100%, 1200px): the fixed one (usually the limit); max(): the percentage */
            for (int i = 0; i < n; i++) if (is_min ? !pc[i] : pc[i] != 0) { pick = i; break; }
        }
        if (pc[pick]) { out->u = U_PCT; out->v = pc[pick]; out->add = px[pick]; }
        else { out->u = U_PX; out->v = px[pick]; }
        *endp = p;
        return 1;
    }
    char *e;
    float v = strtof(s, &e);
    if (e == s) return 0;
    const char *u = e;
    if (*u == '%') { out->u = U_PCT; out->v = v; *endp = u + 1; return 1; }
    float f = 1;
    int ul = 0;
    if (str_ieqn(u, "px", 2)) { ul = 2; }
    else if (str_ieqn(u, "rem", 3)) { f = c->root_size; ul = 3; }
    else if (str_ieqn(u, "em", 2)) { f = c->font_size; ul = 2; }
    else if (str_ieqn(u, "pt", 2)) { f = 4.f / 3; ul = 2; }
    else if (str_ieqn(u, "pc", 2)) { f = 16; ul = 2; }
    else if (str_ieqn(u, "in", 2)) { f = 96; ul = 2; }
    else if (str_ieqn(u, "cm", 2)) { f = 37.8f; ul = 2; }
    else if (str_ieqn(u, "mm", 2)) { f = 3.78f; ul = 2; }
    else if (str_ieqn(u, "vw", 2)) { f = c->view_w / 100.f; ul = 2; }
    else if (str_ieqn(u, "vh", 2) || str_ieqn(u, "dvh", 3) || str_ieqn(u, "svh", 3) || str_ieqn(u, "lvh", 3)) { f = c->view_h / 100.f; ul = tolower((unsigned char)u[0]) == 'v' ? 2 : 3; }
    else if (str_ieqn(u, "vmin", 4)) { f = (c->view_w < c->view_h ? c->view_w : c->view_h) / 100.f; ul = 4; }
    else if (str_ieqn(u, "vmax", 4)) { f = (c->view_w > c->view_h ? c->view_w : c->view_h) / 100.f; ul = 4; }
    else if (str_ieqn(u, "ch", 2)) { f = c->font_size * 0.55f; ul = 2; }
    else if (str_ieqn(u, "ex", 2)) { f = c->font_size * 0.5f; ul = 2; }
    else if (str_ieqn(u, "lh", 2)) { f = c->font_size * 1.2f; ul = 2; }
    else if (str_ieqn(u, "fr", 2)) { out->u = U_FR; out->v = v; *endp = u + 2; return 1; }
    else if (isalpha((unsigned char)*u)) return 0;
    else if (v != 0) {
        /* unitless: only 0 is a length (quirks: some old pages write "width: 300") */
        out->u = U_PX; out->v = v; *endp = u; return 1;
    }
    out->u = U_PX;
    out->v = v * f;
    *endp = u + ul;
    return 1;
}

/* split a value into words (respecting parentheses) */
static int split_words(const char *s, char words[][128], int max) {
    int n = 0;
    while (*s && n < max) {
        while (isspace((unsigned char)*s)) s++;
        if (!*s) break;
        int depth = 0, k = 0;
        while (*s && (depth > 0 || !isspace((unsigned char)*s))) {
            if (*s == '(') depth++;
            else if (*s == ')') depth--;
            if (*s == ',' && depth == 0 && k > 0) break;
            if (k < 127) words[n][k++] = *s;
            s++;
        }
        if (*s == ',' && k > 0) { /* keep commas out of single words */ s++; }
        words[n][k] = 0;
        if (k) n++;
    }
    return n;
}

static int border_style_of(const char *w) {
    if (str_ieq(w, "none") || str_ieq(w, "hidden")) return 0;
    if (str_ieq(w, "solid") || str_ieq(w, "dashed") || str_ieq(w, "dotted") || str_ieq(w, "double") ||
        str_ieq(w, "groove") || str_ieq(w, "ridge") || str_ieq(w, "inset") || str_ieq(w, "outset")) return 1;
    return -1;
}

typedef struct {
    const char *val[P_LONGHANDS];
    CssVar *vars;                   /* this element's custom properties (then the parent's) */
    Arena *arena;
} Spec;

/* substitute var(--x, fallback) */
static const char *var_lookup(CssVar *v, const char *name) {
    for (; v; v = v->next) if (!strcmp(v->name, name)) return v->value;
    return 0;
}

static int substitute_vars(Spec *sp, const char *in, Buf *out, int depth) {
    const char *p = in;
    while (*p) {
        const char *v = str_istr(p, "var(");
        if (!v) { buf_adds(out, p); break; }
        buf_add(out, p, v - p);
        const char *q = v + 4;
        while (isspace((unsigned char)*q)) q++;
        const char *ns = q;
        while (*q && *q != ',' && *q != ')' && !isspace((unsigned char)*q)) q++;
        char name[128];
        size_t nl = q - ns < 127 ? (size_t)(q - ns) : 127;
        memcpy(name, ns, nl);
        name[nl] = 0;
        while (isspace((unsigned char)*q)) q++;
        const char *fb = 0, *fbe = 0;
        int d = 1;
        if (*q == ',') { fb = q + 1; }
        while (*q && d > 0) {
            if (*q == '(') d++;
            else if (*q == ')') { d--; if (d == 0) break; }
            q++;
        }
        if (fb) fbe = q;
        const char *val = var_lookup(sp->vars, name);
        if (val && depth < 8) { if (!substitute_vars(sp, val, out, depth + 1)) return 0; }
        else if (fb) {
            char tmp[1024];
            size_t L = fbe - fb < 1023 ? (size_t)(fbe - fb) : 1023;
            memcpy(tmp, fb, L);
            tmp[L] = 0;
            if (!substitute_vars(sp, str_trim(tmp), out, depth + 1)) return 0;
        } else return 0;
        p = *q ? q + 1 : q;
    }
    return 1;
}

static void set_long(Spec *sp, int p, const char *v) { if (p >= 0 && p < P_LONGHANDS) sp->val[p] = v; }

static void set4(Spec *sp, int first, const char *value) {
    char w[4][128];
    int n = split_words(value, w, 4);
    if (!n) return;
    const char *v[4];
    v[0] = arena_strdup(sp->arena, w[0]);
    v[1] = n > 1 ? arena_strdup(sp->arena, w[1]) : v[0];
    v[2] = n > 2 ? arena_strdup(sp->arena, w[2]) : v[0];
    v[3] = n > 3 ? arena_strdup(sp->arena, w[3]) : v[1];
    for (int i = 0; i < 4; i++) set_long(sp, first + i, v[i]);
}

static void set_border_side(Spec *sp, int side, const char *value) {
    char w[6][128];
    int n = split_words(value, w, 6);
    const char *width = "medium", *style = "none", *color = "currentcolor";
    if (n == 1 && (str_ieq(w[0], "none") || str_ieq(w[0], "0"))) { width = "0"; }
    for (int i = 0; i < n; i++) {
        int ok;
        Len l;
        LenCtx c = {16, 16, 1000, 800};
        if (border_style_of(w[i]) >= 0) style = arena_strdup(sp->arena, w[i]);
        else if (str_ieq(w[i], "thin") || str_ieq(w[i], "medium") || str_ieq(w[i], "thick") || parse_len(w[i], &c, &l))
            width = arena_strdup(sp->arena, w[i]);
        else { css_parse_color(w[i], &ok); if (ok || str_ieq(w[i], "currentcolor")) color = arena_strdup(sp->arena, w[i]); }
    }
    set_long(sp, P_BTW + side, width);
    set_long(sp, P_BTS + side, style);
    set_long(sp, P_BTC + side, color);
}

static void apply_shorthand(Spec *sp, int p, const char *v) {
    char w[8][128];
    int n;
    if (str_ieq(v, "inherit") || str_ieq(v, "initial") || str_ieq(v, "unset") || str_ieq(v, "revert")) {
        int list[16], k = 0;
        switch (p) {
        case P_MARGIN: for (int i = 0; i < 4; i++) list[k++] = P_MARGIN_TOP + i; break;
        case P_PADDING: for (int i = 0; i < 4; i++) list[k++] = P_PADDING_TOP + i; break;
        case P_BORDER: for (int i = 0; i < 12; i++) list[k++] = P_BTW + i; break;
        case P_BACKGROUND: list[k++] = P_BACKGROUND_COLOR; list[k++] = P_BACKGROUND_IMAGE; break;
        case P_FONT: list[k++] = P_FONT_SIZE; list[k++] = P_FONT_FAMILY; list[k++] = P_FONT_WEIGHT; list[k++] = P_LINE_HEIGHT; break;
        }
        for (int i = 0; i < k; i++) set_long(sp, list[i], v);
        return;
    }
    switch (p) {
    case P_MARGIN: set4(sp, P_MARGIN_TOP, v); break;
    case P_PADDING: set4(sp, P_PADDING_TOP, v); break;
    case P_BORDER_WIDTH: set4(sp, P_BTW, v); break;
    case P_BORDER_STYLE: set4(sp, P_BTS, v); break;
    case P_BORDER_COLOR: set4(sp, P_BTC, v); break;
    case P_INSET: set4(sp, P_TOP, v); break;
    case P_BORDER: for (int i = 0; i < 4; i++) set_border_side(sp, i, v); break;
    case P_BORDER_TOP: case P_BORDER_RIGHT: case P_BORDER_BOTTOM: case P_BORDER_LEFT:
        set_border_side(sp, p - P_BORDER_TOP, v);
        break;
    case P_MARGIN_INLINE: case P_PADDING_INLINE: case P_MARGIN_BLOCK: case P_PADDING_BLOCK: {
        n = split_words(v, w, 2);
        if (!n) break;
        const char *a = arena_strdup(sp->arena, w[0]), *b = n > 1 ? arena_strdup(sp->arena, w[1]) : a;
        int base = (p == P_MARGIN_INLINE || p == P_MARGIN_BLOCK) ? P_MARGIN_TOP : P_PADDING_TOP;
        if (p == P_MARGIN_INLINE || p == P_PADDING_INLINE) { set_long(sp, base + 3, a); set_long(sp, base + 1, b); }
        else { set_long(sp, base, a); set_long(sp, base + 2, b); }
        break;
    }
    case P_GAP:
        n = split_words(v, w, 2);
        if (n) {
            set_long(sp, P_ROW_GAP, arena_strdup(sp->arena, w[0]));
            set_long(sp, P_COLUMN_GAP, arena_strdup(sp->arena, n > 1 ? w[1] : w[0]));
        }
        break;
    case P_BACKGROUND: {
        n = split_words(v, w, 8);
        const char *color = "transparent", *image = "none";
        for (int i = 0; i < n; i++) {
            int ok;
            css_parse_color(w[i], &ok);
            if (ok && !str_ieqn(w[i], "url(", 4)) color = arena_strdup(sp->arena, w[i]);
            else if (str_ieqn(w[i], "url(", 4) || str_istr(w[i], "gradient(")) image = arena_strdup(sp->arena, w[i]);
        }
        set_long(sp, P_BACKGROUND_COLOR, color);
        set_long(sp, P_BACKGROUND_IMAGE, image);
        break;
    }
    case P_FONT: {
        n = split_words(v, w, 8);
        if (n == 1) break;                 /* "font: menu" etc. */
        int i = 0;
        set_long(sp, P_FONT_WEIGHT, "normal");
        set_long(sp, P_FONT_STYLE, "normal");
        for (; i < n; i++) {
            if (str_ieq(w[i], "italic") || str_ieq(w[i], "oblique")) set_long(sp, P_FONT_STYLE, "italic");
            else if (str_ieq(w[i], "bold") || str_ieq(w[i], "bolder") || (isdigit((unsigned char)w[i][0]) && !w[i][strspn(w[i], "0123456789")] && atoi(w[i]) >= 100))
                set_long(sp, P_FONT_WEIGHT, arena_strdup(sp->arena, w[i]));
            else if (str_ieq(w[i], "normal") || str_ieq(w[i], "small-caps") || str_ieq(w[i], "lighter") ||
                     str_istr(w[i], "condensed") || str_istr(w[i], "expanded")) continue;
            else break;
        }
        if (i < n) {
            char *slash = strchr(w[i], '/');
            if (slash) {
                *slash = 0;
                if (slash[1]) set_long(sp, P_LINE_HEIGHT, arena_strdup(sp->arena, slash + 1));
                else if (i + 1 < n) { set_long(sp, P_LINE_HEIGHT, arena_strdup(sp->arena, w[i + 1])); i++; }
            } else if (i + 1 < n && w[i + 1][0] == '/') {
                set_long(sp, P_LINE_HEIGHT, arena_strdup(sp->arena, w[i + 1][1] ? w[i + 1] + 1 : (i + 2 < n ? w[i + 2] : "normal")));
                i += w[i + 1][1] ? 1 : 2;
            } else set_long(sp, P_LINE_HEIGHT, "normal");
            set_long(sp, P_FONT_SIZE, arena_strdup(sp->arena, w[i == n ? n - 1 : i]));
            /* the rest is the family */
            const char *fam = v;
            for (int k = 0; k <= i && *fam; k++) {
                while (isspace((unsigned char)*fam)) fam++;
                int depth = 0;
                while (*fam && (depth || !isspace((unsigned char)*fam))) { if (*fam == '(') depth++; if (*fam == ')') depth--; fam++; }
            }
            while (isspace((unsigned char)*fam) || *fam == '/') fam++;
            if (*fam) set_long(sp, P_FONT_FAMILY, arena_strdup(sp->arena, fam));
        }
        break;
    }
    case P_LIST_STYLE:
        n = split_words(v, w, 4);
        for (int i = 0; i < n; i++) {
            if (str_ieq(w[i], "inside") || str_ieq(w[i], "outside")) set_long(sp, P_LIST_STYLE_POSITION, arena_strdup(sp->arena, w[i]));
            else if (!str_ieqn(w[i], "url(", 4)) set_long(sp, P_LIST_STYLE_TYPE, arena_strdup(sp->arena, w[i]));
        }
        break;
    case P_FLEX:
        n = split_words(v, w, 3);
        if (n == 1 && str_ieq(w[0], "none")) { set_long(sp, P_FLEX_GROW, "0"); set_long(sp, P_FLEX_SHRINK, "0"); set_long(sp, P_FLEX_BASIS, "auto"); }
        else if (n == 1 && str_ieq(w[0], "auto")) { set_long(sp, P_FLEX_GROW, "1"); set_long(sp, P_FLEX_SHRINK, "1"); set_long(sp, P_FLEX_BASIS, "auto"); }
        else if (n >= 1) {
            char *e;
            strtof(w[0], &e);
            if (*e == 0) {
                set_long(sp, P_FLEX_GROW, arena_strdup(sp->arena, w[0]));
                set_long(sp, P_FLEX_SHRINK, "1");
                set_long(sp, P_FLEX_BASIS, "0%");
                int k = 1;
                if (n > k) { strtof(w[k], &e); if (*e == 0) { set_long(sp, P_FLEX_SHRINK, arena_strdup(sp->arena, w[k])); k++; } }
                if (n > k) set_long(sp, P_FLEX_BASIS, arena_strdup(sp->arena, w[k]));
            } else {
                set_long(sp, P_FLEX_GROW, "1");
                set_long(sp, P_FLEX_SHRINK, "1");
                set_long(sp, P_FLEX_BASIS, arena_strdup(sp->arena, w[0]));
            }
        }
        break;
    case P_FLEX_FLOW:
        n = split_words(v, w, 2);
        for (int i = 0; i < n; i++) {
            if (str_istr(w[i], "wrap")) set_long(sp, P_FLEX_WRAP, arena_strdup(sp->arena, w[i]));
            else set_long(sp, P_FLEX_DIRECTION, arena_strdup(sp->arena, w[i]));
        }
        break;
    case P_PLACE_ITEMS:
        n = split_words(v, w, 2);
        if (n) set_long(sp, P_ALIGN_ITEMS, arena_strdup(sp->arena, w[0]));
        if (n) set_long(sp, P_JUSTIFY_ITEMS, arena_strdup(sp->arena, w[n > 1]));
        break;
    case P_PLACE_SELF:
        n = split_words(v, w, 2);
        if (n) set_long(sp, P_ALIGN_SELF, arena_strdup(sp->arena, w[0]));
        if (n) set_long(sp, P_JUSTIFY_SELF, arena_strdup(sp->arena, w[n > 1]));
        break;
    case P_GRID_COLUMN: case P_GRID_ROW: case P_GRID_AREA: {
        /* "a / b" (column, row) or "rs / cs / re / ce" (area); a lone name fills every part */
        char part[4][128];
        int np = 0;
        const char *q = v;
        while (np < 4) {
            const char *sl = strchr(q, '/');
            size_t len = sl ? (size_t)(sl - q) : strlen(q);
            if (len > 127) len = 127;
            memcpy(part[np], q, len); part[np][len] = 0;
            char *t = str_trim(part[np]);
            memmove(part[np], t, strlen(t) + 1);
            np++;
            if (!sl) break;
            q = sl + 1;
        }
        int lone_name = np == 1 && isalpha((unsigned char)part[0][0]) && !str_ieqn(part[0], "span", 4) && !str_ieq(part[0], "auto");
        if (p == P_GRID_AREA) {
            static const int order[4] = {P_GRS, P_GCS, P_GRE, P_GCE};
            for (int i = 0; i < 4; i++) {
                const char *val = i < np ? part[i] : lone_name ? part[0] : (i >= 2 && np > i - 2 && isalpha((unsigned char)part[i - 2][0]) && !str_ieqn(part[i - 2], "span", 4)) ? part[i - 2] : "auto";
                set_long(sp, order[i], arena_strdup(sp->arena, val));
            }
        } else {
            int a = p == P_GRID_COLUMN ? P_GCS : P_GRS;
            set_long(sp, a, arena_strdup(sp->arena, part[0]));
            set_long(sp, a + 1, arena_strdup(sp->arena, np > 1 ? part[1] : lone_name ? part[0] : "auto"));
        }
        break;
    }
    case P_GRID_TEMPLATE: {
        /* "rows / columns", or with area strings: "\"a a\" auto \"b c\" 1fr / 200px 1fr" */
        if (str_ieq(v, "none")) { set_long(sp, P_GRID_AREAS, "none"); set_long(sp, P_GRID_COLUMNS, "none"); set_long(sp, P_GRID_ROWS, "none"); break; }
        const char *sl = 0;
        int inq = 0;
        for (const char *k = v; *k; k++) { if (*k == '"' || *k == '\'') inq = !inq; else if (*k == '/' && !inq) { sl = k; break; } }
        size_t rl = sl ? (size_t)(sl - v) : strlen(v);
        Buf areas = {0}, rows = {0};
        for (size_t i = 0; i < rl; i++) {
            if (v[i] == '"' || v[i] == '\'') {
                char qch = v[i++];
                buf_addc(&areas, '"');
                while (i < rl && v[i] != qch) buf_addc(&areas, v[i++]);
                buf_adds(&areas, "\" ");
            } else buf_addc(&rows, v[i]);
        }
        buf_addc(&areas, 0); buf_addc(&rows, 0);
        if (areas.len > 1) set_long(sp, P_GRID_AREAS, arena_strdup(sp->arena, areas.data));
        char *rt = str_trim(rows.data);
        if (*rt) set_long(sp, P_GRID_ROWS, arena_strdup(sp->arena, rt));
        if (sl) set_long(sp, P_GRID_COLUMNS, arena_strdup(sp->arena, str_trim((char *)arena_strdup(sp->arena, sl + 1))));
        buf_free(&areas); buf_free(&rows);
        break;
    }
    }
}

static void apply_decl(Spec *sp, const Decl *d) {
    const char *v = d->value;
    if (d->prop < 0) return;
    if (str_istr(v, "var(")) {
        Buf b = {0};
        if (!substitute_vars(sp, v, &b, 0)) { buf_free(&b); return; }    /* unknown variable: ignored */
        v = arena_strndup(sp->arena, b.data ? b.data : "", b.len);
        buf_free(&b);
    }
    if (d->prop >= P_LONGHANDS) apply_shorthand(sp, d->prop, v);
    else sp->val[d->prop] = v;
}

/* --- From specified values to the computed Style ----------------------------------------- */
static int keyword(const char *v, const char *const *words, int n, int fallback) {
    for (int i = 0; i < n; i++) if (str_ieq(v, words[i])) return i;
    return fallback;
}

static int family_of(const char *v, int inherit) {
    char t[512];
    snprintf(t, sizeof(t), "%s", v);
    str_lower(t);
    char *save = t;
    for (;;) {
        char *c = strchr(save, ',');
        if (c) *c = 0;
        char *f = str_trim(save);
        while (*f == '"' || *f == '\'') f++;
        if (strstr(f, "mono") || strstr(f, "courier") || strstr(f, "consolas") || strstr(f, "menlo") ||
            strstr(f, "monaco") || strstr(f, "code") || strstr(f, "lucida console")) return FAM_MONO;
        if (strstr(f, "sans") || strstr(f, "arial") || strstr(f, "helvetica") || strstr(f, "inter") ||
            strstr(f, "roboto") || strstr(f, "system-ui") || strstr(f, "apple-system") || strstr(f, "segoe") ||
            strstr(f, "verdana") || strstr(f, "tahoma") || strstr(f, "lato") || strstr(f, "ubuntu") ||
            strstr(f, "noto") || strstr(f, "trebuchet") || strstr(f, "lucida") || strstr(f, "geneva") ||
            strstr(f, "blinkmacsystemfont") || strstr(f, "montserrat") || strstr(f, "poppins")) return FAM_SANS;
        if (strstr(f, "serif") || strstr(f, "times") || strstr(f, "georgia") || strstr(f, "garamond") ||
            strstr(f, "palatino") || strstr(f, "cambria") || strstr(f, "merriweather") || strstr(f, "baskerville") ||
            strstr(f, "libertine") || strstr(f, "charter") || strstr(f, "book")) return FAM_SERIF;
        if (strstr(f, "nunito") || strstr(f, "comic") || strstr(f, "rounded") || strstr(f, "quicksand") ||
            strstr(f, "varela") || strstr(f, "fantasy") || strstr(f, "cursive")) return FAM_ROUND;
        if (!c) break;
        save = c + 1;
    }
    return inherit;
}

static void len_or(const char *v, const LenCtx *c, Len *out, Len fallback) {
    if (!v) { *out = fallback; return; }
    if (str_ieq(v, "auto")) { out->u = U_AUTO; out->v = 0; out->add = 0; return; }
    if (str_ieq(v, "none")) { out->u = U_NONE; out->v = 0; out->add = 0; return; }
    if (str_ieq(v, "max-content") || str_ieq(v, "fit-content") || str_ieq(v, "min-content") ||
        str_ieq(v, "-webkit-fill-available") || str_ieq(v, "stretch")) { out->u = U_AUTO; out->v = 0; out->add = 0; return; }
    if (!parse_len(v, c, out)) *out = fallback;
}

static short border_width_of(const char *v, const LenCtx *c) {
    if (!v) return 3;
    if (str_ieq(v, "thin")) return 1;
    if (str_ieq(v, "medium")) return 3;
    if (str_ieq(v, "thick")) return 5;
    Len l;
    if (parse_len(v, c, &l) && l.u == U_PX) {
        if (l.v > 0 && l.v < 1) return 1;
        return (short)(l.v + 0.5f);
    }
    return 3;
}

static Style initial_style;
static int initial_ready;

static void init_initial(void) {
    if (initial_ready) return;
    Style *s = &initial_style;
    memset(s, 0, sizeof(*s));
    s->display = D_INLINE;
    s->font_size = 16;
    s->color = C_RGB(0, 0, 0);
    s->bg = 0;
    s->width.u = s->height.u = U_AUTO;
    s->min_w.u = U_AUTO;
    s->min_h.u = U_PX;
    s->max_w.u = s->max_h.u = U_NONE;
    for (int i = 0; i < 4; i++) {
        s->margin[i].u = U_PX; s->padding[i].u = U_PX;
        s->border_w[i] = 3; s->border_s[i] = 0; s->border_c[i] = 0;
        s->inset[i].u = U_AUTO;
    }
    s->shrink = 1;
    s->basis.u = U_AUTO;
    s->justify = JC_START;
    s->align_items = AI_STRETCH;
    s->align_self = 255;
    s->flex_row = 1;
    initial_ready = 1;
}

#define V(p) (sp->val[p])
#define IS(p, w) (V(p) && str_ieq(V(p), w))

/* grid-template-columns/-rows: "200px 1fr", "repeat(3, 1fr)", "repeat(auto-fill, minmax(200px, 1fr))".
   Returns the number of tracks, or -min_px for auto-fill/auto-fit (one template track in t[0]). */
static int has_any(const char *s, const char *set) {
    for (; *s; s++) if (strchr(set, *s)) return 1;
    return 0;
}

static void one_track(const char *w, const LenCtx *c, Len *t) {
    Len zero = {0, 0, U_AUTO};
    *t = zero;
    if (str_ieqn(w, "minmax(", 7)) {
        const char *comma = strchr(w, ',');
        Len mx;
        if (comma && parse_len(comma + 1, c, &mx) && mx.u != U_AUTO) *t = mx;
        else if (comma) {
            const char *m = comma + 1;
            while (*m == ' ') m++;
            if (str_ieqn(m, "auto", 4) || str_ieqn(m, "max-content", 11)) *t = zero;
            else { t->u = U_FR; t->v = 1; }
        }
        return;
    }
    if (str_ieqn(w, "fit-content", 11) || str_ieq(w, "auto") || str_ieq(w, "min-content") || str_ieq(w, "max-content")) return;
    if (!parse_len(w, c, t)) *t = zero;
}

static short parse_tracks(const char *v, const LenCtx *c, Len *tracks) {
    if (str_ieq(v, "none") || str_ieq(v, "subgrid") || str_ieq(v, "masonry")) return 0;
    char w[24][128];
    int nw = split_words(v, w, 24), nt = 0;
    for (int i = 0; i < nw && nt < 16; i++) {
        if (w[i][0] == '[') continue;
        if (str_ieqn(w[i], "repeat(", 7)) {
            char inner[128];
            snprintf(inner, sizeof(inner), "%s", w[i] + 7);
            char *close = strrchr(inner, ')');
            if (close) *close = 0;
            char *comma = strchr(inner, ',');
            if (!comma) continue;
            *comma = 0;
            char rw[8][128];
            int nr = split_words(comma + 1, rw, 8);
            if (str_istr(inner, "auto-fill") || str_istr(inner, "auto-fit")) {
                Len t, mn;
                const char *tw = nr ? rw[0] : "1fr";
                if (str_ieqn(tw, "minmax(", 7)) {
                    if (!parse_len(tw + 7, c, &mn) || mn.u != U_PX || mn.v <= 0) mn.v = 200;
                    t.u = U_FR; t.v = 1; t.add = 0;
                } else {
                    if (!parse_len(tw, c, &mn) || mn.u != U_PX || mn.v <= 0) mn.v = 200;
                    t = mn;
                }
                tracks[0] = t;
                return (short)-(int)(mn.v < 1 ? 1 : mn.v);
            }
            int count = atoi(inner);
            if (count < 1) count = 1;
            for (int k = 0; k < count && nt < 16; k++)
                for (int j = 0; j < nr && nt < 16; j++) {
                    if (rw[j][0] == '[') continue;
                    one_track(rw[j], c, &tracks[nt++]);
                }
            continue;
        }
        one_track(w[i], c, &tracks[nt++]);
    }
    return (short)nt;
}

static void compute_style(Node *n, Spec *sp, const Style *parent, Style *s, const LenCtx *base) {
    /* inherit / initial / unset: resolve to the parent's or the initial value */
    for (int p = 0; p < P_LONGHANDS; p++) {
        const char *v = sp->val[p];
        if (!v) continue;
        if (str_ieq(v, "inherit")) sp->val[p] = "\x01";
        else if (str_ieq(v, "initial") || str_ieq(v, "revert") || str_ieq(v, "revert-layer")) sp->val[p] = "\x02";
        else if (str_ieq(v, "unset")) sp->val[p] = inherited(p) ? "\x01" : "\x02";
    }
    *s = initial_style;
    /* inherited properties start from the parent */
    s->color = parent->color;
    s->font_size = parent->font_size;
    s->line_height = parent->line_height;
    s->lh_factor = parent->lh_factor;
    s->family = parent->family;
    s->bold = parent->bold;
    s->italic = parent->italic;
    s->text_align = parent->text_align;
    s->white_space = parent->white_space;
    s->list_style = parent->list_style;
    s->list_inside = parent->list_inside;
    s->visibility = parent->visibility;
    s->text_transform = parent->text_transform;
    s->border_collapse = parent->border_collapse;
    s->border_spacing = parent->border_spacing;
    s->letter_spacing = parent->letter_spacing;
    s->text_indent = parent->text_indent;
    s->decoration = parent->decoration;
    s->vars = sp->vars;
#define INH(p) (V(p) && V(p)[0] == '\x01')
#define INI(p) (V(p) && V(p)[0] == '\x02')

    /* font-size first: em values depend on it */
    LenCtx c = *base;
    c.font_size = parent->font_size;
    if (V(P_FONT_SIZE) && !INH(P_FONT_SIZE)) {
        const char *v = V(P_FONT_SIZE);
        static const char *const kw[] = {"xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large"};
        static const short px[] = {9, 10, 13, 16, 18, 24, 32, 48};
        int k = keyword(v, kw, 8, -1);
        Len l;
        if (INI(P_FONT_SIZE)) s->font_size = 16;
        else if (k >= 0) s->font_size = px[k];
        else if (str_ieq(v, "smaller")) s->font_size = (short)(parent->font_size / 1.2f + 0.5f);
        else if (str_ieq(v, "larger")) s->font_size = (short)(parent->font_size * 1.2f + 0.5f);
        else if (parse_len(v, &c, &l)) {
            float f = l.u == U_PCT ? parent->font_size * l.v / 100 + l.add : l.v + l.add;
            if (f > 0) s->font_size = (short)(f + 0.5f);
        }
        if (s->font_size < 1) s->font_size = 1;
        if (s->font_size > 400) s->font_size = 400;
    }
    c.font_size = s->font_size;
    if (n->tag == T_HTML) c.root_size = s->font_size;

    if (V(P_LINE_HEIGHT) && !INH(P_LINE_HEIGHT)) {
        const char *v = V(P_LINE_HEIGHT);
        Len l;
        char *e;
        float f = strtof(v, &e);
        if (INI(P_LINE_HEIGHT) || str_ieq(v, "normal")) { s->line_height = 0; s->lh_factor = 0; }
        else if (e != v && (*e == 0 || isspace((unsigned char)*e))) { s->lh_factor = (short)(f * 100 + 0.5f); }
        else if (parse_len(v, &c, &l)) {
            s->lh_factor = 0;
            s->line_height = (short)(l.u == U_PCT ? s->font_size * l.v / 100 : l.v);
        }
    }
    if (s->lh_factor) s->line_height = (short)(s->font_size * s->lh_factor / 100 + 0.5f);

    if (V(P_COLOR) && !INH(P_COLOR)) {
        int ok;
        if (INI(P_COLOR)) s->color = C_RGB(0, 0, 0);
        else if (!str_ieq(V(P_COLOR), "currentcolor")) {
            uint32_t col = css_parse_color(V(P_COLOR), &ok);
            if (ok) s->color = col;
        }
    }
    if (V(P_FONT_FAMILY) && !INH(P_FONT_FAMILY)) s->family = (unsigned char)(INI(P_FONT_FAMILY) ? FAM_SANS : family_of(V(P_FONT_FAMILY), parent->family));
    if (V(P_FONT_WEIGHT) && !INH(P_FONT_WEIGHT)) {
        const char *v = V(P_FONT_WEIGHT);
        if (str_ieq(v, "bold") || str_ieq(v, "bolder")) s->bold = 1;
        else if (str_ieq(v, "normal") || str_ieq(v, "lighter") || INI(P_FONT_WEIGHT)) s->bold = 0;
        else if (isdigit((unsigned char)v[0])) s->bold = atoi(v) >= 600;
    }
    if (V(P_FONT_STYLE) && !INH(P_FONT_STYLE)) s->italic = str_ieq(V(P_FONT_STYLE), "italic") || str_ieq(V(P_FONT_STYLE), "oblique");

    if (V(P_DISPLAY)) {
        static const char *const kw[] = {"none", "inline", "block", "inline-block", "list-item", "table",
            "inline-table", "table-row", "table-cell", "table-row-group", "table-caption", "table-column", "flex",
            "inline-flex", "grid", "contents"};
        const char *v = V(P_DISPLAY);
        if (INH(P_DISPLAY)) s->display = parent->display;
        else if (INI(P_DISPLAY)) s->display = D_INLINE;
        else {
            int k = keyword(v, kw, 16, -1);
            if (k >= 0) s->display = (unsigned char)k;
            else if (str_ieq(v, "table-header-group") || str_ieq(v, "table-footer-group")) s->display = D_TABLE_ROW_GROUP;
            else if (str_ieq(v, "table-column-group")) s->display = D_TABLE_COLUMN;
            else if (str_ieq(v, "inline-grid")) s->display = D_INLINE_BLOCK;
            else if (str_ieq(v, "flow-root") || str_ieq(v, "run-in") || str_ieq(v, "block flow")) s->display = D_BLOCK;
            else if (str_ieq(v, "-webkit-box") || str_ieq(v, "-ms-flexbox") || str_ieq(v, "-webkit-flex")) s->display = D_FLEX;
            else if (str_ieq(v, "-webkit-inline-box") || str_ieq(v, "-ms-inline-flexbox")) s->display = D_INLINE_FLEX;
            else if (str_ieq(v, "block flex")) s->display = D_FLEX;
            else if (str_ieq(v, "inline flex")) s->display = D_INLINE_FLEX;
            else if (str_ieq(v, "block grid")) s->display = D_GRID;
        }
    }
    if (V(P_POSITION)) {
        static const char *const kw[] = {"static", "relative", "absolute", "fixed", "sticky"};
        s->position = (unsigned char)keyword(V(P_POSITION), kw, 5, 0);
        if (str_ieq(V(P_POSITION), "-webkit-sticky")) s->position = POS_STICKY;
    }
    if (V(P_FLOAT)) { static const char *const kw[] = {"none", "left", "right"}; s->floating = (unsigned char)keyword(V(P_FLOAT), kw, 3, 0); }
    if (V(P_CLEAR)) {
        static const char *const kw[] = {"none", "left", "right", "both"};
        s->clear = (unsigned char)keyword(V(P_CLEAR), kw, 4, 0);
    }
    if (V(P_WHITE_SPACE) && !INH(P_WHITE_SPACE)) {
        static const char *const kw[] = {"normal", "pre", "nowrap", "pre-wrap", "pre-line"};
        s->white_space = (unsigned char)keyword(V(P_WHITE_SPACE), kw, 5, INI(P_WHITE_SPACE) ? 0 : s->white_space);
        if (str_ieq(V(P_WHITE_SPACE), "break-spaces")) s->white_space = WS_PRE_WRAP;
    }
    if (V(P_TEXT_WRAP) && str_ieq(V(P_TEXT_WRAP), "nowrap") && s->white_space == WS_NORMAL) s->white_space = WS_NOWRAP;
    if (V(P_TEXT_ALIGN) && !INH(P_TEXT_ALIGN)) {
        static const char *const kw[] = {"left", "center", "right", "justify", "start", "end", "-webkit-center", "-webkit-left", "-webkit-right", "-moz-center"};
        static const unsigned char map[] = {TA_LEFT, TA_CENTER, TA_RIGHT, TA_JUSTIFY, TA_LEFT, TA_RIGHT, TA_CENTER, TA_LEFT, TA_RIGHT, TA_CENTER};
        int k = keyword(V(P_TEXT_ALIGN), kw, 10, -1);
        if (INI(P_TEXT_ALIGN)) s->text_align = TA_LEFT;
        else if (k >= 0) s->text_align = map[k];
    }
    if (V(P_TEXT_DECORATION) && !INH(P_TEXT_DECORATION)) {
        const char *v = V(P_TEXT_DECORATION);
        if (str_istr(v, "none") || INI(P_TEXT_DECORATION)) s->decoration = 0;
        else {
            unsigned char d = 0;
            if (str_istr(v, "underline")) d |= DEC_UNDERLINE;
            if (str_istr(v, "line-through")) d |= DEC_LINE_THROUGH;
            if (str_istr(v, "overline")) d |= DEC_OVERLINE;
            if (d) s->decoration = d;
        }
    }
    if (V(P_LIST_STYLE_TYPE) && !INH(P_LIST_STYLE_TYPE)) {
        static const char *const kw[] = {"disc", "circle", "square", "decimal", "lower-alpha", "upper-alpha",
            "lower-roman", "upper-roman", "none"};
        const char *v = V(P_LIST_STYLE_TYPE);
        int k = keyword(v, kw, 9, -1);
        if (k < 0) {
            if (str_ieq(v, "lower-latin")) k = LS_LOWER_ALPHA;
            else if (str_ieq(v, "upper-latin")) k = LS_UPPER_ALPHA;
            else if (str_ieq(v, "decimal-leading-zero")) k = LS_DECIMAL;
            else if (v[0] == '"' || v[0] == '\'') k = LS_NONE;
        }
        if (k >= 0) s->list_style = (unsigned char)k;
    }
    if (V(P_LIST_STYLE_POSITION) && !INH(P_LIST_STYLE_POSITION)) s->list_inside = str_ieq(V(P_LIST_STYLE_POSITION), "inside");
    if (V(P_VISIBILITY) && !INH(P_VISIBILITY)) s->visibility = str_ieq(V(P_VISIBILITY), "hidden") || str_ieq(V(P_VISIBILITY), "collapse");
    if (V(P_TEXT_TRANSFORM) && !INH(P_TEXT_TRANSFORM)) {
        static const char *const kw[] = {"none", "uppercase", "lowercase", "capitalize"};
        s->text_transform = (unsigned char)keyword(V(P_TEXT_TRANSFORM), kw, 4, 0);
    }
    if (V(P_BOX_SIZING)) s->border_box = str_ieq(V(P_BOX_SIZING), "border-box");
    if (V(P_FLEX_DIRECTION)) {
        s->flex_row = !str_istr(V(P_FLEX_DIRECTION), "column");
        s->col_reverse = str_istr(V(P_FLEX_DIRECTION), "reverse") != 0;
    }
    if (V(P_FLEX_WRAP)) s->flex_wrap = str_ieq(V(P_FLEX_WRAP), "wrap") || str_ieq(V(P_FLEX_WRAP), "wrap-reverse");
    if (V(P_JUSTIFY_CONTENT)) {
        const char *v = V(P_JUSTIFY_CONTENT);
        if (str_istr(v, "space-between")) s->justify = JC_BETWEEN;
        else if (str_istr(v, "space-around")) s->justify = JC_AROUND;
        else if (str_istr(v, "space-evenly")) s->justify = JC_EVENLY;
        else if (str_istr(v, "center")) s->justify = JC_CENTER;
        else if (str_istr(v, "end") || str_istr(v, "right")) s->justify = JC_END;
        else s->justify = JC_START;
    }
    if (V(P_ALIGN_ITEMS)) {
        const char *v = V(P_ALIGN_ITEMS);
        if (str_istr(v, "center")) s->align_items = AI_CENTER;
        else if (str_istr(v, "end")) s->align_items = AI_END;
        else if (str_istr(v, "start")) s->align_items = AI_START;
        else if (str_istr(v, "baseline")) s->align_items = AI_BASELINE;
        else s->align_items = AI_STRETCH;
    }
    if (V(P_ALIGN_SELF)) {
        const char *v = V(P_ALIGN_SELF);
        if (str_istr(v, "center")) s->align_self = AI_CENTER;
        else if (str_istr(v, "end")) s->align_self = AI_END;
        else if (str_istr(v, "start")) s->align_self = AI_START;
        else if (str_istr(v, "stretch")) s->align_self = AI_STRETCH;
        else s->align_self = 255;
    }
    if (V(P_VERTICAL_ALIGN)) {
        static const char *const kw[] = {"baseline", "middle", "top", "bottom", "sub", "super", "text-top", "text-bottom"};
        s->valign = (unsigned char)keyword(V(P_VERTICAL_ALIGN), kw, 8, 0);
    }
    if (V(P_OVERFLOW) || V(P_OVERFLOW_X) || V(P_OVERFLOW_Y)) {
        /* "overflow: hidden" or "overflow: hidden auto" (x y); overflow-x / overflow-y win */
        char ox[24] = "visible", oy[24] = "visible";
        if (V(P_OVERFLOW)) {
            int k = sscanf(V(P_OVERFLOW), "%23s %23s", ox, oy);
            if (k == 1) snprintf(oy, sizeof(oy), "%s", ox);
        }
        if (V(P_OVERFLOW_X)) snprintf(ox, sizeof(ox), "%s", V(P_OVERFLOW_X));
        if (V(P_OVERFLOW_Y)) snprintf(oy, sizeof(oy), "%s", V(P_OVERFLOW_Y));
        s->clip_x = !str_ieq(ox, "visible");
        s->clip_y = !str_ieq(oy, "visible");
        s->overflow_hidden = s->clip_x || s->clip_y;
    }
    if (V(P_BORDER_COLLAPSE) && !INH(P_BORDER_COLLAPSE)) s->border_collapse = str_ieq(V(P_BORDER_COLLAPSE), "collapse");
    if (V(P_TABLE_LAYOUT)) s->table_fixed = str_ieq(V(P_TABLE_LAYOUT), "fixed");
    if (V(P_BACKGROUND_COLOR) && !INI(P_BACKGROUND_COLOR)) {
        int ok;
        if (INH(P_BACKGROUND_COLOR)) s->bg = parent->bg;
        else if (str_ieq(V(P_BACKGROUND_COLOR), "currentcolor")) s->bg = s->color;
        else { uint32_t col = css_parse_color(V(P_BACKGROUND_COLOR), &ok); if (ok) s->bg = col; }
    }
    if (V(P_BACKGROUND_IMAGE) && !INH(P_BACKGROUND_IMAGE) && !INI(P_BACKGROUND_IMAGE)) {
        const char *v = V(P_BACKGROUND_IMAGE);
        const char *g = str_istr(v, "gradient(");
        if (g && !(s->bg >> 24)) {
            /* gradients: the first colour as an approximation */
            const char *p = g + 9;
            while (*p && *p != ')') {
                int ok;
                while (*p == ' ' || *p == ',') p++;
                uint32_t col = css_parse_color(p, &ok);
                if (ok) { s->bg = col; break; }
                int depth = 0;
                while (*p && (depth || (*p != ',' && *p != ')'))) { if (*p == '(') depth++; if (*p == ')') depth--; p++; }
            }
        } else if (str_ieqn(v, "url(", 4)) {
            const char *p = v + 4;
            while (*p == ' ' || *p == '"' || *p == '\'') p++;
            const char *e = p;
            while (*e && *e != ')' && *e != '"' && *e != '\'') e++;
            s->bg_url = arena_strndup(sp->arena, p, e - p);
        }
    }
    Len zero = {0, 0, U_PX}, autol = {0, 0, U_AUTO}, nonel = {0, 0, U_NONE};
    len_or(V(P_WIDTH), &c, &s->width, autol);
    len_or(V(P_HEIGHT), &c, &s->height, autol);
    len_or(V(P_MIN_WIDTH), &c, &s->min_w, autol);         /* auto: flex items keep their min-content */
    len_or(V(P_MAX_WIDTH), &c, &s->max_w, nonel);
    len_or(V(P_MIN_HEIGHT), &c, &s->min_h, zero);
    len_or(V(P_MAX_HEIGHT), &c, &s->max_h, nonel);
    if (s->min_h.u == U_AUTO) s->min_h = zero;
    for (int i = 0; i < 4; i++) {
        len_or(V(P_MARGIN_TOP + i), &c, &s->margin[i], zero);
        len_or(V(P_PADDING_TOP + i), &c, &s->padding[i], zero);
        if (s->padding[i].u == U_AUTO || (s->padding[i].u == U_PX && s->padding[i].v < 0)) s->padding[i] = zero;
        len_or(V(P_TOP + i), &c, &s->inset[i], autol);
        const char *bs = V(P_BTS + i);
        s->border_s[i] = bs && !INI(P_BTS + i) ? (unsigned char)(border_style_of(bs) > 0) : 0;
        s->border_w[i] = s->border_s[i] ? border_width_of(V(P_BTW + i) && !INI(P_BTW + i) ? V(P_BTW + i) : "medium", &c) : 0;
        s->border_c[i] = s->color;
        const char *bc = V(P_BTC + i);
        if (bc && !INI(P_BTC + i) && !str_ieq(bc, "currentcolor")) { int ok; uint32_t col = css_parse_color(bc, &ok); if (ok) s->border_c[i] = col; }
    }
    if (V(P_BORDER_RADIUS)) {
        Len l;
        if (parse_len(V(P_BORDER_RADIUS), &c, &l)) s->radius = (short)(l.u == U_PCT ? (l.v >= 50 ? 9999 : l.v / 4) : l.v);
    }
    Len l;
    if (V(P_ROW_GAP) && parse_len(V(P_ROW_GAP), &c, &l) && l.u == U_PX) s->gap_row = (short)l.v;
    if (V(P_COLUMN_GAP) && parse_len(V(P_COLUMN_GAP), &c, &l) && l.u == U_PX) s->gap_col = (short)l.v;
    if (V(P_LETTER_SPACING) && !INH(P_LETTER_SPACING)) s->letter_spacing = parse_len(V(P_LETTER_SPACING), &c, &l) && l.u == U_PX ? (short)l.v : 0;
    if (V(P_TEXT_INDENT) && !INH(P_TEXT_INDENT)) s->text_indent = parse_len(V(P_TEXT_INDENT), &c, &l) && l.u == U_PX ? (short)l.v : 0;
    if (V(P_BORDER_SPACING) && !INH(P_BORDER_SPACING) && parse_len(V(P_BORDER_SPACING), &c, &l) && l.u == U_PX) s->border_spacing = (short)l.v;
    if (V(P_ORDER)) s->order = (short)atoi(V(P_ORDER));
    if (V(P_FLEX_GROW)) s->grow = strtof(V(P_FLEX_GROW), 0);
    if (V(P_FLEX_SHRINK)) s->shrink = strtof(V(P_FLEX_SHRINK), 0);
    len_or(V(P_FLEX_BASIS), &c, &s->basis, autol);
    if (V(P_FLEX_BASIS) && str_ieq(V(P_FLEX_BASIS), "content")) s->basis = autol;
    if (V(P_GRID_COLUMNS) && !INI(P_GRID_COLUMNS)) s->grid_cols = parse_tracks(V(P_GRID_COLUMNS), &c, s->grid_track);
    if (V(P_GRID_ROWS) && !INI(P_GRID_ROWS)) s->grid_rows = parse_tracks(V(P_GRID_ROWS), &c, s->grid_row_track);
    if (V(P_GRID_AREAS) && !INI(P_GRID_AREAS) && has_any(V(P_GRID_AREAS), "\"'")) {
        const char *v = V(P_GRID_AREAS);
        if (strchr(v, '\'')) {
            /* the layout reads "..." strings only */
            char *t = arena_alloc(sp->arena, strlen(v) + 1);
            for (size_t i = 0; v[i]; i++) t[i] = v[i] == '\'' ? '"' : v[i];
            v = t;
        }
        s->grid_areas = v;
    }
    for (int i = 0; i < 4; i++) {
        const char *v = V(P_GCS + i);
        if (!v || INI(P_GCS + i) || str_ieq(v, "auto")) continue;
        char w[3][128];
        int nw = split_words(v, w, 3);
        if (!nw) continue;
        if (str_ieq(w[0], "span")) {
            int k = nw > 1 ? atoi(w[1]) : 1;
            s->grid_line[i] = (short)(GRID_SPAN + (k > 0 ? (k > 50 ? 50 : k) : 1));
        } else if (w[0][0] == '-' || isdigit((unsigned char)w[0][0])) {
            int k = atoi(w[0]);
            if (k > 60) k = 60;
            if (k < -60) k = -60;
            s->grid_line[i] = (short)k;
        } else s->grid_name[i] = v;
    }
    s->justify_self = s->justify_items = 255;
    {
        static const char *const kw[] = {"stretch", "start", "center", "end", "baseline", "flex-start", "flex-end", "left", "right", "self-start", "self-end", "normal"};
        static const unsigned char map[] = {AI_STRETCH, AI_START, AI_CENTER, AI_END, AI_START, AI_START, AI_END, AI_START, AI_END, AI_START, AI_END, AI_STRETCH};
        int k;
        if (V(P_JUSTIFY_SELF) && (k = keyword(V(P_JUSTIFY_SELF), kw, 12, -1)) >= 0) s->justify_self = map[k];
        if (V(P_JUSTIFY_ITEMS) && (k = keyword(V(P_JUSTIFY_ITEMS), kw, 12, -1)) >= 0) s->justify_items = map[k];
    }
    if (V(P_ASPECT_RATIO) && !INI(P_ASPECT_RATIO)) {
        /* "16 / 9", "1.5", "auto 4 / 3" */
        const char *v = V(P_ASPECT_RATIO);
        if (str_ieqn(v, "auto", 4)) v += 4;
        while (*v == ' ') v++;
        char *e;
        float a = strtof(v, &e), b = 1;
        while (*e == ' ') e++;
        if (*e == '/') b = strtof(e + 1, 0);
        if (a > 0 && b > 0) s->aspect = a / b;
    }
    s->z_auto = 1;
    if (V(P_Z_INDEX) && !INI(P_Z_INDEX) && !str_ieq(V(P_Z_INDEX), "auto")) { s->z_auto = 0; s->z_index = (short)atoi(V(P_Z_INDEX)); }
    if (V(P_OPACITY) && !INI(P_OPACITY)) {
        const char *v = V(P_OPACITY);
        float o = strtof(v, 0);
        if (strchr(v, '%')) o /= 100;
        if (o < 0.05f && (isdigit((unsigned char)v[0]) || v[0] == '.')) s->transparent = 1;
    }
    if (V(P_CLIP) && str_istr(V(P_CLIP), "rect(")) {
        /* rect(0 0 0 0), rect(1px, 1px, 1px, 1px): nothing of the box is shown */
        const char *q = str_istr(V(P_CLIP), "rect(") + 5;
        float a[4] = {0};
        int k = 0;
        while (k < 4 && *q && *q != ')') {
            while (*q == ' ' || *q == ',') q++;
            if (*q == ')' || !*q) break;
            a[k++] = strtof(q, (char **)&q);
            while (*q && *q != ' ' && *q != ',' && *q != ')') q++;
        }
        if (k == 4 && a[1] - a[3] <= 2 && a[2] - a[0] <= 2) s->sr_only = 1;
    }
    if (V(P_CLIP_PATH)) {
        const char *v = V(P_CLIP_PATH);
        if (str_istr(v, "inset(50%") || str_istr(v, "inset(100%") || str_istr(v, "circle(0") ||
            (str_istr(v, "polygon(") && !has_any(v, "123456789"))) s->sr_only = 1;
    }
    if (V(P_TRANSFORM) && !INI(P_TRANSFORM) && !str_ieq(V(P_TRANSFORM), "none")) {
        const char *v = V(P_TRANSFORM);
        Len zero_l = {0, 0, U_PX};
        s->tx = s->ty = zero_l;
        const char *q;
        if ((q = str_istr(v, "translate(")) || (q = str_istr(v, "translate3d("))) {
            q = strchr(q, '(') + 1;
            char w[3][128];
            char inner[256];
            const char *e = strchr(q, ')');
            size_t len = e ? (size_t)(e - q) : strlen(q);
            if (len > 255) len = 255;
            memcpy(inner, q, len); inner[len] = 0;
            int nw = split_words(inner, w, 3);
            if (nw > 0) parse_len(w[0], &c, &s->tx);
            if (nw > 1) parse_len(w[1], &c, &s->ty);
            s->has_transform = 1;
        }
        if ((q = str_istr(v, "translateX("))) { parse_len(q + 11, &c, &s->tx); s->has_transform = 1; }
        if ((q = str_istr(v, "translateY("))) { parse_len(q + 11, &c, &s->ty); s->has_transform = 1; }
        if (s->tx.u != U_PX && s->tx.u != U_PCT) s->tx = zero_l;
        if (s->ty.u != U_PX && s->ty.u != U_PCT) s->ty = zero_l;
        if ((q = str_istr(v, "scale(")) && strtof(q + 6, 0) == 0 && (q[6] == '0' || q[6] == '.')) s->transparent = 1;
        if ((q = str_istr(v, "scaleY(")) && strtof(q + 7, 0) == 0 && (q[7] == '0' || q[7] == '.')) s->transparent = 1;
        if ((q = str_istr(v, "scaleX(")) && strtof(q + 7, 0) == 0 && (q[7] == '0' || q[7] == '.')) s->transparent = 1;
    }
    /* special cases */
    if (s->position == POS_ABSOLUTE || s->position == POS_FIXED || s->floating) {
        if (s->display == D_INLINE || s->display == D_INLINE_BLOCK || s->display == D_TABLE_CELL ||
            s->display == D_TABLE_ROW || s->display == D_TABLE_ROW_GROUP) s->display = D_BLOCK;
        else if (s->display == D_INLINE_FLEX) s->display = D_FLEX;
        else if (s->display == D_INLINE_TABLE) s->display = D_TABLE;
    }
    if (n->tag == T_HTML && s->display == D_INLINE) s->display = D_BLOCK;
}

/* --- Presentational HTML attributes (width=, bgcolor=, align= ...) -------------------------- */
static void add_hint(Spec *sp, int prop, const char *v) {
    Decl d = {0};
    d.prop = (short)prop;
    d.value = v;
    apply_decl(sp, &d);
}

static const char *px_attr(Arena *a, const char *v) {
    if (!v || !v[0]) return 0;
    char tmp[32];
    char *e;
    float f = strtof(v, &e);
    if (e == v) return 0;
    if (*e == '%') snprintf(tmp, sizeof(tmp), "%g%%", f);
    else snprintf(tmp, sizeof(tmp), "%gpx", f);
    return arena_strdup(a, tmp);
}

static void presentational_hints(Node *n, Spec *sp, Node *table) {
    Arena *a = sp->arena;
    const char *v;
    if ((v = node_attr(n, "bgcolor"))) add_hint(sp, P_BACKGROUND_COLOR, v);
    if (n->tag == T_BODY) {
        if ((v = node_attr(n, "text"))) add_hint(sp, P_COLOR, v);
        if ((v = node_attr(n, "background"))) {
            char t[1100];
            snprintf(t, sizeof(t), "url(%s)", v);
            add_hint(sp, P_BACKGROUND_IMAGE, arena_strdup(a, t));
        }
    }
    if (n->tag == T_FONT) {
        if ((v = node_attr(n, "color"))) add_hint(sp, P_COLOR, v);
        if ((v = node_attr(n, "face"))) add_hint(sp, P_FONT_FAMILY, v);
        if ((v = node_attr(n, "size"))) {
            static const char *const sizes[] = {"x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large"};
            int s = atoi(v);
            if (v[0] == '+' || v[0] == '-') s = 3 + s;
            if (s < 1) s = 1;
            if (s > 7) s = 7;
            add_hint(sp, P_FONT_SIZE, sizes[s - 1]);
        }
    }
    if (n->tag == T_IMG || n->tag == T_TABLE || n->tag == T_TD || n->tag == T_TH || n->tag == T_COL ||
        n->tag == T_IFRAME || n->tag == T_HR || n->tag == T_CANVAS || n->tag == T_VIDEO || n->tag == T_SVG ||
        n->tag == T_INPUT || n->tag == T_OBJECT || n->tag == T_EMBED) {
        if ((v = px_attr(a, node_attr(n, "width")))) add_hint(sp, P_WIDTH, v);
        if (n->tag != T_TABLE && n->tag != T_TD && n->tag != T_TH && (v = px_attr(a, node_attr(n, "height")))) add_hint(sp, P_HEIGHT, v);
    }
    if ((v = node_attr(n, "align"))) {
        if (n->tag == T_IMG || n->tag == T_TABLE) {
            if (str_ieq(v, "left")) add_hint(sp, P_FLOAT, "left");
            else if (str_ieq(v, "right")) add_hint(sp, P_FLOAT, "right");
            else if (n->tag == T_TABLE && str_ieq(v, "center")) { add_hint(sp, P_MARGIN_LEFT, "auto"); add_hint(sp, P_MARGIN_RIGHT, "auto"); }
            else if (n->tag == T_IMG && (str_ieq(v, "middle") || str_ieq(v, "absmiddle"))) add_hint(sp, P_VERTICAL_ALIGN, "middle");
        } else if (str_ieq(v, "center") || str_ieq(v, "middle")) add_hint(sp, P_TEXT_ALIGN, "center");
        else if (str_ieq(v, "right")) add_hint(sp, P_TEXT_ALIGN, "right");
        else if (str_ieq(v, "left")) add_hint(sp, P_TEXT_ALIGN, "left");
    }
    if ((v = node_attr(n, "valign"))) add_hint(sp, P_VERTICAL_ALIGN, v);
    if ((n->tag == T_TD || n->tag == T_TH) && node_attr(n, "nowrap")) add_hint(sp, P_WHITE_SPACE, "nowrap");
    if (n->tag == T_TABLE) {
        if ((v = node_attr(n, "border")) && atoi(v) > 0) {
            char t[64];
            snprintf(t, sizeof(t), "%dpx outset gray", atoi(v));
            add_hint(sp, P_BORDER, arena_strdup(a, t));
        }
        if ((v = node_attr(n, "cellspacing"))) {
            char t[32];
            snprintf(t, sizeof(t), "%dpx", atoi(v));
            add_hint(sp, P_BORDER_SPACING, arena_strdup(a, t));
        }
    }
    if ((n->tag == T_TD || n->tag == T_TH) && table) {
        if ((v = node_attr(table, "cellpadding"))) {
            char t[32];
            snprintf(t, sizeof(t), "%dpx", atoi(v));
            add_hint(sp, P_PADDING, arena_strdup(a, t));
        }
        if ((v = node_attr(table, "border")) && atoi(v) > 0) add_hint(sp, P_BORDER, "1px inset gray");
    }
    if (n->tag == T_HR && (v = node_attr(n, "color"))) { add_hint(sp, P_BORDER_COLOR, v); add_hint(sp, P_BACKGROUND_COLOR, v); }
}

/* --- The cascade ------------------------------------------------------------------------ */
typedef struct {
    const Rule *rule;
    int spec;
    int pe;                         /* 0 the element itself, 1 its ::before, 2 its ::after */
} Match;

static int match_cmp(const void *a, const void *b) {
    const Match *x = a, *y = b;
    if (x->rule->origin != y->rule->origin) return x->rule->origin - y->rule->origin;
    if (x->spec != y->spec) return x->spec - y->spec;
    return x->rule->order - y->rule->order;
}

#define BLOOM_BITS 4096
typedef struct {
    RuleIndex *ix;
    Arena *arena;
    unsigned short bloom[BLOOM_BITS];   /* how many ancestors have each hash */
    LenCtx base;
    Match *matches;
    int match_cap;
    Style root_parent;
    int count;
    int scripting;                  /* scripts run: <noscript> is not shown */
    int has_pe;                     /* the last gather found ::before / ::after rules */
    Document *d;
} Cascade;

static void gather(Cascade *cs, const Node *n, IndexEntry *list, int *nm) {
    for (IndexEntry *e = list; e; e = e->next) {
        const Selector *s = &e->rule->sels[e->sel];
        int no = 0;
        for (int k = 0; k < s->nanc; k++) if (!cs->bloom[s->anc[k] & (BLOOM_BITS - 1)]) { no = 1; break; }
        if (no) continue;
        if (!match_from(n, s, s->n - 1)) continue;
        /* the same rule matched twice (two selectors): keep the higher specificity */
        int dup = -1;
        for (int i = 0; i < *nm; i++) if (cs->matches[i].rule == e->rule && cs->matches[i].pe == s->pseudo_el) { dup = i; break; }
        if (dup >= 0) { if (s->spec > cs->matches[dup].spec) cs->matches[dup].spec = s->spec; continue; }
        if (*nm == cs->match_cap) {
            int cap = cs->match_cap ? cs->match_cap * 2 : 128;
            Match *m = realloc(cs->matches, sizeof(Match) * cap);
            if (!m) return;
            cs->matches = m;
            cs->match_cap = cap;
        }
        cs->matches[(*nm)++] = (Match){e->rule, s->spec, s->pseudo_el};
        if (s->pseudo_el) cs->has_pe = 1;
    }
}

/* the matched rules' declarations in cascade order (and style="" when given) into sp */
static void cascade_into(Cascade *cs, Spec *sp, const Match *m, int nm, Node *n, Node *table, const char *inline_style,
                         int hints) {
    /* custom properties first (they are used by var() in the others) */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nm; i++) {
            const Rule *r = m[i].rule;
            for (int k = 0; k < r->ndecls; k++) {
                const Decl *d = &r->decls[k];
                if (d->prop >= 0 || d->important != pass) continue;
                CssVar *v = arena_alloc(cs->arena, sizeof(CssVar));
                v->name = d->name;
                v->value = d->value;
                v->next = sp->vars;
                sp->vars = v;
            }
        }
    }
    Decl *idecls = 0;
    int nid = 0;
    if (inline_style && inline_style[0]) {
        parse_decls(cs->arena, inline_style, inline_style + strlen(inline_style), &idecls, &nid);
        for (int k = 0; k < nid; k++) {
            if (idecls[k].prop >= 0) continue;
            CssVar *v = arena_alloc(cs->arena, sizeof(CssVar));
            v->name = idecls[k].name;
            v->value = idecls[k].value;
            v->next = sp->vars;
            sp->vars = v;
        }
    }
    /* browser rules, then HTML attributes, then the page's rules, then style="" */
    int i = 0;
    for (; i < nm && m[i].rule->origin == 0; i++)
        for (int k = 0; k < m[i].rule->ndecls; k++)
            if (!m[i].rule->decls[k].important) apply_decl(sp, &m[i].rule->decls[k]);
    if (hints) presentational_hints(n, sp, table);
    for (; i < nm; i++)
        for (int k = 0; k < m[i].rule->ndecls; k++)
            if (!m[i].rule->decls[k].important) apply_decl(sp, &m[i].rule->decls[k]);
    for (int k = 0; k < nid; k++) if (!idecls[k].important) apply_decl(sp, &idecls[k]);
    for (i = 0; i < nm; i++)
        for (int k = 0; k < m[i].rule->ndecls; k++)
            if (m[i].rule->decls[k].important) apply_decl(sp, &m[i].rule->decls[k]);
    for (int k = 0; k < nid; k++) if (idecls[k].important) apply_decl(sp, &idecls[k]);
}

/* the text of "content:" for ::before / ::after; -1 = no box (none, normal) */
static int pseudo_content(const Node *n, const char *v, char *out, int max) {
    while (isspace((unsigned char)*v)) v++;
    if (!*v || str_ieq(v, "none") || str_ieq(v, "normal")) return -1;
    int len = 0;
    const char *p = v;
#define PUT(ch) do { if (len < max - 1) out[len++] = (char)(ch); } while (0)
    while (*p) {
        if (*p == '"' || *p == '\'') {
            char q = *p++;
            while (*p && *p != q) {
                const unsigned char *u = (const unsigned char *)p;
                if (*p == '\\') {
                    p++;
                    unsigned cp = 0;
                    if (isxdigit((unsigned char)*p)) {
                        for (int k = 0; k < 6 && isxdigit((unsigned char)*p); k++, p++)
                            cp = cp * 16 + (unsigned)(isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10));
                        if (*p == ' ') p++;
                    } else if (*p == '\n') { p++; continue; }
                    else if (*p) cp = (unsigned char)*p++;
                    else break;
                    /* icon fonts put their pictures in the private use area: we cannot draw those, so leave them out */
                    if (!cp || (cp >= 0xE000 && cp <= 0xF8FF) || cp >= 0xF0000) continue;
                    char t[8];
                    int k = c_utf8_encode(t, (int)cp);
                    for (int z = 0; z < k; z++) PUT(t[z]);
                } else if (u[0] == 0xEE || (u[0] == 0xEF && u[1] < 0xA4)) {          /* private use, written as is */
                    for (int z = 0; z < 3 && *p; z++) p++;
                } else if ((u[0] == 0xF3 && u[1] >= 0xB0) || u[0] == 0xF4) {
                    for (int z = 0; z < 4 && *p; z++) p++;
                } else PUT(*p++);
            }
            if (*p == q) p++;
        } else if (!strncasecmp(p, "attr(", 5)) {
            p += 5;
            char name[64];
            int k = 0;
            while (*p && *p != ')' && k < 63) { if (!isspace((unsigned char)*p)) name[k++] = (char)tolower((unsigned char)*p); p++; }
            name[k] = 0;
            if (*p == ')') p++;
            const char *a = node_attr(n, name);
            for (; a && *a; a++) PUT(*a);
        } else if (!strncasecmp(p, "open-quote", 10)) { p += 10; PUT(0xE2); PUT(0x80); PUT(0x9C); }
        else if (!strncasecmp(p, "close-quote", 11)) { p += 11; PUT(0xE2); PUT(0x80); PUT(0x9D); }
        else if (*p == '/') break;                                  /* "content: x / alt text" */
        else if (isalpha((unsigned char)*p) || *p == '-') {         /* counter(), url(), no-open-quote ...: nothing */
            while (*p && (isalnum((unsigned char)*p) || *p == '-' || *p == '_')) p++;
            if (*p == '(') { int d = 0; while (*p) { if (*p == '(') d++; if (*p == ')' && --d == 0) { p++; break; } p++; } }
        } else p++;
    }
#undef PUT
    out[len] = 0;
    return len;
}

static int pseudo_allowed(const Node *n) {
    switch (n->tag) {
    case T_IMG: case T_INPUT: case T_BR: case T_SELECT: case T_TEXTAREA: case T_IFRAME: case T_VIDEO: case T_AUDIO:
    case T_CANVAS: case T_SVG: case T_OBJECT: case T_EMBED: case T_OPTION: case T_OPTGROUP: case T_SCRIPT: case T_STYLE:
    case T_HEAD: case T_TEMPLATE: case T_META: case T_LINK: case T_TITLE: case T_BASE: case T_WBR: case T_SOURCE:
    case T_TRACK: case T_AREA: case T_PARAM: case T_MATH: case T_HTML: case T_NOSCRIPT:
        return 0;
    }
    return n->style && n->style->display != D_NONE;
}

/* a ::before (which 1) or ::after (2) box for n from the rules m that matched it (not linked in yet) */
static Node *make_pseudo(Cascade *cs, Node *n, const Match *m, int nm, int which) {
    Spec sp;
    memset(&sp, 0, sizeof(sp));
    sp.arena = cs->arena;
    sp.vars = n->style->vars;
    cascade_into(cs, &sp, m, nm, n, 0, 0, 0);
    if (!sp.val[P_CONTENT]) return 0;
    char text[512];
    int len = pseudo_content(n, sp.val[P_CONTENT], text, sizeof(text));
    if (len < 0) return 0;
    /* in the style arena: it goes away with the styles (made again at every restyle) */
    Node *pn = arena_alloc(cs->arena, sizeof(Node));
    memset(pn, 0, sizeof(*pn));
    pn->type = N_ELEMENT;
    pn->flags = NF_PSEUDO;
    pn->tag = T_SPAN;
    pn->name = arena_strdup(cs->arena, which == 1 ? "::before" : "::after");
    pn->parent = n;
    pn->min_w = pn->max_w = -1;
    Style *s = arena_alloc(cs->arena, sizeof(Style));
    compute_style(pn, &sp, n->style, s, &cs->base);
    if (s->display == D_NONE) return 0;
    pn->style = s;
    if (len > 0) {
        Node *t = arena_alloc(cs->arena, sizeof(Node));
        memset(t, 0, sizeof(*t));
        t->type = N_TEXT;
        t->flags = NF_PSEUDO;
        t->text = arena_strndup(cs->arena, text, len);
        t->text_len = len;
        t->parent = pn;
        t->min_w = t->max_w = -1;
        t->style = s;
        pn->first = pn->last = t;
    }
    return pn;
}

static void style_element(Cascade *cs, Node *n, const Style *parent, Node *table, Node **before, Node **after) {
    int nm = 0;
    IndexEntry **slot;
    cs->has_pe = 0;
    const char *id = node_attr(n, "id");
    if (id && (slot = index_slot(cs->ix, 'i', id, 0))) gather(cs, n, *slot, &nm);
    const char *cls = node_attr(n, "class");
    if (cls) {
        const char *p = cls;
        char one[128];
        while (*p) {
            while (*p && isspace((unsigned char)*p)) p++;
            const char *s = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            if (p > s && p - s < 128) {
                memcpy(one, s, p - s);
                one[p - s] = 0;
                if ((slot = index_slot(cs->ix, 'c', one, 0))) gather(cs, n, *slot, &nm);
            }
        }
    }
    if ((slot = index_slot(cs->ix, 't', n->name, 0))) gather(cs, n, *slot, &nm);
    gather(cs, n, cs->ix->universal, &nm);
    if (nm > 1) qsort(cs->matches, nm, sizeof(Match), match_cmp);

    /* rules for ::before / ::after go aside (in cascade order) */
    Match pe[2][32];
    int npe[2] = {0, 0};
    if (cs->has_pe) {
        int k = 0;
        for (int i = 0; i < nm; i++) {
            int w = cs->matches[i].pe;
            if (!w) cs->matches[k++] = cs->matches[i];
            else if (npe[w - 1] < 32) pe[w - 1][npe[w - 1]++] = cs->matches[i];
        }
        nm = k;
    }

    Spec sp;
    memset(&sp, 0, sizeof(sp));
    sp.arena = cs->arena;
    sp.vars = parent->vars;
    cascade_into(cs, &sp, cs->matches, nm, n, table, node_attr(n, "style"), 1);

    Style *s = arena_alloc(cs->arena, sizeof(Style));
    compute_style(n, &sp, parent, s, &cs->base);
    if (n->tag == T_NOSCRIPT && cs->scripting) s->display = D_NONE;
    n->style = s;
    cs->count++;
    *before = *after = 0;
    if ((npe[0] || npe[1]) && pseudo_allowed(n)) {
        if (npe[0]) *before = make_pseudo(cs, n, pe[0], npe[0], 1);
        if (npe[1]) *after = make_pseudo(cs, n, pe[1], npe[1], 2);
    }
}

/* take out the ::before / ::after boxes of the last restyle (their memory goes with the old styles) */
static void strip_pseudo(Node *n) {
    for (Node *c = n->first, *next; c; c = next) {
        next = c->next;
        if (c->flags & NF_PSEUDO) {
            if (c->prev) c->prev->next = c->next; else n->first = c->next;
            if (c->next) c->next->prev = c->prev; else n->last = c->prev;
            continue;
        }
        if (c->first) strip_pseudo(c);
    }
}

static void bloom_node(Cascade *cs, Node *n, int add) {
    unsigned hs[66];
    int k = 0;
    const char *id = node_attr(n, "id");
    if (id) hs[k++] = hash_str(id, strlen(id)) * 3 + 1;
    node_classes(n);
    for (int i = 0; i < n->ncls && k < 65; i++) hs[k++] = n->cls_hash[i] * 3 + 2;
    hs[k++] = hash_str(n->name, strlen(n->name)) * 3;
    for (int i = 0; i < k; i++) cs->bloom[hs[i] & (BLOOM_BITS - 1)] += add ? 1 : (unsigned short)-1;
}

static void style_tree(Cascade *cs, Node *n, const Style *parent, Node *table) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type != N_ELEMENT) { c->style = (Style *)parent; continue; }
        Node *pb, *pa;
        style_element(cs, c, parent, table, &pb, &pa);
        if (c->tag == T_SVG || c->tag == T_HEAD || c->tag == T_SCRIPT || c->tag == T_STYLE || c->tag == T_TEMPLATE) {
            /* not shown: their insides need no styles */
            for (Node *k = c->first; k; k = k->next) k->style = c->style;
            if (c->tag != T_SVG) continue;
            continue;
        }
        bloom_node(cs, c, 1);
        style_tree(cs, c, c->style, c->tag == T_TABLE ? c : table);
        bloom_node(cs, c, 0);
        /* the ::before / ::after boxes go in only now (the children's selectors must not see them) */
        if (pb) { pb->next = c->first; if (c->first) c->first->prev = pb; else c->last = pb; c->first = pb; }
        if (pa) { pa->prev = c->last; if (c->last) c->last->next = pa; else c->first = pa; c->last = pa; }
    }
}

const char *ua_stylesheet =
    "html,address,blockquote,body,center,dialog,div,figure,figcaption,footer,form,header,hr,legend,listing,"
    "main,p,plaintext,pre,search,xmp,article,aside,h1,h2,h3,h4,h5,h6,hgroup,nav,section,dir,dd,dl,dt,menu,ol,ul,"
    "fieldset,details,summary,optgroup,noscript{display:block}"
    "head,link,meta,script,style,title,base,template,datalist,param,noembed,noframes,area,map,rp,source,track,"
    "iframe,audio,object,embed,dialog:not([open]),input[type=hidden],option{display:none}"
    "[hidden]{display:none}"
    "html{color:#000;font-family:sans-serif;font-size:16px}"
    "body{margin:8px}"
    "li{display:list-item}"
    "table{display:table;border-spacing:2px;box-sizing:border-box}"
    "caption{display:table-caption;text-align:center}"
    "colgroup,col{display:table-column}"
    "thead,tbody,tfoot{display:table-row-group;vertical-align:middle}"
    "tr{display:table-row}"
    "td,th{display:table-cell;padding:1px}"
    "th{font-weight:bold;text-align:center}"
    "p,dl{margin:1em 0}"
    "blockquote,figure{margin:1em 40px}"
    "dd{margin-left:40px}"
    "h1{font-size:2em;margin:.67em 0;font-weight:bold}"
    "h2{font-size:1.5em;margin:.83em 0;font-weight:bold}"
    "h3{font-size:1.17em;margin:1em 0;font-weight:bold}"
    "h4{margin:1.33em 0;font-weight:bold}"
    "h5{font-size:.83em;margin:1.67em 0;font-weight:bold}"
    "h6{font-size:.67em;margin:2.33em 0;font-weight:bold}"
    "ul,ol,menu,dir{margin:1em 0;padding-left:40px}"
    "ul,menu{list-style-type:disc}ol{list-style-type:decimal}"
    "ul ul,ol ul,menu ul{list-style-type:circle}"
    "ul ul ul,ol ul ul,ul ol ul,ol ol ul{list-style-type:square}"
    "ul ul,ul ol,ol ul,ol ol{margin-top:0;margin-bottom:0}"
    "pre,code,kbd,samp,tt,xmp,listing,plaintext{font-family:monospace}"
    "pre,xmp,listing,plaintext{white-space:pre;margin:1em 0}"
    "b,strong{font-weight:bold}"
    "i,em,cite,var,dfn,address{font-style:italic}"
    "u,ins{text-decoration:underline}"
    "s,strike,del{text-decoration:line-through}"
    "small{font-size:smaller}big{font-size:larger}"
    "sub{vertical-align:sub;font-size:smaller}sup{vertical-align:super;font-size:smaller}"
    "center{text-align:center}"
    "a:link{color:#0000ee;text-decoration:underline}"
    "mark{background-color:yellow;color:black}"
    "hr{border-width:1px;border-style:inset;border-color:#bbb;margin:.5em 0;color:gray}"
    "fieldset{margin:0 2px;padding:.35em .75em .625em;border:2px groove #ccc}"
    "legend{padding:0 2px}"
    "input,select,button,textarea{display:inline-block;font-size:13.333px;font-family:sans-serif}"
    /* form controls look like Chrome's when the page does not style them; the page's own CSS wins as usual */
    "button,input[type=submit],input[type=button],input[type=reset]{padding:1px 6px;border:1px solid #767676;border-radius:3px;"
    "background-color:#efefef;color:black;box-sizing:border-box;text-align:center}"
    "input:not([type=submit]):not([type=button]):not([type=reset]):not([type=checkbox]):not([type=radio]):not([type=image])"
    ":not([type=hidden]):not([type=file]):not([type=range]):not([type=color]),select,textarea"
    "{border:1px solid #767676;border-radius:2px;background-color:white;color:black;padding:1px 2px}"
    "select{border-radius:3px;padding:1px 4px}"
    "textarea{padding:2px}"
    "textarea{font-family:monospace;white-space:pre-wrap}"
    "img,svg,canvas,video{display:inline-block}"
    "details:not([open])>:not(summary){display:none}"
    "summary{display:block}"
    "q:before,q:after{}";

static RuleIndex *the_index;
static Sheet *ua_sheet;
static Arena ua_arena;

/* the parsed sheets go (the document closes, or they must be parsed again) */
void css_free_sheets(Document *d) {
    for (int i = 0; i < d->ncss; i++) {
        Sheet *sh = d->css[i].sheet;
        if (sh) free(sh->rules);
        d->css[i].sheet = 0;
    }
    arena_free(&d->sheet_arena);
    d->sheets_w = -1;
    d->sheets_n = 0;
}

void css_compute(Document *d, int view_w) {
    init_initial();
    media_width = view_w;
    if (!ua_sheet) {
        rule_counter = 0;
        ua_sheet = css_parse_sheet(&ua_arena, ua_stylesheet, 0, 0);
    }
    if (!the_index) the_index = malloc(sizeof(RuleIndex));
    if (!the_index) return;
    /* everything from the last time goes: sheets, styles, ::before / ::after boxes (pages that scripts change restyle often) */
    strip_pseudo(d->root);
    arena_free(&d->style_arena);
    memset(the_index, 0, sizeof(RuleIndex));
    Arena ix_arena = {0};
    rule_counter = 100000;
    for (int r = 0; r < ua_sheet->n; r++)
        for (int s = 0; s < ua_sheet->rules[r].nsels; s++) index_add(the_index, &ix_arena, &ua_sheet->rules[r], s);
    /* the page's sheets: parsed again only when the width (@media) or the sheets changed;
       scripts that change the page restyle often, and parsing is most of the time */
    int same = d->sheets_w == view_w && d->sheets_n == d->ncss;
    for (int i = 0; same && i < d->ncss; i++)
        if (d->sheets_text[i] != d->css[i].text || (d->css[i].text && !d->css[i].sheet)) same = 0;
    if (!same) {
        css_free_sheets(d);
        for (int i = 0; i < d->ncss; i++) {
            d->sheets_text[i] = d->css[i].text;
            if (!d->css[i].text) continue;
            d->css[i].sheet = css_parse_sheet(&d->sheet_arena, d->css[i].text, 1, d->css[i].url ? d->css[i].url : d->base_url);
        }
        d->sheets_w = view_w;
        d->sheets_n = d->ncss;
    }
    for (int i = 0; i < d->ncss; i++) {
        Sheet *sh = d->css[i].sheet;
        if (!sh) continue;
        for (int r = 0; r < sh->n; r++)
            for (int s = 0; s < sh->rules[r].nsels; s++) index_add(the_index, &ix_arena, &sh->rules[r], s);
    }
    static Cascade cs;
    memset(&cs, 0, sizeof(cs));
    cs.ix = the_index;
    cs.arena = &d->style_arena;
    cs.base.font_size = 16;
    cs.base.root_size = d->root_font > 0 ? d->root_font : 16;    /* last time's: usually right, saves a second pass */
    cs.base.view_w = view_w;
    cs.base.view_h = 700;
    cs.scripting = d->scripting;
    cs.d = d;
    Style *root = arena_alloc(&d->style_arena, sizeof(Style));
    *root = initial_style;
    root->display = D_BLOCK;
    d->root->style = root;
    style_tree(&cs, d->root, root, 0);
    /* rem: if <html>'s font size is not the one we guessed, compute once more with it */
    if (d->html && d->html->style && d->html->style->font_size != cs.base.root_size) {
        cs.base.root_size = d->html->style->font_size;
        d->root_font = cs.base.root_size;
        strip_pseudo(d->root);
        style_tree(&cs, d->root, root, 0);
    }
    free(cs.matches);
    arena_free(&ix_arena);
}

/* --- Selectors for JavaScript: querySelector(All), matches, closest ------------------------- */
typedef struct { Selector sel[16]; int n; Arena arena; } SelList;

static int sel_list_parse(SelList *l, const char *s) {
    memset(l, 0, sizeof(*l));
    const char *p = s;
    while (*p) {
        const char *e = p;
        int depth = 0;
        char q = 0;
        while (*e) {
            if (q) { if (*e == q) q = 0; }
            else if (*e == '"' || *e == '\'') q = *e;
            else if (*e == '(' || *e == '[') depth++;
            else if (*e == ')' || *e == ']') depth--;
            else if (*e == ',' && depth == 0) break;
            e++;
        }
        const char *a = p, *b = e;
        while (a < b && isspace((unsigned char)*a)) a++;
        while (b > a && isspace((unsigned char)b[-1])) b--;
        if (a == b || l->n >= 16 || !parse_selector(&l->arena, a, b, &l->sel[l->n])) { arena_free(&l->arena); return -1; }
        l->n++;
        p = *e ? e + 1 : e;
    }
    if (!l->n) { arena_free(&l->arena); return -1; }
    return 0;
}

static int sel_list_match(const SelList *l, const Node *n) {
    for (int i = 0; i < l->n; i++) if (!l->sel[i].pseudo_el && match_from(n, &l->sel[i], l->sel[i].n - 1)) return 1;
    return 0;
}

/* 1 / 0, -1 = the selector is not understood */
int css_matches(const Node *n, const char *selector) {
    SelList l;
    if (sel_list_parse(&l, selector)) return -1;
    int r = n->type == N_ELEMENT && sel_list_match(&l, n);
    arena_free(&l.arena);
    return r;
}

static int query_rec(const Node *root, const SelList *l, Node **out, int max, int n) {
    for (Node *c = root->first; c && n < max; c = c->next) {
        if (c->type != N_ELEMENT || (c->flags & NF_PSEUDO)) continue;
        if (sel_list_match(l, c)) out[n++] = c;
        if (c->first) n = query_rec(c, l, out, max, n);
    }
    return n;
}

/* the elements below root that match, in document order; -1 = not understood */
int css_query(const Node *root, const char *selector, Node **out, int max) {
    SelList l;
    if (sel_list_parse(&l, selector)) return -1;
    int n = query_rec(root, &l, out, max, 0);
    arena_free(&l.arena);
    return n;
}
