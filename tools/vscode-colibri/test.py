#!/usr/bin/env python3
"""
Test the extension without VS Code:

    python3 tools/vscode-colibri/test.py           snippets, new program, mistakes, package, extension.js
    python3 tools/vscode-colibri/test.py --qemu    also start a new program in the test PC (half a minute)

Everything runs from the packed .vsix, unpacked outside the repository: like on a computer
that has nothing but the extension. The snippets are put where their description says
("Place: ..."), into the program that the snippet colibri-program makes.
"""

import json
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from xml.dom import minidom

import make_vsix

JSC = "/System/Library/Frameworks/JavaScriptCore.framework/Versions/Current/Helpers/jsc"
# the place named in a snippet -> the piece of colibri-program after which it goes
PLACES = {
    "inside draw()": "<cursor>",
    "inside any braces": "<cursor>",
    "in main(), below c_window_open": "return 1;\n",
    "in main(), below the EV_CLOSE line": "/* the red button */\n",
}


def check(ok, what, details=""):
    print("  %s  %s" % ("ok    " if ok else "FAILED", what))
    if not ok:
        sys.exit(details)


def typed(snippet):
    """What VS Code puts into the file when nothing is changed; <cursor> is the end ($0)."""
    text = "\n".join(snippet["body"]) + "\n"
    defaults = dict(re.findall(r"\$\{(\d+):([^}]*)\}", text))
    text = re.sub(r"\$\{(\d+):([^}]*)\}", lambda m: defaults[m.group(1)], text)
    text = text.replace("$0", "<cursor>")
    return re.sub(r"\$(\d+)", lambda m: defaults[m.group(1)], text)


def main():
    work = Path(tempfile.mkdtemp(prefix="colibri-vscode-test-"))
    package = make_vsix.make(work)

    print("Package")
    with zipfile.ZipFile(package) as z:
        check(z.testzip() is None, "%s can be unpacked" % package.name)
        z.extractall(work / "unpacked")
    inside = work / "unpacked" / "extension"
    for f in ("[Content_Types].xml", "extension.vsixmanifest"):
        minidom.parse(str(work / "unpacked" / f))
    info = json.loads((inside / "package.json").read_text(encoding="utf-8"))
    snippets = json.loads((inside / "snippets.json").read_text(encoding="utf-8"))
    check((inside / info["main"]).is_file() and all((inside / s["path"]).is_file() for s in info["contributes"]["snippets"]),
          "the files that package.json names are there")
    mistake = re.compile(info["contributes"]["problemMatchers"][0]["pattern"]["regexp"])

    def tool(*args):
        r = subprocess.run([sys.executable, "-B", str(inside / "colibri_tool.py"), *map(str, args)], capture_output=True, text=True)
        return r.returncode, r.stdout + r.stderr

    def build(name, text):
        program = work / name
        program.mkdir()
        (program / (name + ".c")).write_text(text.replace("<cursor>", ""), encoding="utf-8")
        return tool("build", program)

    print("Snippets")
    whole = typed(next(s for s in snippets.values() if s["prefix"] == "colibri-program"))
    together = whole
    for s in snippets.values():
        place = re.search(r"Place: (.*)\.$", s["description"]).group(1)
        if place == "an empty file":
            text = typed(s)
        else:
            after = PLACES[place]
            check(after in whole, "%s: its place exists" % s["prefix"])
            text = whole.replace(after, after + typed(s), 1)
            together = together.replace(after, after + typed(s), 1)
        code, output = build(s["prefix"].replace("-", ""), text)
        check(code == 0 and "warning" not in output, s["prefix"] + " builds without a warning", output)
    code, output = build("together", together)
    check(code == 0 and "warning" not in output, "all of them in one program", output)

    print("New Program")
    (work / "programs").mkdir()
    code, output = tool("new", "My Test-Game 2", work / "programs")
    program = Path(output.strip()).parent
    check(code == 0 and program.name == "mytestgame2" and (program / "mytestgame2.c").is_file(), "is created", output)
    source = (program / "mytestgame2.c").read_text(encoding="utf-8")
    check("My App" not in source and "myapp" not in source and "Copy this folder" not in source, "has its own name everywhere", source)
    code, output = tool("build", program)
    check(code == 0 and "warning" not in output and (program / "output" / "MYTESTGAME2" / "MyTestGame2.app").is_file(), "builds", output)
    check(tool("new", "My Test-Game 2", work / "programs")[0] == 2, "does not overwrite a program that is there")
    check(all(tool("new", bad, work / "programs")[0] == 2 for bad in ('a"b', "../up", "123", "ß")), "refuses names that do not work")
    r = subprocess.run(["clangd", "--check=" + str(program / "mytestgame2.c")], capture_output=True, text=True)
    # (its exit code also counts failed refactorings, which do not matter here)
    check("compile_flags.txt" in r.stderr and not re.search(r"\] Line \d+: ", r.stderr), "clangd finds the SDK and has nothing to complain about", r.stderr)

    print("Mistakes")
    for name, text, line in (("typo", "#include <colibri.h>\nint main(void) {\n    c_notfy(\"x\");\n}\n", 3),
                             ("nowhere", "#include <colibri.h>\nint gone(void);\nint main(void) { return gone(); }\n", 2)):
        code, output = build(name, text)
        hits = [m.groups() for m in map(mistake.match, output.splitlines()) if m]
        check(code == 1 and [(h[0], int(h[1]), h[3]) for h in hits] == [(str(work / name / (name + ".c")), line, "error")],
              "%s: on the right line in the Problems list" % name, output)

    print("extension.js")
    r = subprocess.run([JSC, str(make_vsix.HERE / "test_extension.js"), "--", str(inside), str(program / "mytestgame2.c")],
                       capture_output=True, text=True)
    print(r.stdout, end="")
    check(r.returncode == 0 and "FAILED" not in r.stdout and "all checked" in r.stdout, "works with a pretend VS Code", r.stderr)

    if "--qemu" in sys.argv:
        print("Test PC")
        script = work / "script.txt"
        picture = work / "screen.png"
        script.write_text("15000 shot %s\n16000 end\n" % picture)
        code, output = tool("run", program, "--script", script, "--system", make_vsix.ROOT / "output" / "USB-Stick")
        check(code == 0 and output.count("Program mytestgame2") == 1 and "Program mytestgame2 started" in output, "the new program runs in it", output)
        print("  screenshot: %s" % picture)
    print("All good.")


if __name__ == "__main__":
    main()
