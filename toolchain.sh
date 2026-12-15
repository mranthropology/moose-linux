#!/bin/bash
# Builds the ARM946 no-MMU userland toolchain in Docker. Takes a while (GCC).
set -e
cd "$(dirname "$0")"
mkdir -p out
docker build -t dsl-build docker
docker run --rm -v "${WORKVOL:-dsl-work}:/home/build/work" -v "$PWD/docker:/scripts:ro" -v "$PWD/out:/out" \
  dsl-build /scripts/build-toolchain.sh
