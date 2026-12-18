#!/usr/bin/env python3
"""Python for Colibri: makes the folder the runtime "python" is packed from (runtimes/python/runtime.json).
From the official build of python-build-standalone (CPython for Linux with musl, Colibri's Linux layer runs
it), downloaded once by hand with its checksum (see runtimes/python/README.md) into
extern.nosync/linux-dl/python/. This takes out what Colibri has no use for and makes the programs small:
    python3 tools/prepare_python.py         -> extern.nosync/linux-dl/python/colibri
Left out: debug information, Tk/Tcl and IDLE (no X11 on Colibri), the C headers and the test suite. pip stays:
"python3 -m pip install --user NAME" puts packages into /documents/.local (the network: kernel/sock.c)."""
import glob, os, shutil, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DL = os.path.join(HERE, "extern.nosync", "linux-dl", "python")
STRIP = "/opt/homebrew/opt/llvm/bin/llvm-strip"
OUT_OF_LIB = ["idlelib", "tkinter", "turtledemo", "turtle.py", "test", "ensurepip", "lib2to3", "pydoc_data"]


def main():
    tars = sorted(glob.glob(os.path.join(DL, "cpython-*-x86_64-unknown-linux-musl-install_only.tar.gz")))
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
                 "bin/pip", "bin/pip3", "bin/pip3.13", "bin/python3-config", f"bin/{ver}-config", f"bin/{ver}"]:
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
    for p in glob.glob(os.path.join(out, "lib", "libpython*")) + glob.glob(os.path.join(out, "lib", "thread*")):
        shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)      # (the program has Python inside; these are for embedding it)
    for p in glob.glob(os.path.join(out, "lib", ver, "lib-dynload", "_tkinter*")):
        os.remove(p)
    for p in glob.glob(os.path.join(out, "lib", ver, "config-*")):
        shutil.rmtree(p)
    for p in glob.glob(os.path.join(out, "**", "__pycache__"), recursive=True):    # (Python makes them again where it may write)
        shutil.rmtree(p, ignore_errors=True)
    for base, dirs, names in os.walk(out):                          # the programs without their debug information
        for n in names:
            f = os.path.join(base, n)
            if open(f, "rb").read(4) == b"\x7fELF":
                subprocess.run([STRIP, "--strip-unneeded", f], check=True)
    size = sum(os.path.getsize(os.path.join(b, n)) for b, d, ns in os.walk(out) for n in ns)
    print("Python for Colibri: %s (%d MB, %s)" % (out, size >> 20, os.path.basename(tars[-1])))


main()
