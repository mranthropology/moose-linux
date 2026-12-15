#!/bin/bash
# Runs inside the dsl-build container. Fetches Linux $KVER, applies our
# patches, configures tinyconfig + nds-phase0.config, and builds vmlinux with
# -k so every error shows up. Results: /out/build-<KVER>.log and errors-<KVER>.txt
set -e
KVER=${KVER:-7.3.9}
MAJ=${KVER%%.*}
SRC=/home/build/work/linux-$KVER          # inside a Docker volume: case-sensitive
O=/home/build/work/kbuild-$KVER
CROSS=arm-linux-gnueabi-
mkdir -p /home/build/work/src
T=/home/build/work/src/linux-$KVER.tar.xz
[ -f $T ] || wget -q -O $T https://cdn.kernel.org/pub/linux/kernel/v$MAJ.x/linux-$KVER.tar.xz
if [ ! -d $SRC ]; then
  tar -C /home/build/work -xf $T
  for p in /kernel/patches/*.patch; do echo "applying $(basename $p)"; patch -d $SRC -p1 < $p; done
fi
[ "$PREPARE_ONLY" = 1 ] && { echo "source ready: $SRC"; exit 0; }
rm -rf $O && mkdir -p $O
make -C $SRC O=$O ARCH=arm CROSS_COMPILE=$CROSS tinyconfig >/dev/null
$SRC/scripts/kconfig/merge_config.sh -m -O $O $O/.config /kernel/configs/nds-phase0.config >/dev/null
make -C $SRC O=$O ARCH=arm CROSS_COMPILE=$CROSS olddefconfig >/dev/null
echo "--- key config"
grep -E '^(# )?CONFIG_(MMU|ARCH_NDS|CPU_ARM946E|ARM_SINGLE_ARMV7M|CPU_V7M|DRAM_BASE|DRAM_SIZE|BINFMT_FLAT)[= ]' $O/.config || true
grep -q '^CONFIG_CPU_ARM946E=y' $O/.config || { echo "FAIL: CPU_ARM946E not selected"; exit 1; }
grep -q '^CONFIG_ARM_SINGLE_ARMV7M=y' $O/.config && { echo "FAIL: still forced to ARMv7-M"; exit 1; }
cp $O/.config /out/config-$KVER
echo "--- building (make -k)"
set +e
make -C $SRC O=$O ARCH=arm CROSS_COMPILE=$CROSS -k -j$(nproc) 2>&1 | tee /out/build-$KVER.log
rc=${PIPESTATUS[0]}
set -e
grep -E 'error:|Error [0-9]|undefined reference' /out/build-$KVER.log | sort -u > /out/errors-$KVER.txt || true
echo "--- make exit $rc, $(wc -l < /out/errors-$KVER.txt) unique error lines"
ls -l $O/vmlinux $O/arch/arm/boot/Image 2>/dev/null || echo "no vmlinux/Image produced"
