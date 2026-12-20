#!/usr/bin/env python3
"""The file-type database Linux programs read (freedesktop shared-mime-info), made on the Mac.

    python3 tools/mime_db.py <folder with packages/*.xml> <out folder>

On Linux, update-mime-database turns /usr/share/mime/packages/*.xml into files GLib (and so every GTK
program: images, file dialogs ...) reads to tell file types apart. A runtime cannot run that while it is
being installed, so the same files are made here, in their text forms, which GLib reads when there is no
mime.cache: globs2 (names: "*.png"), magic (first bytes: "\\x89PNG"), aliases, subclasses, types.
Used by tools/prepare_gtk.py."""
import os, re, sys
import xml.etree.ElementTree as ET

NS = "{http://www.freedesktop.org/standards/shared-mime-info}"


def number(text):
    text = text.strip()
    if text.lower().startswith("0x"):
        return int(text, 16)
    if len(text) > 1 and text.startswith("0"):
        return int(text, 8)
    return int(text)


def unescape(s):
    """a string value with C escapes (\\x89, \\n, \\0, \\\\) -> bytes"""
    out, i = bytearray(), 0
    while i < len(s):
        c = s[i]
        if c != "\\" or i + 1 == len(s):
            out += c.encode("utf-8")
            i += 1
            continue
        n = s[i + 1]
        if n == "x":
            m = re.match(r"[0-9a-fA-F]{1,2}", s[i + 2:])
            out.append(int(m.group(0), 16))
            i += 2 + len(m.group(0))
        elif n in "01234567":
            m = re.match(r"[0-7]{1,3}", s[i + 1:])
            out.append(int(m.group(0), 8) & 255)
            i += 1 + len(m.group(0))
        else:
            out += {"n": b"\n", "r": b"\r", "t": b"\t", "\\": b"\\"}.get(n, n.encode())
            i += 2
    return bytes(out)


def value_bytes(kind, text):
    """the bytes a <match> compares, and its word size (host-endian numbers: swapped on big-endian hosts)"""
    if kind == "string":
        return unescape(text), 1
    size = {"byte": 1, "big16": 2, "little16": 2, "host16": 2, "big32": 4, "little32": 4, "host32": 4}[kind]
    v = number(text) & ((1 << (8 * size)) - 1)
    order = "big" if kind.startswith("big") else "little"
    return v.to_bytes(size, order), (size if kind.startswith("host") and size > 1 else 1)


def mask_bytes(kind, text, length):
    if kind == "string":
        v = number(text)
        return v.to_bytes(length, "big")
    size = length
    order = "big" if kind.startswith("big") else "little"
    return (number(text) & ((1 << (8 * size)) - 1)).to_bytes(size, order)


def magic_lines(match, depth, out):
    kind = match.get("type")
    off = match.get("offset", "0").split(":")
    start = int(off[0])
    end = int(off[1]) if len(off) > 1 else start
    val, word = value_bytes(kind, match.get("value", ""))
    line = (b"%d" % depth if depth else b"") + b">%d=" % start + len(val).to_bytes(2, "big") + val
    if match.get("mask"):
        line += b"&" + mask_bytes(kind, match.get("mask"), len(val))
    if word > 1:
        line += b"~%d" % word
    if end - start + 1 > 1:
        line += b"+%d" % (end - start + 1)
    out.append(line + b"\n")
    for sub in match.findall(NS + "match"):
        magic_lines(sub, depth + 1, out)


def main(src, dst):
    globs, magic, aliases, parents, types = [], [], [], [], set()
    for name in sorted(os.listdir(src)):
        if not name.endswith(".xml"):
            continue
        for t in ET.parse(os.path.join(src, name)).getroot().findall(NS + "mime-type"):
            mt = t.get("type")
            types.add(mt)
            for g in t.findall(NS + "glob"):
                flags = ":cs" if g.get("case-sensitive") == "true" else ""
                globs.append((int(g.get("weight", "50")), mt, g.get("pattern"), flags))
            for a in t.findall(NS + "alias"):
                aliases.append((a.get("type"), mt))
            for p in t.findall(NS + "sub-class-of"):
                parents.append((mt, p.get("type")))
            for m in t.findall(NS + "magic"):
                lines = []
                for match in m.findall(NS + "match"):
                    magic_lines(match, 0, lines)
                magic.append((int(m.get("priority", "50")), mt, lines))
    os.makedirs(dst, exist_ok=True)
    with open(os.path.join(dst, "globs2"), "w") as f:
        f.write("# made by tools/mime_db.py (Colibri) from shared-mime-info\n")
        for w, mt, pat, flags in sorted(globs, key=lambda g: (-g[0], g[1], g[2])):
            f.write("%d:%s:%s%s\n" % (w, mt, pat, flags))
    with open(os.path.join(dst, "magic"), "wb") as f:
        f.write(b"MIME-Magic\0\n")
        for prio, mt, lines in sorted(magic, key=lambda m: (-m[0], m[1])):
            f.write(b"[%d:%s]\n" % (prio, mt.encode()))
            f.write(b"".join(lines))
    open(os.path.join(dst, "aliases"), "w").write("".join("%s %s\n" % a for a in sorted(aliases)))
    open(os.path.join(dst, "subclasses"), "w").write("".join("%s %s\n" % p for p in sorted(parents)))
    open(os.path.join(dst, "types"), "w").write("".join(t + "\n" for t in sorted(types)))
    print("mime         %d types, %d names, %d magic rules -> %s" % (len(types), len(globs), len(magic), dst))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
