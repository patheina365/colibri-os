#!/usr/bin/env python3
"""Sound for Colibri's Linux programs: makes the folder the "Linux Sound" runtime (runtimes/sound) is packed from.

    python3 tools/prepare_sound.py

  extern.nosync/linux-dl/debian/sound -> libasound.so.2 (ALSA's library, Debian's alsa-lib) with its settings
      (usr/share/alsa), and libpulse.so.0 + libpulse-simple.so.0 from apulse: PulseAudio's library for programs
      that speak PulseAudio (Firefox ...), made on top of ALSA, so no sound server has to run.
      Every one of them ends in the kernel's /dev/snd (kernel/sound.c), where all programs are mixed.
  etc/asound.conf (ours, runtimes/sound/asound.conf): "default" converts what a program plays (rate,
      sample format) to what the kernel takes.

The packages come from Debian 13 (trixie), like Linux Base and X11, checked against Debian's SHA256 (prepare_x11.py)."""
import os, shutil, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from prepare_x11 import DL, HERE, packages, fetch, copy, libraries, licences      # (one way to fetch, for every runtime)

SOUND = "libasound2t64 libasound2-data apulse".split()      # (glib, which apulse needs, comes with Linux Base)
TOOLS = "alsa-utils".split()          # only for tests (aplay, speaker-test): not packed


def main():
    pk = packages()
    root, out = os.path.join(DL, "root-sound"), os.path.join(DL, "sound")
    shutil.rmtree(root, ignore_errors=True)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(root)
    fetch(pk, SOUND, root)
    libraries(root, out)
    apulse = os.path.join(root, "usr", "lib", "x86_64-linux-gnu", "apulse")
    for n in ("libpulse.so.0", "libpulse-simple.so.0"):        # (apulse keeps them aside; here they are the system's)
        copy(os.path.join(apulse, n), os.path.join(out, "lib", "x86_64-linux-gnu", n))
    alsa = os.path.join(root, "usr", "share", "alsa")
    for base, dirs, files in os.walk(alsa):
        for f in files:
            full = os.path.join(base, f)
            if os.path.exists(full):
                copy(full, os.path.join(out, "usr", "share", "alsa", os.path.relpath(full, alsa)))
    copy(os.path.join(HERE, "runtimes", "sound", "asound.conf"), os.path.join(out, "etc", "asound.conf"))
    licences(root, SOUND, out)
    tools = os.path.join(DL, "root-sound-tools")
    shutil.rmtree(tools, ignore_errors=True)
    os.makedirs(tools)
    fetch(pk, TOOLS, tools)
    n = sum(len(f) for _, _, f in os.walk(out))
    size = sum(os.path.getsize(os.path.join(b, f)) for b, _, fs in os.walk(out) for f in fs)
    print("sound        %d files, %.1f MB -> %s" % (n, size / 1e6, out))


if __name__ == "__main__":
    main()
