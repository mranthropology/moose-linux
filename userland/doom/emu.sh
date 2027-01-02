#!/bin/bash
# emu.sh NAME 'COMMANDS' [SECONDS]: run COMMANDS on Moose in the emulator
cd "$(dirname "$0")/../.."
docker run --rm -e T=/out/doom/$1 -e CMD="$2" -e SECS="${3:-55}" -e SHOT -e KEYS -e ROM -v "$PWD/out:/out" -v "$PWD/emu:/emu:ro" \
	-v "$PWD/userland:/userland:ro" --entrypoint bash dsl-emu /userland/doom/emutest.sh 2>&1 | grep -v "^Xlib"
grep -iE "oom|killed|page alloc|doomtest|fault" out/doom/$1/emu.log | head
