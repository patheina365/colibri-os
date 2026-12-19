/* BearSSL (MIT licence, see crypto/bearssl/LICENSE.txt), part 8 of 14.
   build.py (build_sdk) compiles these into the SDK; some BearSSL
   files share private names, so they are spread over a few files. */
#include "bearssl/ec/ec_c25519_m64.c"
#include "bearssl/symcipher/aes_small_ctrcbc.c"
#include "bearssl/rand/sysrng.c"
