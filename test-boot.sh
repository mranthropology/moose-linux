#!/bin/bash
# Boot test: boots out/$ROM (default moose-linux-ds.nds) in headless DeSmuME,
# reads the screen as text and checks prompt, timer, caches/MPU, free memory
# and keypad input. Exit status 0 = pass. Results in out/test/.
#   ./test-boot.sh            test the current image
#   ./test-boot.sh --build    rebuild userland + kernel + .nds first
# Env: BOOT_TIMEOUT (40 s), MIN_FREE_KB (1200), ROM.
set -e
cd "$(dirname "$0")"
if [ "$1" = --build ]; then
  ./userland.sh | grep -E 'FAIL|rootfs:'
  ./boot.sh | grep -E 'FAIL|nds:'
fi
docker build -q -t dsl-emu emu >/dev/null 2>&1
docker run --rm -e ROM="${ROM:-moose-linux-ds.nds}" -e BOOT_TIMEOUT="${BOOT_TIMEOUT:-40}" \
  -e MIN_FREE_KB="${MIN_FREE_KB:-1200}" \
  -v "$PWD/out:/out" -v "$PWD/emu:/emu:ro" dsl-emu /emu/boottest.sh
