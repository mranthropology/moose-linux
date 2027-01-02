#!/bin/bash
# The same random play with huge, tiny and DS-sized caches must draw the same
# frames: no pointer outlives its cache block.
cd "$(dirname "$0")/../.."; O=out/doom
for s in 7 12345 99; do
	for v in "big 2000 2000" "again 2000 2000" "small 32 12" "ds 96 160"; do
		set -- $v
		timeout 50 $O/doom-host -iwad $O/doom.wad -zone 700 -bench 12000 -check 20 -monkey $s -ram $2 -vram $3 > $O/c-$1-$s.log &
	done
	wait
	for v in again small ds; do
		n=$(grep -c ^frame $O/c-$v-$s.log)
		cmp <(grep ^frame $O/c-big-$s.log) <(grep ^frame $O/c-$v-$s.log) && [ $n = 600 ] && echo "PASS seed $s, $v caches: $n pictures the same" || echo "FAIL $s $v ($n)"
		grep -hE "card during|KB most" $O/c-$v-$s.log
	done
done
