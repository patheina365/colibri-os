#!/usr/bin/env python3
"""GTK for Colibri's Linux programs: makes the folder the GTK runtime (runtimes/gtk) is packed from.

    python3 tools/prepare_gtk.py

  extern.nosync/linux-dl/debian/gtk -> the GTK runtime: GTK 3 and what desktop programs for Linux draw and write
      with (cairo, pango, harfbuzz, fontconfig, gdk-pixbuf, atk, dbus ...). Every GTK program uses it, Firefox
      too; each library is here once. What Linux Base (glib, the C++ library, zlib) and X11 (libX11, freetype,
      libpng ...) bring is not here again.
      Fonts: fontconfig looks in /system/fonts, Colibri's own fonts (no second copy of them).
      File types: the shared-mime-info database (usr/share/mime), made by tools/mime_db.py: GTK tells
      images apart with it.

The packages come from Debian 13 (trixie), like Linux Base's and X11's, checked the same way (prepare_x11.py)."""
import os, shutil, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import prepare_x11 as px
import mime_db

GTK = """libgtk-3-0t64 libgdk-pixbuf-2.0-0 libgdk-pixbuf2.0-common libcairo2 libcairo-gobject2 libpango-1.0-0
libpangocairo-1.0-0 libpangoft2-1.0-0 libharfbuzz0b libgraphite2-3 libfribidi0 libthai0 libthai-data libdatrie1
libfontconfig1 fontconfig-config libexpat1 libatk1.0-0t64 libatk-bridge2.0-0t64 libatspi2.0-0t64 at-spi2-common
libdbus-1-3 libsystemd0 libcap2 liblzma5 libudev1 libcups2t64 libavahi-client3 libavahi-common3
libavahi-common-data libgnutls30t64 libgmp10 libhogweed6t64 libnettle8t64 libidn2-0 libunistring5 libp11-kit0
libtasn1-6 libcolord2 liblcms2-2 libcloudproviders0 libjpeg62-turbo libtiff6 libdeflate0 libjbig0 liblerc4
libwebp7 libsharpyuv0 libx11-xcb1 libxcb-render0 libxcb-shm0 libxcomposite1 libxdamage1 libxinerama1
libpci3""".split()
MIME = ["shared-mime-info"]                                     # (only its descriptions: tools/mime_db.py)

# fontconfig: Colibri's fonts instead of Debian's DejaVu package (which fontconfig-config would bring along)
FONTS_CONF = """<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <dir>/system/fonts</dir>
  <cachedir>/tmp/fontconfig</cachedir>
</fontconfig>
"""


def main():
    pk = px.packages()
    root, out = os.path.join(px.DL, "root-gtk"), os.path.join(px.DL, "gtk")
    shutil.rmtree(root, ignore_errors=True)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(root)
    px.fetch(pk, GTK + MIME, root)
    px.libraries(root, out)
    for sub in ("etc/fonts", "usr/share/fontconfig"):              # fontconfig's settings (conf.d: links, copied)
        src = os.path.join(root, sub)
        for base, dirs, files in os.walk(src):
            for f in files:
                full = os.path.join(base, f)
                if os.path.islink(full) and os.readlink(full).startswith("/"):   # (a link meant inside the system)
                    full = os.path.join(root, os.readlink(full).lstrip("/"))
                if os.path.exists(full):
                    px.copy(full, os.path.join(out, sub, os.path.relpath(os.path.join(base, f), src)))
    open(os.path.join(out, "etc", "fonts", "conf.d", "05-colibri.conf"), "w").write(FONTS_CONF)
    for sub in ("usr/share/libthai",):                             # data some libraries read
        src = os.path.join(root, sub)
        if os.path.isdir(src):
            shutil.copytree(src, os.path.join(out, sub))
    mime_db.main(os.path.join(root, "usr", "share", "mime", "packages"), os.path.join(out, "usr", "share", "mime"))
    px.licences(root, GTK + MIME, out)
    n = sum(len(f) for _, _, f in os.walk(out))
    size = sum(os.path.getsize(os.path.join(b, f)) for b, _, fs in os.walk(out) for f in fs)
    print("%-12s %d files, %.1f MB -> %s" % ("gtk", n, size / 1e6, out))


if __name__ == "__main__":
    main()
