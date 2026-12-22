#!/usr/bin/env python3
"""
Build Colibri OS

    python3 build.py

Result:  output/USB-Stick/EFI/BOOT/BOOTX64.EFI  (the kernel)
         output/USB-Stick/COLIBRI/...          (apps and system files)
         (copy the contents of output/USB-Stick onto a FAT32 stick)

The kernel is plain C. clang on the Mac produces x86-64 code for the PC;
tools/pe_link.py turns it into a file that any UEFI firmware can start.
Apps are plain C too, built as Linux-style ELF files.
"""

import fcntl
import glob
import os
import re
import shutil
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, "build.nosync")
STICK = os.path.join(HERE, "output", "USB-Stick")

# Kernel code: no OS underneath, no floating point registers (so the kernel
# does not have to save them on interrupts), UEFI calling convention.
KERNEL_FLAGS = [
    "clang", "-target", "x86_64-unknown-windows", "-std=gnu17",
    "-ffreestanding", "-fno-stack-protector", "-fshort-wchar", "-mno-red-zone",
    "-mno-stack-arg-probe", "-mgeneral-regs-only", "-fno-asynchronous-unwind-tables",
    "-fno-unwind-tables", "-fno-strict-aliasing", "-O2",
    # frame pointers: a crash report can follow the chain of calls (stack trace)
    "-fno-omit-frame-pointer", "-mno-omit-leaf-frame-pointer",
    "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror=implicit-function-declaration",
    "-Werror=incompatible-pointer-types", "-Werror=return-type",
]

# Apps: plain C as Linux ELF, position independent (loadable anywhere)
LLD = "/opt/homebrew/bin/ld.lld"
APP_FLAGS = [
    "clang", "-target", "x86_64-unknown-linux-gnu", "-std=gnu17", "-ffreestanding", "-nostdlibinc",
    "-I" + os.path.join(HERE, "sdk", "include"), "-fPIE", "-fno-stack-protector", "-O2",
    "-ffunction-sections", "-fdata-sections",
    "-Wall", "-Wno-unused-function", "-Werror=implicit-function-declaration",
]


def run(cmd):
    r = subprocess.run(cmd)
    if r.returncode:
        sys.exit("Failed: " + " ".join(cmd[:4]) + " ...")


def build_sdk():
    folder = os.path.join(BUILD, "sdk")
    os.makedirs(folder, exist_ok=True)
    for o in glob.glob(os.path.join(folder, "*.o")):      # parts that left the SDK (tests/build_tests.py takes all of them)
        if not os.path.basename(o).startswith("crypto-") and not os.path.exists(os.path.join(HERE, "sdk", "lib", os.path.basename(o)[:-2] + ".c")):
            os.remove(o)
    objects = []
    for f in sorted(os.listdir(os.path.join(HERE, "sdk", "lib"))):
        if f.endswith(".c"):
            o = os.path.join(folder, f[:-2] + ".o")
            run(APP_FLAGS + ["-c", "-o", o, os.path.join(HERE, "sdk", "lib", f)])
            objects.append(o)
    for f in ("monocypher.c", "monocypher-ed25519.c"):  # signatures (sign.c: packages; the SSH programs)
        o = os.path.join(folder, "crypto-" + f[:-2] + ".o")
        run(APP_FLAGS + ["-Wno-all", "-c", "-o", o, os.path.join(HERE, "crypto", f)])
        objects.append(o)
    for i in range(1, 15):                              # BearSSL: TLS for HTTPS (sdk/lib/fetch.c, tls.c), hashes
        o = os.path.join(folder, "crypto-bearssl-part%d.o" % i)
        run(APP_FLAGS + ["-Wno-all", "-c", "-o", o, os.path.join(HERE, "crypto", "bearssl-part%d.c" % i)])
        objects.append(o)
    return objects


def convert_icon(png, dst):
    from PIL import Image
    img = Image.open(png).convert("RGBA").resize((128, 128), Image.LANCZOS)   # = C_ICON_SIZE
    raw = bytearray()
    for r, g, b, a in img.getdata():
        raw += bytes((b, g, r, a))          # as 0xAARRGGBB in memory
    open(dst, "wb").write(raw)


def make_package(manifest, app_id, folder, dst, kind=0):
    """An installer package (.colibri) -- read by apps/installer.
    Layout (little endian):
      header 448 bytes: "COLIBPKG", u32 format (1 = app, 2 = has a kind), u32 file count,
        u32 crc32 of all after the header, u32 kind (0 app -> /apps/<id>, 1 runtime ->
        /system/runtimes/<id>), id[32], name[48], version[16], author[48], description[256],
        u64 installed size, 16 bytes free
      per file 128 bytes: path[104] (inside the app folder), u64 offset, u64 size, u32 crc32, u32 0
      then the file contents
    A file needs.txt (one need a line: "java", "java 8", "java>=21") says which runtimes must be installed first."""
    import json, struct, zlib
    info = manifest if isinstance(manifest, dict) else json.load(open(manifest))
    files = []
    for base, dirs, names in os.walk(folder):
        dirs.sort()
        for n in sorted(names):
            full = os.path.join(base, n)
            rel = os.path.relpath(full, folder).replace(os.sep, "/")
            # A name all in capitals (ICON.RGBA, an old 8.3 name) becomes small, like at the start (kernel/boot.c);
            # any other keeps its spelling: Python finds xml/dom/NodeFilter.py only so (PowerBird.app too)
            rel = "/".join(p.lower() if p.upper() == p else p for p in rel.split("/"))
            if not re.fullmatch(r"[A-Za-z0-9/._+@,=-]+", rel) or len(rel.encode()) > 103 or "/../" in "/" + rel + "/":
                sys.exit("package %s: the Installer would refuse %r (letters, digits and / . _ - + @ , = only, 103 bytes)" % (app_id, rel))
            files.append((rel, open(full, "rb").read()))
    table, data = b"", b""
    start = 448 + 128 * len(files)
    for rel, content in files:
        table += struct.pack("<104sQQII", rel.encode(), start + len(data), len(content), zlib.crc32(content), 0)
        data += content
    def text(key, n):
        t = info.get(key, "").encode()
        if len(t) > n - 1:              # (the installer would show it cut off in the middle of a word)
            sys.exit(f"{app_id}: its {key} is {len(t)} bytes, at most {n - 1} fit in a package -- write it shorter")
        return t.ljust(n, b"\0")
    body = table + data
    header = (b"COLIBPKG" + struct.pack("<IIII", 2 if kind else 1, len(files), zlib.crc32(body), kind) + app_id.encode().ljust(32, b"\0")
              + text("name", 48) + text("version", 16) + text("author", 48) + text("description", 256)
              + struct.pack("<Q", len(data)) + bytes(16))
    assert len(header) == 448
    open(dst, "wb").write(header + body)
    if signing_ok():                      # Colibri's signature at its end (tools/signing.py): the installer checks it
        signing.sign(dst)
    return os.path.getsize(dst)


