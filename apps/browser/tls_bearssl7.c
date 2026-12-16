/* BearSSL (MIT licence, see bearssl/LICENSE.txt), part 7 of 14.
   build.py only compiles .c files at the top of the app folder, and some BearSSL
   files share private names, so they are spread over a few such files. */
#include "bearssl/ec/ec_c25519_m62.c"
#include "bearssl/symcipher/aes_small_ctr.c"
#include "bearssl/symcipher/chacha20_sse2.c"
