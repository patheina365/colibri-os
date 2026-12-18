/* Colibri SDK -- is a package signed by Colibri? Packages (.colibri) end with an Ed25519 signature of all
   before it and "COLIBSIG" (tools/pkgsign.c makes it, with a secret key that is only on the maker's Mac).
   This is the public key that belongs to it: every Colibri checks with it (crypto/monocypher). */
#include <string.h>
#include "colibri.h"
#include "../../crypto/monocypher-ed25519.h"

static const char PACKAGE_KEY[] = "c234a0f3165dc61233e272efe2b38032c6a6ec0d5b46bdc576edaddc0ffba2ed";
#define TRAILER (64 + 8)

static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c - 'a' + 10; }

const char *c_package_key(void) { return PACKAGE_KEY; }

static int check_with(const unsigned char *d, size_t n, size_t *content, const unsigned char key[32]) {
    *content = n;
    if (n < TRAILER || memcmp(d + n - 8, "COLIBSIG", 8)) return C_SIGNED_NONE;
    *content = n - TRAILER;
    return crypto_ed25519_check(d + n - TRAILER, key, d, n - TRAILER) ? C_SIGNED_CHANGED : C_SIGNED_COLIBRI;
}

int c_package_signed(const void *data, size_t n, size_t *content) {
    unsigned char key[32];
    for (int i = 0; i < 32; i++) key[i] = (unsigned char)(hex(PACKAGE_KEY[2 * i]) << 4 | hex(PACKAGE_KEY[2 * i + 1]));
    return check_with(data, n, content, key);
}
