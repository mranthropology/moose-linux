#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# Inside the dsl-build container, as root with /dev/net/tun (tls-test.sh):
# builds nets for this machine and runs it against good and bad servers.
# Everything but the DS's WiFi driver is the code the DS runs.
# Extra arguments: real sites to fetch too (https://...).
set -e
W=/home/build/work; U=/userland; D=/tmp/tls; mkdir -p $D/b $D/www; cd $D
B=$W/bearssl; L=$W/lwip/src
LC="$L/core/*.c $L/core/ipv4/*.c $L/netif/ethernet.c"
CF="-O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=undefined"
ls $B/src/*/*.c $B/src/*.c | xargs -P6 -I{} sh -c 'gcc -O2 -w -DBR_USE_URANDOM=0 -DBR_USE_UNIX_TIME=0 -I'$B'/inc -I'$B'/src -c {} -o b/$(basename {} .c).o'
ar rcs libbearssl.a b/*.o
gcc $CF -DNET_TLS -DNL_AGENT='"test/1"' -Dopen=shim_open -I$U/net -I$L/include -I$B/inc -c $U/net/netlib.c
gcc $CF -DNET_TLS -I$U/net -I$L/include -I$B/inc -o nets $U/net/{net,https,tls}.c netlib.o $U/tests/tls/shim.c $LC libbearssl.a
python3 -I $U/tests/tls/server.py $D 2> server.log &
for i in $(seq 100); do [ -e ready ] && break; sleep 0.1; done
python3 -I /scripts/mkcerts.py certs.bin testca.pem /usr/share/ca-certificates/mozilla/*.crt
mkdir -p /opt/share /sd/moose && cp certs.bin /opt/share/
echo "10.9.0.2 255.255.255.0 10.9.0.1 10.9.0.1" > /tmp/net.lease
bad=0
try() {  # try NAME URL WANT: WANT is part of the output
  rm -f out.bin
  timeout 60 ./nets get "$2" out.bin > log.txt 2>&1 || true
  if grep -qF "$3" log.txt; then r=PASS; else r=FAIL; bad=1; fi
  echo "$r  $1: $(tr '\r\n' '  ' < log.txt | cut -c1-230)"
  case "$3" in saved*) ;; *) [ ! -e out.bin ] || { echo "FAIL  $1 left a file"; bad=1; };; esac
}
S="saved out.bin: 307200 bytes"
rm -f /sd/moose/seed; try "no seed: gathers first" https://rsa.test/ "$S"
[ $(stat -c %s /sd/moose/seed) = 32 ] && cp /sd/moose/seed s1 && echo "PASS  seed written" || bad=1
for t in rsa4096 p256 p384 aes aes256 nolen; do try $t https://$t.test/ "$S"; done
python3 -I -c 'import sys; sys.exit(open("out.bin","rb").read() != bytes(range(256))*1200)' && echo "PASS  contents" || { echo "FAIL  contents"; bad=1; }
cmp -s s1 /sd/moose/seed && { echo "FAIL  seed reused"; bad=1; } || echo "PASS  seed changes each run"
try "plain http" http://plain.test/ "$S"
try "plain http cut short" http://short.test/ "net get: "
try redirect https://redir.test/ "saved out.bin: 5 bytes"
try "http to https" http://up.test/ "$S"
noname() {  # noname NAME URL FILE: no file name given, so it's the address's last part
  rm -f "$3"; timeout 60 ./nets get "$2" > log.txt 2>&1 || true
  if grep -qF "saved $3: " log.txt && [ -s "$3" ]; then echo "PASS  $1: $3"; else echo "FAIL  $1: $(tr '\r\n' '  ' < log.txt | cut -c1-230)"; bad=1; fi
  rm -f "$3"
}
noname "no file name" https://rsa.test/ index.html
noname "no file name, a path" "https://rsa.test/a/page.html?x=1" page.html
noname "no file name, plain http" http://plain.test/ index.html
noname "no file name, redirect" https://redir.test/ moved
mkdir -p ro && mount -t tmpfs -o ro none ro 2>/dev/null && { (cd ro && timeout 60 ../nets get https://rsa.test/) > log.txt 2>&1 || true
  grep -qF "read-only: cd /home" log.txt && echo "PASS  read-only folder" || { echo "FAIL  read-only folder: $(cat log.txt)"; bad=1; }; umount ro; } || echo "SKIP  read-only folder: can't mount here"
try expired https://expired.test/ "has expired"
try "not valid yet" https://future.test/ "has expired"
try "wrong name" https://wrong.test/ "for another site"
try "unknown authority" https://unknown.test/ "trusted authority"
try "SHA-1 signature" https://sha1.test/ "net get: "
try "changed on the way" https://tamper.test/ "damaged or changed"
try "cut short" https://cut.test/ "cut short"
try "TLS 1.3 only" https://tls13.test/ "refused TLS 1.2"
rm -f /sd/moose/seed; mkdir /sd/moose/seed; try "seed can't be written: gathers" https://rsa.test/ "$S"; rmdir /sd/moose/seed
mv /opt/share/certs.bin /tmp/c; try "no certificates file" https://rsa.test/ "no certificates"; mv /tmp/c /opt/share/certs.bin
for u in "$@"; do timeout 60 ./nets get "$u" out.bin > log.txt 2>&1 || true; echo "REAL  $u: $(tr '\r\n' '  ' < log.txt | cut -c1-200)"; done
grep -v "^site\|^443" server.log || true
[ $bad = 0 ] && echo "TLS: PASS" || { echo "TLS: FAIL"; exit 1; }
