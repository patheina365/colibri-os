/* Colibri's file reader -- reading XML piece by piece (3MF models, SVG pictures, Word and Excel files inside).
   No tree, no checking of the whole: tags, their attributes and the text between them, one after
   the other. What is broken ends the reading, never more. Comments, <? ?> and <!DOCTYPE ...> are skipped. */
#include <stdio.h>
#include <string.h>
#include "colibri.h"
#include "reader.h"

void c_xml_start(CXml *x, const char *data, size_t n) {
    memset(x, 0, sizeof(*x));
    x->d = data;
    x->n = n;
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static const char *find(const char *s, const char *e, const char *what) {
    size_t l = strlen(what);
    for (; s + l <= e; s++) if (!memcmp(s, what, l)) return s;
    return 0;
}

int c_xml_next(CXml *x) {
    const char *s = x->d + x->at, *e = x->d + x->n, *t;
    x->name[0] = 0;
    x->local = x->name;
    x->closing = x->empty = 0;
    x->attrs = x->text = 0;
    x->attrs_n = x->text_n = 0;
    if (s >= e) return C_XML_END;
    if (*s != '<') {                                        /* text up to the next tag */
        t = memchr(s, '<', (size_t)(e - s));
        if (!t) t = e;
        x->text = s;
        x->text_n = (size_t)(t - s);
        x->at = (size_t)(t - x->d);
        return C_XML_TEXT;
    }
    if (e - s >= 4 && !memcmp(s, "<!--", 4)) {
        t = find(s + 4, e, "-->");
        x->at = t ? (size_t)(t + 3 - x->d) : x->n;
        return c_xml_next(x);
    }
    if (e - s >= 9 && !memcmp(s, "<![CDATA[", 9)) {         /* text as it is */
        t = find(s + 9, e, "]]>");
        x->text = s + 9;
        x->text_n = (size_t)((t ? t : e) - x->text);
        x->at = t ? (size_t)(t + 3 - x->d) : x->n;
        x->raw = 1;
        return C_XML_TEXT;
    }
    x->raw = 0;
    if (e - s >= 2 && (s[1] == '?' || s[1] == '!')) {       /* <?xml ...?>, <!DOCTYPE ...> */
        int deep = 0;
        for (t = s + 1; t < e; t++) { if (*t == '[') deep++; else if (*t == ']') deep--; else if (*t == '>' && deep <= 0) break; }
        x->at = t < e ? (size_t)(t + 1 - x->d) : x->n;
        return c_xml_next(x);
    }
    s++;
    if (s < e && *s == '/') { x->closing = 1; s++; }
    {
        size_t k = 0;
        while (s < e && !is_space(*s) && *s != '>' && *s != '/') { if (k < sizeof(x->name) - 1) x->name[k++] = *s; s++; }
        x->name[k] = 0;
        t = strchr(x->name, ':');
        x->local = t ? (char *)t + 1 : x->name;
    }
    x->attrs = s;
    {
        char q = 0;
        for (; s < e; s++) {                                /* to the end of the tag; > inside "..." does not count */
            if (q) { if (*s == q) q = 0; }
            else if (*s == '"' || *s == '\'') q = *s;
            else if (*s == '>') break;
        }
    }
    if (s >= e) { x->at = x->n; return C_XML_END; }         /* cut off inside a tag */
    x->attrs_n = (size_t)(s - x->attrs);
    if (x->attrs_n && s[-1] == '/') { x->empty = 1; x->attrs_n--; }
    x->at = (size_t)(s + 1 - x->d);
    return C_XML_TAG;
}

/* &amp; &lt; &#233; ... in a piece of text -> out (UTF-8) */
int c_xml_decode(const char *s, size_t n, char *out, int max) {
    static const struct { const char *name; char c; } named[] = {{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
    int k = 0;
    const char *e = s + n;
    if (max <= 0) return 0;
    while (s < e && k < max - 4) {
        if (*s == '&') {
            const char *semi = memchr(s, ';', (size_t)(e - s) < 12 ? (size_t)(e - s) : 12);
            if (semi) {
                int c = -1;
                if (s[1] == '#') {
                    const char *p = s + 2;
                    int hex = p < semi && (*p == 'x' || *p == 'X');
                    c = 0;
                    for (p += hex; p < semi && c < 0x110000; p++) {
                        int d = *p >= '0' && *p <= '9' ? *p - '0' : hex && (*p | 32) >= 'a' && (*p | 32) <= 'f' ? (*p | 32) - 'a' + 10 : -1;
                        if (d < 0) { c = -1; break; }
                        c = c * (hex ? 16 : 10) + d;
                    }
                    if (c == 0 || c >= 0x110000 || (c >= 0xD800 && c < 0xE000)) c = c < 0 ? -1 : 0xFFFD;
                } else
                    for (unsigned i = 0; i < sizeof(named) / sizeof(named[0]); i++)
                        if ((size_t)(semi - s - 1) == strlen(named[i].name) && !memcmp(s + 1, named[i].name, (size_t)(semi - s - 1))) c = named[i].c;
                if (c >= 0) { k += c_utf8_encode(out + k, c); s = semi + 1; continue; }
            }
        }
        out[k++] = *s++;
    }
    out[k] = 0;
    return k;
}

/* "x" finds x and m:x; "m:x" only m:x. 1 = there (its value in out, entities decoded) */
int c_xml_attr(const CXml *x, const char *name, char *out, int max) {
    const char *s = x->attrs, *e = x->attrs + x->attrs_n;
    size_t l = strlen(name);
    int whole = strchr(name, ':') != 0;
    if (max > 0) out[0] = 0;
    while (s && s < e) {
        const char *a, *an, *local, *v, *ve;
        char q;
        while (s < e && is_space(*s)) s++;
        a = s;
        while (s < e && *s != '=' && !is_space(*s)) s++;
        an = s;
        local = a;
        for (const char *c = a; c < an; c++) if (*c == ':') local = c + 1;
        while (s < e && is_space(*s)) s++;
        if (s >= e || *s != '=') { if (s < e && s == an) s++; continue; }
        s++;
        while (s < e && is_space(*s)) s++;
        if (s >= e || (*s != '"' && *s != '\'')) return 0;
        q = *s++;
        v = s;
        ve = memchr(v, q, (size_t)(e - v));
        if (!ve) return 0;
        s = ve + 1;
        if (whole ? (size_t)(an - a) == l && !memcmp(a, name, l) : (size_t)(an - local) == l && !memcmp(local, name, l)) {
            if (max > 0) c_xml_decode(v, (size_t)(ve - v), out, max);
            return 1;
        }
    }
    return 0;
}
