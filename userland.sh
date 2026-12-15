#!/bin/bash
# Builds the FLAT BusyBox and ROMfs root (after ./toolchain.sh and ./build.sh).
set -e
cd "$(dirname "$0")"
mkdir -p out
docker build -q -t dsl-build docker >/dev/null
docker run --rm -v "${WORKVOL:-dsl-work}:/home/build/work" -v "$PWD/docker:/scripts:ro" -v "$PWD/userland:/userland:ro" -v "$PWD/out:/out" \
  dsl-build bash -c "[ -d /home/build/work/sysroot-xip ] || /scripts/build-uclibc.sh && /scripts/build-userland.sh"
