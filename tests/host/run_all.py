#!/usr/bin/env python3
"""Builds and starts every test in tests/host/*_test.c on the Mac and says whether all is green:
    python3 tests/host/run_all.py            all of them
    python3 tests/host/run_all.py region     only those whose name has "region" in it
How to build a test is written at its top, in its comment: the line "clang ... && /tmp/x" (the files it
needs). It is built with checks for memory slips (address and undefined-behaviour sanitizers).
A test that needs more steps says so in a line "run_all: <shell command>", where {exe} is the program to
make and {dir} a folder for what it needs on the way (built as it says, without the sanitizers)."""
import os, re, shlex, subprocess, sys, time
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(HERE, "build.nosync", "hosttests")
SAN = ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-fno-sanitize=alignment", "-g", "-O1", "-w", "-std=gnu17"]


def how(path):
    head = open(path).read(3000)
    m = re.search(r"(clang [^\n]*?)\s*&&", head)
    if not m:
        sys.exit("%s: no line \"clang ... && ...\" at its top that says how to build it" % path)
    words = shlex.split(m.group(1))
    if "-o" in words:
        i = words.index("-o")
        del words[i:i + 2]
    return words


def main():
    os.makedirs(OUT, exist_ok=True)
    tests = sorted(f for f in os.listdir(os.path.join(HERE, "tests", "host")) if f.endswith("_test.c"))
    if len(sys.argv) > 1:
        tests = [t for t in tests if any(a in t for a in sys.argv[1:])]
    bad = []
    for t in tests:
        name = t[:-2]
        exe = os.path.join(OUT, name)
        start = time.time()
        own = re.search(r"run_all:\s*(.+)", open(os.path.join(HERE, "tests", "host", t)).read(3000))
        if own:
            d = os.path.join(OUT, name + ".parts")
            os.makedirs(d, exist_ok=True)
            cmd = re.sub(r"\s*\*/\s*$", "", own.group(1).strip())          # (the comment's end is not part of it)
            b = subprocess.run(cmd.replace("{exe}", shlex.quote(exe)).replace("{dir}", shlex.quote(d)),
                               shell=True, cwd=HERE, capture_output=True, text=True)
        else:
            b = subprocess.run(how(os.path.join(HERE, "tests", "host", t)) + SAN + ["-o", exe], cwd=HERE, capture_output=True, text=True)
        if b.returncode:
            print("  %-22s DOES NOT BUILD\n%s" % (name, b.stderr[-3000:]))
            bad.append(name)
            continue
        r = subprocess.run([exe], cwd=HERE, capture_output=True, text=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
        last = (r.stdout.strip().splitlines() or ["(nothing)"])[-1]
        ok = r.returncode == 0
        print("  %-22s %s  %s  (%.1f s)" % (name, "green" if ok else "RED  ", last, time.time() - start))
        if not ok:
            print("\n".join("      " + l for l in (r.stdout + r.stderr).splitlines() if "FAILED" in l or "ERROR" in l or "runtime error" in l)[:4000])
            bad.append(name)
    print("all %d green" % len(tests) if not bad else "%d of %d red: %s" % (len(bad), len(tests), " ".join(bad)))
    return 1 if bad else 0


sys.exit(main())
