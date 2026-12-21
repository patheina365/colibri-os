"""Media (FFmpeg) for Colibri's Linux programs: makes the folder the Media runtime (runtimes/media) is packed from.

    python3 tools/prepare_media.py

  extern.nosync/linux-dl/debian/media -> FFmpeg's libraries (libavcodec, libavutil, libswresample ...) and the
      codec libraries they are built with (dav1d, vpx, opus, x264 ...). Firefox plays AAC sound and H.264 video
      with them (YouTube), and so can every other program (video players, Python's av ...). Only what Linux Base,
      X11 and GTK do not bring already: each library is here once.

The packages come from Debian 13 (trixie), like the other runtimes', checked the same way (prepare_x11.py).
Which packages: FFmpeg's libraries and everything they need, worked out from Debian's own package list, less
what the other runtimes have and less the C library (glibc, in Linux Base's glibc part)."""
import os, re, shutil, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import prepare_x11 as px
import prepare_gtk as pg

WANT = ["libavcodec61", "libavutil59", "libswresample5", "libavformat61", "libswscale8"]
# Linux Base, X11 and GTK list these too, but GTK is made slim (only what GTK programs were seen to open) and X11
# is not always there: FFmpeg needs them, so they come here as well -- each only if no runtime that is always
# installed has it already (OTHERS: looked up in the finished packages)
SLIMMED = """libdrm2 liblzma5 libgnutls30t64 libnettle8t64 libhogweed6t64 libgmp10 libidn2-0 libunistring5 libp11-kit0
libtasn1-6 libffi8 liblcms2-2 libwebp7 libwebpmux3 libsharpyuv0 libbrotli1 libssl3t64""".split()
OTHERS = ["LINUX", "GTK", "SOUND"]
# never here: the C library and what every runtime has under it, programs and data of the system
NEVER = set("""libc6 libgcc-s1 libstdc++6 gcc-14-base debconf fontconfig shared-mime-info fonts-dejavu-core
fonts-dejavu-mono libgdk-pixbuf2.0-common libzvbi-common""".split())
# (the graphics card helpers -- VA-API, VDPAU, OpenCL, oneVPL -- are here although Colibri has no drivers for them
#  yet: FFmpeg's libraries are linked with them; without a driver they only say "none" and FFmpeg decodes itself)


def depends(pk, name):
    out = []
    for part in pk.get(name, {}).get("Depends", "").split(","):
        alt = part.split("|")[0].strip()
        n = re.split(r"[ (:]", alt)[0]
        if n:
            out.append(n)
    return out


def needed(pk):
    have = (set(px.BASE) | set(px.X11) | set(pg.GTK) | NEVER) - set(SLIMMED)
    seen, todo, out = set(), list(WANT), []
    while todo:
        n = todo.pop()
        if n in seen or n in have:
            continue
        seen.add(n)
        if n not in pk:
            continue
        out.append(n)
        todo += depends(pk, n)
    return sorted(out)


def in_other_runtimes():
    """the library names the always-installed runtimes have, from their finished packages (output/Runtimes);
    none yet (the first build): nothing is left out"""
    import zlib, struct
    names = set()
    for r in OTHERS:
        path = os.path.join(px.HERE, "output", "Runtimes", r + ".COLIBRI")
        if not os.path.exists(path):
            continue
        data = open(path, "rb").read()
        count = struct.unpack_from("<I", data, 12)[0]
        for i in range(count):
            name = data[448 + 128 * i: 448 + 128 * i + 104].split(b"\0")[0].decode("utf-8", "replace")
            names.add(os.path.basename(name))
    return names


def main():
    pk = px.packages()
    names = needed(pk)
    size = sum(int(pk[n].get("Size", 0)) for n in names)
    print("media     %d packages, %.1f MB to fetch" % (len(names), size / 1e6))
    root, out = os.path.join(px.DL, "root-media"), os.path.join(px.DL, "media")
    shutil.rmtree(root, ignore_errors=True)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(root)
    px.fetch(pk, names, root)
    px.libraries(root, out, skip=in_other_runtimes())
    n = sum(len(f) for _, _, f in os.walk(out))
    total = sum(os.path.getsize(os.path.join(b, x)) for b, _, fs in os.walk(out) for x in fs)
    print("media     %d files, %.1f MB -> %s" % (n, total / 1e6, out))


if __name__ == "__main__":
    main()
