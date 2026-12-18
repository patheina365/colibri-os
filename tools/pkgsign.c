/* Signing Colibri packages (.colibri) on the Mac, with Ed25519 (crypto/monocypher, the same code that checks
   them in Colibri: sdk/lib/sign.c). tools/signing.py builds and uses it:
     pkgsign public KEYFILE              the public key of a secret key (32 random bytes), as hex
     pkgsign sign KEYFILE PACKAGE        sign it: 64 bytes of signature and "COLIBSIG" at its end (an old
                                         signature is taken off first)
     pkgsign check PUBLICHEX PACKAGE     0 = signed with that key, 1 = not signed, 2 = signed, but changed since */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "monocypher.h"
#include "monocypher-ed25519.h"

#define MARK "COLIBSIG"
#define TRAILER (64 + 8)

static unsigned char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    unsigned char *d;
    long len;
    if (!f) { perror(path); exit(3); }
    fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    d = malloc((size_t)len + TRAILER);
    if (!d || fread(d, 1, (size_t)len, f) != (size_t)len) { fprintf(stderr, "%s: cannot read\n", path); exit(3); }
    fclose(f);
    *n = (size_t)len;
    return d;
}
static int signed_(const unsigned char *d, size_t n) { return n >= TRAILER && !memcmp(d + n - 8, MARK, 8); }
static void secret(const char *keyfile, unsigned char sk[64], unsigned char pk[32]) {
    size_t n;
    unsigned char *seed = slurp(keyfile, &n);
    if (n != 32) { fprintf(stderr, "%s: a key is 32 bytes\n", keyfile); exit(3); }
    crypto_ed25519_key_pair(sk, pk, seed);                  /* (wipes the seed in memory) */
    free(seed);
}

int main(int argc, char **argv) {
    unsigned char sk[64], pk[32];
    if (argc == 3 && !strcmp(argv[1], "public")) {
        secret(argv[2], sk, pk);
        for (int i = 0; i < 32; i++) printf("%02x", pk[i]);
        printf("\n");
        crypto_wipe(sk, sizeof(sk));
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "sign")) {
        size_t n;
        unsigned char *d = slurp(argv[3], &n);
        FILE *f;
        if (signed_(d, n)) n -= TRAILER;
        secret(argv[2], sk, pk);
        crypto_ed25519_sign(d + n, sk, d, n);
        memcpy(d + n + 64, MARK, 8);
        crypto_wipe(sk, sizeof(sk));
        if (!(f = fopen(argv[3], "wb")) || fwrite(d, 1, n + TRAILER, f) != n + TRAILER || fclose(f)) { perror(argv[3]); return 3; }
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "check")) {
        size_t n;
        unsigned char *d = slurp(argv[3], &n);
        for (int i = 0; i < 32; i++) if (sscanf(argv[2] + 2 * i, "%2hhx", &pk[i]) != 1) return 3;
        if (!signed_(d, n)) return 1;
        return crypto_ed25519_check(d + n - TRAILER, pk, d, n - TRAILER) ? 2 : 0;
    }
    fprintf(stderr, "pkgsign public KEY | sign KEY PACKAGE | check PUBLICHEX PACKAGE\n");
    return 3;
}
