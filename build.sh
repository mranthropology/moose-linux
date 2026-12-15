#!/bin/bash
# Phase 0 kernel build. Needs Docker (OrbStack, colima or Docker Desktop).
# Usage: ./build.sh [KVER]   (default 7.3.9). Output in ./out/
# PREPARE_ONLY=1: only fetch and patch the source (enough for ./boot.sh).
# WORKVOL: Docker volume or absolute host path for the work tree (default dsl-work).
set -e
cd "$(dirname "$0")"
mkdir -p out
docker build -t dsl-build docker
docker run --rm \
  -e KVER="${1:-7.3.9}" -e PREPARE_ONLY="${PREPARE_ONLY:-}" \
  -v "${WORKVOL:-dsl-work}:/home/build/work" \
  -v "$PWD/kernel:/kernel:ro" \
  -v "$PWD/docker:/scripts:ro" \
  -v "$PWD/out:/out" \
  dsl-build /scripts/kbuild.sh
