#!/usr/bin/env python3
"""Put the finished version into the public repository.

    python3 tools/publish.py
    python3 tools/publish.py --stick      only the branch "stick" again

Run it after tools/release.py. The public repository shows what is saved
(committed) here, as one commit per version, written under the GitHub
no-reply address. The history of this folder stays where it is.

The branch "stick" there holds what goes onto a USB stick, ready to copy: the two folders
EFI and COLIBRI with the apps to install. It is one commit that every version replaces, so the
repository does not grow by a whole system each time.

Before anything is sent, every file of the source and of the downloads is searched
for the private words of this computer (name and address from git, home folder).
One hit stops it.
"""
import io, json, pathlib, re, shutil, subprocess, sys, tarfile, zipfile

from release import EXTRA, release_notes

ROOT = pathlib.Path(__file__).resolve().parent.parent
REPO = "colibri-os"
ABOUT = "Colibri OS - a 64-bit hobby operating system, written from scratch in C"


def out(*cmd, cwd=ROOT):
    return subprocess.run(cmd, cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


def find_private(name, data, words):
    """The private words in this file, also inside a ZIP."""
    if data[:4] == b"PK\x03\x04":
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            return [hit for n in z.namelist() for hit in find_private(f"{name}: {n}", z.read(n), words)]
    # only where a word begins: "ProtocolInterface" is nobody's name
    return [f"{name} contains {w!r}" for w in words
            if re.search(rb"(?<![a-z])" + re.escape(w.encode()), name.encode() + b"\n" + data, re.I)]


STICK_README = """# Colibri OS {v}: the stick

1. Download this page as a ZIP: the green button **Code**, then **Download ZIP**.
2. Take an empty USB stick, formatted as **FAT32**.
3. Copy the two folders **EFI** and **COLIBRI** from the ZIP onto it, at the top, not into another folder.
4. Switch off "Secure Boot" in the PC's firmware settings and pick the stick in its boot menu.

You need a PC with UEFI and an Intel or AMD 64-bit processor. Colibri runs from the stick; it changes
the drives of the PC only if you install it there.

**Use an empty stick, not one Colibri already ran from:** your files lie in the folder COLIBRI, and copying
over it can delete them (on a Mac, "Replace" does). A Colibri that is installed in a PC is updated like this:
start it, plug in the new stick, Settings > General.

This is a hobby project: do not trust it with files you have no copy of. The source code and more help:
[main page](https://github.com/{repo}). The licences are in `COLIBRI/SYSTEM/licenses.txt`.
"""


def as_public(cwd, user):
    """Commits there are written under the GitHub no-reply address."""
    out("git", "config", "user.name", user["login"], cwd=cwd)
    out("git", "config", "user.email", f"{user['id']}+{user['login']}@users.noreply.github.com", cwd=cwd)


def put_stick(v, repo, user, downloads):
    """The branch "stick": the release ZIP unpacked, and the apps to install on the desktop."""
    folder = ROOT / "releases.nosync/public-stick"
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir()
    with zipfile.ZipFile(downloads[0]) as z:
        z.extractall(folder)
    desktop = folder / "COLIBRI/DESKTOP"
    desktop.mkdir(exist_ok=True)
    for app in downloads[1:]:
        shutil.copy(app, desktop)
    (folder / "README.md").write_text(STICK_README.format(v=v, repo=repo))
    out("git", "init", "-q", "-b", "stick", cwd=folder)
    as_public(folder, user)
    out("git", "config", "core.autocrlf", "false", cwd=folder)
    out("git", "add", "-A", "-f", ".", cwd=folder)
    out("git", "commit", "-q", "-m", f"Colibri {v}: the stick", cwd=folder)
    out("git", "push", "-q", "--force", f"https://github.com/{repo}.git", "stick", cwd=folder)      # (only ever this branch)
    print(f"the stick of {v}: https://github.com/{repo}/tree/stick")


def main():
    v = (ROOT / "VERSION").read_text().strip()
    tag = f"v{v}"
    source = subprocess.run(["git", "archive", "--format=tar", "HEAD"], cwd=ROOT, check=True, capture_output=True).stdout
    desktop = ROOT / f"releases.nosync/build-{v}/output/USB-Stick/COLIBRI/DESKTOP"
    downloads = [ROOT / f"releases.nosync/Colibri-{v}.zip"] + [desktop / n for n in EXTRA]

    words = [out("git", "config", "user.email"), out("git", "config", "user.name"), str(pathlib.Path.home())]
    hits = []
    with tarfile.open(fileobj=io.BytesIO(source)) as t:
        for m in t.getmembers():
            if m.isfile():
                hits += find_private(m.name, t.extractfile(m).read(), words)
    for d in downloads:
        hits += find_private(d.name, d.read_bytes(), words)
    if hits:
        sys.exit("Private words found, nothing was published:\n  " + "\n  ".join(hits))
    print("no private words in the source and", len(downloads), "downloads")

    user = json.loads(out("gh", "api", "user"))
    repo = f"{user['login']}/{REPO}"
    if sys.argv[1:] == ["--stick"]:
        return put_stick(v, repo, user, downloads)
    copy = ROOT / "releases.nosync/public"
    shutil.rmtree(copy, ignore_errors=True)
    new = subprocess.run(["gh", "repo", "view", repo], capture_output=True).returncode != 0
    if new:
        copy.mkdir()
        out("git", "init", "-q", "-b", "main", cwd=copy)
        out("git", "remote", "add", "origin", f"https://github.com/{repo}.git", cwd=copy)
    else:
        out("gh", "repo", "clone", repo, str(copy))
        out("git", "rm", "-rqf", "--ignore-unmatch", ".", cwd=copy)
    with tarfile.open(fileobj=io.BytesIO(source)) as t:
        t.extractall(copy)
    as_public(copy, user)
    out("git", "add", "-A", "-f", ".", cwd=copy)
    out("git", "commit", "-q", "-m", f"Colibri {v}\n\nCo-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>", cwd=copy)
    out("git", "tag", "-a", tag, "-m", f"Colibri {v}", cwd=copy)
    if words[0] in out("git", "log", "--format=%ae %ce", cwd=copy) + out("git", "cat-file", "-p", tag, cwd=copy):
        sys.exit("The private address is in the commit, nothing was published")
    if new:
        out("gh", "repo", "create", repo, "--public", "--description", ABOUT)
    out("git", "push", "-q", "-u", "origin", "main", tag, cwd=copy)
    out("gh", "release", "create", tag, *map(str, downloads), "--repo", repo, "--title", f"Colibri {v}",
        "--notes", release_notes(v))
    print(f"version {v} is public: https://github.com/{repo}")
    put_stick(v, repo, user, downloads)


if __name__ == "__main__":
    main()
