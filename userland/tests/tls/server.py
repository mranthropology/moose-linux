#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""The other end of the wire for run.sh: tap0 (10.9.0.1), a DNS server that
answers every name with that address, and port 443 and 80, which play the
*.test sites (good and bad) and pass any other name on to the real site."""
import fcntl
import os
import socket
import ssl
import struct
import subprocess
import sys
import threading
import time

D = sys.argv[1]
IP = "10.9.0.1"
BODY = bytes(range(256)) * 1200          # 300 KB
names = {}                               # what was asked last, for port 80


def sh(*a, **k):
    subprocess.run(a, check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, cwd=D, **k)


def ca(name):
    sh("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout",
       name + ".key", "-out", name + ".pem", "-days", "365", "-subj", "/CN=" + name)


def cert(name, signer, key, host=None, start=-1, end=30, md="sha256"):
    host = host or name + ".test"
    day = lambda d: time.strftime("%Y%m%d%H%M%SZ", time.gmtime(time.time() + d * 86400))
    kind = ["ec", "-pkeyopt", "ec_paramgen_curve:" + key] if key.startswith("P-") else [key]
    sh("openssl", "req", "-newkey", *kind, "-nodes", "-keyout", name + ".key",
       "-out", name + ".csr", "-subj", "/CN=" + host)
    open(f"{D}/{name}.ext", "w").write("subjectAltName=DNS:" + host)
    sh("openssl", "x509", "-req", "-in", name + ".csr", "-CA", signer + ".pem",
       "-CAkey", signer + ".key", "-CAcreateserial", "-out", name + ".pem",
       "-extfile", name + ".ext", "-" + md, "-not_before", day(start), "-not_after", day(end))


def context(name, ciphers=None, v13=False):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.set_ciphers((ciphers or "ECDHE") + ":@SECLEVEL=0")
    c.load_cert_chain(f"{D}/{name}.pem", f"{D}/{name}.key")
    c.minimum_version = ssl.TLSVersion.TLSv1_3 if v13 else ssl.TLSVersion.TLSv1_2
    if not v13:
        c.maximum_version = ssl.TLSVersion.TLSv1_2
    return c


def sni(hello):
    """The name in a ClientHello."""
    i = 43 + 1 + hello[43]
    i += 2 + struct.unpack_from(">H", hello, i)[0]
    i += 1 + hello[i] + 2
    while i + 4 <= len(hello):
        t, n = struct.unpack_from(">HH", hello, i)
        if t == 0:
            return hello[i + 9:i + 4 + n].decode()
        i += 4 + n
    return ""


def pipe(a, b, tamper=False):
    total = 0
    try:
        while d := a.recv(4096):
            if tamper and total < 20000 <= total + len(d):
                d = bytearray(d)
                d[20000 - total] ^= 1
            total += len(d)
            b.sendall(d)
    except OSError:
        pass
    for s in (a, b):
        try:
            s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def relay(s, to, tamper=False):
    r = socket.create_connection(to, 10)
    threading.Thread(target=pipe, args=(s, r), daemon=True).start()
    pipe(r, s, tamper)


def site(s, name):
    k = name[:-5]
    try:
        t = contexts[k].wrap_socket(s, server_side=True)
        q = b""
        while b"\r\n\r\n" not in q:
            d = t.recv(4096)
            if not d:
                return
            q += d
        h = (b"HTTP/1.0 200 OK\r\nContent-Security-Policy: " + b"x" * 9000 +
             b"\r\n" + b"Set-Cookie: a=b\r\n" * 200)
        if k == "redir":
            t.sendall(b"HTTP/1.0 302 Found\r\nLocation: /moved\r\n\r\n" if b"/moved" not in q
                      else h + b"Content-Length: 5\r\n\r\nmoved")
        elif k in ("nolen", "cut"):
            t.sendall(h + b"\r\n" + BODY)
            if k == "cut":              # closed without TLS's goodbye
                os.close(t.detach())
                return
        else:
            t.sendall(h + b"Content-Length: %d\r\n\r\n" % len(BODY) + BODY)
        t.unwrap()
    except (OSError, ValueError) as e:
        print("site", name, repr(e), file=sys.stderr)
    finally:
        s.close()


def secure(s):
    hello = s.recv(2048, socket.MSG_PEEK)
    name = sni(hello)
    if name == "tamper.test":
        a, b = socket.socketpair()
        threading.Thread(target=site, args=(b, name), daemon=True).start()
        threading.Thread(target=pipe, args=(s, a), daemon=True).start()
        pipe(a, s, True)
    elif name.endswith(".test"):
        site(s, name)
    else:
        relay(s, (name, 443))


def plain(s):
    q = s.recv(2048, socket.MSG_PEEK).decode("latin1")
    host = q.split("Host: ")[1].split("\r\n")[0]
    if host == "up.test":                # http to https, as many sites do
        s.recv(2048)
        s.sendall(b"HTTP/1.0 301 Moved\r\nLocation: https://rsa.test/x\r\n\r\n")
        s.close()
    elif host == "plain.test":
        s.recv(2048)
        s.sendall(b"HTTP/1.0 200 OK\r\nX-Long: " + b"x" * 9000 + b"\r\nContent-Length: %d\r\n\r\n"
                  % len(BODY) + BODY)
        s.close()
    elif host == "short.test":           # less than it promised
        s.recv(2048)
        s.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: 999999\r\n\r\n" + BODY)
        s.close()
    else:
        relay(s, (host, 80))


def serve(port, fn):
    l = socket.create_server((IP, port))
    while True:
        s, _ = l.accept()

        def go(s=s):
            try:
                fn(s)
            except Exception as e:
                print(port, repr(e), file=sys.stderr)
                s.close()
        threading.Thread(target=go, daemon=True).start()


def dns():
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.bind((IP, 53))
    while True:
        q, a = u.recvfrom(512)
        u.sendto(q[:2] + b"\x81\x80\0\1\0\1\0\0\0\0" + q[12:] +
                 b"\xc0\x0c\0\1\0\1\0\0\0\1\0\4" + socket.inet_aton(IP), a)


ca("testca")
ca("stranger")
cert("rsa", "testca", "rsa:2048")
cert("rsa4096", "testca", "rsa:4096")
cert("p256", "testca", "P-256")
cert("p384", "testca", "P-384", md="sha384")
cert("aes", "testca", "P-256")
cert("expired", "testca", "P-256", start=-30, end=-2)
cert("future", "testca", "P-256", start=5)
cert("wrong", "testca", "P-256", host="other.test")
cert("unknown", "stranger", "P-256")
cert("sha1", "testca", "P-256", md="sha1")
contexts = {n: context(n) for n in ("rsa", "rsa4096", "p256", "p384", "expired",
                                    "future", "wrong", "unknown", "sha1")}
contexts["aes"] = context("aes", "ECDHE-ECDSA-AES128-GCM-SHA256")
cert("aes256", "testca", "rsa:2048")
contexts["aes256"] = context("aes256", "ECDHE-RSA-AES256-GCM-SHA384")
cert("tls13", "testca", "P-256")
contexts["tls13"] = context("tls13", v13=True)
for n in ("nolen", "cut", "redir", "tamper"):
    cert(n, "testca", "P-256")
    contexts[n] = context(n)

fd = os.open("/dev/net/tun", os.O_RDWR)
req = struct.pack("16sH22x", b"tap0", 0x1002)
fcntl.ioctl(fd, 0x400454CA, req)         # TUNSETIFF
fcntl.ioctl(fd, 0x400454CB, 1)           # TUNSETPERSIST
os.close(fd)
c = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
addr = lambda a: struct.pack("16sH2x4s8x", b"tap0", socket.AF_INET, socket.inet_aton(a))
fcntl.ioctl(c, 0x8916, addr(IP))
fcntl.ioctl(c, 0x891C, addr("255.255.255.0"))
fcntl.ioctl(c, 0x8914, struct.pack("16sH22x", b"tap0", 0x43))
threading.Thread(target=dns, daemon=True).start()
threading.Thread(target=serve, args=(80, plain), daemon=True).start()
threading.Thread(target=serve, args=(443, secure), daemon=True).start()
open(f"{D}/ready", "w").close()
threading.Event().wait()
