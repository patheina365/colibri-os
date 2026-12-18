#!/usr/bin/env python3
"""Builds Colibri's own C library (sdk/lib/libc.c, stdio.c, math.c, decimal.c) for the Mac's x86 mode (Rosetta), with
every name it defines renamed to cl_<name> so that it lives next to the Mac's own library in one test:
    python3 tests/host/colibri_libc.py OUT.o           (tests/host/libc_test.c uses it)"""
import os, re, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FILES = ["libc.c", "stdio.c", "math.c", "decimal.c"]
CC = ["clang", "-target", "x86_64-apple-macos11", "-std=gnu17", "-ffreestanding", "-fno-builtin", "-nostdlibinc", "-O1", "-w", "-fno-stack-protector",
      "-I" + os.path.join(HERE, "sdk", "include")]


def main():
    out = sys.argv[1]
    tmp = tempfile.mkdtemp()
    names = set()
    for f in FILES:                         # first: what names do they define?
        o = os.path.join(tmp, f + ".o")
        subprocess.run(CC + ["-c", os.path.join(HERE, "sdk", "lib", f), "-o", o], check=True)
        for line in subprocess.run(["nm", o], capture_output=True, text=True, check=True).stdout.splitlines():
            m = re.match(r"\S*\s+[TDBSC]\s+_(\w+)$", line)
            if m and not m.group(1).startswith("cl_"):
                names.add(m.group(1))
    rename = os.path.join(tmp, "rename.h")
    with open(rename, "w") as h:
        for n in sorted(names):
            h.write("#define %s cl_%s\n" % (n, n))
    objs = []
    for f in FILES:                         # then again, renamed
        o = os.path.join(tmp, f + ".renamed.o")
        subprocess.run(CC + ["-include", rename, "-c", os.path.join(HERE, "sdk", "lib", f), "-o", o], check=True)
        objs.append(o)
    subprocess.run(["ld", "-r", "-arch", "x86_64", "-o", out] + objs, check=True)


main()
