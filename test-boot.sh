#!/bin/bash
# Boot test: boots out/$ROM (default moose-linux-ds.nds) in headless DeSmuME,
# reads the screen as text and checks prompt, timer, caches/MPU, free memory
# and keypad input. Exit status 0 = pass. Results in out/test/.
#   ./test-boot.sh            test the current image
#   ./test-boot.sh --build    rebuild userland + kernel + .nds first
# Env: BOOT_TIMEOUT (40 s), MIN_FREE_KB (920), ROM (moose-linux-ds-mpcf.nds).
set -e
cd "$(dirname "$0")"
if [ "$1" = --build ]; then
  ./userland.sh | grep -E 'FAIL|rootfs:'
  ./boot.sh | grep -E 'FAIL|nds:'
fi
docker build -q -t dsl-emu emu >/dev/null 2>&1
# MIN_FREE_KB: free RAM at boot (after dropping the file cache, so timing
# doesn't move it) must stay above this; 984 KB with command history
# moose-linux-ds-mpcf.nds: the same image with the test DLDI driver patched in
# Beside it, in containers of their own: the card game on the touch screen
# (emu/cardstest.sh, results in out/test-cards/), the other touch-screen apps
# (emu/touchtest.sh, out/test-touch/), and all their rules, on this machine
docker run --rm -e ROM="${ROM:-moose-linux-ds-mpcf.nds}" -e BOOT_TIMEOUT="${BOOT_TIMEOUT:-40}" \
  -v "$PWD/out:/out" -v "$PWD/emu:/emu:ro" dsl-emu /emu/cardstest.sh > out/test-cards.log 2>&1 &
cards=$!
docker run --rm -v "$PWD/out:/out:ro" dsl-emu sh -c 'r=0
  for t in cards wifiset calc doubles facets; do /out/testbin/${t}test || r=1; done
  exit $r' > out/test-rules.log 2>&1 &
rules=$!
docker run --rm -e ROM="${ROM:-moose-linux-ds-mpcf.nds}" -e BOOT_TIMEOUT="${BOOT_TIMEOUT:-40}" \
  -v "$PWD/out:/out" -v "$PWD/emu:/emu:ro" dsl-emu /emu/touchtest.sh > out/test-touch.log 2>&1 &
touch=$!
ok=0
docker run --rm -e ROM="${ROM:-moose-linux-ds-mpcf.nds}" -e BOOT_TIMEOUT="${BOOT_TIMEOUT:-40}" \
  -e MIN_FREE_KB="${MIN_FREE_KB:-970}" \
  -v "$PWD/out:/out" -v "$PWD/emu:/emu:ro" dsl-emu /emu/boottest.sh || ok=1
wait $cards || ok=1
wait $rules || ok=1
wait $touch || ok=1
cat out/test-cards.log out/test-touch.log out/test-rules.log
exit $ok
