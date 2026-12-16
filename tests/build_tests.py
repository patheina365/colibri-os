#!/usr/bin/env python3
"""Build the test programs in tests/ (not part of the system) into
build.nosync/tests/<name>. Run python3 build.py first (it builds the SDK)."""
import glob, os, sys
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, HERE)
import build

out = os.path.join(build.BUILD, "tests")
os.makedirs(out, exist_ok=True)
sdk = sorted(glob.glob(os.path.join(build.BUILD, "sdk", "*.o")))
for src in sorted(glob.glob(os.path.join(HERE, "tests", "*.c"))):
    name = os.path.basename(src)[:-2]
    o = os.path.join(out, name + ".o")
    build.run(build.APP_FLAGS + ["-c", "-o", o, src])
    build.run([build.LLD, "-static", "-pie", "--no-dynamic-linker", "-z", "norelro", "-z", "noexecstack",
               "--gc-sections", "-e", "_start", "-o", os.path.join(out, name), o] + sdk)
    print("  Test       " + name)
