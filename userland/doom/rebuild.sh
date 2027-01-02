#!/bin/bash
# engine source + edits, then the PC test program and the Moose program
set -e
cd "$(dirname "$0")/../.."
cp -R out/doom/orig/. out/doom/src/
python3 -I userland/doom/edit.py out/doom/src
./userland/doom/hostbuild.sh &
docker run --rm -v dsl-work:/home/build/work:ro -v "$PWD/out:/out" -v "$PWD/userland:/userland:ro" -e OPT --entrypoint bash dsl-build /userland/doom/build.sh 2>&1 | grep -E "error|undefined|Data|BSS|Stack|^ *[0-9]+\s+[0-9]+\s+[0-9]+" || true
wait
