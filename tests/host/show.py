#!/usr/bin/env python3
"""Draws a file with the SDK's own code on the Mac (no Colibri needed), as a PNG:
    python3 tests/host/show.py pdf file.pdf 1 1.5 out.png        (page, scale)
    python3 tests/host/show.py shapes x 1 1 out.png
    python3 tests/host/show.py model file.stl 30 1 out.png         (turned by degrees, smooth edges)"""
import os, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(HERE, "tests", "host"))
from sources import build
env = dict(os.environ, FONTS=os.path.join(HERE, "system", "fonts"), ASAN_OPTIONS="detect_leaks=0")
sys.exit(subprocess.run([build("show", sanitize=bool(os.environ.get("SAN")))] + sys.argv[1:], env=env).returncode)
