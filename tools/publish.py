#!/usr/bin/env python3
"""Put the finished version into the public repository.

    python3 tools/publish.py
    python3 tools/publish.py --stick      only the branch "stick" again
    python3 tools/publish.py --packages   only the branches "package/<id>" again

Run it after tools/release.py. The public repository shows what is saved
(committed) here, as one commit per version, written under the GitHub
no-reply address. The history of this folder stays where it is.

The branch "stick" there holds what goes onto a USB stick, ready to copy: the two folders
EFI and COLIBRI with the apps to install. It is one commit that every version replaces, so the
repository does not grow by a whole system each time.

Every app and runtime that is not part of the system (apps/*/package.json, runtimes/*/runtime.json,
without "public": false) gets a branch "package/<id>" the same way: its signed .colibri file, a
README and info.json (what a catalogue -- the Pi -- reads: version, size, checksum, where to load it).
A file over 95 MB (Java) does not fit into a branch on GitHub: it is a download of the release, and
the branch says where. The README of the main page lists them by their "group".

Before anything is sent, every file of the source and of the downloads is searched
for the private words of this computer (name and address from git, home folder).
One hit stops it.
"""
import io, json, pathlib, re, shutil, subprocess, sys, tarfile, zipfile

from release import EXTRA, release_notes
import hashlib
import signing

ROOT = pathlib.Path(__file__).resolve().parent.parent
REPO = "colibri-os"
ABOUT = "Colibri OS - a 64-bit hobby operating system, written from scratch in C"


