#!/bin/sh
# compile one OpenBSD file against the compat layer, show the first errors
cd "$(dirname "$0")/../.."
O=extern.nosync/openbsd/src/sys
/opt/homebrew/opt/llvm/bin/clang -target x86_64-unknown-linux-gnu -ffreestanding -fno-builtin -nostdinc \
  -isystem /opt/homebrew/opt/llvm/lib/clang/*/include \
  -fpie -fvisibility=hidden -mno-red-zone -mno-sse -mno-mmx -msoft-float -O2 -std=gnu11 \
  -Wno-unused-function -Wno-pointer-sign -Wno-sign-compare -Wno-unused-variable -Wno-unused-but-set-variable \
  -Wno-missing-field-initializers -Wno-gnu-variable-sized-type-not-at-end \
  -include drivers/wifi/compat/bsd.h -I drivers/wifi/compat -I $O -c -o /private/tmp/claude-501/s/431190219259/scratchpad/wifi_$(basename $1 .c).o $O/$1 2>&1
