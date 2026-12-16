/* Colibri SDK: minimal <inttypes.h>.
   The C99 integer types come from <stdint.h>; here we add the printf/scanf
   format macros that some code (e.g. QuickJS) needs. On this LP64 target a
   64-bit value is a long, so the 64-bit macros use the "l" length. */
#ifndef _COLIBRI_INTTYPES_H
#define _COLIBRI_INTTYPES_H
#include <stdint.h>

#define PRId8   "d"
#define PRIi8   "i"
#define PRIu8   "u"
#define PRIx8   "x"
#define PRId16  "d"
#define PRIi16  "i"
#define PRIu16  "u"
#define PRIx16  "x"
#define PRId32  "d"
#define PRIi32  "i"
#define PRIu32  "u"
#define PRIx32  "x"
#define PRIX32  "X"
#define PRIo32  "o"
#define PRId64  "ld"
#define PRIi64  "li"
#define PRIu64  "lu"
#define PRIx64  "lx"
#define PRIX64  "lX"
#define PRIo64  "lo"
#define PRIdPTR "ld"
#define PRIiPTR "li"
#define PRIuPTR "lu"
#define PRIxPTR "lx"

#endif
