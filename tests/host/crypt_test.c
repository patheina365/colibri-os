/* The ciphers of protected PDF files (sdk/lib/crypt.c) against known answers, on the Mac:
     clang -o /tmp/t tests/host/crypt_test.c sdk/lib/crypt.c && /tmp/t        "0 failed"
   The tables in crypt.c are worked out when first used: a slip there would spoil every protected PDF */
#include <stdio.h>
#include <string.h>
#include "../../sdk/lib/crypt.h"

static int bad;
static void hex(const char *h, unsigned char *out) { for (size_t i = 0; h[2 * i]; i++) sscanf(h + 2 * i, "%2hhx", &out[i]); }
static void must(const char *what, const unsigned char *got, const char *want) {
    unsigned char w[64];
    size_t n = strlen(want) / 2;
    hex(want, w);
    printf("%s  %s\n", memcmp(got, w, n) ? "FAILED" : "ok    ", what);
    bad += memcmp(got, w, n) != 0;
}

int main(void) {
    static const char *const long_text = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    unsigned char out[64], key[32], block[32], zero[16] = {0};
    crypt_md5("", 0, out); must("MD5 of nothing", out, "d41d8cd98f00b204e9800998ecf8427e");
    crypt_md5("abc", 3, out); must("MD5 abc", out, "900150983cd24fb0d6963f7d28e17f72");
    crypt_md5("12345678901234567890123456789012345678901234567890123456789012345678901234567890", 80, out);
    must("MD5 of 80 digits", out, "57edf4a22be3c955ac49da2e2107b67a");
    crypt_sha2(256, "abc", 3, out); must("SHA-256 abc", out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    crypt_sha2(256, long_text, strlen(long_text), out); must("SHA-256 two blocks", out, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    crypt_sha2(384, "abc", 3, out);
    must("SHA-384 abc", out, "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");
    crypt_sha2(512, "abc", 3, out);
    must("SHA-512 abc", out, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    memcpy(block, "Plaintext", 9); crypt_rc4((const unsigned char *)"Key", 3, block, 9); must("RC4", block, "bbf316e8d940af0ad3");
    for (int i = 0; i < 32; i++) key[i] = (unsigned char)i;
    hex("00112233445566778899aabbccddeeff", block);
    crypt_aes_encrypt(key, 128, zero, block, 16); must("AES-128 (FIPS-197 C.1)", block, "69c4e0d86a7b0430d8cdb78070b4c55a");
    crypt_aes_decrypt(key, 128, zero, block, 16, 0); must("AES-128 back", block, "00112233445566778899aabbccddeeff");
    crypt_aes_encrypt(key, 256, zero, block, 16); must("AES-256 (FIPS-197 C.3)", block, "8ea2b7ca516745bfeafc49904b496089");
    crypt_aes_decrypt(key, 256, zero, block, 16, 0); must("AES-256 back", block, "00112233445566778899aabbccddeeff");
    printf("%d failed\n", bad);
    return bad != 0;
}
