#!/usr/bin/env python3
"""Firefox for Colibri: makes the folder the Firefox runtime (runtimes/firefox) is packed from.

    python3 tools/prepare_firefox.py

The real, unchanged Firefox ESR for Linux from Mozilla runs on Colibri's Linux layer, like Java and Python.
  extern.nosync/linux-dl/firefox/firefox-<v>.tar.xz   Mozilla's build, checked against Mozilla's SHA512SUMS
  extern.nosync/linux-dl/firefox/colibri               what the runtime is packed from:
      firefox/                      Mozilla's files (without the updater and crash reporter: Colibri updates
                                    Firefox as a runtime, and there is nowhere to send crash reports to)
      bin/firefox                   starts it: the Terminal's "firefox" (runtimes/firefox/launcher.c)
Only Firefox's own files: the libraries it needs come from the runtimes it needs (runtime.json): Linux Base
(glib, the C++ library), X11, GTK (GTK 3, cairo, pango, fontconfig, dbus) and Sound (ALSA, PulseAudio's library)."""
import hashlib, os, shutil, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import prepare_x11 as px                                       # (where the downloads lie)

VERSION = "153.9.0esr"
LANG = "de"
MOZ = "https://download-installer.cdn.mozilla.net/pub/firefox/releases/%s/" % VERSION
TOP = os.path.join(px.HERE, "extern.nosync", "linux-dl", "firefox")
OUT = os.path.join(TOP, "colibri")

LEAVE_OUT = ("updater", "updater.ini", "update-settings.ini", "crashreporter", "crashhelper", "pingsender",
             "precomplete", "removed-files", "firefox-bin.sig", "firefox.sig", "libxul.so.sig")

# Firefox's own settings for Colibri ("policies", the way companies set up Firefox): it is updated as a
# runtime, not by itself; nothing is sent to Mozilla on its own. Its windows get Colibri's title bar
# (the tabs not in it: Firefox's own buttons would sit next to Colibri's). The page cache is in memory (256 MB),
# not in the profile: on a USB stick every cached picture would be one more file to save, and saving was slow;
# the open tabs are noted every minute instead of every 15 s, for the same reason. Protected music and videos
# (EME) are allowed: Firefox fetches Google's Widevine module itself on the person's PC (none of it is packed here)
POLICIES = """{
  "policies": {
    "DisableAppUpdate": true,
    "EncryptedMediaExtensions": {"Enabled": true},
    "DisableTelemetry": true,
    "DisableDefaultBrowserAgent": true,
    "DontCheckDefaultBrowser": true,
    "OverrideFirstRunPage": "",
    "OverridePostUpdatePage": "",
    "Preferences": {
      "browser.tabs.inTitlebar": {"Value": 0, "Status": "default"},
      "browser.cache.disk.enable": {"Value": false, "Status": "default"},
      "browser.cache.memory.enable": {"Value": true, "Status": "default"},
      "browser.cache.memory.capacity": {"Value": 262144, "Status": "default"},
      "browser.sessionstore.interval": {"Value": 60000, "Status": "default"}
    }
  }
}
"""



def mozilla():
    """Mozilla's build: downloaded once, checked against SHA512SUMS (fetched over HTTPS from Mozilla)"""
    name = "firefox-%s.tar.xz" % VERSION
    path = os.path.join(TOP, name)
    sums = os.path.join(TOP, "SHA512SUMS")
    os.makedirs(TOP, exist_ok=True)
    if not os.path.exists(sums):
        px.urllib.request.urlretrieve(MOZ + "SHA512SUMS", sums)
    want = "linux-x86_64/%s/%s" % (LANG, name)
    digest = [l.split()[0] for l in open(sums) if l.split()[1:] == [want]]
    if not digest:
        sys.exit("SHA512SUMS has no " + want)
    if not os.path.exists(path):
        px.urllib.request.urlretrieve(MOZ + want, path)
    if hashlib.sha512(open(path, "rb").read()).hexdigest() != digest[0]:
        sys.exit(name + " does not match Mozilla's SHA512SUMS: delete it and run again")
    return path


def build_launcher():
    """bin/firefox: runtimes/firefox/launcher.c, placed anywhere (PIE), no C library: hands over to firefox-bin"""
    obj = os.path.join(TOP, "launcher.o")
    os.makedirs(os.path.join(OUT, "bin"), exist_ok=True)
    subprocess.run([px.LLVM + "clang", "--target=x86_64-linux-gnu", "-O2", "-fPIE", "-ffreestanding", "-fno-stack-protector",
                    "-c", os.path.join(px.HERE, "runtimes", "firefox", "launcher.c"), "-o", obj], check=True)
    subprocess.run([px.LLD, "-pie", "--no-dynamic-linker", "-z", "noexecstack", "-e", "_start",
                    "-o", os.path.join(OUT, "bin", "firefox"), obj], check=True)
    os.remove(obj)


def main():
    tar = mozilla()
    shutil.rmtree(OUT, ignore_errors=True)
    os.makedirs(OUT)
    subprocess.run(["tar", "-xJf", tar, "-C", OUT], check=True)
    for n in LEAVE_OUT:
        p = os.path.join(OUT, "firefox", n)
        if os.path.isdir(p):
            shutil.rmtree(p)
        elif os.path.exists(p):
            os.remove(p)
    for base, dirs, files in os.walk(os.path.join(OUT, "firefox")):   # FAT has no links
        for f in files + dirs:
            full = os.path.join(base, f)
            if os.path.islink(full):
                real = os.path.realpath(full)
                os.remove(full)
                shutil.copyfile(real, full)
    os.makedirs(os.path.join(OUT, "firefox", "distribution"), exist_ok=True)
    open(os.path.join(OUT, "firefox", "distribution", "policies.json"), "w").write(POLICIES)
    build_launcher()
    shutil.copyfile(os.path.join(OUT, "firefox", "browser", "chrome", "icons", "default", "default128.png"),
                    os.path.join(px.HERE, "apps", "firefox", "icon.png"))   # the app's icon: Firefox's own (not in Git)

    n = sum(len(f) for _, _, f in os.walk(OUT))
    size = sum(os.path.getsize(os.path.join(b, f)) for b, _, fs in os.walk(OUT) for f in fs)
    print("firefox      %d files, %.1f MB -> %s" % (n, size / 1e6, OUT))


if __name__ == "__main__":
    main()
