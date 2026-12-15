#!/bin/bash
# Boot out/$1 (default moose-linux-ds.nds) headless in DeSmuME; screenshots in out/shots/.
set -e
cd "$(dirname "$0")"
docker build -q -t dsl-emu emu >/dev/null
docker run --rm -e ROM="${1:-moose-linux-ds.nds}" -e SECS="${SECS:-40}" -e STEP="${STEP:-5}" -e KEYS="${KEYS:-}" -v "$PWD/out:/out" -v "$PWD/emu:/emu:ro" dsl-emu /emu/run.sh
