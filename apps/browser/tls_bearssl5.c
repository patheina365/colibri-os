/* BearSSL (MIT licence, see bearssl/LICENSE.txt), part 5 of 14.
   build.py only compiles .c files at the top of the app folder, and some BearSSL
   files share private names, so they are spread over a few such files. */
#include "bearssl/rsa/rsa_i62_priv.c"
#include "bearssl/ec/ec_c25519_m15.c"
#include "bearssl/ec/ecdsa_i31_vrfy_raw.c"
#include "bearssl/x509/x509_minimal.c"
#include "bearssl/symcipher/aes_ct_ctr.c"
#include "bearssl/symcipher/aes_pwr8_ctr.c"
#include "bearssl/symcipher/aes_small_dec.c"
#include "bearssl/symcipher/aes_x86ni_ctr.c"
#include "bearssl/symcipher/poly1305_i15.c"
