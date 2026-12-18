"""Signing packages (.colibri) with Colibri's key: build.py signs every package it makes when the key is
here, tools/release.py needs it. The secret key never goes into the project, GitHub or a release:
    ~/.colibri/package-signing.key      32 random bytes (python3 tools/signing.py new makes it once; keep a
                                        copy somewhere safe: without it no new package can be signed)
    sdk/lib/sign.c                      the public key, which every Colibri checks packages with
    python3 tools/signing.py check FILE   says whether a package is signed with it"""
import os, subprocess, sys
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEY = os.path.expanduser(os.environ.get("COLIBRI_SIGNING_KEY", "~/.colibri/package-signing.key"))
TOOL = os.path.join(HERE, "build.nosync", "tools", "pkgsign")


def tool():
    src = [os.path.join(HERE, "tools", "pkgsign.c"), os.path.join(HERE, "crypto", "monocypher.c"), os.path.join(HERE, "crypto", "monocypher-ed25519.c")]
    if not os.path.exists(TOOL) or any(os.path.getmtime(s) > os.path.getmtime(TOOL) for s in src):
        os.makedirs(os.path.dirname(TOOL), exist_ok=True)
        subprocess.run(["clang", "-O2", "-w", "-I" + os.path.join(HERE, "crypto"), "-o", TOOL] + src, check=True)
    return TOOL


def have_key():
    return os.path.exists(KEY)


def public_key():
    return subprocess.run([tool(), "public", KEY], capture_output=True, text=True, check=True).stdout.strip()


def built_in_key():
    import re
    return re.search(r'PACKAGE_KEY\[\] = "([0-9a-f]{64})"', open(os.path.join(HERE, "sdk", "lib", "sign.c")).read()).group(1)


def sign(path):
    """Signs the package at path (in place). The key must be the one built into Colibri."""
    subprocess.run([tool(), "sign", KEY, path], check=True)


def check(path):
    """0 = signed with Colibri's key, 1 = not signed, 2 = signed, but changed since"""
    return subprocess.run([tool(), "check", built_in_key(), path]).returncode


if __name__ == "__main__":
    if sys.argv[1:] == ["new"]:
        if have_key():
            sys.exit("%s is there already: a new key would make every Colibri refuse the packages signed with it" % KEY)
        os.makedirs(os.path.dirname(KEY), mode=0o700, exist_ok=True)
        fd = os.open(KEY, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        os.write(fd, os.urandom(32))
        os.close(fd)
        print("new key:", KEY)
        print("public key (into sdk/lib/sign.c):", public_key())
    elif len(sys.argv) == 3 and sys.argv[1] == "check":
        print(["signed with Colibri's key", "not signed", "SIGNED, BUT CHANGED SINCE"][check(sys.argv[2])])
    else:
        print(__doc__)