def out(*cmd, cwd=ROOT):
    return subprocess.run(cmd, cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


def find_private(name, data, words, runtime_words=None):
    """The private words in this file, also inside a ZIP. runtime_words: for the runtime packages in it
    (COLIBRI/SYSTEM/PACKAGES, the ones every Colibri has): checked like the runtimes themselves, see main()"""
    if data[:4] == b"PK\x03\x04":
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            return [hit for n in z.namelist()
                    for hit in find_private(f"{name}: {n}", z.read(n),
                                            runtime_words if runtime_words is not None and "/SYSTEM/PACKAGES/" in n else words)]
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

The runtimes every Colibri has (Firefox, Python, Java ...) are not on this branch (too big for it): Colibri
fetches each one when a program first needs it. The ZIP of the release has them all ready.

This is a hobby project: do not trust it with files you have no copy of. The source code and more help:
[main page](https://github.com/{repo}). The licences are in `COLIBRI/SYSTEM/licenses.txt`.
"""


GROUPS = ["Bird Office", "Tools", "Runtimes", "Tests"]           # their order on the main page (others after them)
IN_BRANCH = 95 << 20                                               # GitHub takes no file over 100 MB into a branch


def package_list(v):
    """The packages of this version that are shown: app or runtime, its description, its file."""
    build = ROOT / f"releases.nosync/build-{v}"
    found = []
    for kind, files, folder, desc in (("app", "output/USB-Stick/COLIBRI/DESKTOP/*.COLIBRI", "apps", "package.json"),
                                      ("runtime", "output/Runtimes/*.COLIBRI", "runtimes", "runtime.json")):
        for f in sorted(build.glob(files)):
            pid = f.stem.lower()
            d = build / folder / pid / desc
            if not d.exists():
                continue
            info = json.loads(d.read_text())
            if info.get("public") is False:
                continue
            if signing.check(str(f)) != 0:
                sys.exit(f"{f.name} is not signed with Colibri's key: nothing was published")
            found.append({"id": pid, "kind": kind, "file": f, "info": info, "group": info.get("group", "Other")})
    return found


def package_url(repo, v, p):
    if p["file"].stat().st_size > IN_BRANCH:
        return f"https://github.com/{repo}/releases/download/v{v}/{p['file'].name}"
    return f"https://github.com/{repo}/raw/package/{p['id']}/{p['file'].name}"


def packages_table(repo, v, pkgs):
    """The list on the main page: by group, each with its branch."""
    lines = []
    order = GROUPS + sorted({p["group"] for p in pkgs} - set(GROUPS))
    for g in order:
        mine = [p for p in pkgs if p["group"] == g]
        if not mine:
            continue
        lines += [f"### {g}", "", "| Package | Version | What it is | Size |", "|---|---|---|---|"]
        for p in mine:
            i = p["info"]
            what = i.get("description", "").split(". ")[0].rstrip(".")
            mb = p["file"].stat().st_size / (1 << 20)
            lines.append(f"| [{i['name']}](../../tree/package/{p['id']}) | {i['version']} | {what} | {mb:.1f} MB |")
        lines.append("")
    return "\n".join(lines)


def fill_readme(folder, repo, v, pkgs):
    readme = folder / "README.md"
    text = readme.read_text()
    a, b = text.find("<!-- packages -->"), text.find("<!-- /packages -->")
    if a >= 0 and b > a:
        readme.write_text(text[:a] + "<!-- packages -->\n" + packages_table(repo, v, pkgs) + text[b:])


PACKAGE_README = """# {name} {version}

{description}

- **Group:** {group}
- **Kind:** {kind}
- **Size:** {mb:.1f} MB
- **SHA-256:** `{sha}`
- **Signed** with Colibri's key: Colibri's installer checks it ("Checked by Colibri") and refuses it when
  anything in it was changed.
{needs}
## Install it

{how}

Put the file into `COLIBRI/DESKTOP` on the stick, or download it in Colibri, and double-click it.
The installer asks for your password. From Colibri {v}; back to the [main page](https://github.com/{repo}).
"""


def put_packages(v, repo, user, pkgs):
    """A branch "package/<id>" for each: one commit that every version replaces."""
    for p in pkgs:
        i, f = p["info"], p["file"]
        folder = ROOT / "releases.nosync/public-packages" / p["id"]
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        data = f.read_bytes()
        url = package_url(repo, v, p)
        in_branch = len(data) <= IN_BRANCH
        if in_branch:
            shutil.copy(f, folder)
        needs = i.get("needs", [])
        meta = {"id": p["id"], "name": i["name"], "version": i["version"], "group": p["group"], "kind": p["kind"],
                "description": i.get("description", ""), "size": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                "signed": True, "needs": needs, "file": f.name, "url": url, "colibri": v}
        (folder / "info.json").write_text(json.dumps(meta, indent=2, ensure_ascii=False) + "\n")
        (folder / "README.md").write_text(PACKAGE_README.format(
            name=i["name"], version=i["version"], description=i.get("description", ""), group=p["group"],
            kind="runtime (for other programs)" if p["kind"] == "runtime" else "app", mb=len(data) / (1 << 20),
            sha=meta["sha256"], v=v, repo=repo,
            needs=f"- **Needs first:** {', '.join(needs)}\n" if needs else "",
            how=f"The file is here: [{f.name}]({f.name})." if in_branch else
                f"The file is too big for a branch: download it from the release, [{f.name}]({url})."))
        out("git", "init", "-q", "-b", f"package/{p['id']}", cwd=folder)
        as_public(folder, user)
        out("git", "config", "core.autocrlf", "false", cwd=folder)
        out("git", "add", "-A", "-f", ".", cwd=folder)
        out("git", "commit", "-q", "-m", f"{i['name']} {i['version']} (Colibri {v})", cwd=folder)
        out("git", "push", "-q", "--force", f"https://github.com/{repo}.git", f"package/{p['id']}", cwd=folder)
        print(f"  package/{p['id']}: {i['name']} {i['version']}" + ("" if in_branch else " (the file: in the release)"))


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
    shutil.rmtree(folder / "COLIBRI/SYSTEM/PACKAGES", ignore_errors=True)   # (Firefox, Java: over GitHub's 100 MB a file;
                                                        #  without them Colibri fetches each runtime when it is first needed)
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
    pkgs = package_list(v)
    runtimes = [p["file"] for p in pkgs if p["kind"] == "runtime"]   # (Java is too big for a branch: in the release)

    words = [out("git", "config", "user.email"), out("git", "config", "user.name"), str(pathlib.Path.home())]
    hits = []
    with tarfile.open(fileobj=io.BytesIO(source)) as t:
        for m in t.getmembers():
            if m.isfile():
                hits += find_private(m.name, t.extractfile(m).read(), words)
    for d in downloads:
        hits += find_private(d.name, d.read_bytes(), words, words[:1] + words[2:])
    for d in runtimes:          # Java, Python ...: other people's unchanged builds. Their credits name other
        hits += find_private(d.name, d.read_bytes(), words[:1] + words[2:])   # people with the same first name:
                                # the address and the home folder are looked for, not the bare name
    if hits:
        sys.exit("Private words found, nothing was published:\n  " + "\n  ".join(hits))
    print("no private words in the source and", len(downloads) + len(runtimes), "downloads")

    user = json.loads(out("gh", "api", "user"))
    repo = f"{user['login']}/{REPO}"
    if sys.argv[1:] == ["--stick"]:
        return put_stick(v, repo, user, downloads)
    if sys.argv[1:] == ["--packages"]:
        return put_packages(v, repo, user, pkgs)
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
    fill_readme(copy, repo, v, pkgs)
    as_public(copy, user)
    out("git", "add", "-A", "-f", ".", cwd=copy)
    if not new and out("git", "tag", "-l", tag, cwd=copy):     # (this version's source is out already: stopped later last time)
        print(f"the source of {v} is public already: on with the release")
    elif out("git", "status", "--porcelain", cwd=copy):
        out("git", "commit", "-q", "-m", f"Colibri {v}\n\nCo-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>", cwd=copy)
        out("git", "tag", "-a", tag, "-m", f"Colibri {v}", cwd=copy)
        if words[0] in out("git", "log", "--format=%ae %ce", cwd=copy) + out("git", "cat-file", "-p", tag, cwd=copy):
            sys.exit("The private address is in the commit, nothing was published")
        if new:
            out("gh", "repo", "create", repo, "--public", "--description", ABOUT)
        out("git", "push", "-q", "-u", "origin", "main", tag, cwd=copy)
    if subprocess.run(["gh", "release", "view", tag, "--repo", repo], capture_output=True).returncode != 0:
        r = subprocess.run(["gh", "release", "create", tag, *map(str, downloads + runtimes), "--repo", repo, "--title",
                            f"Colibri {v}", "--notes", release_notes(v)], capture_output=True, text=True)
        if r.returncode:
            sys.exit("GitHub did not take the release: " + (r.stderr or r.stdout).strip()[-400:])
    print(f"version {v} is public: https://github.com/{repo}")
    put_stick(v, repo, user, downloads)
    put_packages(v, repo, user, pkgs)


if __name__ == "__main__":
    main()
