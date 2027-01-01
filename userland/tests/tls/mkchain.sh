#!/bin/bash
# SPDX-License-Identifier: GPL-2.0
# mkchain.sh DIR: throwaway certificates for tlsbench: two sites as real ones
# are signed today. ec: P-256 <- P-384 <- RSA-4096 root; rsa: RSA-2048 twice,
# <- RSA-4096 root. Each site's DER chain, and its key.
set -e
mkdir -p "$1"; cd "$1"; rm -f *
q() { openssl "$@" 2>/dev/null; }
q req -x509 -newkey rsa:4096 -nodes -keyout root.key -out root.pem -days 3650 -subj "/O=Moose test/CN=Bench Root"
echo "basicConstraints=critical,CA:TRUE" > ca.ext
echo "subjectAltName=DNS:bench.test" > site.ext
sign() { q x509 -req -in $1.csr -CA $2.pem -CAkey $2.key -CAcreateserial -out $1.pem -days 3650 -extfile $3.ext; }
q req -newkey ec -pkeyopt ec_paramgen_curve:P-384 -nodes -keyout eci.key -out eci.csr -subj "/CN=Bench EC"; sign eci root ca
q req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout ec.key -out ec.csr -subj "/CN=bench.test"; sign ec eci site
q req -newkey rsa:2048 -nodes -keyout rsai.key -out rsai.csr -subj "/CN=Bench RSA"; sign rsai root ca
q req -newkey rsa:2048 -nodes -keyout rsa.key -out rsa.csr -subj "/CN=bench.test"; sign rsa rsai site
for s in ec rsa; do
  q x509 -in $s.pem -outform DER -out $s.crt; q x509 -in ${s}i.pem -outform DER -out ${s}i.crt
  q pkey -in $s.key -outform DER -out $s.pk8
done
