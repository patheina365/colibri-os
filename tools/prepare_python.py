#!/usr/bin/env python3
"""Python for Colibri: makes the folder the runtime "python" is packed from (runtimes/python/runtime.json).
From the official build of python-build-standalone (CPython for Linux with glibc, the kind PyPI's ready-made
packages are built for: pygame, numpy ...), downloaded once by hand with its checksum (see
runtimes/python/README.md) into extern.nosync/linux-dl/python/. Its own python3 sits at fixed low addresses, where
Colibri's kernel lives; so python3 here is a small program of ours that can be placed anywhere and hands over to
Python's library (runtimes/python/launcher.c, linked against Linux Base's glibc). This also takes out what Colibri
has no use for and makes the programs small:
    python3 tools/prepare_python.py         -> extern.nosync/linux-dl/python/colibri
Left out: debug information, Tk/Tcl and IDLE (no X11 on Colibri), the C headers and the test suite. pip stays:
"python3 -m pip install --user NAME" puts packages into /documents/.local (the network: kernel/sock.c)."""
import glob, os, shutil, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DL = os.path.join(HERE, "extern.nosync", "linux-dl", "python")
GLIBC = os.path.join(HERE, "extern.nosync", "linux-dl", "glibc", "root", "usr", "lib", "x86_64-linux-gnu")   # (Linux Base's)
LLVM = "/opt/homebrew/opt/llvm/bin/"
STRIP = LLVM + "llvm-strip"
LLD = "/opt/homebrew/bin/ld.lld"


def build_launcher(out, ver):
    """bin/python3: runtimes/python/launcher.c, placed anywhere (PIE), finds lib/ next to bin/ ($ORIGIN/../lib)"""
    lib = os.path.join(out, "lib", "lib%s.so.1.0" % ver)
    obj = os.path.join(DL, "launcher.o")
    subprocess.run([LLVM + "clang", "--target=x86_64-linux-gnu", "-O2", "-fPIE", "-ffreestanding", "-fno-stack-protector",
                    "-c", os.path.join(HERE, "runtimes", "python", "launcher.c"), "-o", obj], check=True)
    subprocess.run([LLD, "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2", "-rpath", "$ORIGIN/../lib", "--as-needed",
                    "-e", "_start", "-o", os.path.join(out, "bin", "python3"), obj, lib, os.path.join(GLIBC, "libc.so.6")], check=True)
    os.remove(obj)
OUT_OF_LIB = ["idlelib", "tkinter", "turtledemo", "turtle.py", "test", "ensurepip", "lib2to3", "pydoc_data"]


def main():
    tars = sorted(glob.glob(os.path.join(DL, "cpython-*-x86_64-unknown-linux-gnu-install_only.tar.gz")))
    if not tars:
        sys.exit("no download in " + DL + " (see runtimes/python/README.md)")
    raw, out = os.path.join(DL, "root"), os.path.join(DL, "colibri")
    shutil.rmtree(raw, ignore_errors=True)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(raw)
    subprocess.run(["tar", "-xzf", tars[-1], "-C", raw], check=True)
    src = os.path.join(raw, "python")
    ver = os.path.basename(glob.glob(os.path.join(src, "lib", "python3.*"))[0])     # "python3.13"
    shutil.copytree(src, out, symlinks=False)                       # (FAT has no links: real copies)
    for gone in ["include", "share", "lib/pkgconfig", "bin/idle3", "bin/idle3.13", "bin/pydoc3", "bin/pydoc3.13",
                 "bin/pip", "bin/pip3", "bin/pip3.13", "bin/python3-config", f"bin/{ver}-config", f"bin/{ver}", "bin/python",
                 "bin/python3", "lib/libpython3.so", f"lib/lib{ver}.so"]:     # (python3: ours instead, below)
        # (python: a second name for python3 instead, runtime.json "aliases"; FAT has no links)
        p = os.path.join(out, gone)
        if os.path.isdir(p): shutil.rmtree(p)
        elif os.path.exists(p): os.remove(p)
    for p in glob.glob(os.path.join(out, "lib", "libtcl*")) + glob.glob(os.path.join(out, "lib", "libtk*")) + glob.glob(os.path.join(out, "lib", "itcl*")) \
             + glob.glob(os.path.join(out, "lib", "tcl*")) + glob.glob(os.path.join(out, "lib", "tk*")):
        shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
    for gone in OUT_OF_LIB:
        p = os.path.join(out, "lib", ver, gone)
        if os.path.isdir(p): shutil.rmtree(p)
        elif os.path.exists(p): os.remove(p)
    for p in glob.glob(os.path.join(out, "lib", "thread*")):
        shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
    for p in glob.glob(os.path.join(out, "lib", ver, "lib-dynload", "_tkinter*")):
        os.remove(p)
    for p in glob.glob(os.path.join(out, "lib", ver, "config-*")):
        shutil.rmtree(p)
    for p in glob.glob(os.path.join(out, "**", "__pycache__"), recursive=True):    # (Python makes them again where it may write)
        shutil.rmtree(p, ignore_errors=True)
    build_launcher(out, ver)
    for base, dirs, names in os.walk(out):                          # the programs without their debug information
        for n in names:
            f = os.path.join(base, n)
            if open(f, "rb").read(4) == b"\x7fELF":
                subprocess.run([STRIP, "--strip-unneeded", f], check=True)
    size = sum(os.path.getsize(os.path.join(b, n)) for b, d, ns in os.walk(out) for n in ns)
    print("Python for Colibri: %s (%d MB, %s)" % (out, size >> 20, os.path.basename(tars[-1])))


main()
