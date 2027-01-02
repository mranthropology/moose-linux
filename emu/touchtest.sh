#!/bin/bash
# In the dsl-emu container: the small touch-screen apps (userland/touch) and
# the home screen's second page. Boots /out/$ROM with saved games on the card
# and has desk use each app from a script on the card (desk -s). Exit 0 =
# pass. Results in /out/test-touch/. test-boot.sh runs this beside the others.
ROM=${ROM:-moose-linux-ds-mpcf.nds}
BOOT_TIMEOUT=${BOOT_TIMEOUT:-40}
T=/out/test-touch
mkdir -p $T && rm -f $T/*
export DISPLAY=:99 SDL_AUDIODRIVER=dummy PATH=$PATH:/usr/games

printf 'doubles1 0 500\n2 2 0 0\n0 0 0 0\n0 0 0 0\n0 0 0 0\n' > /tmp/doubles.sav
# the fourth and fifth gems of the fourth row, swapped, make a line
cat > /tmp/facets.sav <<'SAV'
facets1 0 0
EDCCGEBE
DGGAFEBG
CBGEBDFE
EFDBGEDC
CDBFBCAE
ABCCGFGB
GEFAEGGF
GABABAAG
SAV
cat > /tmp/c <<'SCRIPT'
wait 2500
strip home
wait 1000
log step home
wait 2000
tap 224 140
wait 800
log step more
wait 2000
icon doubles
wait 3000
press left
wait 1500
log step doubles
wait 2000
drag 60 60 110 62
wait 1500
strip close
wait 1500
icon facets
wait 3000
log step facets
wait 2000
drag 76 73 97 73
wait 6000
log step swapped
wait 2000
icon calc
wait 3000
state
tap 30 125
tap 90 125
press x
tap 30 125
tap 90 125
tap 220 125
tap 160 125
tap 220 153
wait 800
log step calc
wait 2000
strip close
wait 1500
strip close
wait 2500
icon wifi
wait 9000
log step wifi
wait 2000
strip close
wait 1500
state
type clear; sync; echo 3 > /proc/sys/vm/drop_caches; head -1 /home/doubles.sav; head -1 /home/facets.sav
enter
wait 2500
log step saved
wait 2000
quit
SCRIPT
Xvfb :99 -screen 0 800x600x24 >/dev/null 2>&1 &
sleep 2
B=/out/sd/moose/opt/bin
python3 -I /emu/fatimg.py make $T/card.img "c=@/tmp/c" "moose/home/doubles.sav=@/tmp/doubles.sav" \
  "moose/home/facets.sav=@/tmp/facets.sav" "moose/opt/bin/doubles=@$B/doubles" \
  "moose/opt/bin/facets=@$B/facets" "moose/opt/bin/calc=@$B/calc" "moose/opt/bin/wifiset=@$B/wifiset"
stdbuf -oL desmume-cli --disable-sound --cflash-image $T/card.img /out/$ROM > $T/emu.log 2>&1 &
EMU=$!

both() { xwd -root -silent | convert xwd:- -crop 256x384+272+108 +repage $T/$1.png; }
# shot NAME: both screens, and the top one as text
shot() {
  both $1
  convert $T/$1.png -crop 256x192+0+0 +repage -depth 8 gray:/tmp/s.gray
  python3 -I /emu/screen2text.py /emu/font4x6.txt /tmp/s.gray > $T/$1.txt
}
px() { convert $T/$1.png -crop 1x1+$2+$3 -format '%[fx:int(255*r)],%[fx:int(255*g)],%[fx:int(255*b)]' info:; }
lower() { convert $T/$1.png -crop 256x168+0+192 +repage -depth 8 rgb:- | md5sum | cut -c1-8; }
tap() {
  xdotool windowfocus "$(xdotool search --name . 2>/dev/null | tail -1)" 2>/dev/null
  xdotool mousemove $((272 + $1)) $((300 + $2)) mousedown 1; sleep 0.1; xdotool mouseup 1
}
waitlog() { for i in $(seq 1 $((${2:-15} * 4))); do grep -q "$1" $T/emu.log && return 0; sleep 0.25; done; return 1; }
RESULT=0
check() {
  if [ "$2" = 0 ]; then echo "PASS  $1  $3"; else echo "FAIL  $1  $3"; RESULT=1; fi
}

for i in $(seq 1 $BOOT_TIMEOUT); do
  sleep 1; shot boot
  grep -q '^scroll-bench' $T/boot.txt && tail -1 $T/boot.txt | grep -q '^/ #' && break
done
for xy in 80,132 72,108 64,132 160,132 96,180 184,84 64,132 96,180 200,156 64,132 80,132 200,156 88,156 236,132; do	# desk -s /sd/c RET
  tap ${xy%,*} ${xy#*,}; sleep 0.3
done
for s in home more doubles facets swapped calc wifi saved; do
  waitlog "desk: step $s" 30 && shot $s
done
waitlog 'back to the keyboard' 10
{
ink() { convert $T/$1.png -crop 24x24+$2+$((192 + $3)) -format '%[fx:int(255*minima)]' info: 2>/dev/null; }
a=$(ink home 212 120); b=$(ink more 20 24); c=$(ink more 20 120)
[ "${a:-255}" -lt 80 ] && [ "${b:-255}" -lt 80 ] && [ "${c:-0}" -gt 80 ] && [ "$(lower home)" != "$(lower more)" ]
check touch-more $? "the home screen's 12th icon is More: ink $a; its second page: ink $b, and nothing below: $c"
four=$(px doubles 9 $((192 + 6)))
echo "$four" | awk -F, '{exit !($1 > 245 && ($2 - 204) ^ 2 < 50 && ($3 - 153) ^ 2 < 50)}'
check touch-doubles $? "the saved game, slid left by the D-pad: 2 and 2 make 4: pixel $four"
line=$(grep -o '^doubles1 .*' $T/saved.txt)
[ -n "$line" ] && [ "$(echo "$line" | cut -d' ' -f2)" -ge 4 ] && [ "$(echo "$line" | cut -d' ' -f3)" = 500 ]
check touch-doubles-saved $? "CLOSE, and the file on the card: $line"
line=$(grep -o '^facets1 .*' $T/saved.txt)
[ -n "$line" ] && [ "$(echo "$line" | cut -d' ' -f2)" -ge 30 ] && [ "$(lower facets)" != "$(lower swapped)" ]
check touch-facets $? "a gem dragged onto its neighbour, a line made, and the file on the card: $line"
# 12 + 3 = 15: two figures on the display, and a line in the list above
w=$(convert $T/calc.png -crop 250x23+3+$((192 + 2)) +repage -threshold 30% -trim -format '%w' info: 2>/dev/null)
list=$(convert $T/calc.png -crop 88x12+160+154 -format '%[fx:int(255*maxima)]' info: 2>/dev/null)
[ "${w:-0}" -ge 14 ] && [ "${w:-0}" -le 24 ] && [ "${list:-0}" -gt 200 ] &&
  grep -q 'desk: front=calc tasks=sh 1,facets,calc,' $T/emu.log
check touch-calc $? "12 + 3 =: an answer $w pixels wide, listed above ($list); $(grep -o 'front=calc.*' $T/emu.log | head -1)"
grep -q 'No networks found' $T/wifi.txt
check touch-wifi $? "looked by itself; the emulator has no radio: $(grep -o 'No networks found' $T/wifi.txt | head -1)"
[ "$(grep -c 'desk: front=sh 1 tasks=sh 1,$' $T/emu.log)" -ge 1 ]
check touch-closed $? "all closed: $(grep 'desk: front=' $T/emu.log | tail -1 | grep -o 'front.*')"
! grep -qE 'Kernel panic|Oops|Unable to handle|BUG:|broke the protocol' $T/emu.log; check touch-no-oops $? ""
[ $RESULT = 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
} | tee $T/result.txt
kill $EMU 2>/dev/null
grep -q '^RESULT: PASS' $T/result.txt
