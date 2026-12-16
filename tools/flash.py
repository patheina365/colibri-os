#!/usr/bin/env python3
"""flash.py -- put Colibri on a USB stick or SD card (macOS and Linux).

The same file is in Colibri Lite and in Colibri OS: it looks at the project it is in.

    python3 tools/flash.py                  list the sticks and cards it could use
    python3 tools/flash.py pc               erase a stick and put the PC version on it
    python3 tools/flash.py pi5              Colibri Lite: an SD card / stick for the Raspberry Pi 5
    python3 tools/flash.py pc --update      a new version onto a Colibri stick, keeping its data
    python3 tools/flash.py pc --image f.img the same into a disk image file (to try it safely)

Build first (python3 build.py, or build.py pi5). Before anything is erased it shows the
disk (name, size, what is on it) and you type its name (e.g. disk4 or sdb) to go on.
It only offers external disks, never the computer's own, and nothing over 1 TB.
After copying it reads every file back and compares it.

--update erases nothing. It copies the new system and leaves everything else: users,
passwords, settings, documents. Colibri Lite: only the parts that are never encrypted
(the start files and /system/bin, /system/core, the signed list), so an encrypted device
does not see foreign files and lock down. Files that hold settings are only added when
missing."""
import filecmp, json, os, plistlib, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LITE = os.path.exists(os.path.join(ROOT, "kernel", "nls.c"))
NAME = "Colibri Lite" if LITE else "Colibri OS"
LABEL = "COLIBRILITE" if LITE else "COLIBRI"          # the volume name (FAT32: at most 11 letters)
TARGETS = {"pc": "output/USB-Stick"}
if LITE:
    TARGETS["pi5"] = "output/Pi5-SD"
MAX_SIZE = 1000 * 1000 * 1000 * 1000                  # 1 TB: bigger is surely not a stick

# --update, Colibri Lite: what may be replaced on a device that may be encrypted
LITE_UPDATE = ("EFI/", "COLIBRI/SYSTEM/BIN/", "COLIBRI/SYSTEM/CORE/", "COLIBRI/SYSTEM/MANIFEST.TXT",
               "COLIBRI/SYSTEM/KERNEL.SYM")


def say(*a):
    print(*a, flush=True)


def stop(text):
    sys.exit("flash: " + text)


def run(*cmd, check=True):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if check and r.returncode:
        stop("%s failed:\n%s" % (" ".join(cmd), (r.stderr or r.stdout).strip()))
    return r.stdout


def size_text(n):
    for unit in ("B", "KB", "MB", "GB", "TB"):
        if n < 1000 or unit == "TB":
            return ("%.1f %s" % (n, unit)) if unit != "B" else "%d B" % n
        n /= 1000.0


def version():
    try:
        return open(os.path.join(ROOT, "VERSION")).read().strip()
    except OSError:
        return "?"


# ---------------------------------------------------------------- the disks

def disks_mac():
    out = plistlib.loads(subprocess.run(["diskutil", "list", "-plist", "external", "physical"],
                                        capture_output=True).stdout or b"<plist><dict/></plist>")
    found = []
    for d in out.get("AllDisksAndPartitions", []):
        info = plistlib.loads(subprocess.run(["diskutil", "info", "-plist", d["DeviceIdentifier"]],
                                             capture_output=True).stdout)
        vols = [p.get("VolumeName") for p in d.get("Partitions", []) if p.get("VolumeName")]
        found.append({"id": d["DeviceIdentifier"], "dev": "/dev/" + d["DeviceIdentifier"],
                      "name": info.get("MediaName", "?"), "size": info.get("TotalSize", d.get("Size", 0)),
                      "internal": info.get("Internal", False), "bus": info.get("BusProtocol", "?"),
                      "volumes": vols})
    return found


def disks_linux():
    out = json.loads(run("lsblk", "-J", "-b", "-o", "NAME,SIZE,MODEL,RM,TRAN,TYPE,LABEL,MOUNTPOINT"))
    found = []
    for d in out.get("blockdevices", []):
        if d.get("type") != "disk" or not (d.get("rm") in (True, "1", 1) or d.get("tran") == "usb"):
            continue
        vols = [c.get("label") or c.get("name") for c in d.get("children", []) or []]
        found.append({"id": d["name"], "dev": "/dev/" + d["name"], "name": (d.get("model") or "?").strip(),
                      "size": int(d.get("size") or 0), "internal": False, "bus": d.get("tran") or "?",
                      "volumes": vols})
    return found


def disks():
    if sys.platform == "darwin":
        return disks_mac()
    if sys.platform.startswith("linux"):
        return disks_linux()
    stop("only macOS and Linux for now (on Windows: copy the output folder onto a FAT32 stick by hand)")


