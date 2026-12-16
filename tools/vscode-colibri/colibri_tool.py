#!/usr/bin/env python3
"""
The helper behind the VS Code extension. It also works in a terminal:

    python3 colibri_tool.py new "My Game" FOLDER   a new program from the SDK's template
    python3 colibri_tool.py suggestions PROGRAM    write compile_flags.txt, which clangd reads
    python3 colibri_tool.py build PROGRAM          compile one program -> PROGRAM/output/
    python3 colibri_tool.py run PROGRAM            build it and start it in the test PC (QEMU)
    python3 colibri_tool.py find FOLDER            what belongs to this folder (JSON, for extension.js)

    --sdk FOLDER      use this SDK (else: the one around the program, else the built-in one)
    --system FOLDER   use this Colibri OS for "run": a folder with EFI and COLIBRI in it

It does not know how to compile or how to start QEMU: build.py and tools/run.py of
Colibri OS do that. They run in a "workshop", a temporary folder that looks like the
Colibri OS folder but holds only one program. So the real output/ stays as it is.

Exit codes: 1 = mistakes in the program, 2 = something is missing or wrong around it.
"""

import argparse
import fcntl
import importlib.util
import json
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import unicodedata
import zlib
from pathlib import Path

HERE = Path(os.path.abspath(__file__)).parent
# build.py, tools/run.py and sdk/: packed into the extension by make_vsix.py, or those of this repository
BUILT_IN = HERE / "built-in" if (HERE / "built-in").is_dir() else HERE.parent.parent
FLAGS_FILE = "compile_flags.txt"
FLAGS_MARK = "# Made by the Colibri extension: tells clangd where the SDK is"


def stop(message):
    print(message, file=sys.stderr)
    sys.exit(2)


# --- What belongs together -----------------------------------------------------
def is_sdk(folder):
    return (folder / "include" / "colibri.h").is_file()


class Place:
    """The SDK, the tools and the system that belong to a folder."""

    def __init__(self, folder, sdk=None, system=None):
        self.folder = Path(os.path.abspath(folder))
        self.sdk = self.repository = None
        for d in [self.folder, *self.folder.parents]:
            found = next((s for s in (d / "sdk", d) if is_sdk(s)), None)
            if found:
                self.sdk = found
                if (d / "build.py").is_file() and (d / "tools" / "run.py").is_file():
                    self.repository = d
                break
        self.sdk_is_near = bool(self.sdk) and not sdk
        if sdk:
            chosen = Path(os.path.abspath(sdk))
            self.sdk = next((s for s in (chosen / "sdk", chosen) if is_sdk(s)), None)
            if not self.sdk:
                stop("This is not the Colibri SDK (include/colibri.h is missing): %s" % chosen)
        self.sdk = self.sdk or BUILT_IN / "sdk"
        self.tools = self.repository or BUILT_IN
        self.system = None
        for s in ([Path(os.path.abspath(system))] if system else []) + [self.tools / "output" / "USB-Stick"]:
            if (s / "EFI" / "BOOT" / "BOOTX64.EFI").is_file():
                self.system = s
                break

    def program(self):
        """The program this folder belongs to: the nearest folder with .c files."""
        for d in [self.folder, *self.folder.parents]:
            if d.is_dir() and any(d.glob("*.c")):
                return d
            if d in (self.repository, self.sdk):
                break
        return None


def load(path):
    """One of Colibri's own tools as a Python module (without leaving __pycache__ behind)."""
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location(path.stem, str(path))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


# --- Suggestions while typing ----------------------------------------------------
def flags_text(place, program):
    """The same compiler settings as in build.py, one per line."""
    near = place.sdk_is_near            # relative: the program can be moved and shared together with the SDK
    include = os.path.relpath(place.sdk / "include", program) if near else str(place.sdk / "include")
    flags = [f for f in load(place.tools / "build.py").APP_FLAGS[1:] if not f.startswith("-I")]
    return "\n".join([FLAGS_MARK] + flags + ["-I" + include]) + "\n"


def flags_state(place, program):
    """ "ok", "old" (ours, but the SDK has moved) or "none" """
    own = program / FLAGS_FILE
    if own.is_file() and own.read_text(encoding="utf-8").startswith(FLAGS_MARK):
        return "ok" if own.read_text(encoding="utf-8") == flags_text(place, program) else "old"
    for d in [program, *program.parents]:
        if any((d / f).exists() for f in (FLAGS_FILE, ".clangd", "compile_commands.json")):
            return "ok"                 # somebody's own setup: leave it alone
    return "none"


def write_suggestions(place, program):
    (program / FLAGS_FILE).write_text(flags_text(place, program), encoding="utf-8")


