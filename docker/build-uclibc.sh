#!/bin/bash
# Runs in the dsl-build container after build-toolchain.sh. Rebuilds the
# toolchain's uClibc-ng for execute-in-place (XIP) FLAT binaries into
# ~/work/sysroot-xip. Structure adapted from Nugget Linux's
# docker/build-uclibc.sh.
#
# Why (Phase 0 log, 2026-12-15):
#  - crosstool-ng's uClibc is PIC that finds its data PC-relative
#    (-mpic-data-is-text-relative). With text run in place from the ROMfs,
#    data is somewhere else, so programs jump to garbage.
#  - Non-PIC binaries work but binfmt_flat copies all of .text to RAM per
#    process (BusyBox: ~430 KB). A 4 MB DS can't afford that.
#  - So: classic uClinux-ARM XIP. All code reaches data through the GOT,
#    based at r10 (-msingle-pic-base -mpic-register=r10), and binfmt_flat
#    sets r10 = start of data. Text has no relocations and stays in ROMfs.
# Programs link with -specs=$SYSROOT/usr/lib/xip.specs (FLAT_CFLAGS below).
set -e
VER=1.0.54
W=/home/build/work
CROSS=$(ls $W/x-tools/*/bin/*-gcc | head -1); CROSS=${CROSS%gcc}
SYS=$(${CROSS}gcc -print-sysroot)
NEW=$W/sysroot-xip
PICFLAGS="-msingle-pic-base -mpic-register=r10 -mno-pic-data-is-text-relative"
rm -rf $W/uclibc && mkdir -p $W/uclibc && cd $W/uclibc
tar xf $W/src/uClibc-ng-$VER.tar.xz && cd uClibc-ng-$VER

# crt1.S: uClibc builds crt1.o without PIC (absolute main/_init/_fini in
# text), and its PIC path recomputes sl (r10) PC-relative from .L_GOT.
# Force the PIC path and keep the kernel's r10.
python3 -I - libc/sysdeps/linux/arm/crt1.S <<'PY'
import sys
p = sys.argv[1]; s = open(p).read()
old = "\tldr sl, .L_GOT\n\tadr a4, .L_GOT\n\tadd sl, sl, a4\n"
assert s.count(old) == 1, "crt1.S sl anchor not found"
s = s.replace(old, "\t/* Moose Linux XIP: sl (r10) = GOT base, set by binfmt_flat */\n")
old = "#if defined(__FDPIC__)\n"
assert s.count(old) == 1, "crt1.S FDPIC anchor not found"
s = s.replace(old, "/* Moose Linux XIP: always take the GOT path */\n#ifndef __PIC__\n#define __PIC__ 1\n#endif\n" + old)
open(p, "w").write(s)
PY

sed -n -e 's/^#define __\([A-Za-z0-9_]*\)__ 1$/\1=y/p' \
       -e 's/^#define __\([A-Za-z0-9_]*\)__ \(.*\)$/\1=\2/p' \
       -e 's/^#undef __\([A-Za-z0-9_]*\)__$/# \1 is not set/p' \
       $SYS/usr/include/bits/uClibc_config.h > .config
cat >> .config <<CFG
DOPIC=y
# UCLIBC_HAS_STDIO_BUFSIZ_4096 is not set
UCLIBC_HAS_STDIO_BUFSIZ_512=y
UCLIBC_EXTRA_CFLAGS="$PICFLAGS"
KERNEL_HEADERS="$SYS/usr/include"
CROSS_COMPILER_PREFIX="$CROSS"
RUNTIME_PREFIX="/"
DEVEL_PREFIX="/usr/"
CFG
yes "" | make oldconfig >/dev/null 2>&1
grep -E "^(# )?(DOPIC|UCLIBC_FORMAT_FLAT|UCLIBC_HAS_STDIO_BUFSIZ_512|UCLIBC_EXTRA_CFLAGS)[= ]" .config
make -j$(nproc) >build.log 2>&1 || { tail -30 build.log; exit 1; }
rm -rf $NEW && cp -a $SYS $NEW && chmod -R u+w $NEW
make PREFIX=$NEW install >/dev/null

# Keep libgcc's unwinder (PC-relative GOT) out of links: see userland/nounwind.c
${CROSS}gcc -mcpu=arm946e-s -Os -fno-unwind-tables -fno-asynchronous-unwind-tables \
  --sysroot=$NEW -c /userland/nounwind.c -o nounwind.o
${CROSS}ar rcs $NEW/usr/lib/libc.a nounwind.o

# No crtbegin.o/crtend.o: they're non-PIC (absolute addresses in text) and
# only serve C++/EH frame registration, which this C userland doesn't use.
cat > $NEW/usr/lib/xip.specs <<'SPEC'
*startfile:
crt1.o%s crti.o%s

*endfile:
crtn.o%s
SPEC

# Every libc object must be free of absolute relocations in text.
mkdir -p chk && cd chk && ${CROSS}ar x $NEW/usr/lib/libc.a
BAD=$(for f in *.o; do ${CROSS}readelf -rW $f | awk '/^Relocation section .\.rel\.text/{t=1;next} /^Relocation section/{t=0} t&&/R_ARM_ABS32/{print FILENAME}' FILENAME=$f | head -1; done | sort -u)
for f in $NEW/usr/lib/crt1.o $NEW/usr/lib/crti.o $NEW/usr/lib/crtn.o; do
  ${CROSS}readelf -rW $f | awk '/^Relocation section .\.rel\.text/{t=1;next} /^Relocation section/{t=0} t&&/R_ARM_ABS32/{bad=1} END{exit bad}' || BAD="$BAD $f"
done
[ -z "$BAD" ] || { echo "FAIL: libc objects with absolute text relocations:"; echo "$BAD" | head; exit 1; }
echo "uClibc-ng $VER (XIP PIC, r10 GOT) installed in $NEW"
