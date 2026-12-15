#!/bin/bash
# Runs in the dsl-build container. Regenerates
# /kernel/patches/0003-ARM-nds-irq-timer-drivers.patch from /kernel/src,
# relative to the tree as patch 0001 leaves it. kernel/src is the source of
# truth for Phase 1 machine code; build-boot.sh also copies it into the
# work tree so edits build without regenerating the patch.
set -e
KVER=${KVER:-7.3.9}
W=/home/build/work
cd /tmp && rm -rf a b linux-$KVER
tar -xf $W/src/linux-$KVER.tar.xz linux-$KVER/arch/arm/Kconfig linux-$KVER/arch/arm/Makefile
mv linux-$KVER a
patch -s -d a -p1 < /kernel/patches/0001-ARM-nds-restore-nommu-armv5-path.patch
cp -a a b && cp -r /kernel/src/. b/
OUT=/kernel/patches/0003-ARM-nds-irq-timer-drivers.patch
diff -urN a b > $OUT || true
grep -c '^diff ' $OUT | xargs echo "files in patch:"
