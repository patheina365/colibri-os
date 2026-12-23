#!/usr/bin/env python3
"""Wayland and X11 for Colibri's Linux programs: makes the folders two runtimes are packed from.

    python3 tools/prepare_x11.py

  extern.nosync/linux-dl/debian/linux-extra  -> part of Linux Base (runtimes/linux): what every Linux program
      needs to talk to apps/wayland (libwayland-client, libxkbcommon) and the keyboard descriptions (xkb-data),
      and small building blocks many programs share: the C++ library, glib, zlib (BASE)
  extern.nosync/linux-dl/debian/x11          -> the X11 runtime (runtimes/x11): Xwayland, X11's libraries and
      xkbcomp, for programs that only speak X11 (Java Swing, older games ...). libgbm.so.1 there is ours
      (runtimes/x11/gbm.c): the real one would bring Mesa and LLVM (some 170 MB) for 3D that Colibri has not yet.

The packages come from Debian 13 (trixie), the same as Linux Base's glibc: Debian's package list is fetched over
HTTPS and every package is checked against the SHA256 in it. FAT has no links: links become real copies."""
import hashlib, lzma, os, re, shutil, subprocess, sys, tempfile, time, urllib.request

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DL = os.path.join(HERE, "extern.nosync", "linux-dl", "debian")
MIRROR = "https://deb.debian.org/debian/"
LLVM = "/opt/homebrew/opt/llvm/bin/"
LLD = "/opt/homebrew/bin/ld.lld"
GLIBC = os.path.join(HERE, "extern.nosync", "linux-dl", "glibc", "root", "usr", "lib", "x86_64-linux-gnu")

WAYLAND = "libwayland-client0 libwayland-cursor0 libwayland-egl1 libxkbcommon0 xkb-data libffi8".split()
# small building blocks many Linux programs need, once for all of them (in Linux Base): the C++ library,
# glib (GTK programs, apulse ...) and what glib needs, zlib, the OpenGL/Vulkan loaders, the X11 client
# libraries and the common drawing ones (FreeType, libpng, pixman ...)
BASE = """libstdc++6 libgcc-s1 libatomic1 libglib2.0-0t64 libpcre2-8-0 libmount1 libblkid1 libselinux1
zlib1g libglvnd0 libgl1 libglx0 libegl1 libgles2 libvulkan1
libx11-6 libx11-data libxau6 libxdmcp6 libxcb1 libxext6 libxfixes3 libxi6 libxrandr2 libxrender1 libxcursor1 libxss1
libxtst6 libice6 libsm6 libxt6t64 libxmu6 libxpm4 libxaw7 libuuid1
libepoxy0 libfreetype6 libpng16-16t64 libpixman-1-0 libzstd1 libbrotli1 libbz2-1.0
libgssapi-krb5-2 libkrb5-3 libk5crypto3 libkrb5support0 libkeyutils1 libcom-err2""".split()
# X11's own: only the X server (Xwayland) and what nothing else needs -- the libraries X11 programs use are
# in Linux Base (above), so GTK and Firefox run without this runtime
X11 = """xwayland xserver-common x11-xkb-utils x11-common libdecor-0-0 libdrm-common libdrm2 libfontenc1 libgcrypt20
libgpg-error0 libssl3t64 libtirpc-common libtirpc3t64 libxcvt0 libxfont2 libxkbfile1 libxshmfence1 libbrotli1
""".split()                                                     # (zlib: in Linux Base)


# Debian's security fixes come out in their own archive first (weeks before a point release): both lists are read,
# and of each package the newest version is taken
SECURITY = "https://security.debian.org/debian-security/"
LISTS = ((MIRROR, "trixie", "Packages.xz"), (MIRROR, "trixie-updates", "Packages-updates.xz"),
         (SECURITY, "trixie-security", "Packages-security.xz"))
LIST_MAX_AGE = 24 * 3600                                        # older: fetched again (else the fixes never come)


def _order(c):                                                  # dpkg: ~ first, then the end, letters, the rest
    return -1 if c == "~" else 0 if not c else ord(c) if c.isalpha() else ord(c) + 256


def _cmp_part(a, b):
    while a or b:
        i = j = 0
        while (i < len(a) and not a[i].isdigit()) or (j < len(b) and not b[j].isdigit()):
            ca = a[i] if i < len(a) and not a[i].isdigit() else ""
            cb = b[j] if j < len(b) and not b[j].isdigit() else ""
            if _order(ca) != _order(cb):
                return -1 if _order(ca) < _order(cb) else 1
            i += 1 if ca else 0
            j += 1 if cb else 0
        a, b = a[i:], b[j:]
        na = re.match(r"\d*", a).group()
        nb = re.match(r"\d*", b).group()
        if int(na or 0) != int(nb or 0):
            return -1 if int(na or 0) < int(nb or 0) else 1
        a, b = a[len(na):], b[len(nb):]
    return 0


def debian_version_cmp(x, y):
    """Debian's version order (epoch:upstream-revision, as dpkg compares them): -1, 0, 1"""
    def split(v):
        epoch, rest = (v.split(":", 1) if ":" in v else ("0", v))
        up, rev = (rest.rsplit("-", 1) if "-" in rest else (rest, "0"))
        return int(epoch or 0), up, rev
    ex, ux, rx = split(x)
    ey, uy, ry = split(y)
    if ex != ey:
        return -1 if ex < ey else 1
    return _cmp_part(ux, uy) or _cmp_part(rx, ry)


