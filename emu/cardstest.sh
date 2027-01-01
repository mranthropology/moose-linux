#!/bin/bash
# In the dsl-emu container: an app that draws and is touched on the bottom
# screen, tested with the card game. Boots /out/$ROM with an almost won game
# saved on the card, and has desk play it from a script on the card (desk -s).
# Exit 0 = pass. Results in /out/test-cards/. test-boot.sh runs this beside
# boottest.sh, in a container of its own.
ROM=${ROM:-moose-linux-ds-mpcf.nds}
BOOT_TIMEOUT=${BOOT_TIMEOUT:-40}
T=/out/test-cards
mkdir -p $T && rm -f $T/*
export DISPLAY=:99 SDL_AUDIODRIVER=dummy PATH=$PATH:/usr/games

# King of spades in the deck; the queen of clubs on the king of clubs, face
# down, in the first column; the rest home (userland/cards/cards.c, save_text)
cat > /tmp/cards.sav <<'SAV'
cards1 99
0M
0
0ABCDEFGHIJKL
0NOPQRSTUVWXYZ
0[\]^_`abcdefg
0hijklmnopqr
1ts
0
0
0
0
0
0
SAV
cat > /tmp/c <<'SCRIPT'
wait 2500
icon cards
wait 3000
state
log step cards
wait 2000
tap 20 20
wait 300
drag 56 20 128 70
wait 700
log step drag
wait 2000
press y
wait 500
log step undo
wait 2000
drag 56 20 128 70
wait 500
strip home
wait 1000
log step home
wait 2000
strip task
wait 1000
log step back
wait 2000
tap 20 50
tap 20 50
wait 2500
log step won
wait 2000
strip close
wait 2500
state
type clear; sync; echo 3 > /proc/sys/vm/drop_caches; cat /home/cards.sav
enter
wait 2500
log step saved
wait 2000
quit
SCRIPT
Xvfb :99 -screen 0 800x600x24 >/dev/null 2>&1 &
sleep 2
python3 -I /emu/fatimg.py make $T/card.img "c=@/tmp/c" "moose/home/cards.sav=@/tmp/cards.sav" \
  "moose/opt/bin/cards=@/out/sd/moose/opt/bin/cards"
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
for s in cards drag undo home back won saved; do
  waitlog "desk: step $s" 20 && shot $s
done
waitlog 'back to the keyboard' 10
{
grep -q 'desk: front=cards tasks=sh 1,cards,' $T/emu.log && grep -q 'moves 99$' $T/cards.txt
check cards-start $? "cards from /opt/bin, the saved game: $(grep -o 'moves.*' $T/cards.txt)"
white=$(px drag 115 $((192 + 72)) 2>/dev/null); gone=$(px undo 115 $((192 + 72)) 2>/dev/null)
echo "$white" | awk -F, '{exit !($1 > 240 && $2 > 240 && $3 > 240)}' && grep -q 'moves 101$' $T/drag.txt
check cards-drag $? "deck tapped, the king dragged to the fourth column: pixel $white; $(grep -o 'moves.*' $T/drag.txt)"
echo "$gone" | awk -F, '{exit !($1 < 60 && $2 > 60)}' && grep -q 'moves 100$' $T/undo.txt
check cards-undo $? "Y: pixel $gone; $(grep -o 'moves.*' $T/undo.txt)"
[ "$(lower drag)" = "$(lower back)" ] && [ "$(lower home)" != "$(lower back)" ]
check cards-redraw $? "HOME, then TASK: the touch screen drawn again the same ($(lower drag), home $(lower home), $(lower back))"
grep -q 'moves 104$' $T/won.txt && ! cmp -s $T/won.png $T/back.png
check cards-won $? "the queen tapped twice, the kings went by themselves: $(grep -o 'moves.*' $T/won.txt)"
grep -q 'desk: front=sh 1 tasks=sh 1,$' $T/emu.log && grep -q '^cards1 104' $T/saved.txt
check cards-saved $? "CLOSE, and the file on the card: $(grep -o '^cards1.*' $T/saved.txt)"
# desk's tabs and keyboard are back where the game was: an ink tab, a key's edge
tab=$(px saved 4 $((192 + 12)) 2>/dev/null); edge=$(px saved 100 $((192 + 48)) 2>/dev/null)
echo "$tab $edge" | tr ' ' ',' | awk -F, '{exit !($1 < 60 && $2 < 60 && $3 < 60 && $4 < 60 && $5 < 60 && $6 < 60)}'
check cards-after $? "desk's tab $tab and keyboard $edge drawn again"
! grep -qE 'Kernel panic|Oops|Unable to handle|BUG:|broke the protocol' $T/emu.log; check cards-no-oops $? ""
[ $RESULT = 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
} | tee $T/result.txt
kill $EMU 2>/dev/null
grep -q '^RESULT: PASS' $T/result.txt
