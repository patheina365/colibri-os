/* BearSSL (MIT licence, see bearssl/LICENSE.txt), part 3 of 14.
   build.py only compiles .c files at the top of the app folder, and some BearSSL
   files share private names, so they are spread over a few such files. */
#include "bearssl/hash/sha2small.c"
#include "bearssl/rsa/rsa_i31_priv.c"
#include "bearssl/ec/ec_c25519_i15.c"
#include "bearssl/ec/ecdsa_i15_vrfy_raw.c"
#include "bearssl/ec/ecdsa_i31_sign_asn1.c"
#include "bearssl/x509/skey_decoder.c"
#include "bearssl/symcipher/aes_ct64.c"
#include "bearssl/symcipher/aes_ct64_ctr.c"
#include "bearssl/symcipher/aes_ct_dec.c"
#include "bearssl/symcipher/aes_pwr8_cbcdec.c"
#include "bearssl/symcipher/aes_x86ni_cbcdec.c"
#include "bearssl/symcipher/poly1305_ctmulq.c"
