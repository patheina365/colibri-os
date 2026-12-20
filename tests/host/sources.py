"""Builds a test program for the Mac out of tests/host/<name>.c, the parts of the SDK that only compute and the file
reader (reader/): it answers the questions right in the test program (read_here), as /system/bin/open would."""
import os, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIB = os.path.join(HERE, "sdk", "lib")
READER = os.path.join(HERE, "reader")
PARTS = ["picture.c", "pack.c", "filetype.c", "code.c", "textview.c", "textedit.c", "file.c", "utf8.c", "paint.c", "raster.c", "ttf.c", "outline.c", "glyphs.c",
         "model.c", "base64.c", "table.c", "markdown.c", "read.c", "unpack.c", "symbols.c", "journey.c"]


def build(name, sanitize=True):
    out = os.path.join(HERE, "build.nosync", "fuzz")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, name + ("-san" if sanitize else ""))
    flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-fno-sanitize=alignment", "-O1"] if sanitize else ["-O2"]
    cc = ["clang", "-std=gnu17", "-g", "-w"] + flags + ["-DWITH_PDF", "-I" + os.path.join(HERE, "tests", "host"), "-I" + LIB, "-I" + READER]
    parts = [os.path.join(LIB, f) for f in PARTS if os.path.exists(os.path.join(LIB, f))]
    parts += [os.path.join(READER, f) for f in sorted(os.listdir(READER)) if f.endswith(".c") and f != "open.c"]
    reader_main = os.path.join(out, "open" + ("-san" if sanitize else "") + ".o")      # the reader's own main is not the test's
    if subprocess.run(cc + ["-Dmain=open_main", "-c", "-o", reader_main, os.path.join(READER, "open.c")]).returncode:
        sys.exit("does not build")
    r = subprocess.run(cc + ["-Wl,-undefined,dynamic_lookup", "-o", exe, os.path.join(HERE, "tests", "host", name + ".c"), reader_main] + parts)
    if r.returncode:
        sys.exit("does not build")
    return exe
