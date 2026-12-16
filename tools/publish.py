#!/usr/bin/env python3
"""Put the finished version into the public repository.

    python3 tools/publish.py

Run it after tools/release.py. The public repository shows what is saved
(committed) here, as one commit per version, written under the GitHub
no-reply address. The history of this folder stays where it is.

Before anything is sent, every file of the source and of the downloads is searched
for the private words of this computer (name and address from git, home folder).
One hit stops it.
"""
import io, json, pathlib, re, shutil, subprocess, sys, tarfile, zipfile

from release import OFFICE, release_notes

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


def main():
    v = (ROOT / "VERSION").read_text().strip()
    tag = f"v{v}"
    source = subprocess.run(["git", "archive", "--format=tar", "HEAD"], cwd=ROOT, check=True, capture_output=True).stdout
    desktop = ROOT / f"releases.nosync/build-{v}/output/USB-Stick/COLIBRI/DESKTOP"
    downloads = [ROOT / f"releases.nosync/Colibri-{v}.zip"] + [desktop / n for n in OFFICE]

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
    out("git", "config", "user.name", user["login"], cwd=copy)
    out("git", "config", "user.email", f"{user['id']}+{user['login']}@users.noreply.github.com", cwd=copy)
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


if __name__ == "__main__":
    main()
