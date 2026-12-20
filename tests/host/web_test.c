/* The SDK's web parts that only compute, on the Mac: the growing buffer and web addresses (url.c),
   JSON (json.c, numbers by paint.c) and checksums (hash.c on BearSSL).
   clang -I tests/host tests/host/web_test.c sdk/lib/url.c sdk/lib/json.c sdk/lib/hash.c sdk/lib/utf8.c sdk/lib/paint.c sdk/lib/raster.c crypto/bearssl-part1.c crypto/bearssl-part2.c crypto/bearssl-part3.c crypto/bearssl-part4.c crypto/bearssl-part5.c crypto/bearssl-part6.c crypto/bearssl-part7.c crypto/bearssl-part8.c crypto/bearssl-part9.c crypto/bearssl-part10.c crypto/bearssl-part11.c crypto/bearssl-part12.c crypto/bearssl-part13.c crypto/bearssl-part14.c -lm && /tmp/web */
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

static void json(void) {
    static const char doc[] =
        "{ \"latest\": {\"release\": \"1.21.4\"},\n"
        "  \"versions\": [ {\"id\": \"1.21.4\", \"type\": \"release\", \"java\": 21},\n"
        "                {\"id\": \"24w14a\", \"type\": \"snapshot\", \"ok\": true, \"gone\": null} ],\n"
        "  \"text\": \"a\\\"b\\\\c\\n\\u00e9\\ud83d\\ude00\", \"num\": -1.5e2 }";
    char why[120];
    CJson *root = c_json_parse(doc, strlen(doc), why, sizeof(why));
    must("a JSON document is read", root != 0);
    must_str("a path through objects", c_json_text(c_json_path(root, "latest.release")), "1.21.4");
    must_str("a path into a list", c_json_text(c_json_path(root, "versions.1.id")), "24w14a");
    must_int("a number", (long long)c_json_num(c_json_path(root, "versions.0.java"), 0), 21);
    must_int("an exponent", (long long)c_json_num(c_json_get(root, "num"), 0), -150);
    must_int("true reads as 1", (long long)c_json_num(c_json_path(root, "versions.1.ok"), 0), 1);
    must_int("null is a value", c_json_path(root, "versions.1.gone")->type, C_JSON_NULL);
    must_str("escapes undone, \\u as UTF-8, a pair as one character", c_json_text(c_json_get(root, "text")),
             "a\"b\\c\n\xc3\xa9\xf0\x9f\x98\x80");
    must_int("a list counts its items", c_json_count(c_json_get(root, "versions")), 2);
    must_str("a member's name", c_json_key(root, 1), "versions");
    must_int("what is not there: an empty node", c_json_path(root, "versions.7.id")->type, C_JSON_NONE);
    must_str("... and \"\" as text", c_json_text(c_json_path(root, "a.b.c")), "");
    must_int("... and the fallback number", (long long)c_json_num(c_json_get(root, "nope"), 7), 7);
    c_json_free(root);
    must("a broken document is refused", !c_json_parse("{\"a\": [1, 2,}", 13, why, sizeof(why)));
    must("... and says why", why[0] != 0);
    must("text after the end is refused", !c_json_parse("1 2", 3, why, sizeof(why)));
    must("a text without its end is refused", !c_json_parse("\"abc", 4, why, sizeof(why)));
    {
        char deep[2000];
        memset(deep, '[', 1000); memset(deep + 1000, ']', 1000);
        must("1000 levels deep is refused (no crash)", !c_json_parse(deep, 2000, why, sizeof(why)));
    }
    {
        CBuf b = {0};
        c_json_add_text(&b, "say \"hi\"\n\x01");
        must_str("a text written for JSON", b.data, "\"say \\\"hi\\\"\\n\\u0001\"");
        root = c_json_parse(b.data, b.len, why, sizeof(why));
        must_str("... and read back", c_json_text(root), "say \"hi\"\n\x01");
        c_json_free(root);
        c_buf_free(&b);
    }
}

static void hashes(void) {
    unsigned char h[64];
    char hex[129];
    c_md5("abc", 3, h); c_hex(h, 16, hex);
    must_str("MD5 of abc", hex, "900150983cd24fb0d6963f7d28e17f72");
    c_sha1("abc", 3, h); c_hex(h, 20, hex);
    must_str("SHA-1 of abc", hex, "a9993e364706816aba3e25717850c26c9cd0d89d");
    c_sha256("abc", 3, h); c_hex(h, 32, hex);
    must_str("SHA-256 of abc", hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    c_sha512("abc", 3, h); c_hex(h, 64, hex);
    must_str("SHA-512 of abc", hex, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
                                    "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    must("a checksum matches (capitals do not matter)", c_hash_matches("abc", 3, "A9993E364706816ABA3E25717850C26C9CD0D89D"));
    must("... and not for other bytes", !c_hash_matches("abd", 3, "a9993e364706816aba3e25717850c26c9cd0d89d"));
    must("... and not for a broken checksum", !c_hash_matches("abc", 3, "a9993e"));
}

int main(void) {
    CHECKS_START();
    buffer();
    urls();
    json();
    hashes();
    return checks_done();
}
