#!/usr/bin/env python3
"""
Tiny linker: COFF object file -> UEFI program (.EFI)

The compiler on the Mac (clang) can produce x86 code for the PC, but the
Mac lacks the matching linker that turns it into an .EFI file. This script
does that job. An .EFI file is a Windows executable (PE32+) with the
subsystem "EFI application" -- every PC's firmware can load it.

What it does:
  1. Collect all sections of the object: code into .text, data into .data
  2. Give every section an address in the program
  3. Compute and fill in all references (relocations)
  4. Build a list of the absolutee addresses (.reloc) -- this lets the
     firmware place the program anywhere in memory

Usage:  python3 pe_link.py input.obj output.efi entry [symbols.txt]

With symbols.txt it also writes the names of all functions with their
place in the program (RVA), one per line "rva name", for the crash report
(kernel/guard.c turns an address into "fat_flush+0x45").
"""

import struct
import sys

IMAGE_BASE = 0x10000000
SECT_ALIGN = 0x1000
FILE_ALIGN = 0x200

SCN_CODE = 0x20
SCN_INIT = 0x40
SCN_UNINIT = 0x80
SCN_REMOVE = 0x800
SCN_DISCARD = 0x02000000


def align_up(n, a):
    return (n + a - 1) // a * a


def read_obj(path):
    d = open(path, "rb").read()
    machine, n_sect, _, sym_off, n_sym, opt, _ = struct.unpack_from("<HHIIIHH", d, 0)
    if machine != 0x8664:
        sys.exit("Not an x86-64 object")
    str_off = sym_off + n_sym * 18
    def get_name(raw):
        if raw[:4] == b"\0\0\0\0":
            o = struct.unpack_from("<I", raw, 4)[0]
            e = d.index(b"\0", str_off + o)
            return d[str_off + o:e].decode()
        return raw.rstrip(b"\0").decode()

    sections = []
    for i in range(n_sect):
        o = 20 + opt + i * 40
        raw = d[o:o + 8]
        name = raw.rstrip(b"\0").decode()
        if name.startswith("/"):
            k = int(name[1:])
            name = d[str_off + k:d.index(b"\0", str_off + k)].decode()
        vsize, vaddr, size, raw_off, rel_off, _, n_rel, _, flags = struct.unpack_from("<IIIIIIHHI", d, o + 8)
        data = d[raw_off:raw_off + size] if not (flags & SCN_UNINIT) else b"\0" * size
        relocs = [struct.unpack_from("<IIH", d, rel_off + k * 10) for k in range(n_rel)]
        align = (flags >> 20) & 0xF
        sections.append({"name": name, "data": bytearray(data), "relocs": relocs,
                          "flags": flags, "align": 1 << (align - 1) if align else 1})

    symbols = []
    i = 0
    while i < n_sym:
        o = sym_off + i * 18
        raw = d[o:o + 8]
        value, sect, typ, storage, aux = struct.unpack_from("<IhHBB", d, o + 8)
        symbols.append({"name": get_name(raw), "value": value, "sect": sect, "storage": storage, "type": typ})
        for _ in range(aux):
            symbols.append(None)
        i += 1 + aux
    return sections, symbols


def dropped(s):
    n = s["name"]
    return (s["flags"] & SCN_REMOVE or n.startswith(".debug") or n in (".drectve", ".llvm_addrsig")
            or n.startswith(".pdata") or n.startswith(".xdata") or n.startswith(".llvm"))


