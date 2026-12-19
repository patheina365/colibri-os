#!/usr/bin/env python3
"""Make a new Colibri version.

    python3 tools/release.py small     0.2.0.3 -> 0.2.0.4  (at 10: 0.2.0.9 -> 0.2.1.0)
    python3 tools/release.py medium    0.2.0.3 -> 0.2.1.0
    python3 tools/release.py big       0.2.0.3 -> 0.3.0.0
    python3 tools/release.py 1.0.0.0   an exact number (the first real version)

Four numbers: first = the first real version, then big,
medium, small changes. Ten small ones make a medium one.

1. writes the number into VERSION and kernel/base.h
2. saves only VERSION, base.h, CHANGELOG.md and RELEASE-NOTES.md, then builds a clean copy of what is saved
   in releases.nosync/build-<version> (other sessions' half-done work stays out)
3. zips the finished stick contents (system only) to releases.nosync/Colibri-<version>.zip;
   the apps to install (PowerBird, PageBird, CountBird, SSH, Streamer) go up as their own files
4. makes a git commit and a tag v<version>
5. pushes to GitHub (the repository this folder belongs to) and puts the ZIP up as a release

Write the "Was ist neu" entry in CHANGELOG.md (German, for the owner) and the same in English in
RELEASE-NOTES.md (what GitHub shows on the release) before running it.
tools/publish.py then puts the finished version into the public repository.
"""
import json, pathlib, re, shutil, subprocess, sys, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
# The stick gets only the system. These apps are their own downloads
# (attached to the release); test packages (testvirus, crashtest) stay out.
EXTRA = ("POWERBIRD.COLIBRI", "PAGEBIRD.COLIBRI", "COUNTBIRD.COLIBRI", "SSH.COLIBRI", "STREAMER.COLIBRI")


def run(*cmd):
    subprocess.run(cmd, cwd=ROOT, check=True)


def release_notes(v):
    """What RELEASE-NOTES.md (English) says about this version: the text of the GitHub release."""
    notes = (ROOT / "RELEASE-NOTES.md").read_text().split(f"## {v}", 1)[1].split("\n## ", 1)[0]
    return notes.partition("\n")[2].strip() or f"Colibri {v}"


def check_app_versions():
    """Every app with a package has its own number ("version" in package.json). Whoever
    changes the app counts it up; here we stop when someone forgot."""
    def git(*cmd):
        return subprocess.run(["git", *cmd], cwd=ROOT, capture_output=True, text=True).stdout
    last, forgotten = git("describe", "--tags", "--abbrev=0", "--match", "v*").strip(), []
    for package in sorted(ROOT.glob("apps/*/package.json")):
        folder = package.parent.relative_to(ROOT).as_posix()
        old = git("show", f"{last}:{folder}/package.json")
        new = git("show", f"HEAD:{folder}/package.json")        # what is saved: that is what gets built
        changed = git("diff", "--name-only", last, "HEAD", "--", folder).split()
        shelf = ("group", "public")                     # where it is listed changes nothing in the app
        if old and new and changed == [f"{folder}/package.json"] and \
           {k: v for k, v in json.loads(old).items() if k not in shelf} == {k: v for k, v in json.loads(new).items() if k not in shelf}:
            continue
        if old and new and changed and json.loads(old)["version"] == json.loads(new)["version"]:
            forgotten.append(f"  {folder}: still {json.loads(new)['version']}")
    if forgotten:
        sys.exit(f"Changed since {last}, but the number in package.json was not counted up:\n" + "\n".join(forgotten))


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: release.py small | medium | big | X.Y.Z.W")
    cur = [int(x) for x in (ROOT / "VERSION").read_text().strip().split(".")]
    cur = (cur + [0, 0, 0, 0])[:4]
    what = sys.argv[1]
    if what == "small":
        cur[3] += 1
        if cur[3] >= 10: cur[2] += 1; cur[3] = 0
    elif what == "medium":
        cur[2] += 1; cur[3] = 0
    elif what == "big":
        cur[1] += 1; cur[2] = cur[3] = 0
    elif re.fullmatch(r"\d+\.\d+\.\d+\.\d+", what):
        cur = [int(x) for x in what.split(".")]
    else:
        sys.exit("usage: release.py small | medium | big | X.Y.Z.W")
    v = ".".join(str(x) for x in cur)
    for notes in ("CHANGELOG.md", "RELEASE-NOTES.md"):
        if not (ROOT / notes).exists() or f"## {v}" not in (ROOT / notes).read_text():
            sys.exit(f"{notes} has no '## {v}' entry yet")

    check_app_versions()

    (ROOT / "VERSION").write_text(v + "\n")
    base = ROOT / "kernel/base.h"
    base.write_text(re.sub(r'#define VERSION "[^"]*"', f'#define VERSION "{v}"', base.read_text(), count=1))

    # Other sessions may have half-done work in this folder: save only the
    # version files, and build from a clean copy of exactly what is saved.
    run("git", "add", "VERSION", "kernel/base.h", "CHANGELOG.md", "RELEASE-NOTES.md")
    run("git", "commit", "-q", "-m", f"Colibri {v}\n\nCo-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>",
        "--", "VERSION", "kernel/base.h", "CHANGELOG.md", "RELEASE-NOTES.md")
    out = ROOT / "releases.nosync"
    out.mkdir(exist_ok=True)
    clean = out / f"build-{v}"
    if clean.exists():
        shutil.rmtree(clean)
    clean.mkdir()
    subprocess.run(f'git archive HEAD | tar -x -C "{clean}"', shell=True, check=True, cwd=ROOT)
    (clean / "extern.nosync").symlink_to(ROOT / "extern.nosync")
    subprocess.run([sys.executable, "build.py"], check=True, cwd=clean)

    zpath = out / f"Colibri-{v}.zip"
    stick = clean / "output/USB-Stick"
    extras = []
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(stick.rglob("*")):
            if not f.is_file() or f.name.startswith("._") or f.name == ".DS_Store":
                continue
            if "FIRMWARE" in [x.upper() for x in f.relative_to(stick).parts[:-1]]:
                continue        # Nvidia's firmware: their licence, never in a public release
            if f.parent.name.upper() == "DESKTOP" and f.parent.parent.name.upper() == "COLIBRI":
                if f.name.upper() in EXTRA:
                    extras.append(str(f))
                continue
            z.write(f, f.relative_to(stick))
    with zipfile.ZipFile(zpath) as z:
        if any("/FIRMWARE/" in n.upper() for n in z.namelist()):
            sys.exit("Nvidia firmware ended up in the ZIP -- stopping before anything is published")
    print("stick contents:", zpath, "+", len(extras), "apps to install")

    run("git", "tag", "-a", f"v{v}", "-m", f"Colibri {v}")
    run("git", "push", "-q", "origin", "main", f"v{v}")
    run("gh", "release", "create", f"v{v}", str(zpath), *extras, "--title", f"Colibri {v}", "--notes", release_notes(v))
    print(f"version {v} done and on GitHub")


if __name__ == "__main__":
    main()