def packages():
    """Debian's list of packages: name -> fields (the newest of trixie, trixie-updates and trixie-security; each
    list checked against its archive's Release file, each package later against its SHA256)"""
    pk = {}
    os.makedirs(DL, exist_ok=True)
    for mirror, dist, name in LISTS:
        path = os.path.join(DL, name)
        if not os.path.exists(path) or time.time() - os.path.getmtime(path) > LIST_MAX_AGE:
            urllib.request.urlretrieve(mirror + "dists/%s/main/binary-amd64/Packages.xz" % dist, path)
        release = urllib.request.urlopen(mirror + "dists/%s/Release" % dist).read().decode()
        digest = hashlib.sha256(open(path, "rb").read()).hexdigest()
        if not re.search(r"^ %s\s+\d+ main/binary-amd64/Packages.xz$" % digest, release, re.M):
            os.remove(path)
            sys.exit("%s does not match Debian's Release file (it was just updated?): run again" % name)
        cur = {}
        for line in lzma.open(path, "rt", errors="replace"):
            if line == "\n":
                if "Package" in cur:
                    cur["_mirror"] = mirror
                    old = pk.get(cur["Package"])
                    if not old or debian_version_cmp(cur.get("Version", "0"), old.get("Version", "0")) > 0:
                        pk[cur["Package"]] = cur
                cur = {}
            elif line[0] not in " \t":
                k, _, v = line.partition(":")
                cur[k] = v.strip()
    return pk


def fetch(pk, names, root):
    """download (checked) and unpack the packages into root"""
    os.makedirs(os.path.join(DL, "deb"), exist_ok=True)
    for n in names:
        p = pk[n]
        deb = os.path.join(DL, "deb", os.path.basename(p["Filename"]))
        if not os.path.exists(deb) or hashlib.sha256(open(deb, "rb").read()).hexdigest() != p["SHA256"]:
            data = urllib.request.urlopen(p.get("_mirror", MIRROR) + p["Filename"]).read()
            if hashlib.sha256(data).hexdigest() != p["SHA256"]:
                sys.exit("checksum wrong: " + n)
            open(deb, "wb").write(data)
        with tempfile.TemporaryDirectory() as t:
            subprocess.run(["ar", "x", deb], cwd=t, check=True)
            data = [f for f in os.listdir(t) if f.startswith("data.tar")][0]
            subprocess.run(["tar", "-xf", os.path.join(t, data), "-C", root], check=True)


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)                                    # (follows links: FAT has none)


def libraries(root, out, skip=()):
    """every library once, under its "soname" (libX11.so.6, libbz2.so.1.0): the name programs ask for"""
    lib = os.path.join(root, "usr", "lib", "x86_64-linux-gnu")
    for n in sorted(os.listdir(lib)):
        full = os.path.join(lib, n)
        if ".so" not in n or os.path.islink(full) or not os.path.isfile(full):
            continue
        so = re.search(r"\(SONAME\)\s+Library soname: \[(.+)\]", subprocess.run([LLVM + "llvm-readelf", "-d", full],
                       capture_output=True, text=True).stdout)
        if so and so.group(1) not in skip:
            copy(full, os.path.join(out, "lib", "x86_64-linux-gnu", so.group(1)))


def licences(root, names, out):
    for n in names:
        c = os.path.join(root, "usr", "share", "doc", n, "copyright")
        if os.path.exists(c):
            copy(c, os.path.join(out, "copyright", n + ".txt"))


def build_gbm(out):
    obj = os.path.join(DL, "gbm.o")
    subprocess.run([LLVM + "clang", "--target=x86_64-linux-gnu", "-O2", "-fPIC", "-ffreestanding", "-fno-stack-protector",
                    "-c", os.path.join(HERE, "runtimes", "x11", "gbm.c"), "-o", obj], check=True)
    subprocess.run([LLD, "-shared", "-soname", "libgbm.so.1", "-o", os.path.join(out, "lib", "x86_64-linux-gnu", "libgbm.so.1"),
                    obj], check=True)
    os.remove(obj)


def main():
    pk = packages()
    for part, names in (("linux-extra", WAYLAND + BASE + ["vulkan-tools"]), ("x11", X11)):
        root, out = os.path.join(DL, "root-" + part), os.path.join(DL, part)
        shutil.rmtree(root, ignore_errors=True)
        shutil.rmtree(out, ignore_errors=True)
        os.makedirs(root)
        fetch(pk, names, root)
        if part == "linux-extra":
            libraries(root, out)
            for data in ("xkb", "locale"):              # keyboard layouts; Xlib's locale data (compose keys)
                top = os.path.join(root, "usr", "share", "X11", data)
                for base, dirs, files in os.walk(top, followlinks=True):
                    for f in files:
                        full = os.path.join(base, f)
                        if os.path.exists(full):
                            copy(full, os.path.join(out, "usr", "share", "X11", data, os.path.relpath(full, top)))
            for prog in ("vulkaninfo", "vkcube"):       # to try a graphics card's Vulkan driver
                copy(os.path.join(root, "usr", "bin", prog), os.path.join(out, "bin", prog))
        else:
            libraries(root, out, skip=("libgbm.so.1",))
            build_gbm(out)
            for prog in ("Xwayland", "xkbcomp"):
                copy(os.path.join(root, "usr", "bin", prog), os.path.join(out, "usr", "bin", prog))
            proto = os.path.join(root, "usr", "lib", "xorg", "protocol.txt")
            if os.path.exists(proto):
                copy(proto, os.path.join(out, "usr", "lib", "xorg", "protocol.txt"))
        licences(root, names, out)
        n = sum(len(f) for _, _, f in os.walk(out))
        size = sum(os.path.getsize(os.path.join(b, f)) for b, _, fs in os.walk(out) for f in fs)
        print("%-12s %d files, %.1f MB -> %s" % (part, n, size / 1e6, out))


if __name__ == "__main__":
    main()
