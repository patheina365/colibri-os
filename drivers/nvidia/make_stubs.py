"""Placeholders for every function Nvidia's core wants and glue.c does not have yet.

Each placeholder says once in the log that it was asked for ("NV wants ...")
and answers "not supported" (NV_STATUS), "no" (NvBool), nothing (pointers)
or 0. The log then shows exactly which "shelf" is still missing.

Usage: make_stubs.py <core undefined symbols> <glue defined symbols> <protos.json> <out.c>
protos.json: the exact C types of the functions, read once from Nvidia's
headers (name -> [type, [[param name, param type], ...]]).
"""
import json
import sys

undefined = set(open(sys.argv[1]).read().split())
defined = set(open(sys.argv[2]).read().split())
protos = json.load(open(sys.argv[3]))
out = open(sys.argv[4], "w")

out.write("/* made by make_stubs.py -- do not edit */\n")
out.write('#include <nv.h>\n#include <nv-priv.h>\n#include <os-interface.h>\n#include <osapi.h>\n#include <stdarg.h>\n\n')
out.write("void colibri_nv_wants(const char *name, int *told);\n\n")

count = 0
for name in sorted(undefined - defined):
    count += 1
    if name in protos:
        t, params = protos[name]
        if t.startswith("VAR "):
            out.write("%s %s;\n" % (t[4:], name))
            continue
        ret = t[: t.index("(")].strip()
        types = [p[1].replace("struct __va_list_tag *", "va_list") for p in params]
        args = ", ".join("%s a%d" % (ty, i) if "(*" not in ty else ty.replace("(*)", "(*a%d)" % i)
                         for i, ty in enumerate(types)) or "void"
        if t.rstrip().endswith("...)"):
            args += ", ..."
        if ret == "void":
            body = ""
        elif ret == "NV_STATUS":
            body = "return NV_ERR_NOT_SUPPORTED;"
        elif "*" in ret:
            body = "return 0;"
        else:
            body = "return (%s)0;" % ret
        out.write("%s %s(%s) {\n    static int told;\n    colibri_nv_wants(\"%s\", &told);\n    %s\n}\n"
                  % (ret, name, args, name, body))
    else:
        # no exact type known (encryption, NVSwitch, NVLink extras): returns 0
        out.write("long long %s() {\n    static int told;\n    colibri_nv_wants(\"%s\", &told);\n    return 0;\n}\n"
                  % (name, name))
out.close()
print("%d placeholders" % count)
