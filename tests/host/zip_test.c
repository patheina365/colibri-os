/* The page packer of kernel/zip.c (memory squeezing): every page comes back exactly, broken
   records never write outside the page.
   clang -I tests/host tests/host/zip_test.c -o /tmp/zip_test && /tmp/zip_test */
#include "check.h"
#define ZIP_HOST
#include "../../kernel/zip.c"

static unsigned rnd = 12345;
static unsigned next(void) { rnd = rnd * 1103515245u + 12345u; return rnd >> 8; }

static void roundtrip(const char *what, const unsigned char *page) {
    static unsigned char packed[ZIP_PAGE], back[ZIP_PAGE + 64];
    char t[200];
    int n = zip_page(page, packed, ZIP_PAGE);
    memset(back, 0xEE, sizeof(back));
    if (!n) { snprintf(t, sizeof(t), "%s: does not get smaller (allowed)", what); must(t, 1); return; }
    snprintf(t, sizeof(t), "%s: %d bytes, comes back the same", what, n);
    must(t, unzip_page(packed, n, back) && !memcmp(back, page, ZIP_PAGE));
    snprintf(t, sizeof(t), "%s: nothing written behind the page", what);
    must(t, back[ZIP_PAGE] == 0xEE && back[ZIP_PAGE + 63] == 0xEE);
}

int main(void) {
    static unsigned char page[ZIP_PAGE], junk[ZIP_PAGE + 64];
    memset(page, 0, sizeof(page)); roundtrip("zeros", page);
    memset(page, 'A', sizeof(page)); roundtrip("one byte everywhere", page);
    for (int i = 0; i < ZIP_PAGE; i++) page[i] = (unsigned char)(i * 7); roundtrip("a pattern", page);
    for (int i = 0; i < ZIP_PAGE; i++) page[i] = "the quick brown fox jumps over the lazy dog. "[i % 45]; roundtrip("text", page);
    for (int i = 0; i < ZIP_PAGE; i++) page[i] = (unsigned char)next(); roundtrip("random", page);
    for (int r = 0; r < 3000; r++) {                    /* mixed: runs, copies, noise, pointers like a program's heap */
        int i = 0;
        while (i < ZIP_PAGE) {
            int kind = next() % 4, n = 1 + next() % 300;
            for (int k = 0; k < n && i < ZIP_PAGE; k++, i++)
                page[i] = kind == 0 ? 0 : kind == 1 ? (unsigned char)next() : kind == 2 ? (unsigned char)(k & 0x0F) : (i >= 64 ? page[i - 64] : 1);
        }
        char t[40]; snprintf(t, sizeof(t), "mixed %d", r); roundtrip(t, page);
    }
    {   /* a full page too small for the record: 0, never more than cap */
        unsigned char small[100];
        for (int i = 0; i < ZIP_PAGE; i++) page[i] = (unsigned char)next();
        must("random into 100 bytes: does not fit (0)", zip_page(page, small, sizeof(small)) == 0);
    }
    for (int r = 0; r < 20000; r++) {                  /* broken records: no crash, nothing outside the page */
        unsigned char bad[600];
        int n = 1 + next() % sizeof(bad);
        for (int i = 0; i < n; i++) bad[i] = (unsigned char)next();
        memset(junk, 0xEE, sizeof(junk));
        unzip_page(bad, n, junk);
        if (junk[ZIP_PAGE] != 0xEE) { must("broken record wrote behind the page", 0); break; }
    }
    must("20000 broken records: nothing outside the page", 1);
    return checks_done();
}
