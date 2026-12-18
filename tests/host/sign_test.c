/* Signed packages (sdk/lib/sign.c, tools/pkgsign.c): a signed package passes, one byte changed anywhere
   fails, no signature is "not signed", and a signature made with another key is no good. The packages the
   build made are checked too, when they are there.
   clang -I tests/host -I crypto tests/host/sign_test.c crypto/monocypher.c crypto/monocypher-ed25519.c && /tmp/sign */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "colibri.h"
#include "check.h"
#include "../../sdk/lib/sign.c"            /* (also its own check_with, to try other keys) */

static void sign_with(const unsigned char seed[32], unsigned char *d, size_t n, unsigned char pub[32]) {
    unsigned char sk[64], s[32];
    memcpy(s, seed, 32);
    crypto_ed25519_key_pair(sk, pub, s);
    crypto_ed25519_sign(d + n, sk, d, n);
    memcpy(d + n + 64, "COLIBSIG", 8);
}

int main(void) {
    unsigned char seed[32], other[32], pub[32], pub2[32], *d;
    size_t n = 5000, content;
    int bad = 0;
    CHECKS_START();
    for (int i = 0; i < 32; i++) { seed[i] = (unsigned char)(i * 7 + 1); other[i] = (unsigned char)(i * 13 + 5); }
    d = malloc(n + TRAILER);
    for (size_t i = 0; i < n; i++) d[i] = (unsigned char)(i * 31 + 7);
    memcpy(d, "COLIBPKG", 8);
    must_int("no signature: not signed", check_with(d, n, &content, seed), C_SIGNED_NONE);
    must_int("... and all of it is the package", (long long)content, (long long)n);
    sign_with(seed, d, n, pub);
    must_int("signed: it passes", check_with(d, n + TRAILER, &content, pub), C_SIGNED_COLIBRI);
    must_int("... the package without its signature", (long long)content, (long long)n);
    for (size_t at = 0; at < n + 64; at += 97) {               /* one bit changed anywhere: refused */
        d[at] ^= 0x10;
        if (check_with(d, n + TRAILER, &content, pub) != C_SIGNED_CHANGED) bad++;
        d[at] ^= 0x10;
    }
    must_int("one bit changed anywhere (package or signature): refused", bad, 0);
    sign_with(other, d, n, pub2);
    must_int("signed with another key: refused", check_with(d, n + TRAILER, &content, pub), C_SIGNED_CHANGED);
    must_int("signed, then cut short: refused", check_with(d, n + TRAILER - 1, &content, pub), C_SIGNED_NONE);
    must_int("only the mark, no room for a signature", check_with((const unsigned char *)"COLIBSIG", 8, &content, pub), C_SIGNED_NONE);
    must_int("a made-up package is not signed by Colibri", c_package_signed(d, n, &content), C_SIGNED_NONE);
    must_int("signed by someone else is never Colibri's", c_package_signed(d, n + TRAILER, &content), C_SIGNED_CHANGED);
    {   /* what the build made (with Colibri's key on this Mac) */
        static const char *const made[] = {"output/USB-Stick/COLIBRI/DESKTOP/POWERBIRD.COLIBRI", "output/Runtimes/LINUX.COLIBRI"};
        for (int i = 0; i < 2; i++) {
            FILE *f = fopen(made[i], "rb");
            unsigned char *p;
            long len;
            char what[200];
            if (!f) continue;
            fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
            p = malloc((size_t)len);
            if (fread(p, 1, (size_t)len, f) == (size_t)len) {
                int got = c_package_signed(p, (size_t)len, &content);
                snprintf(what, sizeof(what), "%s: signed by Colibri, or not signed when built without the key", made[i]);
                must(what, got == C_SIGNED_COLIBRI || got == C_SIGNED_NONE);
                if (got == C_SIGNED_COLIBRI) {
                    p[len / 2] ^= 1;
                    snprintf(what, sizeof(what), "%s with one bit changed: refused", made[i]);
                    must_int(what, c_package_signed(p, (size_t)len, &content), C_SIGNED_CHANGED);
                }
            }
            free(p);
            fclose(f);
        }
    }
    free(d);
    return checks_done();
}
