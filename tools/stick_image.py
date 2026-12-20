#!/usr/bin/env python3
"""Make a real FAT32 stick image (a file) from output/USB-Stick -- for testing
saving to the stick in QEMU:

    python3 tools/stick_image.py /path/stick.img
    COLIBRI_DISK=/path/stick.img python3 tools/run.py script.txt
    python3 tools/stick_image.py --big /path/stick.img      # 2.3 GB (STICK_MB=6000: bigger), 32 KB clusters (like a real stick)
    python3 tools/stick_image.py --check /path/stick.img    # macOS disk check + list files

Uses macOS hdiutil (mounts the image for a moment, not visible in Finder)."""
import os, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STICK = os.path.join(ROOT, "output", "USB-Stick")


def run(*cmd):
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


def attach(img, mount):
    out = run("hdiutil", "attach", "-imagekey", "diskimage-class=CRawDiskImage",
              *([] if mount else ["-nomount"]), "-nobrowse", img)
    disk = re.search(r"(/dev/disk\d+)\s", out).group(1)
    part = re.search(r"(/dev/disk\d+s1)\s", out).group(1)
    vol = re.search(r"(/Volumes/.*)", out)
    return disk, part, vol.group(1).strip() if vol else None


def make(img, big=False):
    """big: 2.3 GB with 32 KB clusters like a real stick -- reads of 32 KB at once"""
    with tempfile.TemporaryDirectory() as tmp:
        dmg = os.path.join(tmp, "s.dmg")
        run("hdiutil", "create", "-size", (os.environ.get("STICK_MB", "2300") + "m") if big else "200m", "-fs", "MS-DOS FAT32", "-volname", "COLTEST",
            "-layout", "MBRSPUD", dmg)
        if big:
            disk, part, _ = attach(dmg, False)
            try:
                run("newfs_msdos", "-F", "32", "-c", "64", "-v", "COLTEST", part)
            finally:
                run("hdiutil", "detach", disk)
        out = run("hdiutil", "attach", "-nobrowse", dmg)
        vol = re.search(r"(/Volumes/.*)", out).group(1).strip()
        try:
            subprocess.run(["cp", "-RX", STICK + "/", vol + "/"], check=True)
        finally:
            run("hdiutil", "detach", vol)
        if os.path.exists(img):
            os.remove(img)
        run("hdiutil", "convert", dmg, "-format", "UDTO", "-o", img)
        if os.path.exists(img + ".cdr"):
            os.rename(img + ".cdr", img)
    print("Stick image:", img)


def check(img):
    disk, part, _ = attach(img, False)
    try:
        r = subprocess.run(["fsck_msdos", "-n", part], capture_output=True, text=True)
        print(r.stdout + r.stderr)
        run("diskutil", "mount", "readOnly", part)
        vol = re.search(r"Mount Point:\s*(\S.*)", run("diskutil", "info", part)).group(1).strip()
        for base, dirs, files in os.walk(os.path.join(vol, "COLIBRI")):
            if "fonts" in base:
                continue
            for f in dirs:
                print(f"  folder  {os.path.join(base, f)[len(vol):]}")
            for f in files:
                if f.startswith("._"):
                    continue
                p = os.path.join(base, f)
                print(f"{os.path.getsize(p):8d}  {p[len(vol):]}")
    finally:
        run("hdiutil", "detach", disk)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--check":
        check(sys.argv[2])
    elif len(sys.argv) == 3 and sys.argv[1] == "--big":
        make(sys.argv[2], True)
    elif len(sys.argv) == 2:
        make(sys.argv[1])
    else:
        print(__doc__)
