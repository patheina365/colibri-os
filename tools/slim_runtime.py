#!/usr/bin/env python3
"""Which files of a runtime programs really use -- to pack it without the rest. For every runtime.

    python3 tools/slim_runtime.py gtk kernel-log.txt [more logs ...]   add what these logs show to runtimes/gtk/used.txt
    python3 tools/slim_runtime.py --fresh gtk log ...                   start the list again from these logs
    python3 tools/slim_runtime.py --show gtk                           what build.py would leave out, and how much

How to measure: in a test PC (or on a real one), turn on "sudo settings set system.runtime_trace on". From then
on the kernel writes every runtime file a program opens, looks at or starts to its log, once ("Runtime file:
/system/runtimes/gtk/lib/..."; kernel/linux.c). Use the programs that need the runtime the way people do --
for a shared runtime (GTK, Linux Base) with every program that uses it -- and give the logs to this tool.

build.py packs a runtime whose runtime.json says "slim": true with only the files in used.txt, and the ones its
"keep" patterns name (licences, settings files read only sometimes ...). Without "slim" nothing is left out.
A list only grows (several measurements add up), unless --fresh."""
import fnmatch, json, os, re, sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def used_path(rid):
    return os.path.join(HERE, "runtimes", rid, "used.txt")


def read_used(rid):
    p = used_path(rid)
    return set(l.strip() for l in open(p) if l.strip() and not l.startswith("#")) if os.path.exists(p) else set()


def keep_file(rel, used, keep):
    """build.py: does this file of the runtime go into the package?"""
    return rel in used or any(fnmatch.fnmatch(rel, k) for k in keep)


def show(rid):
    info = json.load(open(os.path.join(HERE, "runtimes", rid, "runtime.json")))
    top = os.path.join(HERE, info["folder"])
    used, keep = read_used(rid), info.get("keep", [])
    out, size = [], 0
    for base, dirs, files in os.walk(top):
        for f in files:
            rel = os.path.relpath(os.path.join(base, f), top)
            if not keep_file(rel, used, keep):
                out.append(rel)
                size += os.path.getsize(os.path.join(base, f))
    for rel in sorted(out):
        print("  left out:", rel)
    print("%s: %d files left out, %.1f MB (slim is %s in runtime.json)" % (rid, len(out), size / 1e6,
                                                                         "on" if info.get("slim") else "off"))


def main(args):
    fresh = "--fresh" in args
    args = [a for a in args if a != "--fresh"]
    if args and args[0] == "--show":
        return show(args[1])
    if len(args) < 2:
        sys.exit(__doc__)
    rid, logs = args[0], args[1:]
    found = set()
    pat = re.compile(r"Runtime file: /system/runtimes/%s/(\S+)" % re.escape(rid))
    for log in logs:
        for line in open(log, errors="replace"):
            m = pat.search(line)
            if m:
                found.add(m.group(1))
    before = set() if fresh else read_used(rid)
    used = before | found
    with open(used_path(rid), "w") as f:
        f.write("# Files of the runtime %s that programs used (tools/slim_runtime.py, from kernel logs)\n" % rid)
        f.write("".join(u + "\n" for u in sorted(used)))
    print("%s: %d files used (%d new from these logs) -> %s" % (rid, len(used), len(found - before), used_path(rid)))


if __name__ == "__main__":
    main(sys.argv[1:])