# --- A new program -----------------------------------------------------------------
def internal_name(name):
    """ "My Game" -> "mygame" (ä -> a): folder names in /apps are small letters and digits """
    plain = unicodedata.normalize("NFD", name.lower())
    return "".join(c for c in plain if c in "abcdefghijklmnopqrstuvwxyz0123456789")


def new_program(place, name):
    name = " ".join(name.split())
    app = internal_name(name)
    if not re.fullmatch(r"[\w -]+", name) or not re.match(r"[a-z]", app) or len(app) > 24:
        stop("Please choose another name: letters, digits, spaces and -, starting with a letter, not too long.")
    program = place.folder / app
    if program.exists():
        stop('There is already a program "%s" here. Please choose another name.' % app)
    template = next((t for t in sorted(place.sdk.glob("template/*/")) + sorted(place.sdk.glob("vorlage/*/"))
                     if any(t.glob("*.c"))), None)       # (the SDK zip of 0.1.0 calls it "vorlage")
    if not template:
        stop("The SDK has no template: %s" % place.sdk)
    old_name = (template / "name.txt").read_text(encoding="utf-8").strip()
    shutil.copytree(template, program, ignore=shutil.ignore_patterns(".*", "output", FLAGS_FILE))
    (program / (template.name + ".c")).rename(program / (app + ".c"))
    for f in list(program.glob("*.c")) + [program / "name.txt"]:
        text = f.read_text(encoding="utf-8").replace(old_name, name).replace(template.name, app)
        # the template's first lines say how to copy it: that is done now
        text = re.sub(r"a template for your own Colibri program\.\s+Copy this folder.*?build\.py\"\. ",
                      "a Colibri program.\n   ", text, flags=re.S)
        f.write_text(text, encoding="utf-8")
    write_suggestions(place, program)
    print(program / (app + ".c"))


# --- Building ------------------------------------------------------------------------
def link(target, name):
    name.parent.mkdir(parents=True, exist_ok=True)
    if name.is_symlink():
        name.unlink()
    name.symlink_to(target, target_is_directory=target.is_dir())


