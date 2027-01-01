#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Trusted root certificates for the DS: PEM files in, certs.bin out.

  mkcerts.py OUT PEM...

Keeps only each root's name and public key; the format is in
userland/net/tls.c. Roots with keys BearSSL can't use are left out.
"""
import base64
import hashlib
import re
import struct
import sys

CURVES = {"2a8648ce3d030107": 23, "2b81040022": 24, "2b81040023": 25}


def items(b):
    """The DER items in b: (tag, contents, whole)."""
    i, out = 0, []
    while i < len(b):
        start, tag, n = i, b[i], b[i + 1]
        i += 2
        if n & 0x80:
            k = n & 0x7F
            n = int.from_bytes(b[i:i + k], "big")
            i += k
        out.append((tag, b[i:i + n], b[start:i + n]))
        i += n
    return out


def root(der):
    tbs = items(items(items(der)[0][1])[0][1])
    if tbs[0][0] == 0xA0:
        tbs = tbs[1:]
    name, spki = tbs[4][2], items(tbs[5][1])
    alg = items(spki[0][1])
    bits = spki[1][1][1:]
    if alg[0][1].hex() == "2a864886f70d010101":
        n, e = (x[1].lstrip(b"\0") for x in items(items(bits)[0][1]))
        return name, 0, n, e
    if alg[0][1].hex() == "2a8648ce3d0201" and alg[1][1].hex() in CURVES:
        return name, CURVES[alg[1][1].hex()], bits, b""
    return None


def main():
    roots = {}
    for path in sys.argv[2:]:
        for m in re.finditer(r"-----BEGIN CERTIFICATE-----(.*?)-----END",
                             open(path).read(), re.S):
            der = base64.b64decode(m.group(1))
            r = root(der)
            if r:
                roots.setdefault((r[0], r[2]), r)
            else:
                print("left out:", path)
    roots = [roots[k] for k in sorted(roots)]
    off, index, data = 8 + 16 * len(roots), b"", b""
    for name, curve, a, b in roots:
        index += struct.pack("<4sIHHHH", hashlib.sha256(name).digest()[:4],
                             off + len(data), len(name), curve, len(a), len(b))
        data += name + a + b
    open(sys.argv[1], "wb").write(b"MCA1" + struct.pack("<I", len(roots)) + index + data)
    print(f"certs.bin: {len(roots)} roots, {off + len(data)} bytes")


main()