def show(d):
    vols = ", ".join(v for v in d["volumes"] if v) or "no volume"
    return "%-8s %-28s %10s   %s   (%s)" % (d["id"], d["name"][:28], size_text(d["size"]), vols, d["bus"])


def pick(confirm):
    found = [d for d in disks() if not d["internal"] and 0 < d["size"] <= MAX_SIZE]
    if not found:
        stop("no stick or card found -- plugged in? (only external disks up to 1 TB are offered)")
    say("Sticks and cards:")
    for d in found:
        say("  " + show(d))
    if confirm:
        name = confirm
    else:
        try:
            name = input("Which one? Type its name (e.g. %s), or Enter to stop: " % found[0]["id"]).strip()
        except EOFError:
            name = ""
    name = name.replace("/dev/", "")
    for d in found:
        if d["id"] == name:
            return d
    stop("nothing done" if not name else "%s is not in the list" % name)


# ---------------------------------------------------------------- erase and mount

def erase_mac(d):
    run("diskutil", "unmountDisk", d["dev"], check=False)
    run("diskutil", "eraseDisk", "FAT32", LABEL, "MBRFormat", d["dev"])
    for line in run("diskutil", "list", d["dev"]).splitlines():
        m = re.search(r"(%ss\d+)$" % d["id"], line.strip())
        if m and LABEL in line:
            return "/dev/" + m.group(1)
    return d["dev"] + "s1"


def mount_mac(part):
    info = plistlib.loads(subprocess.run(["diskutil", "info", "-plist", part], capture_output=True).stdout)
    if not info.get("MountPoint"):
        run("diskutil", "mount", part)
        info = plistlib.loads(subprocess.run(["diskutil", "info", "-plist", part], capture_output=True).stdout)
    if not info.get("MountPoint"):
        stop("could not open %s" % part)
    return info["MountPoint"]


def need_root():
    if os.geteuid() != 0:
        stop("on Linux this needs root: sudo python3 tools/flash.py ...")


def erase_linux(d):
    need_root()
    for c in run("lsblk", "-ln", "-o", "NAME", d["dev"]).split()[1:]:
        run("umount", "/dev/" + c, check=False)
    run("wipefs", "-a", d["dev"])
    subprocess.run(["sfdisk", d["dev"]], input="label: dos\n,,c,*\n", text=True, check=True,
                   capture_output=True)
    run("partprobe", d["dev"], check=False)
    part = d["dev"] + ("p1" if d["id"][-1].isdigit() else "1")
    run("mkfs.vfat", "-F", "32", "-n", LABEL, part)
    return part


def mount_linux(part):
    need_root()
    mp = tempfile.mkdtemp(prefix="colibri-flash-")
    run("mount", part, mp)
    return mp


def first_partition(d):
    if sys.platform == "darwin":
        return d["dev"] + "s1"
    return d["dev"] + ("p1" if d["id"][-1].isdigit() else "1")


# ---------------------------------------------------------------- copy

def files_of(src):
    out = []
    for base, dirs, names in os.walk(src):
        dirs.sort()
        for n in sorted(names):
            if n.startswith("."):
                continue
            full = os.path.join(base, n)
            out.append(os.path.relpath(full, src).replace(os.sep, "/"))
    return out


def find_on_stick(root, rel):
    """FAT ignores upper/lower case: find the file as it is already spelled on the stick"""
    cur = root
    for part in rel.split("/"):
        if not os.path.isdir(cur):
            return os.path.join(root, rel)
        match = [e for e in os.listdir(cur) if e.lower() == part.lower()]
        cur = os.path.join(cur, match[0] if match else part)
    return cur


copied = set()


def copy(src, dst, update):
    todo = files_of(src)
    done = kept = 0
    copied.clear()
    for rel in todo:
        target = find_on_stick(dst, rel) if update else os.path.join(dst, rel)
        if update and os.path.exists(target):
            if LITE and "/" in rel and not rel.upper().startswith(LITE_UPDATE):
                kept += 1
                continue
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(os.path.join(src, rel), "rb") as a, open(target + ".new", "wb") as b:
            b.write(a.read())
            b.flush()
            os.fsync(b.fileno())
        os.replace(target + ".new", target)
        copied.add(rel)
        done += 1
    return todo, done, kept


def drop_old_packages(src, dst):
    """--update, Colibri OS: app packages the new version no longer brings (e.g. one
    that was renamed) leave the shared desktop folder. Only *.colibri there: the
    users' own files are in COLIBRI/USERS and are never touched."""
    rel = "COLIBRI/DESKTOP"
    have = find_on_stick(dst, rel)
    if not os.path.isdir(have):
        return []
    new = {n.upper() for n in os.listdir(os.path.join(src, rel))} if os.path.isdir(os.path.join(src, rel)) else set()
    gone = []
    for n in os.listdir(have):
        if n.lower().endswith(".colibri") and not n.startswith("._") and n.upper() not in new:
            os.remove(os.path.join(have, n))
            gone.append(n)
    return gone


