#!/usr/bin/env python3
"""security_check.py -- which known security holes are in the code from others that Colibri ships?

    python3 tools/security_check.py            check, and write the list of parts (output/sbom.json)
    python3 tools/security_check.py --offline  only the list, ask nobody

1. The Debian packages the runtimes are made of (every .deb under extern.nosync/linux-dl): their source package
   and version, from Debian's package index, are asked at OSV.dev (the open database of security holes,
   https://osv.dev, ecosystem "Debian:13"). Only names and versions go out, nothing else.
2. The other parts (tools/third_party.json: BearSSL, QuickJS-ng, OpenBSD's WiFi driver, Firefox, Java ...)
   are listed with where to look; OSV.dev does not cover them as Debian packages.

A hole that is not published yet is in no database: this finds what is known, so it can be fixed quickly.
Fixes for Debian's packages come from Debian (a newer version: run the prepare_*.py again)."""
import glob, json, os, re, sys, urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from prepare_x11 import debian_version_cmp, DL as DEBIAN_DL      # (the same order Debian uses)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DL = os.path.join(ROOT, "extern.nosync", "linux-dl")
OSV = "https://api.osv.dev/v1"


def debian_packages():
    """{(source, version)}: every .deb we use, by its Debian source package"""
    import lzma
    index = {}
    for listname in ("Packages.xz", "Packages-updates.xz", "Packages-security.xz"):
      path = os.path.join(DEBIAN_DL, listname)
      if not os.path.exists(path):
          continue
      with lzma.open(path, "rt", encoding="utf-8", errors="replace") as f:
        for block in f.read().split("\n\n"):
            fields = dict(re.findall(r"^([A-Za-z-]+): (.*)$", block, re.M))
            if "Package" not in fields:
                continue
            src, ver = fields["Package"], fields.get("Version", "")
            if "Source" in fields:
                m = re.match(r"(\S+)(?: \((.+)\))?", fields["Source"])
                src = m.group(1)
                if m.group(2):
                    ver = m.group(2)
            v = fields.get("Version", "")
            index[(fields["Package"], v.split(":", 1)[-1])] = (src, ver)    # (a file name has no epoch "2:")
    found = set()
    skip = {"linux"}                    # (linux-libc-dev: headers only, to build -- Colibri runs no Linux kernel)
    newest = {}                         # (an update leaves the old .deb behind: the newest of each is the one used)
    for deb in glob.glob(os.path.join(DL, "**", "*.deb"), recursive=True):
        m = re.match(r"([^_]+)_([^_]+)_[^_]+\.deb$", os.path.basename(deb))
        if not m:
            continue
        name, ver = m.group(1), m.group(2).replace("%3a", ":")
        if name not in newest or debian_version_cmp(ver, newest[name]) > 0:
            newest[name] = ver
    for name, ver in newest.items():
        part = index.get((name, ver), (name, re.sub(r"\+b\d+$", "", ver)))
        if part[0] not in skip:
            found.add(part)
    return sorted(found)


def post(path, body):
    req = urllib.request.Request(OSV + path, data=json.dumps(body).encode(), headers={"Content-Type": "application/json",
                                 "User-Agent": "colibri-security-check"})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.loads(r.read())


def get(path):
    req = urllib.request.Request(OSV + path, headers={"User-Agent": "colibri-security-check"})
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.loads(r.read())


def fixed_in(vuln, source):
    for a in vuln.get("affected", []):
        if a.get("package", {}).get("name") != source:
            continue
        for r in a.get("ranges", []):
            for e in r.get("events", []):
                if "fixed" in e:
                    return e["fixed"]
    return "not fixed yet"


def main():
    offline = "--offline" in sys.argv
    debs = debian_packages()
    others = json.load(open(os.path.join(ROOT, "tools", "third_party.json")))["parts"]
    os.makedirs(os.path.join(ROOT, "output"), exist_ok=True)
    with open(os.path.join(ROOT, "output", "sbom.json"), "w") as f:
        json.dump({"debian_13": [{"source": s, "version": v} for s, v in debs], "other": others}, f, indent=1)
    print("Parts from others: %d Debian source packages, %d others (list: output/sbom.json)" % (len(debs), len(others)))
    if offline:
        return
    holes = []
    for i in range(0, len(debs), 500):
        chunk = debs[i:i + 500]
        answer = post("/querybatch", {"queries": [{"package": {"name": s, "ecosystem": "Debian:13"}, "version": v} for s, v in chunk]})
        for (s, v), res in zip(chunk, answer.get("results", [])):
            for vuln in res.get("vulns", []):
                holes.append((s, v, vuln["id"]))
    print()
    if not holes:
        print("Debian packages: no known security holes in the versions we use.")
    else:
        by_pkg = {}
        for s, v, vid in holes:
            by_pkg.setdefault((s, v), []).append(vid)
        print("Debian packages with known security holes: %d packages, %d holes" % (len(by_pkg), len(holes)))
        urgent = []
        for (s, v), ids in sorted(by_pkg.items(), key=lambda kv: -len(kv[1])):
            fixes = set()
            for vid in ids[:20]:
                try:
                    fixes.add(fixed_in(get("/vulns/" + vid), s))
                except Exception:
                    pass
            ours = [x for x in fixes if "deb13" in x and debian_version_cmp(x, v) > 0]   # a fix for Debian 13 we lack
            if ours:
                what = "UPDATE: Debian 13 has %s (run the prepare_*.py again)" % max(ours, key=__import__("functools").cmp_to_key(debian_version_cmp))
                urgent.append(s)
            else:
                what = "no fix for Debian 13 yet (only in newer Debian, or none)"
            print("  %-28s %-28s %3d  %s" % (s, v, len(ids), what))
        print()
        print("To update now: %s" % (", ".join(urgent) if urgent else "nothing -- every fix Debian 13 has is in"))
    print()
    print("By hand (not in OSV.dev as Debian packages): look at their pages")
    for p in others:
        print("  %-32s %-28s %s%s" % (p["name"], p["version"], p["advisories"], ("\n      " + p["note"]) if p.get("note") else ""))


if __name__ == "__main__":
    main()
