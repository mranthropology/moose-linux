#!/bin/bash
# In the dsl-build container: the engine in /out/doom/src -> /out/doom/doom
# (FLAT, loaded to RAM). OPT sets the optimisation of all but the renderer.
set -e
W=/home/build/work; S=/out/doom/src; O=/tmp/o; mkdir -p $O
GCC=$(ls $W/x-tools/*/bin/*-gcc | head -1); CROSS=${GCC%gcc}
FLTHDR=$(ls $W/x-tools/*/bin/*flthdr | head -1)
SYSROOT=$W/sysroot-xip
CF="--sysroot=$SYSROOT -mcpu=arm946e-s -std=gnu2x -w -I$S/include -ffunction-sections -fdata-sections -fno-strict-aliasing
 -fpic -msingle-pic-base -mpic-register=r10 -mno-pic-data-is-text-relative -specs=$SYSROOT/usr/lib/xip.specs"
for f in $S/source/*.c /userland/doom/moose.c; do
	b=$(basename $f .c)
	case $b in m_recip|w_wad|doom_iwad|i_main|i_audio|i_audio_win|s_mix|s_mix_ref) continue;; esac
	case $b in r_hotpath.iwram) o=-O2;; *) o=${OPT:--Os};; esac
	echo "$o $f $O/$b.o"
done | xargs -P 4 -L 1 sh -c '"$0" '"$(echo $CF)"' $1 -c $2 -o $3' $GCC
$GCC $CF -c $S/source/fixeddiv.s -o $O/fixeddiv.o
$GCC $CF -Wl,-elf2flt -Wl,-move-rodata -Wl,--gc-sections -Wl,--build-id=none -o /out/doom/doom $O/*.o
$FLTHDR -s 16384 /out/doom/doom >/dev/null
$FLTHDR /out/doom/doom | grep -E "Text|Data|BSS|Stack|Reloc|Flags"
ls -l /out/doom/doom
${CROSS}size /out/doom/doom.gdb
${CROSS}nm -S --size-sort /out/doom/doom.gdb | tail -25