def clickable(line, program):
    """The linker names no line: find one, so that its mistakes land in the Problems list too."""
    m = re.match(r"ld\.lld: error: (.*)", line)
    if not m:
        return line
    symbol = re.search(r"symbol: (\w+)", m.group(1))
    sources = sorted(program.glob("*.c"))
    for f in sources if symbol else []:
        for n, text in enumerate(f.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            hit = re.search(r"\b%s\b" % symbol.group(1), text)
            if hit:
                return "%s:%d:%d: error: %s" % (f, n, hit.start() + 1, m.group(1))
    return "%s:1:1: error: %s" % (sources[0], m.group(1))


def build(place, program):
    """Build one program with Colibri's build.py. -> (internal name, its folder as it goes onto the stick)"""
    app = internal_name(program.name)
    tools = load(place.tools / "build.py")
    if not app:
        stop("The folder name needs letters or digits: %s" % program.name)
    if not shutil.which("clang"):
        stop("The compiler is missing. Install it with:  xcode-select --install")
    if not os.path.exists(tools.LLD):
        stop("The linker is missing. Install it with:  brew install lld")
    if (program / "icon.png").exists() and not importlib.util.find_spec("PIL"):
        stop("Reading icon.png needs Pillow. Install it with:  python3 -m pip install pillow")
    workshop = Path(tempfile.gettempdir()) / ("colibri-%s-%08x" % (app, zlib.crc32(str(program).encode())))
    workshop.mkdir(exist_ok=True)
    lock = open(workshop / "lock", "w")          # one build of the same program at a time
    fcntl.flock(lock, fcntl.LOCK_EX)
    link(place.tools / "build.py", workshop / "build.py")
    link(place.sdk, workshop / "sdk")
    link(program, workshop / "apps" / app)
    stick = workshop / "output" / "USB-Stick" / "COLIBRI"
    shutil.rmtree(stick, ignore_errors=True)
    print("Building %s ..." % app)
    p = subprocess.Popen([sys.executable, "-Bu", "-c",
                          "import sys; sys.path.insert(0, sys.argv[1]); import build; build.build_apps(build.build_sdk())",
                          str(workshop)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                         env=dict(os.environ, COLIBRI_PREINSTALL="1"))   # a package is also installed, for "run"
    for line in p.stdout:
        line = line.replace(str(workshop / "apps" / app), str(program)).replace(str(workshop / "sdk"), str(place.sdk))
        if not re.match(r"  (App|Package) ", line):
            print(clickable(line.rstrip("\n"), program))
    p.wait()
    made = next((d for d in (stick / "APPS" / app.upper(), stick / "SYSTEM" / "CORE" / app.upper())
                 if any(d.glob("*.app"))), None)
    if p.returncode or not made:
        print("\nNot built. The mistakes are in the Problems list: click one to jump to it.")
        sys.exit(1)
    result = program / "output"
    result.mkdir(exist_ok=True)
    package = stick / "DESKTOP" / (app.upper() + ".COLIBRI")
    if package.exists():
        shutil.copy(package, result)
        print("Done: %s  (double-click it in Colibri to install)" % (result / package.name))
    else:
        shutil.rmtree(result / made.name, ignore_errors=True)
        shutil.copytree(made, result / made.name)
        print("Done: %s  (belongs in COLIBRI/APPS on the stick)" % (result / made.name))
    return app, made


# --- The test PC ---------------------------------------------------------------------------
def settings_db():
    """A settings file that says "the first setup is done" (format: kernel/prefs.c)."""
    key = b"system.setup_done"
    entry = bytes([len(key)]) + key + b"\x01" + struct.pack("<Hq", 8, 1)
    return b"CLBPREFS" + struct.pack("<IIII", 1, 1, len(entry), zlib.crc32(entry)) + entry


def run(place, program, script=None):
    if not place.system:
        stop("The test PC needs Colibri OS itself: a folder with EFI and COLIBRI in it.\n"
             + ("Build it once:  python3 build.py   (in %s)" % place.repository if place.repository else
                "Download the Colibri OS zip, unpack it and choose that folder (setting colibri.systemFolder)."))
    qemu = load(place.tools / "tools" / "run.py")
    if not os.path.exists(qemu.QEMU) or not os.path.exists(qemu.FIRMWARE):
        stop("The test PC (QEMU) is missing. Install it with:  brew install qemu")
    app, made = build(place, program)
    for s in (signal.SIGTERM, signal.SIGHUP):    # the task was stopped: still clean up below
        signal.signal(s, lambda *_: sys.exit(2))
    pc = Path(tempfile.mkdtemp(prefix="colibri-pc-"))
    try:
        link(place.tools / "tools" / "run.py", pc / "tools" / "run.py")
        stick = pc / "output" / "USB-Stick"      # a copy without the big Nvidia driver (QEMU has no such card)
        shutil.copytree(place.system, stick, ignore=shutil.ignore_patterns("NVIDIA", ".DS_Store"))
        system = stick / "COLIBRI" / "SYSTEM"
        home = stick / made.relative_to(made.parents[2])
        shutil.rmtree(home, ignore_errors=True)
        shutil.copytree(made, home)
        (system / "settings.db").write_bytes(settings_db())
        start = "/%s/%s" % (home.relative_to(stick / "COLIBRI").as_posix().lower(), next(home.glob("*.app")).name)
        (system / "autostart.txt").write_text(start.replace("//", "/") + "\n", encoding="utf-8")
        print("Starting the test PC. Your program opens by itself. To end it, close the window.", flush=True)
        subprocess.run([sys.executable, "-B", str(pc / "tools" / "run.py")] + ([script] if script else []),
                       env=dict(os.environ, COLIBRI_USB="1"))    # else Colibri says "No keyboard" until a key is pressed
        log = pc / "build.nosync" / "kernel-log.txt"
        if log.exists():
            print("\nWhat the test PC wrote (your printf is in here too):\n")
            print(log.read_text(encoding="utf-8", errors="replace"))
    finally:
        shutil.rmtree(pc, ignore_errors=True)


def main():
    p = argparse.ArgumentParser(usage=__doc__)
    p.add_argument("what", choices=["new", "suggestions", "build", "run", "find"])
    p.add_argument("args", nargs="+")
    p.add_argument("--sdk")
    p.add_argument("--system")
    p.add_argument("--script", help="run without a window, following a script (see tools/run.py)")
    a = p.parse_args()
    place = Place(a.args[-1], a.sdk, a.system)
    program = place.program()
    if a.what == "new":
        if len(a.args) != 2:
            stop('Use it like this:  new "My Game" FOLDER')
        return new_program(place, a.args[0])
    if a.what == "find":
        return print(json.dumps({
            "sdk": str(place.sdk),
            "apps": str(place.repository / "apps") if place.repository else None,
            "program": str(program) if program else None,
            "system": str(place.system) if place.system else None,
            "suggestions": flags_state(place, program) if program else None}))
    if not program:
        stop("There is no program here (a folder with a .c file): %s" % place.folder)
    if a.what == "suggestions":
        write_suggestions(place, program)
    elif a.what == "build":
        build(place, program)
    else:
        run(place, program, a.script)


if __name__ == "__main__":
    main()
