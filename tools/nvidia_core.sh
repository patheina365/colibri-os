#!/bin/sh
# Builds Nvidia's open driver core (nv-kernel.o) and display part (nv-modeset-kernel.o) for Colibri, once.
#
#   sh tools/nvidia_core.sh
#
# Source: https://github.com/NVIDIA/open-gpu-kernel-modules (MIT licence),
# version 620.85.02, in extern.nosync/ (142 MB, not in git).
# The firmware for the card's control processor (stage 2) comes from
# Nvidia's driver package NVIDIA-Linux-x86_64-620.85.02.run (unpacked by
# hand, never run): extern.nosync/nvidia-run/x/firmware/.
#
# Two changes to Nvidia's Makefile, so Colibri can load the core anywhere
# in memory: -mcmodel=small instead of -mcmodel=kernel, -fpie instead of -fno-pic.
set -e
# Nvidia writes who built it, and on which computer, into the driver: not our name
export NV_BUILD_USER=colibri NV_BUILD_HOST=build
cd "$(dirname "$0")/../extern.nosync"
[ -d open-gpu-kernel-modules ] || git clone --depth 1 --branch 620.85.02 https://github.com/NVIDIA/open-gpu-kernel-modules.git
cd open-gpu-kernel-modules/src/nvidia
sed -i '' 's/^  CFLAGS += -mcmodel=kernel$/  CFLAGS += -mcmodel=small  # Colibri: was -mcmodel=kernel/' Makefile
sed -i '' 's/^CFLAGS += -fno-pic$/CFLAGS += -fpie -fvisibility=hidden  # Colibri: was -fno-pic (loaded anywhere)/' Makefile
L=/opt/homebrew/opt/llvm/bin
nice -n 15 make -j6 TARGET_ARCH=x86_64 \
    CC="$L/clang -target x86_64-unknown-linux-gnu" CXX="$L/clang++ -target x86_64-unknown-linux-gnu" \
    LD=/opt/homebrew/bin/ld.lld OBJCOPY=$L/llvm-objcopy AR=$L/llvm-ar
ls -la _out/Darwin_x86_64/nv-kernel.o

# Nvidia's display part (nvidia-modeset, "NVKMS", stage 3): the same two changes.
# Plus one by hand, because the path has spaces: in ../../utils.mk,
# READ_ONLY_OBJECT_FROM_FILE_RULE, put the ld output path (-o ...) in double quotes.
cd ../nvidia-modeset
grep -q -- '-o "' ../../utils.mk || { echo "utils.mk: quote the -o path first (see above)"; exit 1; }
sed -i '' 's/^  CFLAGS += -mcmodel=kernel$/  CFLAGS += -mcmodel=small  # Colibri: was -mcmodel=kernel/' Makefile
sed -i '' 's/^CFLAGS += -fno-pic$/CFLAGS += -fpie -fvisibility=hidden  # Colibri: was -fno-pic (loaded anywhere)/' Makefile
nice -n 15 make -j6 TARGET_ARCH=x86_64 LD_TARGET_EMULATION_FLAG="-m elf_x86_64" \
    CC="$L/clang -target x86_64-unknown-linux-gnu" CXX="$L/clang++ -target x86_64-unknown-linux-gnu" \
    LD=/opt/homebrew/bin/ld.lld OBJCOPY=$L/llvm-objcopy AR=$L/llvm-ar
ls -la _out/Darwin_x86_64/nv-modeset-kernel.o