def check(src, dst, todo):
    bad = []
    for rel in todo:
        target = find_on_stick(dst, rel)
        if not os.path.exists(target):
            bad.append(rel)
        elif not filecmp.cmp(os.path.join(src, rel), target, shallow=False):
            bad.append(rel)
    return bad


def clean_mac_files(dst):
    for base, dirs, names in os.walk(dst):
        for n in names:
            if n.startswith("._"):
                os.remove(os.path.join(base, n))
    for junk in (".fseventsd", ".Spotlight-V100", ".Trashes"):
        p = os.path.join(dst, junk)
        if os.path.isdir(p):
            subprocess.run(["rm", "-rf", p], capture_output=True)   # macOS may keep some: harmless


# ---------------------------------------------------------------- main

def main():
    args = sys.argv[1:]
    if args in ([], ["list"]):
        say("%s %s -- targets: %s" % (NAME, version(), ", ".join(TARGETS)))
        for d in disks():
            if not d["internal"]:
                say("  " + show(d))
        return
    if args[0] not in TARGETS:
        stop("what? %s (see the top of tools/flash.py)" % " | ".join(TARGETS))
    src = os.path.join(ROOT, TARGETS[args[0]])
    update = "--update" in args
    confirm = image = None
    if "--confirm" in args:
        confirm = args[args.index("--confirm") + 1]
    if "--image" in args:
        image = os.path.abspath(args[args.index("--image") + 1])
    if not os.path.isdir(src) or not files_of(src):
        stop("%s is empty -- build first: python3 build.py%s" % (TARGETS[args[0]], " pi5" if args[0] == "pi5" else ""))

    say("%s %s, %s version: %d files from %s" % (NAME, version(), args[0], len(files_of(src)), TARGETS[args[0]]))
    if image:                                      # a disk image file: safe to try everything
        if sys.platform != "darwin":
            stop("--image works on macOS only")
        if not os.path.exists(image):
            with open(image, "wb") as f:
                f.truncate(300 * 1024 * 1024)
        out = run("hdiutil", "attach", "-imagekey", "diskimage-class=CRawDiskImage", "-nomount", "-nobrowse", image)
        dev = re.search(r"(/dev/disk\d+)\s", out).group(1)
        d = {"id": dev[5:], "dev": dev, "name": "image " + os.path.basename(image), "size": os.path.getsize(image),
             "internal": False, "bus": "image", "volumes": []}
    else:
        d = pick(confirm)

    say("")
    if update:
        say("Update: %s -- nothing is erased, your data stays." % show(d))
    else:
        say("ERASE: %s" % show(d))
        say("Everything on it is deleted. It becomes %s (FAT32)." % LABEL)
    if not image:
        try:
            again = confirm or input("Type %s again to go on: " % d["id"]).strip()
        except EOFError:
            again = ""
        if again.replace("/dev/", "") != d["id"]:
            stop("nothing done")

    try:
        if update:
            part = first_partition(d)
            mp = mount_mac(part) if sys.platform == "darwin" else mount_linux(part)
            if not any(e.lower() in ("colibri", "efi", "kernel_2712.img") for e in os.listdir(mp)):
                stop("this is no Colibri stick -- without --update it is erased and made new")
        else:
            say("Erasing ...")
            part = erase_mac(d) if sys.platform == "darwin" else erase_linux(d)
            mp = mount_mac(part) if sys.platform == "darwin" else mount_linux(part)
        say("Copying ...")
        todo, done, kept = copy(src, mp, update)
        if update and not LITE:
            for n in drop_old_packages(src, mp):
                say("Removed the old package %s (the new version no longer has it)." % n)
        if sys.platform == "darwin":
            clean_mac_files(mp)
        os.sync()
        bad = check(src, mp, [r for r in todo if not (update and LITE and "/" in r and not r.upper().startswith(LITE_UPDATE)
                                                       and r not in copied)])
        if bad:
            stop("%d files are not right on the stick: %s -- try another stick" % (len(bad), ", ".join(bad[:5])))
        say("Copied %d files, all read back and the same.%s" % (done, " Kept %d of yours." % kept if kept else ""))
    finally:
        if sys.platform == "darwin":
            run("diskutil", "eject", d["dev"], check=False) if not image else run("hdiutil", "detach", d["dev"], check=False)
        else:
            run("sync", check=False)
            for c in run("lsblk", "-ln", "-o", "MOUNTPOINT", d["dev"], check=False).split():
                run("umount", c, check=False)
    say("Done. %s" % ("The image is ready: " + image if image else "You can pull it out now."))


if __name__ == "__main__":
    main()
