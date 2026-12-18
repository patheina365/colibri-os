# The runtime "python"

CPython 3.13 for Linux (x86-64, musl) from [python-build-standalone](https://github.com/astral-sh/python-build-standalone)
(the builds `uv` and others use), unchanged except for what Colibri has no use for.

1. Download `cpython-3.13.18+20261215-x86_64-unknown-linux-musl-install_only.tar.gz` and `SHA256SUMS` from
   the release `20261215` into `extern.nosync/linux-dl/python/` and compare the checksum
   (`shasum -a 256`).
2. `python3 tools/prepare_python.py` makes `extern.nosync/linux-dl/python/colibri`: without debug
   information, Tk/Tcl, IDLE, the C headers and the test suite (pip stays: `python3 -m pip install --user NAME`).
3. `python3 build.py` packs it as `output/Runtimes/PYTHON.COLIBRI` (it needs the runtime "linux").

Licence: the PSF licence (Python) and the licences of the libraries in it: `lib/python3.13/LICENSE.txt`
in the runtime.
