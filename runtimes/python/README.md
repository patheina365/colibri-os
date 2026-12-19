# The runtime "python"

CPython 3.13 for Linux (x86-64, glibc) from [python-build-standalone](https://github.com/astral-sh/python-build-standalone)
(the builds `uv` and others use), unchanged except for what Colibri has no use for. glibc, because the
ready-made packages on PyPI are built for it (pygame, numpy ...): `pip` finds a fitting one instead of trying
to build it from source.

1. Download `cpython-3.13.18+20261215-x86_64-unknown-linux-gnu-install_only.tar.gz` and `SHA256SUMS` from
   the release `20261215` into `extern.nosync/linux-dl/python/` and compare the checksum
   (`shasum -a 256`).
2. `python3 tools/prepare_python.py` makes `extern.nosync/linux-dl/python/colibri`: without debug
   information, Tk/Tcl, IDLE, the C headers and the test suite (pip stays: `python3 -m pip install --user NAME`).
   Its own `python3` sits at fixed low addresses, where Colibri's kernel lives; so `bin/python3` is our small
   `launcher.c` (2.7 KB, placed anywhere), which hands over to Python's library `lib/libpython3.13.so.1.0`.
   Built with clang and ld.lld (Homebrew's llvm and lld) against Linux Base's glibc.
3. `python3 build.py` packs it as `output/Runtimes/PYTHON.COLIBRI` (it needs the runtime "linux").
   `python` is a second name for `python3` (runtime.json "aliases", sdk/lib/command.c).

Packages go to `/documents/.local` (`--user`). A package with a window (pygame) needs SDL to draw into a
Colibri window, which is not there yet; `SDL_VIDEODRIVER=dummy` works without a window.

Licence: the PSF licence (Python) and the licences of the libraries in it: `lib/python3.13/LICENSE.txt`
in the runtime.