_signing = None
def signing_ok():
    """Is Colibri's secret key on this Mac, and the one the SDK checks with? (Once per build.)"""
    global _signing
    if _signing is None:
        _signing = signing.have_key() and signing.public_key() == signing.built_in_key()
        if not _signing:
            print("  (packages are not signed: no key in ~/.colibri, or not the one in sdk/lib/sign.c)")
    return _signing


left_out = []                             # programs that did not build (main says so at the end)
sys.path.insert(0, os.path.join(HERE, "tools"))
import signing                            # (tools/signing.py)
import lang                               # the translations (tools/lang.py, sdk/langtab.h)


def copy_translations(folder, dst):
    """<folder>/lang/<code>.txt -> <dst>/LANG/<CODE>.TXT, checked first (a broken one stops the build)"""
    src = os.path.join(folder, "lang")
    shutil.rmtree(os.path.join(dst, "LANG"), ignore_errors=True)
    if not os.path.isdir(src):
        return
    os.makedirs(os.path.join(dst, "LANG"))
    for f in sorted(os.listdir(src)):
        if f.endswith(".txt"):
            try:
                lang.check(os.path.join(src, f))
            except ValueError as e:
                sys.exit("Translation: %s" % e)
            shutil.copy(os.path.join(src, f), os.path.join(dst, "LANG", f.upper()))


def build_languages():
    """lang/<code>/*.txt -> COLIBRI/SYSTEM/LANG/<CODE>.TXT (the system's texts: SDK, kernel, commands)"""
    dst = os.path.join(STICK, "COLIBRI", "SYSTEM", "LANG")
    shutil.rmtree(dst, ignore_errors=True)
    os.makedirs(dst)
    for code in lang.languages():
        try:
            n = lang.build_system(code, os.path.join(dst, code.upper() + ".TXT"))
        except ValueError as e:
            sys.exit("Translation: %s" % e)
        print("  Language   %-14s %d texts" % (code, n))


def compile_program(name, folder, sdk):
    """All .c files of a folder -> a program (build.nosync/<apps|viewers>/<name>/program). Ends with SystemExit when one does not build"""
    obj_folder = os.path.join(BUILD, os.path.basename(os.path.dirname(folder)), name)
    os.makedirs(obj_folder, exist_ok=True)
    objects = []
    for f in sorted(os.listdir(folder)):
        if f.endswith(".c"):
            o = os.path.join(obj_folder, f[:-2] + ".o")
            run(APP_FLAGS + ["-I" + folder, "-c", "-o", o, os.path.join(folder, f)])
            objects.append(o)
    program = os.path.join(obj_folder, "program")
    run([LLD, "-static", "-pie", "--no-dynamic-linker", "-z", "norelro", "-z", "noexecstack",
         "--gc-sections", "-e", "_start", "-o", program] + objects + sdk)
    return program


def compile_commands(name, folder, sdk):
    """An app's Terminal commands: apps/<x>/cli/<command>.c, each linked with the app's own parts
    (all its .c files but the window's, <x>.c) -> [(command, program)]. The Terminal finds them in
    /apps/<x>/bin (apps/terminal: find_command)."""
    cli = os.path.join(folder, "cli")
    if not os.path.isdir(cli):
        return []
    obj_folder = os.path.join(BUILD, "apps", name)
    parts = [os.path.join(obj_folder, f[:-2] + ".o") for f in sorted(os.listdir(folder))
             if f.endswith(".c") and f != name + ".c"]
    made = []
    for f in sorted(os.listdir(cli)):
        if not f.endswith(".c"):
            continue
        o = os.path.join(obj_folder, "cli-" + f[:-2] + ".o")
        prog = os.path.join(obj_folder, "cli-" + f[:-2])
        run(APP_FLAGS + ["-I" + folder, "-c", "-o", o, os.path.join(cli, f)])
        run([LLD, "-static", "-pie", "--no-dynamic-linker", "-z", "norelro", "-z", "noexecstack",
             "--gc-sections", "-e", "_start", "-o", prog, o] + parts + sdk)
        made.append((f[:-2], prog))
    return made


