#!/bin/bash
# In the dsl-emu container: boot Moose with Doom on the card, run the
# commands in $CMD from a script on the card, keep its output and pictures.
#   T (output folder), CMD, SECS (longest wait), SHOT (seconds between pictures)
T=${T:-/out/doom/emu}; mkdir -p $T
export DISPLAY=:99 SDL_AUDIODRIVER=dummy PATH=$PATH:/usr/games
Xvfb :99 -screen 0 800x600x24 >/dev/null 2>&1 &
sleep 1
printf 'echo doomtest: started > /dev/kmsg\n{\n%s\n} > /sd/out.txt 2>&1\nsync\necho doomtest: finished > /dev/kmsg\n' "$CMD" > /tmp/m
python3 -I /emu/fatimg.py make /tmp/card.img "moose/opt/bin/doom=@/out/doom/doom" \
	"moose/opt/share/doom.wad=@/out/doom/doom.wad" "moose/opt/bin/m=@/tmp/m" || exit 1
stdbuf -oL desmume-cli --disable-sound --cflash-image /tmp/card.img ${ROM:-/out/doom/kout/moose-linux-ds-mpcf.nds} > $T/emu.log 2>&1 &
EMU=$!
pic() { xwd -root -silent | convert xwd:- -crop 256x384+272+108 +repage $T/$1.png; }
tap() { xdotool windowfocus "$(xdotool search --name . 2>/dev/null | tail -1)" 2>/dev/null
	xdotool mousemove $((272 + $1)) $((300 + $2)) mousedown 1; sleep 0.1; xdotool mouseup 1; }
for i in $(seq 40); do
	sleep 1; pic boot; convert $T/boot.png -crop 256x192+0+0 +repage -depth 8 gray:/tmp/s.gray
	python3 -I /emu/screen2text.py /emu/font4x6.txt /tmp/s.gray > /tmp/s.txt
	grep -q '^scroll-bench' /tmp/s.txt && tail -1 /tmp/s.txt | grep -q '^/ #' && break
done
echo "booted in $i s"
for k in '184 156' '96 180' '152 156' '236 132'; do tap $k; sleep 0.4; done	# . m RET
sleep 4; grep -q 'doomtest: started' $T/emu.log || { echo 'did not start'; pic end; kill $EMU; exit 1; }
if [ -n "$KEYS" ]; then	# hold each key for a second, a picture after each
	sleep 8; n=50
	for k in $KEYS; do
		xdotool keydown ${k//+/ keydown }; sleep 1; n=$((n + 1)); pic p$n; xdotool keyup ${k//+/ keyup }; sleep 0.3
	done
fi
end=$((SECONDS + ${SECS:-60})); n=0
while [ $SECONDS -lt $end ] && ! grep -q 'doomtest: finished' $T/emu.log && kill -0 $EMU 2>/dev/null; do
	sleep ${SHOT:-3}; n=$((n + 1)); pic p$(printf %02d $n)
done
grep -q 'doomtest: finished' $T/emu.log && echo finished || echo "not finished"
sleep 1; pic end; kill $EMU; sleep 0.5
python3 -I /emu/fatimg.py cat /tmp/card.img out.txt > $T/out.txt; grep -n . $T/out.txt | tail -${LINES_:-22}
