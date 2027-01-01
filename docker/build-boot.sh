#!/bin/bash
# Runs in the dsl-build container. Builds the first-boot kernel (DS, 4 MB,
# framebuffer console, ROMfs root on mtd0), the DTB, the stubs, and packs
# /out/moose-linux-ds.nds. Needs ./build.sh (source) and ./userland.sh (ROMfs) first.
set -e
KVER=${KVER:-7.3.9}
SRC=/home/build/work/linux-$KVER
O=/home/build/work/kbuild-boot
CROSS=arm-linux-gnueabi-
mkdir -p $O
# Phase 1 machine code: kernel/src is the source of truth (patch 0003 via mkpatch.sh)
cp -r /kernel/src/. $SRC/
make -C $SRC O=$O ARCH=arm CROSS_COMPILE=$CROSS tinyconfig >/dev/null
$SRC/scripts/kconfig/merge_config.sh -m -O $O $O/.config /kernel/configs/nds-phase0.config /kernel/configs/nds-boot.config >/dev/null
make -C $SRC O=$O ARCH=arm CROSS_COMPILE=$CROSS olddefconfig >/dev/null
echo "--- requested options that did not stick:"
for f in /kernel/configs/nds-boot.config; do
  grep -E '^CONFIG_' $f | while read -r l; do grep -qx "$l" $O/.config || echo "  $l"; done
done
cp $O/.config /out/config-boot
make -C $SRC O=$O ARCH=arm CROSS_COMPILE=$CROSS -j$(nproc) Image 2>&1 | grep -E 'error|warning|Error' || true
test -f $O/arch/arm/boot/Image
grep -E ' (_text|_end)$' $O/System.map
END=$(awk '$3=="_end"{print $1}' $O/System.map)
[ $((16#$END)) -lt $((0x02240000)) ] || { echo "FAIL: kernel _end 0x$END runs into the DTB at 0x02240000"; exit 1; }
cp $O/arch/arm/boot/Image /out/Image-boot; cp $O/System.map /out/System.map-boot
# ROMfs window = ROMfs size rounded up to 4 KiB (patch 0005 lets it be any size)
RSZ=$(stat -c %s /out/rootfs.romfs)
ROMFS_SIZE=$(printf '0x%08x' $(( (RSZ + 0xfff) & ~0xfff )))
echo "ROMfs window: $ROMFS_SIZE ($RSZ bytes used)"
cpp -nostdinc -undef -P -x assembler-with-cpp -DROMFS_SIZE=$ROMFS_SIZE /kernel/dts/nds-ds.dts \
  | $O/scripts/dtc/dtc -q -I dts -O dtb -o /out/nds-ds.dtb -
B=/tmp/boot; mkdir -p $B
${CROSS}gcc -mcpu=arm946e-s -nostdlib -Wl,-Ttext=0x02000000 -DDTB_ADDR=0x02240000 -DKERNEL_ADDR=0x02008000 -DROMFS_ADDR=0x02280000 -o $B/stub9.elf /boot/stub9.S
# its WiFi scan, on this machine, with made-up networks
gcc -O1 -w -DWIFI_TEST -o /tmp/wifitest /boot/arm7/wifitest.c && /tmp/wifitest
# ARM7 companion firmware (boot/arm7): freestanding, ARMv4T only, no libgcc
${CROSS}gcc -mcpu=arm7tdmi -marm -O2 -Wall -Werror -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -nostdlib \
  -fno-asynchronous-unwind-tables -Wl,--no-warn-rwx-segments,--build-id=none -T /boot/arm7/arm7.ld -o $B/stub7.elf /boot/arm7/start.S /boot/arm7/main.c /boot/arm7/wifi.c
! ${CROSS}objdump -d $B/stub7.elf | grep -E '\s(blx|clz|ldrd|strd|pld)\s' || { echo "FAIL: ARMv5 instruction in ARM7 firmware"; exit 1; }
${CROSS}objcopy -O binary -j .text $B/stub9.elf $B/stub9.bin
${CROSS}objcopy -O binary -j .text $B/stub7.elf $B/stub7.bin
echo "ARM7 firmware: $(stat -c %s $B/stub7.bin) bytes"
python3 -I /boot/mknds.py $B/stub9.bin $B/stub7.bin $O/arch/arm/boot/Image /out/nds-ds.dtb /out/rootfs.romfs /out/moose-linux-ds.nds
# Test image only: the kernel's DLDI stub patched with our own driver for
# DeSmuME's GBA-slot CompactFlash (boot/dldi-mpcf), so the boot test can use
# storage. The image for hardware stays unpatched: the flashcart's loader
# patches in its own driver.
${CROSS}gcc -mcpu=arm946e-s -marm -Os -Wall -Werror -ffreestanding -fno-builtin -nostdlib -fno-pic \
  -fno-asynchronous-unwind-tables -Wl,--no-warn-rwx-segments,--build-id=none -T /boot/dldi-mpcf/dldi.ld \
  -o $B/mpcf.elf /boot/dldi-mpcf/header.S /boot/dldi-mpcf/mpcf.c
${CROSS}objcopy -O binary $B/mpcf.elf /out/mpcf.dldi
[ $(stat -c %s /out/mpcf.dldi) -le 1024 ] || { echo "FAIL: mpcf.dldi is over 1 KB (__size_log2)"; exit 1; }
python3 -I /boot/dldipatch.py /out/mpcf.dldi /out/moose-linux-ds.nds /out/moose-linux-ds-mpcf.nds