def build_viewers(sdk):
    """Viewers: the small programs behind c_view, one for each group of files (docs/PREVIEW.md).
    viewers/<name>/ -> /system/viewers/<name>/<Name>.app and views.txt"""
    if not os.path.exists(LLD):
        return
    dst_root = os.path.join(STICK, "COLIBRI", "SYSTEM", "VIEWERS")
    shutil.rmtree(dst_root, ignore_errors=True)
    for name in sorted(os.listdir(os.path.join(HERE, "viewers"))):
        folder = os.path.join(HERE, "viewers", name)
        if not os.path.exists(os.path.join(folder, "views.txt")):
            continue
        try:
            program = compile_program(name, folder, sdk)
        except SystemExit as e:
            print("  Viewer     %-14s FAILED, left out (%s)" % (name, e))
            left_out.append(name)
            continue
        dst = os.path.join(dst_root, name.upper())
        os.makedirs(dst)
        shutil.copy(program, os.path.join(dst, name.capitalize() + ".app"))
        shutil.copy(os.path.join(folder, "views.txt"), os.path.join(dst, "VIEWS.TXT"))
        copy_translations(folder, dst)
        print("  Viewer     %-14s %d KB" % (name, os.path.getsize(program) // 1024))


def build_apps(sdk):
    if not os.path.exists(LLD):
        print("  (ld.lld missing -- apps are not built)")
        return
    src_root = os.path.join(HERE, "apps")
    dst_root = os.path.join(STICK, "COLIBRI", "APPS")
    for name in sorted(os.listdir(src_root)):
        folder = os.path.join(src_root, name)
        if not os.path.isdir(folder):
            continue
        if not any(f.endswith(".c") for f in os.listdir(folder)):
            continue
        dst = os.path.join(dst_root, name.upper())
        if os.path.exists(os.path.join(folder, "hidden")):    # the system's own programs live in /system/core
            shutil.rmtree(dst, ignore_errors=True)            # (an older build put them in /apps)
            dst = os.path.join(STICK, "COLIBRI", "SYSTEM", "CORE", name.upper())
        try:   # one broken app (maybe still being written) must not stop all the others
            program = compile_program(name, folder, sdk)
            commands = compile_commands(name, folder, sdk)
        except SystemExit as e:
            print("  App        %-14s FAILED, left out (%s)" % (name, e))
            left_out.append(name)
            continue
        manifest = os.path.join(folder, "package.json")
        if os.path.exists(manifest):          # comes as an installer package instead
            stage = os.path.join(BUILD, "apps", name, "stage")
            shutil.rmtree(stage, ignore_errors=True)
            shutil.rmtree(dst, ignore_errors=True)       # not preinstalled
            dst = stage
        os.makedirs(dst, exist_ok=True)
        # the program is called like the app: "Text Editor" -> TextEditor.app
        title = name.capitalize()
        if os.path.exists(os.path.join(folder, "name.txt")):
            title = open(os.path.join(folder, "name.txt")).read().strip().splitlines()[0]
        exe = "".join(c for c in title if c.isalnum()) + ".app"
        for old in os.listdir(dst):                      # an older program (PROGRAM, other name)
            if old.upper() == "PROGRAM" or old.lower().endswith(".app"):
                os.remove(os.path.join(dst, old))
        shutil.copy(program, os.path.join(dst, exe))
        if os.path.exists(os.path.join(folder, "name.txt")):
            shutil.copy(os.path.join(folder, "name.txt"), os.path.join(dst, "NAME.TXT"))
        if os.path.exists(os.path.join(folder, "subtitle.txt")):    # what it is, under its name (c_app_subtitle)
            shutil.copy(os.path.join(folder, "subtitle.txt"), os.path.join(dst, "SUBTITLE.TXT"))
        if os.path.exists(os.path.join(folder, "opens.txt")):      # file endings this app opens
            shutil.copy(os.path.join(folder, "opens.txt"), os.path.join(dst, "OPENS.TXT"))
        if os.path.exists(os.path.join(folder, "needs.txt")):      # runtimes it needs (e.g. java)
            shutil.copy(os.path.join(folder, "needs.txt"), os.path.join(dst, "NEEDS.TXT"))
        if os.path.exists(os.path.join(folder, "service.txt")):    # it is a service (kernel/services.c)
            shutil.copy(os.path.join(folder, "service.txt"), os.path.join(dst, "SERVICE.TXT"))
        icon = os.path.join(folder, "icon.png")
        if not os.path.exists(icon) and os.path.exists(os.path.join(folder, "icon-from.txt")):   # someone else's icon
            icon = os.path.join(HERE, open(os.path.join(folder, "icon-from.txt")).read().strip())  # (not in Git: from its download)
        if os.path.exists(icon):
            convert_icon(icon, os.path.join(dst, "ICON.RGBA"))
        if os.path.exists(os.path.join(folder, "hidden")):    # shell parts: not listed in the dock
            open(os.path.join(dst, "HIDDEN"), "w").close()
        copy_translations(folder, dst)
        if commands:                                    # its Terminal commands (apps/<x>/cli): /apps/<x>/bin
            os.makedirs(os.path.join(dst, "BIN"), exist_ok=True)
            for cmd, prog in commands:
                shutil.copy(prog, os.path.join(dst, "BIN", cmd))
        data = os.path.join(folder, "data")             # extra files go along
        if os.path.isdir(data):
            shutil.copytree(data, os.path.join(dst, "DATA"), dirs_exist_ok=True)
        if os.path.exists(manifest):
            if os.environ.get("COLIBRI_PREINSTALL"):     # for testing the app itself: also put it in /apps
                pre = os.path.join(dst_root, name.upper())
                shutil.rmtree(pre, ignore_errors=True)
                shutil.copytree(dst, pre)
            out = os.path.join(STICK, "COLIBRI", "DESKTOP")
            os.makedirs(out, exist_ok=True)
            size = make_package(manifest, name, dst, os.path.join(out, name.upper() + ".COLIBRI"))
            print("  Package    %-14s %d KB  (desktop/%s.colibri)" % (name, size // 1024, name))
            continue
        print("  App        %-14s %d KB  (%s)" % (name, os.path.getsize(os.path.join(dst, exe)) // 1024, exe))
    system = os.path.join(HERE, "system")
    if os.path.isdir(system):
        dst = os.path.join(STICK, "COLIBRI", "SYSTEM")
        shutil.copytree(system, dst, dirs_exist_ok=True, ignore=shutil.ignore_patterns("*.png"))
        # wallpapers: packed (QOI) + small previews for Settings; the system unpacks
        # the chosen one into /system/wallpaper.raw at the start (kernel/compositor.c)
        sys.path.insert(0, os.path.join(HERE, "tools"))
        import wallpapers
        wallpapers.pack_for_stick(os.path.join(system, "wallpapers"), os.path.join(dst, "wallpapers"))
        for old in ("WALLPAPER.RAW", "wallpaper.raw"):  # the old unpacked one (16 MB) is not needed any more
            if os.path.exists(os.path.join(dst, old)):
                os.remove(os.path.join(dst, old))


RUNTIME_SOURCE = "https://github.com/Toobad269/colibri-os/releases/latest/download"   # where the public packages are


def build_runtimes():
    """Runtimes (Java, the Linux base): not apps -- they go to /system/runtimes/<id>,
    are not in the app list, and apps can need them (needs.txt). Each one is
    described in runtimes/<id>/runtime.json; its files come from downloads in
    extern.nosync/ (not in Git). Packages: output/Runtimes/<ID>.COLIBRI (not on
    the stick by themselves: they are big). Missing downloads: skipped."""
    import json
    sys.path.insert(0, os.path.join(HERE, "tools"))
    import slim_runtime
    src_root = os.path.join(HERE, "runtimes")
    if not os.path.isdir(src_root):
        return
    out = os.path.join(HERE, "output", "Runtimes")
    offered = []                                          # the list Colibri downloads a missing runtime from
    for rid in sorted(os.listdir(src_root)):
        desc = os.path.join(src_root, rid, "runtime.json")
        if not os.path.exists(desc):
            continue
        info = json.load(open(desc))
        stage = os.path.join(BUILD, "runtimes", rid)
        sources = []                                      # (path in the runtime, file on the Mac)
        if "folder" in info:
            top = os.path.join(HERE, info["folder"])
            if not os.path.isdir(top):
                print("  Runtime    %-14s skipped (download missing: %s)" % (rid, info["folder"]))
                continue
            used = slim_runtime.read_used(rid) if info.get("slim") else None   # only what programs use (tools/slim_runtime.py)
            for base, dirs, names in os.walk(top):
                for n in names:
                    full = os.path.join(base, n)
                    rel = os.path.relpath(full, top)
                    if used is None or slim_runtime.keep_file(rel, used, info.get("keep", [])):
                        sources.append((rel, full))
        for rel, f in info.get("files", {}).items():
            if not os.path.exists(os.path.join(HERE, f)):
                print("  Runtime    %-14s skipped (download missing: %s)" % (rid, f))
                sources = None
                break
            sources.append((rel, os.path.join(HERE, f)))
        if sources is None:
            continue
        dst = os.path.join(out, rid.upper() + ".COLIBRI")
        service = os.path.join(src_root, rid, "service.txt")
        newest = max([os.path.getmtime(f) for _, f in sources] + [os.path.getmtime(desc), os.path.getmtime(__file__)] +
                     ([os.path.getmtime(service)] if os.path.exists(service) else []))
        if os.path.exists(dst) and os.path.getmtime(dst) >= newest:
            if signing_ok() and signing.check(dst) != 0:          # (made before packages were signed)
                signing.sign(dst)
            print("  Runtime    %-14s %d MB  (unchanged)" % (rid, os.path.getsize(dst) >> 20))
            offered.append((rid, info, os.path.getsize(dst)))
            continue
        shutil.rmtree(stage, ignore_errors=True)
        for rel, f in sources:                            # real copies: FAT has no links
            os.makedirs(os.path.dirname(os.path.join(stage, rel)), exist_ok=True)
            shutil.copyfile(f, os.path.join(stage, rel))
        if info.get("needs"):
            open(os.path.join(stage, "needs.txt"), "w").write("\n".join(info["needs"]) + "\n")
        if os.path.exists(os.path.join(src_root, rid, "service.txt")):   # a service it brings (kernel/services.c)
            shutil.copyfile(os.path.join(src_root, rid, "service.txt"), os.path.join(stage, "service.txt"))
        if info.get("aliases"):                           # second names of its commands (sdk/lib/command.c)
            open(os.path.join(stage, "aliases.txt"), "w").write("".join("%s %s\n" % kv for kv in sorted(info["aliases"].items())))
        open(os.path.join(stage, "version"), "w").write(info["version"] + "\n")   # c_runtime_version reads it
        if info.get("family"):                            # several of one kind side by side: java-8 ... java-25 (sdk/lib/runtime.c)
            open(os.path.join(stage, "family"), "w").write(info["family"] + "\n")
        os.makedirs(out, exist_ok=True)
        size = make_package(info, rid, stage, dst, kind=1)
        print("  Runtime    %-14s %d MB  (output/Runtimes/%s.COLIBRI)" % (rid, size >> 20, rid.upper()))
        offered.append((rid, info, size))
    # /system/runtime-list.txt: which runtimes there are to download (id, kind, version, bytes). When a program
    # needs one that is missing ("java 8"), the Installer finds it here and fetches <ID>.COLIBRI from the source.
    with open(os.path.join(STICK, "COLIBRI", "SYSTEM", "runtime-list.txt"), "w") as f:
        f.write("# id kind version bytes -- runtimes Colibri can download (made by build.py)\n")
        f.write("source %s\n" % RUNTIME_SOURCE)
        for rid, info, size in offered:
            f.write("%s %s %s %d\n" % (rid, info.get("family", rid), info["version"], size))
    # The runtimes every Colibri has ("preinstalled": true in runtime.json): their packages on the stick, in
    # /system/packages; after switch-on Colibri puts in what is missing or older (kernel/services.c, the
    # installer's --system). Only signed ones: unsigned, the installer would leave them out anyway.
    keep = os.path.join(STICK, "COLIBRI", "SYSTEM", "PACKAGES")
    os.makedirs(keep, exist_ok=True)
    wanted = set()
    for rid, info, size in offered:
        if not info.get("preinstalled"):
            continue
        src = os.path.join(out, rid.upper() + ".COLIBRI")
        if not (signing_ok() and signing.check(src) == 0):
            print("  Runtime    %-14s not preinstalled: the package is not signed" % rid)
            continue
        wanted.add(rid.upper() + ".COLIBRI")
        dst = os.path.join(keep, rid.upper() + ".COLIBRI")
        if not os.path.exists(dst) or os.path.getmtime(dst) < os.path.getmtime(src) or os.path.getsize(dst) != os.path.getsize(src):
            shutil.copyfile(src, dst)
    for n in os.listdir(keep):                          # (one no longer preinstalled goes)
        if n not in wanted:
            os.remove(os.path.join(keep, n))
    print("  Preinstalled: %s" % (", ".join(sorted(w[:-8].lower() for w in wanted)) or "none"))


def build_commands(sdk):
    """The commands (ls, cat, sudo ...): one small program each, in /system/bin
    -- like on Linux. Their source is bin/<name>.c; bin/common.c is linked into
    every one. Some programs answer to two names (rm/rmdir, cp/mv ...)."""
    if not os.path.exists(LLD):
        return
    src = os.path.join(HERE, "bin")
    dst = os.path.join(STICK, "COLIBRI", "SYSTEM", "BIN")
    obj_dir = os.path.join(BUILD, "bin")
    os.makedirs(obj_dir, exist_ok=True)
    os.makedirs(dst, exist_ok=True)
    common = os.path.join(obj_dir, "common.o")
    run(APP_FLAGS + ["-I" + src, "-c", "-o", common, os.path.join(src, "common.c")])
    aliases = {"rm": ["rmdir"], "cp": ["mv"], "head": ["tail"], "true": ["false"], "ls": ["dir"], "ssh": ["scp", "ssh-copy-id"],
               "wifi": ["wlan"], "ip": ["ifconfig", "net"], "traceroute": ["tracert"], "nslookup": ["host"], "curl": ["wget"],
               "disks": ["disk"], "sensors": ["temp", "battery"], "hardware": ["lsdev"], "version": ["ver"], "date": ["time"],
               "settings": ["defaults"], "shutdown": ["poweroff", "reboot", "crash"], "language": ["lang"]}
    made = []
    for f in sorted(os.listdir(src)):
        if not f.endswith(".c") or f == "common.c":
            continue
        name = f[:-2]
        o = os.path.join(obj_dir, name + ".o")
        prog = os.path.join(obj_dir, name)
        try:
            run(APP_FLAGS + ["-I" + src, "-I" + os.path.join(HERE, "crypto"),
                             "-I" + os.path.join(HERE, "crypto", "bearssl", "inc"), "-c", "-o", o, os.path.join(src, f)])
            run([LLD, "-static", "-pie", "--no-dynamic-linker", "-z", "norelro", "-z", "noexecstack",
                 "--gc-sections", "-e", "_start", "-o", prog, o, common] + sdk)
        except SystemExit as e:
            print("  Command    %-14s FAILED, left out (%s)" % (name, e))
            left_out.append(name)
            continue
        for n in [name] + aliases.get(name, []):
            shutil.copy(prog, os.path.join(dst, n))
            made.append(n)
    print("  Commands   %d in /system/bin: %s" % (len(made), " ".join(sorted(made))))


def build_gpu_glass():
    """gpu-glass, the frosted glass on the graphics card (drivers/gpu-glass): a glibc program for the Linux layer,
    in /system/bin (sudo gpu-glass), its shader in /drivers/gpu-glass. Only Colibri's own code: the card maker's
    Vulkan libraries are never part of Colibri (the program is told where they are). glass.spv is made again
    when glass.comp changed and glslang is there; else the one in git is used."""
    src = os.path.join(HERE, "drivers", "gpu-glass")
    glibc = os.path.join(HERE, "extern.nosync", "linux-dl", "glibc", "root", "usr", "lib", "x86_64-linux-gnu", "libc.so.6")
    clang = "/opt/homebrew/opt/llvm/bin/clang"
    if not os.path.exists(glibc) or not os.path.exists(clang) or not os.path.exists(LLD):
        print("  gpu-glass  left out (needs glibc from tools/prepare_linux and LLVM)")
        return
    comp, spv = os.path.join(src, "glass.comp"), os.path.join(src, "glass.spv")
    glslang = shutil.which("glslangValidator")
    if glslang and (not os.path.exists(spv) or os.path.getmtime(comp) > os.path.getmtime(spv)):
        run([glslang, "-V", "--target-env", "vulkan1.1", "-o", spv, comp])
    obj_dir = os.path.join(BUILD, "gpu-glass")
    os.makedirs(obj_dir, exist_ok=True)
    o, prog = os.path.join(obj_dir, "gpu_glass.o"), os.path.join(obj_dir, "gpu-glass")
    run([clang, "-target", "x86_64-linux-gnu", "-O2", "-fPIC", "-ffreestanding", "-fno-stack-protector", "-Wall",
         "-Wno-unused-function", "-ffile-prefix-map=%s/=" % HERE, "-c", "-o", o, os.path.join(src, "gpu_glass.c")])
    run([LLD, "-pie", "--export-dynamic", "--dynamic-linker=/lib64/ld-linux-x86-64.so.2", o, glibc, "-o", prog])
    shutil.copy(prog, os.path.join(STICK, "COLIBRI", "SYSTEM", "BIN", "gpu-glass"))
    shaders = os.path.join(STICK, "COLIBRI", "DRIVERS", "GPU-GLASS")
    os.makedirs(shaders, exist_ok=True)
    shutil.copy(spv, os.path.join(shaders, "glass.spv"))
    print("  gpu-glass  /system/bin/gpu-glass %d KB, shader %d KB" % (os.path.getsize(prog) // 1024, os.path.getsize(spv) // 1024))


def build_reader(sdk):
    """The file reader, /system/bin/open: the only program that reads pictures, PDF, 3D models, Office files,
    archives ... (reader/). Programs ask it (sdk/lib/read.c); people too (open --info FILE ...)."""
    if not os.path.exists(LLD):
        return
    src = os.path.join(HERE, "reader")
    obj_dir = os.path.join(BUILD, "reader")
    os.makedirs(obj_dir, exist_ok=True)
    objects = []
    try:
        for f in sorted(os.listdir(src)):
            if f.endswith(".c"):
                o = os.path.join(obj_dir, f[:-2] + ".o")
                run(APP_FLAGS + ["-I" + src, "-I" + os.path.join(HERE, "sdk", "lib"), "-c", "-o", o, os.path.join(src, f)])
                objects.append(o)
        prog = os.path.join(obj_dir, "open")
        run([LLD, "-static", "-pie", "--no-dynamic-linker", "-z", "norelro", "-z", "noexecstack",
             "--gc-sections", "-e", "_start", "-o", prog] + objects + sdk)
    except SystemExit as e:
        print("  Reader     FAILED, left out (%s)" % e)
        left_out.append("open")
        return
    dst = os.path.join(STICK, "COLIBRI", "SYSTEM", "BIN")
    os.makedirs(dst, exist_ok=True)
    shutil.copy(prog, os.path.join(dst, "open"))
    print("  Reader     /system/bin/open %d KB" % (os.path.getsize(prog) // 1024))


def build_wifi():
    """WiFi driver module: OpenBSD's iwx driver (Intel AX200/AX210) + its WiFi stack
    net80211 + crypto (extern.nosync/openbsd, ISC/BSD licence) + our translation
    layer drivers/wifi/glue.c. Intel's firmware for the card comes along
    (extern.nosync/intel-fw). Result on the stick: COLIBRI/DRIVERS/WIFI/."""
    src = os.path.join(HERE, "drivers", "wifi")
    obsd = os.path.join(HERE, "extern.nosync", "openbsd", "src", "sys")
    fw = os.path.join(HERE, "extern.nosync", "intel-fw")
    dst_dir = os.path.join(STICK, "COLIBRI", "DRIVERS", "WIFI")
    if not os.path.exists(os.path.join(obsd, "dev", "pci", "if_iwx.c")):
        print("  (OpenBSD WiFi code not downloaded -- no WiFi driver)")
        shutil.rmtree(dst_dir, ignore_errors=True)
        return
    files = ["dev/pci/if_iwx.c", "kern/subr_tree.c"]
    files += ["net80211/" + f for f in sorted(os.listdir(os.path.join(obsd, "net80211")))
              if f.endswith(".c") and f != "ieee80211_sae.c"]
    files += ["crypto/%s.c" % f for f in ("sha1", "sha2", "hmac", "md5", "aes", "key_wrap", "cmac", "arc4", "michael")]
    folder = os.path.join(BUILD, "wifi")
    os.makedirs(folder, exist_ok=True)
    mod = os.path.join(folder, "wifi.mod")
    inputs = [os.path.join(obsd, f) for f in files] + [os.path.join(src, "glue.c"), os.path.join(src, "bridge.h"), os.path.join(src, "signoff.h"),
                                                       os.path.join(src, "compat", "bsd.h")]
    if not os.path.exists(mod) or max(os.path.getmtime(f) for f in inputs) > os.path.getmtime(mod):
        llvm = "/opt/homebrew/opt/llvm/bin/"
        inc = glob.glob("/opt/homebrew/opt/llvm/lib/clang/*/include")[0]
        cc = [llvm + "clang", "-target", "x86_64-unknown-linux-gnu", "-ffreestanding", "-fno-builtin", "-nostdinc",
              "-isystem", inc, "-fpie", "-fvisibility=hidden", "-mno-red-zone", "-mno-sse", "-mno-mmx", "-msoft-float",
              "-O2", "-std=gnu11", "-ffunction-sections", "-fdata-sections", "-fno-stack-protector",
              "-Wno-unused-function", "-Wno-pointer-sign", "-Wno-sign-compare", "-Wno-unused-variable",
              "-Wno-unused-but-set-variable", "-Wno-missing-field-initializers", "-Wno-gnu-variable-sized-type-not-at-end",
              "-Wno-deprecated-non-prototype", "-Wno-incompatible-library-redeclaration",
              "-ffile-prefix-map=%s/=" % HERE,            # its messages name their file: without this computer's folders
              "-include", os.path.join(src, "compat", "bsd.h"), "-I", os.path.join(src, "compat"), "-I", obsd]
        objects = []
        for f in files + ["glue.c"]:
            c = os.path.join(src, f) if f == "glue.c" else os.path.join(obsd, f)
            o = os.path.join(folder, f.replace("/", "_")[:-2] + ".o")
            hook = ["-Dieee80211_inputm=glue_inputm"] if f.endswith("if_iwx.c") else []       # glue.c sees every frame first
            r = subprocess.run(cc + hook + ["-c", "-o", o, c])
            if r.returncode:
                sys.exit("Failed: WiFi " + f)
            objects.append(o)
        run([LLD, "-pie", "--no-dynamic-linker", "-Bsymbolic", "--gc-sections", "-z", "norelro",
             "-z", "nognustack", "-e", "wifimod_entry", "-o", mod] + objects)
    os.makedirs(dst_dir, exist_ok=True)
    shutil.copy(mod, os.path.join(dst_dir, "WIFI.MOD"))
    for f in ("iwlwifi-ty-a0-gf-a0-77.ucode", "iwlwifi-ty-a0-gf-a0.pnvm"):   # named the way OpenBSD asks for them
        if os.path.exists(os.path.join(fw, f)):
            shutil.copy(os.path.join(fw, f), os.path.join(dst_dir, f.replace("iwlwifi-", "iwx-").replace(".ucode", "")))


def build_nvidia():
    """Nvidia driver module: Nvidia's open core and display part (built once with
    tools/nvidia_core.sh into extern.nosync) + our translation layer drivers/nvidia/glue.c
    (for the core) and kms.c (for the display part).
    Result on the stick: COLIBRI/DRIVERS/NVIDIA/NVIDIA.MOD (loaded only by "sudo gpu nvidia")."""
    src = os.path.join(HERE, "drivers", "nvidia")
    nv = os.path.join(HERE, "extern.nosync", "open-gpu-kernel-modules", "src", "nvidia")
    core = os.path.join(nv, "_out", "Darwin_x86_64", "nv-kernel.o")
    kms_dir = os.path.join(HERE, "extern.nosync", "open-gpu-kernel-modules", "src", "nvidia-modeset")
    kms = os.path.join(kms_dir, "_out", "Darwin_x86_64", "nv-modeset-kernel.o")
    dst_dir = os.path.join(STICK, "COLIBRI", "DRIVERS", "NVIDIA")
    if not os.path.exists(core) or not os.path.exists(kms):
        print("  (Nvidia core or display part not built -- no Nvidia driver; see tools/nvidia_core.sh)")
        shutil.rmtree(dst_dir, ignore_errors=True)
        return
    folder = os.path.join(BUILD, "nvidia")
    os.makedirs(folder, exist_ok=True)
    mod = os.path.join(folder, "nvidia.mod")
    inputs = [core, kms, os.path.join(HERE, "drivers", "heap.h")] + [os.path.join(src, f) for f in os.listdir(src)]
    if not os.path.exists(mod) or max(os.path.getmtime(f) for f in inputs) > os.path.getmtime(mod):
        llvm = "/opt/homebrew/opt/llvm/bin/"
        flags = [line for line in open(os.path.join(src, "core_flags.txt")).read().split("\n") if line]
        cc = [llvm + "clang"] + flags + ["-I", src, "-Wno-missing-prototypes", "-Wno-strict-prototypes",
                                          "-Wno-deprecated-non-prototype",
                                          "-Wno-incompatible-pointer-types-discards-qualifiers"]

        def compile_(c, o, how=None, where=nv):
            r = subprocess.run((how or cc) + ["-c", "-o", o, c], cwd=where)
            if r.returncode:
                sys.exit("Failed: Nvidia layer " + os.path.basename(c))

        glue_o = os.path.join(folder, "glue.o")
        compile_(os.path.join(src, "glue.c"), glue_o)
        kms_o = os.path.join(folder, "kms.o")
        kms_flags = [line for line in open(os.path.join(src, "kms_flags.txt")).read().split("\n") if line]
        compile_(os.path.join(src, "kms.c"), kms_o, [llvm + "clang"] + kms_flags, kms_dir)

        def symbols(args, obj, out):
            r = subprocess.run([llvm + "llvm-nm"] + args + [obj], capture_output=True, text=True)
            open(out, "w").write("\n".join(line.split()[-1] for line in r.stdout.splitlines() if line.strip()))
            return out

        # Both Nvidia parts carry a few helpers of the same name (built from the same
        # source, e.g. nvstatusToString): the display part keeps its copies to itself.
        core_has = set(open(symbols(["--defined-only", "-g"], core, os.path.join(folder, "has.txt"))).read().split())
        kms_has = set(open(symbols(["--defined-only", "-g"], kms, os.path.join(folder, "has.txt"))).read().split())
        kms_local = os.path.join(folder, "nv-modeset-kernel.o")
        run([llvm + "llvm-objcopy"] + ["--localize-symbol=" + n for n in sorted(core_has & kms_has)] + [kms, kms_local])
        kms = kms_local
        wanted = set()
        for obj in (core, kms, kms_o):
            wanted |= set(open(symbols(["-u"], obj, os.path.join(folder, "wants.txt"))).read().split())
        have = set()
        for obj in (glue_o, kms_o, kms, core):
            have |= set(open(symbols(["--defined-only", "-g"], obj, os.path.join(folder, "has.txt"))).read().split())
        undefined = os.path.join(folder, "core_wants.txt")
        defined = os.path.join(folder, "glue_has.txt")
        open(undefined, "w").write("\n".join(sorted(wanted)))
        open(defined, "w").write("\n".join(sorted(have)))
        stubs_c = os.path.join(folder, "stubs.c")
        run([sys.executable, os.path.join(src, "make_stubs.py"), undefined, defined,
             os.path.join(src, "protos.json"), stubs_c])
        stubs_o = os.path.join(folder, "stubs.o")
        compile_(stubs_c, stubs_o)
        run([LLD, "-pie", "--no-dynamic-linker", "-Bsymbolic", "--gc-sections", "-z", "norelro",
             "-z", "nognustack", "-e", "nvmod_entry", "-o", mod, core, kms, glue_o, kms_o, stubs_o])
    os.makedirs(dst_dir, exist_ok=True)
    shutil.copy(mod, os.path.join(dst_dir, "NVIDIA.MOD"))
    # Nvidia's firmware for the card's control processor (GSP): it must be the exact version of
    # the core. It comes from Nvidia's Linux driver package (not ours to share: never in git or
    # a release); Colibri reads only the family of the card in the PC (boot.c).
    version = re.search(r"NVIDIA_VERSION = (\S+)", open(os.path.join(HERE, "extern.nosync", "open-gpu-kernel-modules",
                                                                     "version.mk")).read()).group(1)
    fw_src = os.path.join(HERE, "extern.nosync", "nvidia-firmware", version)
    fw_dst = os.path.join(dst_dir, "FIRMWARE")
    if os.path.isdir(fw_src):
        os.makedirs(fw_dst, exist_ok=True)
        for f in sorted(os.listdir(fw_src)):
            if f.endswith(".bin"):
                d = os.path.join(fw_dst, f)
                if not os.path.exists(d) or os.path.getsize(d) != os.path.getsize(os.path.join(fw_src, f)):
                    shutil.copy(os.path.join(fw_src, f), d)
    else:
        print("  (no Nvidia firmware %s in extern.nosync/nvidia-firmware -- stage 2 cannot start the card)" % version)
        shutil.rmtree(fw_dst, ignore_errors=True)


def build_acpi():
    """ACPI driver module: the battery, the mains plug, brightness keys (kernel/power.c).
    uACPI (drivers/acpi/uacpi, MIT) + our own parts in drivers/acpi. Result on the
    stick: COLIBRI/DRIVERS/ACPI/ACPI.MOD."""
    src = os.path.join(HERE, "drivers", "acpi")
    files = sorted(glob.glob(os.path.join(src, "*.c"))) + sorted(glob.glob(os.path.join(src, "uacpi", "source", "*.c")))
    folder = os.path.join(BUILD, "acpi")
    os.makedirs(folder, exist_ok=True)
    mod = os.path.join(folder, "acpi.mod")
    inputs = files + glob.glob(os.path.join(src, "**", "*.h"), recursive=True) + [
        os.path.join(HERE, "drivers", "heap.h"), os.path.join(HERE, "sdk", "abi.h")]
    if not os.path.exists(mod) or max(os.path.getmtime(f) for f in inputs) > os.path.getmtime(mod):
        cc = ["clang", "-target", "x86_64-unknown-linux-gnu", "-std=gnu17", "-ffreestanding", "-nostdlibinc", "-fpie",
              "-fvisibility=hidden", "-mno-red-zone", "-mgeneral-regs-only", "-O2", "-ffunction-sections", "-fdata-sections",
              "-fno-stack-protector", "-Wall", "-Wextra", "-Wno-unused-parameter",
              "-ffile-prefix-map=%s/=" % HERE, "-I", os.path.join(src, "uacpi", "include")]
        objects = []
        for f in files:
            o = os.path.join(folder, ("uacpi_" if "uacpi" in os.path.relpath(f, src) else "") + os.path.basename(f)[:-2] + ".o")
            run(cc + ["-c", "-o", o, f])
            objects.append(o)
        run([LLD, "-pie", "--no-dynamic-linker", "-Bsymbolic", "--gc-sections", "-z", "norelro",
             "-z", "nognustack", "-e", "acpimod_entry", "-o", mod] + objects)
    dst_dir = os.path.join(STICK, "COLIBRI", "DRIVERS", "ACPI")
    os.makedirs(dst_dir, exist_ok=True)
    shutil.copy(mod, os.path.join(dst_dir, "ACPI.MOD"))


def build_rescue_pack(out):
    """A copy of the system apps for the F8 console ("restore"). It lies in
    \\EFI\\BOOT next to the kernel: Colibri itself cannot see or delete it.
    Format: "CLBRESC1", u32 count, then per file: u16 path length, path
    (like /system/core/taskbar/taskbar.app), u32 size, the bytes."""
    import struct
    entries = []
    for apps, prefix in ((os.path.join(STICK, "COLIBRI", "APPS"), "/apps/"),
                         (os.path.join(STICK, "COLIBRI", "SYSTEM", "CORE"), "/system/core/")):
        if not os.path.isdir(apps):
            continue
        for app in sorted(os.listdir(apps)):
            d = os.path.join(apps, app)
            if not os.path.isdir(d):
                continue
            for root, _, files in os.walk(d):
                for f in sorted(files):
                    full = os.path.join(root, f)
                    rel = os.path.relpath(full, apps).replace(os.sep, "/").lower()
                    entries.append((prefix + rel, open(full, "rb").read()))
    bins = os.path.join(STICK, "COLIBRI", "SYSTEM", "BIN")       # the commands, too
    if os.path.isdir(bins):
        for f in sorted(os.listdir(bins)):
            entries.append(("/system/bin/" + f.lower(), open(os.path.join(bins, f), "rb").read()))
    with open(out, "wb") as o:
        o.write(b"CLBRESC1" + struct.pack("<I", len(entries)))
        for path, data in entries:
            p = path.encode()
            o.write(struct.pack("<H", len(p)) + p + struct.pack("<I", len(data)) + data)
    print("Rescue copy: %d files of the system apps (%d KB)" % (len(entries), os.path.getsize(out) >> 10))


def build_licenses():
    """COLIBRI/SYSTEM/licenses.txt: the licences of the foreign parts inside Colibri.
    Their texts come from licenses/, from the parts' own licence files, and for the
    OpenBSD WiFi code and QuickJS from the notices at the top of their source files.
    (The fonts carry theirs in /system/fonts.)"""
    ext = os.path.join(HERE, "extern.nosync")

    def read(*path):
        return open(os.path.join(*path), encoding="utf-8", errors="replace").read().strip()

    def notices(files):
        found = []
        for f in files:
            for c in re.findall(r"/\*.*?\*/", read(f), re.S):
                text = re.sub(r"(?m)^[ \t]*\*+/?[ \t]?|\*/|/\*+-?", "", c).strip()
                if re.search(r"Copyright.*(19|20)\d\d", text) and text not in found:
                    found.append(text)
        return "\n\n".join(found)

    parts = [("BearSSL (secure connections in the Browser, SSH)", read(HERE, "crypto", "bearssl", "LICENSE.txt")),
             ("Monocypher (SSH)", read(HERE, "crypto", "LICENCE.md")),
             ("uACPI (reading the battery of laptops)", read(HERE, "drivers", "acpi", "uacpi", "LICENSE"))]
    js = os.path.join(ext, "quickjs-ng", "quickjs-amalgam.c")
    if os.path.exists(js):
        parts.append(("QuickJS-ng (JavaScript in the Browser)", notices([js])))
    if os.path.exists(os.path.join(STICK, "COLIBRI", "DRIVERS", "WIFI", "WIFI.MOD")):
        obsd = os.path.join(ext, "openbsd", "src", "sys")
        files = sum((sorted(glob.glob(os.path.join(obsd, d))) for d in
                     ("dev/pci/if_iwx*.[ch]", "kern/subr_tree.c", "net80211/*.[ch]", "crypto/*.[ch]")), [])
        parts.append(("OpenBSD (the WiFi driver)", notices(files)))
        parts.append(("Intel (the WiFi cards' firmware)", read(HERE, "licenses", "intel-wifi-firmware.txt")))
    if os.path.exists(os.path.join(STICK, "COLIBRI", "DRIVERS", "NVIDIA", "NVIDIA.MOD")):
        nv = os.path.join(ext, "open-gpu-kernel-modules")
        mit = read(nv, "COPYING").split("However, when linked")[0].strip()
        parts.append(("Nvidia open GPU kernel modules (the graphics card driver)",
                      mit + "\n\n" + read(nv, "src", "common", "softfloat", "COPYING.txt")))
    with open(os.path.join(STICK, "COLIBRI", "SYSTEM", "licenses.txt"), "w", encoding="utf-8") as o:
        o.write("Colibri OS contains parts made by other people. Thank you! These are their licences.\n")
        for title, text in parts:
            o.write("\n\n%s\n%s\n\n%s\n" % (title, "=" * len(title), text))


def build_release_list():
    """COLIBRI/SYSTEM/release.txt: every file of this version with its checksum, for
    the updater (kernel/update.c). "Colibri OS <version>", then per file
    "<crc32> <size> <mark> <path>", then "end <number of files>". The marks:
      -  has to be on the stick
      ?  may be missing there (Nvidia's firmware and the app packages are not in the
         public download): the updated Colibri then keeps what it has
      1  only written when it is missing (the user may have changed it)"""
    version = re.search(r'#define VERSION "([^"]+)"', open(os.path.join(HERE, "kernel", "base.h")).read()).group(1)
    out = os.path.join(STICK, "COLIBRI", "SYSTEM", "release.txt")
    lines = []
    for root, dirs, files in os.walk(STICK):
        dirs.sort()
        for f in sorted(files):
            full = os.path.join(root, f)
            rel = os.path.relpath(full, STICK).replace(os.sep, "/")
            if full == out or f.startswith("._") or f == ".DS_Store":
                continue
            mark = "?" if "/FIRMWARE/" in rel.upper() or rel.upper().startswith("COLIBRI/DESKTOP/") else \
                   "1" if rel.lower() == "colibri/system/autostart.txt" else "-"
            data = open(full, "rb").read()
            lines.append("%08x %d %s %s" % (zlib.crc32(data), len(data), mark, rel))
            if len(rel.encode()) > 122:
                sys.exit("release.txt: path too long for the updater (UpFile in kernel/update.c): " + rel)
    if len(lines) > 512:
        sys.exit("release.txt: %d files, the updater takes 512 (UP_MAX in kernel/update.c)" % len(lines))
    with open(out, "w") as o:
        o.write("Colibri OS %s\n%s\nend %d\n" % (version, "\n".join(lines), len(lines)))


def main():
    os.makedirs(BUILD, exist_ok=True)
    # only one build at a time (several sessions may work in this folder)
    global _lock
    _lock = open(os.path.join(BUILD, "build.lock"), "w")
    fcntl.flock(_lock, fcntl.LOCK_EX)

    kernel = os.path.join(HERE, "kernel")
    font_data = os.path.join(kernel, "font_data.h")
    font_tool = os.path.join(HERE, "tools", "font.py")
    if not os.path.exists(font_data) or os.path.getmtime(font_tool) > os.path.getmtime(font_data):
        run([sys.executable, font_tool, font_data])
    cursor_data = os.path.join(kernel, "cursor_data.h")
    cursor_tool = os.path.join(HERE, "tools", "cursor.py")
    if not os.path.exists(cursor_data) or os.path.getmtime(cursor_tool) > os.path.getmtime(cursor_data):
        run([sys.executable, cursor_tool, cursor_data])

    bird_data = os.path.join(kernel, "deadbird_data.h")
    bird_font = os.path.join(HERE, "system", "fonts", "Colibri.ttf")
    if not os.path.exists(bird_data) or os.path.getmtime(bird_font) > os.path.getmtime(bird_data):
        run([sys.executable, os.path.join(HERE, "tools", "deadbird.py"), bird_font, bird_data])

    obj = os.path.join(BUILD, "colibri.obj")
    efi = os.path.join(BUILD, "BOOTX64.EFI")
    run(KERNEL_FLAGS + ["-c", "-o", obj, os.path.join(kernel, "all.c")])
    syms = os.path.join(BUILD, "kernel.sym")
    run([sys.executable, os.path.join(HERE, "tools", "pe_link.py"), obj, efi, "efi_main", syms])

    sdk = build_sdk()
    build_languages()
    build_apps(sdk)
    build_viewers(sdk)
    build_commands(sdk)
    build_gpu_glass()
    build_reader(sdk)
    build_runtimes()
    build_nvidia()
    build_wifi()
    build_acpi()
    os.makedirs(os.path.join(STICK, "EFI", "BOOT"), exist_ok=True)
    build_rescue_pack(os.path.join(STICK, "EFI", "BOOT", "RESCUE.PAK"))
    shutil.copy(efi, os.path.join(STICK, "EFI", "BOOT", "BOOTX64.EFI"))
    # the kernel's function names (crash reports: "fat_flush+0x45" instead of a bare address)
    os.makedirs(os.path.join(STICK, "COLIBRI", "SYSTEM"), exist_ok=True)
    shutil.copy(syms, os.path.join(STICK, "COLIBRI", "SYSTEM", "KERNEL.SYM"))
    build_licenses()
    build_release_list()                  # last: it lists everything above
    print("Done.  " + os.path.relpath(STICK, HERE) + "/")
    if left_out:                          # usable for trying things, but nothing to give away (tools/release.py stops)
        sys.exit("Not complete, left out: " + ", ".join(left_out))


if __name__ == "__main__":
    main()