def main():
    input_path, output_path, entry = sys.argv[1], sys.argv[2], sys.argv[3]
    sections, symbols = read_obj(input_path)

    # 1. Collect and assign addresses
    groups = {".text": [], ".data": []}
    for idx, s in enumerate(sections):
        if dropped(s):
            continue
        if not (s["flags"] & (SCN_CODE | SCN_INIT | SCN_UNINIT)):
            continue
        g = ".text" if s["flags"] & SCN_CODE else ".data"
        groups[g].append(idx)
    for g in groups:   # .data before .bss, otherwise keep the compiler's order
        groups[g].sort(key=lambda i: 1 if sections[i]["flags"] & SCN_UNINIT else 0)

    rva = SECT_ALIGN
    placed = {}
    pe_sects = []
    for g in (".text", ".data"):
        start = rva
        content = bytearray()
        for idx in groups[g]:
            s = sections[idx]
            pos = align_up(len(content), s["align"])
            content += b"\0" * (pos - len(content))
            placed[idx] = start + pos
            content += s["data"]
        if not content:
            content = bytearray(b"\0" * 16)
        pe_sects.append([g, start, content])
        rva = align_up(start + len(content), SECT_ALIGN)

    # 2. Resolve symbols
    global_def = {}
    for sym in symbols:
        if sym and sym["sect"] > 0 and sym["storage"] == 2 and sym["sect"] - 1 in placed:
            global_def[sym["name"]] = placed[sym["sect"] - 1] + sym["value"]

    def address(sym):
        if sym["sect"] > 0:
            if sym["sect"] - 1 not in placed:
                sys.exit("Reference into a dropped section: " + sym["name"])
            return placed[sym["sect"] - 1] + sym["value"]
        if sym["sect"] == -1:
            return sym["value"] - IMAGE_BASE
        if sym["name"] in global_def:
            return global_def[sym["name"]]
        sys.exit("Unknown symbol: " + sym["name"])

    # 3. Relocations
    absolute = []
    def pe_bytes(r):
        for name, start, content in pe_sects:
            if start <= r < start + len(content):
                return content, r - start
        sys.exit("Address outside all sections: %x" % r)

    for idx, base in placed.items():
        s = sections[idx]
        for (off, si, typ) in s["relocs"]:
            sym = symbols[si]
            target = address(sym)
            where = base + off
            content, o = pe_bytes(where)
            if typ == 1:                                   # ADDR64
                a = struct.unpack_from("<Q", content, o)[0]
                struct.pack_into("<Q", content, o, IMAGE_BASE + target + a)
                absolute.append(where)
            elif typ == 3:                                 # ADDR32NB (RVA)
                a = struct.unpack_from("<I", content, o)[0]
                struct.pack_into("<I", content, o, (target + a) & 0xFFFFFFFF)
            elif 4 <= typ <= 9:                            # REL32, REL32_1..5
                a = struct.unpack_from("<i", content, o)[0]
                value = target + a - (where + 4 + (typ - 4))
                struct.pack_into("<i", content, o, value)
            else:
                sys.exit("Relocation type %d not supported (%s)" % (typ, sym["name"]))

    # 4. Build .reloc: one block per 4 KB page
    reloc = bytearray()
    pages = {}
    for a in sorted(absolute):
        pages.setdefault(a & ~0xFFF, []).append(a & 0xFFF)
    for page, offs in sorted(pages.items()):
        entries = [(10 << 12) | o for o in offs]
        if len(entries) % 2:
            entries.append(0)
        reloc += struct.pack("<II", page, 8 + 2 * len(entries))
        reloc += struct.pack("<%dH" % len(entries), *entries)
    if not reloc:
        reloc = bytearray(struct.pack("<IIHH", 0, 12, 0, 0))
    pe_sects.append([".reloc", rva, reloc])
    image_size = align_up(rva + len(reloc), SECT_ALIGN)

    if entry not in global_def:
        sys.exit("Entry point %s missing" % entry)

    # 5. Write the file
    header_size = FILE_ALIGN * 2
    out = bytearray(header_size)
    out[0:2] = b"MZ"
    struct.pack_into("<I", out, 0x3C, 0x40)
    o = 0x40
    out[o:o + 4] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", out, o + 4, 0x8664, len(pe_sects), 0, 0, 0, 240, 0x0022)
    opt = o + 24
    code_size = align_up(len(pe_sects[0][2]), FILE_ALIGN)
    data_size = sum(align_up(len(s[2]), FILE_ALIGN) for s in pe_sects[1:])
    struct.pack_into("<HBBIIIII", out, opt, 0x20B, 14, 0, code_size, data_size, 0,
                     global_def[entry], pe_sects[0][1])
    struct.pack_into("<QIIHHHHHHIIIIHHQQQQII", out, opt + 24,
                     IMAGE_BASE, SECT_ALIGN, FILE_ALIGN, 0, 0, 0, 0, 0, 0, 0,
                     image_size, header_size, 0, 10, 0,
                     0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    data_dirs = opt + 112
    struct.pack_into("<II", out, data_dirs + 5 * 8, pe_sects[2][1], len(pe_sects[2][2]))

    tab = opt + 240
    characteristics = {".text": 0x60000020, ".data": 0xC0000040, ".reloc": 0x42000040}
    raw_pos = header_size
    for i, (name, start, content) in enumerate(pe_sects):
        raw_size = align_up(len(content), FILE_ALIGN)
        struct.pack_into("<8sIIIIIIHHI", out, tab + i * 40, name.encode(), len(content), start,
                         raw_size, raw_pos, 0, 0, 0, 0, characteristics[name])
        raw_pos += raw_size
    for name, start, content in pe_sects:
        out += content + b"\0" * (align_up(len(content), FILE_ALIGN) - len(content))

    open(output_path, "wb").write(out)

    if len(sys.argv) > 4:                      # names of the functions, for crash reports
        funcs = {}
        for sym in symbols:
            if (sym and sym["sect"] > 0 and sym["sect"] - 1 in placed and (sym["type"] >> 4) == 2
                    and sections[sym["sect"] - 1]["flags"] & SCN_CODE and not sym["name"].startswith(".")):
                funcs.setdefault(placed[sym["sect"] - 1] + sym["value"], sym["name"])
        with open(sys.argv[4], "w") as f:
            f.write("# colibri kernel symbols, text %x %x\n" % (pe_sects[0][1], len(pe_sects[0][2])))
            for a in sorted(funcs):
                f.write("%08x %s\n" % (a, funcs[a]))
    print("  EFI file  %d KB, code %d KB, data %d KB, %d relocatable addresses"
          % (len(out) // 1024, len(pe_sects[0][2]) // 1024, len(pe_sects[1][2]) // 1024, len(absolute)))


if __name__ == "__main__":
    main()
