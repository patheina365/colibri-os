#!/usr/bin/env python3
"""
The translations of Colibri OS (sdk/langtab.h describes the file, c_tr uses it).

    python3 tools/lang.py                  check all of them
    python3 tools/lang.py missing <file.c> ...   texts in c_tr("...") that have no German yet

Sources:
    lang/<code>/*.txt               the system's texts (SDK, kernel, commands) -> /system/lang/<code>.txt
    apps/<x>/lang/<code>.txt        an app's own -> /apps/<x>/lang/<code>.txt (also inside its package)
    viewers/<x>/lang/<code>.txt     a viewer's own

build.py calls check() on every file before it goes onto the stick: a broken file stops the build.
"""

import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# a printf placeholder: %d, %5.1f, %-12s, %llu, %%, %c ...
PLACEHOLDER = re.compile(r"%[-+ #0']*(\*|\d+)?(\.(\*|\d+))?(hh|h|ll|l|z|j|t|L)?[diouxXeEfgGcspn%]")


def placeholders(text):
    return [m.group(0) for m in PLACEHOLDER.finditer(text)]


def unescape(line):
    out, i = [], 0
    while i < len(line):
        c = line[i]
        if c == "\\" and i + 1 < len(line):
            i += 1
            c = {"n": "\n", "t": "\t"}.get(line[i], line[i])
        out.append(c)
        i += 1
    return "".join(out)


def read(path):
    """The pairs of one file, in order: [(english, translation, line number)]. Raises ValueError when broken."""
    pairs, english, at = [], None, 0
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\r\n")
            if line.startswith("= "):                   # (a text starting with "#" or "= " is written "\#", "\= ")
                if english is None:
                    raise ValueError("%s:%d: a translation without its English text above it" % (path, n))
                pairs.append((unescape(english), unescape(line[2:]), at))
                english = None
            elif line == "=":
                raise ValueError("%s:%d: empty translation (write '= ' and the text)" % (path, n))
            elif line and not line.startswith("#"):
                if english is not None:
                    raise ValueError("%s:%d: '%s' has no translation (the next line must start with '= ')" % (path, at, english))
                english, at = line, n
    if english is not None:
        raise ValueError("%s:%d: '%s' has no translation" % (path, at, english))
    return pairs


def check(path, pairs=None):
    """Raises ValueError on the first problem: placeholders that differ, a text twice with two translations"""
    pairs = read(path) if pairs is None else pairs
    seen = {}
    for en, tr, n in pairs:
        if placeholders(en) != placeholders(tr):
            raise ValueError("%s:%d: the placeholders differ: '%s' %s, but '%s' %s"
                             % (path, n, en, placeholders(en) or "none", tr, placeholders(tr) or "none"))
        if not tr.strip():
            raise ValueError("%s:%d: empty translation of '%s'" % (path, n, en))
        if en in seen and seen[en] != tr:
            raise ValueError("%s:%d: '%s' was translated before, differently" % (path, n, en))
        seen[en] = tr
    return pairs


def system_sources(code):
    return sorted(glob.glob(os.path.join(HERE, "lang", code, "*.txt")))


def languages():
    return sorted(d for d in os.listdir(os.path.join(HERE, "lang")) if os.path.isdir(os.path.join(HERE, "lang", d)))


def build_system(code, dst):
    """lang/<code>/*.txt -> one file dst. Every source is checked, and all of them together"""
    out, seen = [], {}
    for src in system_sources(code):
        for en, tr, n in check(src):
            where = "%s:%d" % (os.path.relpath(src, HERE), n)
            if en in seen:
                if seen[en][0] != tr:
                    raise ValueError("%s: '%s' is in %s too, translated differently" % (where, en, seen[en][1]))
                continue
            seen[en] = (tr, where)
            out.append((en, tr))
    escape = lambda s: ("\\" if s.startswith("#") or s.startswith("= ") else "") + s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t")
    with open(dst, "w", encoding="utf-8") as f:
        f.write("# Colibri OS -- built from lang/%s/ by build.py. The format: sdk/langtab.h\n" % code)
        for en, tr in out:
            f.write("%s\n= %s\n" % (escape(en), escape(tr)))
    return len(out)


def all_files():
    files = []
    for code in languages():
        files += system_sources(code)
    for kind in ("apps", "viewers"):
        files += sorted(glob.glob(os.path.join(HERE, kind, "*", "lang", "*.txt")))
    return files


C_STRING = re.compile(r'"((?:[^"\\\n]|\\.)*)"')


def c_text(parts):
    """C string literals (their insides) joined, escapes undone"""
    raw = "".join(parts)
    return bytes(raw, "utf-8").decode("unicode_escape").encode("latin-1").decode("utf-8")


def texts_in(source):
    """The English texts a C file passes to c_tr / tr: every literal inside the call (also in "a ? b : c"),
    literals next to each other joined like C does"""
    text = open(source, encoding="utf-8", errors="replace").read()
    found = []
    for m in re.finditer(r"\b(?:c_tr|tr)\(", text):
        depth, j = 1, m.end()
        while j < len(text) and depth:
            c = text[j]
            if c == '"':
                k = j + 1
                while text[k] != '"':
                    k += 2 if text[k] == "\\" else 1
                j = k
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
            j += 1
        inside = text[m.end():j - 1]
        for group in re.finditer(r'(?:"(?:[^"\\\n]|\\.)*"\s*)+', inside):
            found.append(c_text(C_STRING.findall(group.group(0))))
    return found


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "missing":
        known = set()
        for f in all_files():
            known |= {en for en, tr, n in read(f)}
        for src in sys.argv[2:]:
            for en in texts_in(src):
                if en not in known:
                    print("%s: %r" % (os.path.relpath(src, HERE), en))
        return
    bad = 0
    for f in all_files():
        try:
            check(f)
        except ValueError as e:
            print(e)
            bad += 1
    for code in languages():
        try:
            build_system(code, os.devnull)
        except ValueError as e:
            print(e)
            bad += 1
    print("%d files, %s" % (len(all_files()), "all fine" if not bad else "%d with problems" % bad))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
