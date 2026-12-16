#!/usr/bin/env python3
"""Makes tls_anchors.c: the root certificates the browser trusts (for HTTPS).

    python3 apps/browser/make_anchors.py [cert.pem]

Default source: /etc/ssl/cert.pem of the Mac (the same roots macOS and curl use).
Reads each certificate's name and public key with a tiny DER reader, so no extra
Python packages are needed. Output: BearSSL trust anchors (br_x509_trust_anchor)."""
import base64, os, re, sys

CURVES = {"1.2.840.10045.3.1.7": "BR_EC_secp256r1", "1.3.132.0.34": "BR_EC_secp384r1", "1.3.132.0.35": "BR_EC_secp521r1"}


def tlv(b, i):
    tag, l = b[i], b[i + 1]
    i += 2
    if l & 0x80:
        n = l & 0x7F
        l = int.from_bytes(b[i:i + n], "big")
        i += n
    return tag, i, i + l                     # tag, content start, end


def children(b, start, end):
    out, i = [], start
    while i < end:
        tag, s, e = tlv(b, i)
        out.append((tag, i, s, e))           # tag, header start, content start, end
        i = e
    return out


def oid(b):
    parts = [b[0] // 40, b[0] % 40]
    v = 0
    for x in b[1:]:
        v = (v << 7) | (x & 0x7F)
        if not x & 0x80:
            parts.append(v)
            v = 0
    return ".".join(map(str, parts))


def anchor(der):
    _, s, e = tlv(der, 0)
    tbs = children(der, *tlv(der, s)[1:])
    if tbs[0][0] == 0xA0:                    # [0] version
        tbs = tbs[1:]
    subject = tbs[4]
    dn = der[subject[1]:subject[3]]          # the whole encoded Name
    spki = tbs[5]
    alg, key = children(der, spki[2], spki[3])
    alg_parts = children(der, alg[2], alg[3])
    algo = oid(der[alg_parts[0][2]:alg_parts[0][3]])
    bits = der[key[2] + 1:key[3]]            # skip the "unused bits" byte
    if algo == "1.2.840.113549.1.1.1":       # RSA
        n, e = children(bits, *tlv(bits, 0)[1:])
        return dn, ("rsa", bits[n[2]:n[3]].lstrip(b"\0"), bits[e[2]:e[3]].lstrip(b"\0"))
    if algo == "1.2.840.10045.2.1":          # EC
        curve = oid(der[alg_parts[1][2]:alg_parts[1][3]])
        if curve not in CURVES:
            return None
        return dn, ("ec", CURVES[curve], bits)
    return None


def carray(name, data):
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join("0x%02X" % x for x in data[i:i + 16]) + ",")
    return "static const unsigned char %s[] = {\n%s\n};\n" % (name, "\n".join(lines))


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "/etc/ssl/cert.pem"
    pem = open(src).read()
    ders = [base64.b64decode("".join(m.group(1).split()))
            for m in re.finditer(r"-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----", pem, re.S)]
    out = ["/* Root certificates the browser trusts for HTTPS (made by make_anchors.py from",
           "   %s, %d certificates). Do not edit by hand. */" % (src, len(ders)),
           '#include "bearssl/inc/bearssl.h"', ""]
    entries = []
    for k, der in enumerate(ders):
        a = anchor(der)
        if not a:
            continue
        dn, key = a
        out.append(carray("TA%d_DN" % k, dn))
        if key[0] == "rsa":
            out.append(carray("TA%d_N" % k, key[1]))
            out.append(carray("TA%d_E" % k, key[2]))
            entries.append("    { { (unsigned char *)TA%d_DN, sizeof TA%d_DN }, BR_X509_TA_CA, { BR_KEYTYPE_RSA, "
                           "{ .rsa = { (unsigned char *)TA%d_N, sizeof TA%d_N, (unsigned char *)TA%d_E, sizeof TA%d_E } } } },"
                           % (k, k, k, k, k, k))
        else:
            out.append(carray("TA%d_Q" % k, key[2]))
            entries.append("    { { (unsigned char *)TA%d_DN, sizeof TA%d_DN }, BR_X509_TA_CA, { BR_KEYTYPE_EC, "
                           "{ .ec = { %s, (unsigned char *)TA%d_Q, sizeof TA%d_Q } } } }," % (k, k, key[1], k, k))
    out.append("const br_x509_trust_anchor tls_anchors[] = {\n%s\n};" % "\n".join(entries))
    out.append("const size_t tls_anchors_count = sizeof tls_anchors / sizeof tls_anchors[0];")
    dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tls_anchors.c")
    open(dst, "w").write("\n".join(out) + "\n")
    print("tls_anchors.c: %d trust anchors" % len(entries))


if __name__ == "__main__":
    main()
