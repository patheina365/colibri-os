#!/usr/bin/env python3
"""Damaged files for the SDK's readers (pictures, text, PDF, 3D models ...), checked on the Mac
with the compiler's memory checker (address + undefined behaviour):

    python3 tests/host/fuzz.py <reader> <rounds per file> <files ...>

The damaged file that made it fail is kept in build.nosync/fuzz/<reader>.last"""
import os, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(HERE, "tests", "host"))
from sources import build
OUT = os.path.join(HERE, "build.nosync", "fuzz")

reader, rounds, files = sys.argv[1], sys.argv[2], sys.argv[3:]
exe = build("fuzz")
env = dict(os.environ, FONTS=os.path.join(HERE, "system", "fonts"), FUZZ_LAST=os.path.join(OUT, reader + ".last"), ASAN_OPTIONS="allocator_may_return_null=1:detect_leaks=0")
for f in files:
    for seed in range(1, 1 + int(os.environ.get("SEEDS", "1"))):
        r = subprocess.run([exe, reader, rounds, str(seed), f], env=env, capture_output=True, text=True)
        if r.returncode:
            print("FAILED (%s, seed %d)" % (f, seed))
            print("\n".join((r.stderr or "ended by signal %d" % -r.returncode).splitlines()[:25]))
            sys.exit(1)
print("%s: %d files, %s rounds each: fine" % (reader, len(files), rounds))
