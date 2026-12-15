#!/bin/bash
# Builds out/moose-linux-ds.nds (kernel, DTB, stubs, ROMfs). Needs ./build.sh and ./userland.sh first.
set -e
cd "$(dirname "$0")"
docker build -q -t dsl-build docker >/dev/null
docker run --rm -v "${WORKVOL:-dsl-work}:/home/build/work" -v "$PWD/kernel:/kernel:ro" -v "$PWD/boot:/boot:ro" \
  -v "$PWD/docker:/scripts:ro" -v "$PWD/out:/out" dsl-build /scripts/build-boot.sh
