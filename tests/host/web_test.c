/* The SDK's web parts that only compute, on the Mac: the growing buffer and web addresses (url.c).
   clang -I tests/host tests/host/web_test.c sdk/lib/url.c && /tmp/web */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"
#include "check.h"

static void buffer(void) {
    CBuf b = {0};
    c_buf_adds(&b, "Hello");
    c_buf_addc(&b, ' ');
    c_buf_add(&b, "World!!", 5);
    must_str("a buffer grows and stays a string", b.data, "Hello World");
    must_int("... its length", (long long)b.len, 11);
    for (int i = 0; i < 1000; i++) c_buf_adds(&b, "0123456789");
    must_int("... 10 000 more bytes", (long long)b.len, 10011);
    must("... still ends with a NUL", b.data[b.len] == 0);
    c_buf_free(&b);
    must("... free: empty again", !b.data && !b.len && !b.cap);
}

static void urls(void) {
    CUrl u;
    char out[2048];
    CBuf e = {0};
    must_int("parse https", c_url_parse("HTTPS://Api.Modrinth.com/v2/search?query=sodium#top", &u), 0);
    must_str("... scheme in small letters", u.scheme, "https");
    must_str("... host in small letters", u.host, "api.modrinth.com");
    must_int("... port 443 by default", u.port, 443);
    must_str("... path with the query", u.path, "/v2/search?query=sodium");
    must_str("... fragment", u.fragment, "top");
    must_int("a port of its own", (c_url_parse("http://localhost:8080", &u), u.port), 8080);
    must_str("... no path: /", u.path, "/");
    must("no scheme: not an address", c_url_parse("example.com/x", &u) != 0);
    c_url_parse("https://example.com:443/a/b", &u);
    c_url_format(&u, out, sizeof(out));
    must_str("write it back (default port left out)", out, "https://example.com/a/b");
    c_url_resolve("https://example.com/a/b/c.html", "../d.png", out, sizeof(out));
    must_str("a relative link", out, "https://example.com/a/d.png");
    c_url_resolve("https://example.com/a/b/c.html", "/x?y=1", out, sizeof(out));
    must_str("a link from the root", out, "https://example.com/x?y=1");
    c_url_resolve("https://example.com/a/", "//cdn.example.org/f.js", out, sizeof(out));
    must_str("a link without scheme", out, "https://cdn.example.org/f.js");
    c_url_resolve("https://example.com/a", "https://other.org/z", out, sizeof(out));
    must_str("a full link stays", out, "https://other.org/z");
    c_url_encode_component("fabric api & co/1.0", &e);
    must_str("escape a value for ?a=...", e.data, "fabric+api+%26+co%2F1.0");
    c_buf_free(&e);
}

int main(void) {
    CHECKS_START();
    buffer();
    urls();
    return checks_done();
}
