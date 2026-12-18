"""Builds a test program for the Mac out of tests/host/<name>.c and the parts of the SDK that only compute."""
import os, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIB = os.path.join(HERE, "sdk", "lib")
PARTS = ["image.c", "pack.c", "filetype.c", "code.c", "textview.c", "textedit.c", "file.c", "utf8.c", "paint.c", "raster.c", "ttf.c", "outline.c", "glyphs.c",
         "pdf.c", "pdffont.c", "pdfdraw.c", "crypt.c", "fax.c", "model.c", "archive.c", "json.c", "xml.c", "base64.c", "table.c", "doctext.c", "media.c", "markdown.c", "svg.c"]


def build(name, sanitize=True):
    out = os.path.join(HERE, "build.nosync", "fuzz")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, name + ("-san" if sanitize else ""))
    parts = [os.path.join(LIB, f) for f in PARTS if os.path.exists(os.path.join(LIB, f))]
    flags = ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-fno-sanitize=alignment", "-O1"] if sanitize else ["-O2"]
    r = subprocess.run(["clang", "-std=gnu17", "-g", "-w"] + flags + (["-DWITH_PDF"] if os.path.exists(os.path.join(LIB, "pdf.c")) else []) +
                       ["-Wl,-undefined,dynamic_lookup", "-I" + os.path.join(HERE, "tests", "host"), "-I" + LIB,
                        "-o", exe, os.path.join(HERE, "tests", "host", name + ".c")] + parts)
    if r.returncode:
        sys.exit("does not build")
    return exe
