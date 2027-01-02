#!/bin/bash
# In the dsl-emu container: boot /out/$ROM in DeSmuME, read the top screen as
# text (screen2text.py), and check that the system came up. Exit 0 = pass.
# Results: /out/test/{boot,keys,osk}.txt and .png, /out/test/result.txt,
# /out/test/kernel.log (kernel messages from the nocash debug console).
#   BOOT_TIMEOUT  seconds to wait for the shell prompt (default 40)
#   MIN_FREE_KB   lowest acceptable "free" at boot (default 920: 1380 before the
#                 block layer and FAT for the SD card, which cost ~370 KB)
ROM=${ROM:-moose-linux-ds.nds}
BOOT_TIMEOUT=${BOOT_TIMEOUT:-40}
MIN_FREE_KB=${MIN_FREE_KB:-920}
T=/out/test
mkdir -p $T && rm -f $T/*
export DISPLAY=:99 SDL_AUDIODRIVER=dummy PATH=$PATH:/usr/games

Xvfb :99 -screen 0 800x600x24 >/dev/null 2>&1 &
sleep 2
# Line-buffered: the kernel's debug console (nocash) prints to stdout.
# The card: a FAT16 image in the GBA slot's emulated CompactFlash, which the
# test image's DLDI driver (boot/dldi-mpcf) reads and writes
head -c 1200000 /dev/zero > /tmp/fill.bin	# for fragtest: fills the file cache
python3 -I /emu/fatimg.py make $T/card.img "desktest=@/out/testbin/deskscript" "fill.bin=@/tmp/fill.bin" "moose/opt/bin/fragtest=@/out/testbin/fragtest" "moose/opt/bin/tlsbench=@/out/testbin/tlsbench" "moose/opt/bin/nets=@/out/sd/moose/opt/bin/nets" $(for f in /out/testbin/tls/*; do echo "tls/${f##*/}=@$f"; done) "hello.txt=hello from the card
" "moose/opt/bin/net=@/out/sd/moose/opt/bin/net" "moose/opt/bin/web=@/out/sd/moose/opt/bin/web" "moose/opt/bin/edit=@/out/sd/moose/opt/bin/edit" "moose/opt/bin/files=@/out/sd/moose/opt/bin/files"
stdbuf -oL desmume-cli --disable-sound --cflash-image $T/card.img /out/$ROM > $T/emu.log 2>&1 &
EMU=$!

# screen NAME: screenshot the top screen to $T/NAME.png and $T/NAME.txt
screen() {
  xwd -root -silent | convert xwd:- -crop 256x192+272+108 +repage $T/$1.png
  convert $T/$1.png -depth 8 gray:/tmp/s.gray
  python3 -I /emu/screen2text.py /emu/font4x6.txt /tmp/s.gray > $T/$1.txt
}
# press KEY: tap a key in the emulator window (A=x B=z Start=Return ...)
press() {
  xdotool windowfocus "$(xdotool search --name . 2>/dev/null | tail -1)" 2>/dev/null
  xdotool keydown "$1"; sleep 0.15; xdotool keyup "$1"
}
# tap X Y: stylus tap at bottom-screen pixel X,Y (bottom screen is below the top).
# Held 0.1 s: well under the 400 ms key-repeat delay, with the ARM7 firmware
# adding ~33 ms to a release.
tap() {
  xdotool windowfocus "$(xdotool search --name . 2>/dev/null | tail -1)" 2>/dev/null
  xdotool mousemove $((272 + $1)) $((300 + $2)) mousedown 1; sleep 0.1; xdotool mouseup 1
}
prompts() { grep -c '^/ #' $T/$1.txt; }
# waitlog TEXT [SECONDS]: wait for a kernel message (desk's script logs steps)
waitlog() { for i in $(seq 1 $((${2:-15} * 4))); do grep -q "$1" $T/emu.log && return 0; sleep 0.25; done; return 1; }
# both NAME: screenshot both screens (top above bottom) to $T/NAME.png
both() { xwd -root -silent | convert xwd:- -crop 256x384+272+108 +repage $T/$1.png; }
# px NAME X Y: "r,g,b" of a pixel in $T/NAME.png (bottom screen starts at y=192)
px() { convert $T/$1.png -crop 1x1+$2+$3 -format '%[fx:int(255*r)],%[fx:int(255*g)],%[fx:int(255*b)]' info:; }
# drag X0 Y X1: stylus stroke along bottom-screen row Y
drag() {
  xdotool mousemove $((272 + $1)) $((300 + $2)) mousedown 1
  for x in $(seq $1 8 $3); do xdotool mousemove $((272 + x)) $((300 + $2)); sleep 0.03; done
  xdotool mouseup 1
}
yellow() { echo "$1" | awk -F, '{exit !($1 > 200 && $2 > 180 && $3 < 100)}'; }

RESULT=0
check() {  # check NAME CONDITION-EXIT-STATUS DETAIL
  if [ "$2" = 0 ]; then echo "PASS  $1  $3"; else echo "FAIL  $1  $3"; RESULT=1; fi
}

# 1. Boot: wait for init to finish (last sysinit line) and the prompt
booted=1
for i in $(seq 1 $BOOT_TIMEOUT); do
  sleep 1
  kill -0 $EMU 2>/dev/null || { echo "emulator exited"; break; }
  screen boot
  grep -qE 'Kernel panic|Oops|Unable to handle' $T/boot.txt && break
  grep -q '^scroll-bench' $T/boot.txt && tail -1 $T/boot.txt | grep -q '^/ #' && { booted=0; break; }
done
B=$T/boot.txt
{
echo "boot screen after ${i}s:"; sed 's/^/  | /' $B; echo
check prompt $booted "shell prompt after init (${i}s)"
! grep -qE 'Kernel panic|Oops|Unable to handle|BUG:' $B; check no-panic $? ""
grep -q 'Moose Linux (mainline' $B; check banner $? ""
grep -q 'sd card on /sd: [0-9]* KB free; /home and /opt on it' $B; check sd-mount $? "$(grep -o 'sd card on.*' $B)"

up=$(sed -n 's/^uptime: \([0-9.]*\).*/\1/p' $B)
awk -v u="${up:-0}" 'BEGIN{exit !(u >= 1.0)}'; check timer-sleep $? "uptime ${up:-none} s after sleep 1"
irqs=$(awk '/nds-timer2/{print $2}' $B)
[ "${irqs:-0}" -gt 0 ] 2>/dev/null; check timer-irq $? "${irqs:-0} timer interrupts"

cr=$(sed -n 's/.*cr=\([0-9a-f]*\).*/\1/p' $B)
if [ -n "$cr" ]; then
  [ $(( 0x$cr & 0x1005 )) = $((0x1005)) ]; check caches-mpu $? "cr=$cr: I-cache, D-cache, MPU on"
  [ $(( 0x$cr & 0x2000 )) = 0 ]; check low-vectors $? "cr=$cr: V bit clear"
  [ $(( 0x$cr & 0x50000 )) = $((0x40000)) ]; check tcm $? "cr=$cr: ITCM on (backs the vectors at 0), DTCM off"
else
  check caches-mpu 1 "no cr= line"
fi

sb=$(sed -n 's/^scroll-bench: 300 lines \([0-9.]*\) \([0-9.]*\).*/\1 \2/p' $B)
ms=$(echo "$sb" | awk 'NF==2{printf "%d", ($2-$1)*1000/300}')
[ -n "$ms" ]; check scroll-speed $? "console scroll: ${ms:-?} ms a line (300 lines of seq)"
free=$(awk '$1=="Mem:"{print $4}' $B)
[ "${free:-0}" -ge "$MIN_FREE_KB" ] 2>/dev/null; check free-memory $? "${free:-?} KB free (floor $MIN_FREE_KB)"

# 2. Input: the emulator's A (key x) shows the keyboard's highlight, on "g"
#    (its other keys reach the DS scrambled in this desmume-cli build)
if [ $booted = 0 ]; then
  press x; sleep 1; both keys
  sel_px=$(px keys 106 $((192 + 123)))
  echo "$sel_px" | awk -F, '{exit !($2 > 120 && $1 < 60 && $3 < 100)}'
  check keypad $? "A pressed: the highlight on g is $sel_px (green)"
else
  check keypad 1 "skipped, no prompt"
fi
# 3. Touch: ARM7 firmware -> IPC FIFO -> nds-arm7 driver, calibrated to pixels
#    (both taps above the on-screen keyboard, which starts at y=72)
# 4. On-screen keyboard: type "echo hi" + RET with the stylus
osk_ok=1
if [ $booted = 0 ]; then
  tap 100 50; sleep 0.5; tap 200 60; sleep 1
  for xy in 72,108 88,156 128,132 168,108 96,180 128,132 152,108 236,132; do
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  sleep 1.5; screen osk
  grep -q '^/ # echo hi$' $T/osk.txt && grep -q '^hi$' $T/osk.txt && osk_ok=0
fi
# 4a. Command history: the keyboard's ^ key recalls "echo hi", RET runs it
hist_ok=1
if [ $booted = 0 ]; then
  tap 220 180; sleep 0.5; tap 236 132; sleep 1.5; screen oskhist	# ^ RET
  [ "$(grep -c '^/ # echo hi$' $T/oskhist.txt)" = 2 ] && [ "$(grep -c '^hi$' $T/oskhist.txt)" = 2 ] && hist_ok=0
fi
# 4b. D-pad typing at the console: padtest presses buttons through the
#    keypad's input device: from g (shown by the A press above), left twice
#    to d, A, right to f, A, Start. The tty echoes "df" while padtest runs;
#    the shell then runs it.
dpad_ok=1
if [ $booted = 0 ]; then
  for xy in 184,108 48,132 80,132 104,108 72,108 64,132 104,108 236,132; do	# padtest RET
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  sleep 3; screen dpadcon
  grep -q '^df$' $T/dpadcon.txt && grep -q 'Filesystem' $T/dpadcon.txt && dpad_ok=0
fi
# 4c. WiFi: "wifi scan" through /dev/wifi and the ARM7. The emulator has
#    no WiFi chip, so any clean answer passes (a count of networks, or
#    "didn't start" with an error); a hang would fail it and every later
#    step. Then "wifi join moose" must say there's no such network, and
#    "net up" (lwIP, from the card's /opt/bin) that it isn't connected.
#    Scanning and joining for real are hardware tests.
wifi_ok=1; join_ok=1; net_ok=1
if [ $booted = 0 ]; then
  for xy in 56,108 152,108 96,132 152,108 96,180 64,132 88,156 48,132 136,156 236,132; do	# wifi scan RET
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  sleep 6; screen wifi
  grep -qE "^[0-9]+ networks?$|radio: didn't start" $T/wifi.txt && wifi_ok=0
  for xy in 56,108 152,108 96,132 152,108 96,180 144,132 168,108 152,108 136,156 96,180 152,156 168,108 168,108 64,132 72,108 236,132; do	# wifi join moose RET
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  for i in $(seq 1 30); do		# it looks four times over: ~10 s
    sleep 1; screen net; grep -q "join: " $T/net.txt && break
  done
  for xy in 136,156 72,108 104,108 96,180 136,108 184,108 236,132; do	# net up RET
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  sleep 4
  # leave always goes to the ARM7 (join's request path): it must answer
  for xy in 56,108 152,108 96,132 152,108 96,180 176,132 72,108 48,132 104,156 72,108 236,132; do	# wifi leave RET
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  sleep 3; screen net
  grep -q "join: no network named moose in range" $T/net.txt &&
    grep -q "^left$" $T/net.txt && join_ok=0
  grep -q "net: not connected" $T/net.txt && net_ok=0
fi
# 5. Desktop groundwork (Phase 8 milestone 1): /bin/draw maps both screens,
#    takes the bottom one from the keyboard, follows the stylus via evdev
draw_ok=1; draw_px=; top_px=; back_px=
if [ $booted = 0 ]; then
  for xy in 80,132 88,108 48,132 56,108 236,132; do	# d r a w RET
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  sleep 2; drag 40 100 200; sleep 1; both draw
  draw_px=$(px draw 120 292); top_px=$(px draw 200 100)
  tap 240 12; sleep 2; screen drawn; both drawn
  back_px=$(px drawn 120 292)
  grep -q 'exit by tap' $T/drawn.txt && draw_ok=0
  # made-up jittery strokes (diagonal lines) for 3 s: "draw -s -t 3"
  for xy in 80,132 88,108 48,132 56,108 96,180 184,84 64,132 96,180 184,84 104,108 96,180 56,84 236,132; do
    tap ${xy%,*} ${xy#*,}; sleep 0.3
  done
  sleep 6; screen drawsynth
fi
# 6. desk (Phase 8 milestone 2): terminals on ptys, task switching, Info
#    desk's keyboard has the kernel keyboard's layout, 24 px higher (y 48);
#    the button strip is at y 168: HOME x 32, TASK 96, CLOSE 160, OFF 224
taps() { for xy in "$@"; do tap ${xy%,*} ${xy#*,}; sleep 0.3; done; }
ECHO_HI="72,84 88,132 128,108 168,84 96,156 128,108 152,84 236,108"
ECHO_TWO="72,84 88,132 128,108 168,84 96,156 104,84 56,84 168,84 236,108"
if [ $booted = 0 ]; then
  taps 80,132 72,108 64,132 160,132 236,132	# d e s k RET
  sleep 4; taps $ECHO_HI; sleep 2; screen desk1
  tap 32 180; sleep 2; both deskhome; tap 32 44; sleep 3	# HOME, Term
  taps $ECHO_TWO; sleep 2; screen desk2
  tap 32 12; sleep 2; screen desk3; both deskterm	# tab "sh 1"
  tap 32 180; sleep 1; tap 32 92; sleep 3; screen desk4; both desk	# HOME, Sysmon
  tap 32 180; sleep 1; tap 224 92; sleep 3; screen desk5	# HOME, Exit
fi
# 7. desk apps (Phase 8 milestone 3), driven by desk's script mode
#    (/sd/desktest, from build-userland.sh): worm on the touch pad, sysmon, switching, CLOSE
if [ $booted = 0 ]; then
  taps 80,132 72,108 64,132 160,132 104,108 72,108 64,132 104,108 236,132	# desktest RET
  waitlog 'desk: step worm' 20 && { screen worm; both wormpair; }
  waitlog 'desk: step sysmon' && screen sysmon
  waitlog 'desk: step paused' && screen paused
  waitlog 'desk: step setup' 15 && { screen setup; both setuppair; }
  waitlog 'desk: step setyear' && screen setyear
  waitlog 'desk: step date' && screen date
  waitlog 'desk: step sd' && screen sd
  waitlog 'desk: step opt' && screen opt
  waitlog 'desk: step frag' 30 && screen frag
  waitlog 'desk: step tls' 90 && screen tls
  waitlog 'desk: step dpad' && screen dpad
  waitlog 'desk: step web' 25 && { screen web; both webpair; }
  waitlog 'desk: step weblink' && screen weblink
  waitlog 'desk: step webnet' && screen webnet
  waitlog 'desk: step webedit' && screen webedit
  waitlog 'desk: step edit' 25 && { screen edit; both editpair; }
  waitlog 'desk: step edittype' && screen edittype
  waitlog 'desk: step editsave' && screen editsave
  waitlog 'desk: step editlist' && screen editlist
  waitlog 'desk: step files' 25 && { screen files; both filespair; }
  waitlog 'desk: step filescopy' 20 && screen filescopy
  waitlog 'desk: step filesrename' && screen filesrename
  waitlog 'desk: step filesedit' && screen filesedit
  waitlog 'desk: step filesback' && screen filesback
  waitlog 'desk: step filesdel' 20 && screen filesdel
  waitlog 'desk: step fileslink' && screen fileslink
  waitlog 'back to the keyboard' 10
  sleep 3; screen desk6
  # 8. Power off at the console: init's shutdown action unmounts the card
  #    (clearing its "in use" mark), then the ARM7 is asked to cut the power
  mark_up=$(python3 -I /emu/fatimg.py dirty $T/card.img)
  taps 184,108 168,108 56,108 72,108 88,108 168,108 96,132 96,132 236,132	# poweroff RET
  waitlog 'POWERED OFF VIA ARM7' 20; sleep 1
  mark_off=$(python3 -I /emu/fatimg.py dirty $T/card.img)
fi
# 3. Debug channel: kernel messages reach the host without the screen
grep -vE '^(ALSA lib|Failed to Initialize|Microphone init|DeSmuME [0-9]|/usr/games)' $T/emu.log > $T/kernel.log
grep -q 'Linux version 7' $T/kernel.log; check debug-log $? "$(grep -c . $T/kernel.log) lines in kernel.log"
! grep -qE 'Kernel panic|Oops|Unable to handle|BUG:' $T/kernel.log; check no-panic-log $? ""
grep -q 'ARM7 firmware up, protocol v6' $T/kernel.log; check arm7-link $? "$(grep -o 'protocol v[0-9]*' $T/kernel.log | head -1)"
pens=$(sed -n 's/.*pen down at \([0-9]*\),\([0-9]*\).*/\1 \2/p' $T/kernel.log | head -2 | tr '\n' ' ')
echo "$pens" | awk '{ok = NF == 4 && ($1-100)^2 <= 4 && ($2-50)^2 <= 4 && ($3-200)^2 <= 4 && ($4-60)^2 <= 4; exit !ok}'
check touch $? "taps at 100,50 and 200,60 read as: ${pens:-none}"
[ $dpad_ok = 0 ]
check dpad-console $? "padtest's D-pad and A typed: $(grep -m1 '^df$' $T/dpadcon.txt 2>/dev/null); df ran: $(grep -m1 -o 'Filesystem' $T/dpadcon.txt 2>/dev/null)"
grep -q 'on-screen keyboard on the bottom screen' $T/kernel.log && [ $osk_ok = 0 ]
check osk-typing $? "typed 'echo hi' + RET on the bottom screen"
[ $hist_ok = 0 ]
check history $? "^ then RET ran it again: $(grep -c '^hi$' $T/oskhist.txt 2>/dev/null) x hi"
grep -q 'MPU region 3: BG VRAM' $T/kernel.log && grep -q 'fb1: 256x192, 16 bpp' $T/kernel.log && [ $draw_ok = 0 ]
[ $wifi_ok = 0 ]
check wifi-scan $? "$(grep -E "networks?$|radio:|scan:" $T/wifi.txt 2>/dev/null | tail -1)"
[ $join_ok = 0 ]
check wifi-join $? "$(grep -E "join:|moose" $T/net.txt 2>/dev/null | tail -1); leave: $(grep -E "^left$|leave:" $T/net.txt 2>/dev/null | tail -1)"
[ $net_ok = 0 ]
check net-card $? "net from /opt/bin on the card: $(grep -E "^net:" $T/net.txt 2>/dev/null | tail -1)"
check draw-run $? "$(grep '^draw: ' $T/drawn.txt 2>/dev/null | tr '\n' ' ')"
yellow "$draw_px" && [ "$(echo "$top_px" | awk -F, '{print ($1 > 240 && $2 > 240 && $3 > 240)}')" = 1 ]
check draw-stylus $? "stroke on the bottom screen: $draw_px; marker on top: $top_px"
grep -q 'bottom screen handed to draw' $T/kernel.log && grep -q 'bottom screen back to the keyboard' $T/kernel.log && ! yellow "$back_px"
synth=$(sed -n 's/^draw: \([0-9]*\) touch reports, .*exit by timeout$/\1/p' $T/drawsynth.txt 2>/dev/null)
[ "${synth:-0}" -ge 100 ] 2>/dev/null
check draw-synth $? "draw -s -t 3: ${synth:-no} made-up reports, back by itself"
grep -q 'echo hi$' $T/desk1.txt 2>/dev/null && grep -q '^hi$' $T/desk1.txt
check desk-term $? "typed 'echo hi' into desk's terminal (a shell on a pty)"
grep -q '^two$' $T/desk2.txt 2>/dev/null && ! grep -q '^hi$' $T/desk2.txt &&
  grep -q '^hi$' $T/desk3.txt && ! grep -q '^two$' $T/desk3.txt
check desk-switch $? "second terminal shows 'two'; its tab back to the first shows 'hi'"
grep -q 'System monitor' $T/desk4.txt 2>/dev/null && grep -q ' desk ' $T/desk4.txt && grep -q 'KB free of' $T/desk4.txt
check desk-sysmon $? "$(grep -o 'memory.*' $T/desk4.txt 2>/dev/null)"
# the home view: the status page on top (LCD paper, the clock in ink), the
# icon grid and the dark button strip below
top_bg=$(px deskhome 2 100 2>/dev/null); strip_px=$(px deskhome 2 $((192 + 190)) 2>/dev/null)
clock_min=$(convert $T/deskhome.png -crop 256x48+0+30 -format '%[fx:int(255*minima)]' info: 2>/dev/null)
icon_min=$(convert $T/deskhome.png -crop 24x24+20+$((192 + 24)) -format '%[fx:int(255*minima)]' info: 2>/dev/null)
echo "$top_bg" | awk -F, '{exit !($1 > 180 && $2 > 180 && $3 > 120 && $3 < 180)}' &&
  [ "${clock_min:-255}" -lt 80 ] && [ "${icon_min:-255}" -lt 80 ] &&
  echo "$strip_px" | awk -F, '{exit !($1 < 60 && $2 < 60 && $3 < 60)}'
check desk-home $? "HOME: status page $top_bg, clock ink $clock_min, Term icon ink $icon_min, strip $strip_px"
grep -q 'desk: front=worm tasks=sh 1,worm,' $T/kernel.log && grep -q 'worm   score' $T/worm.txt 2>/dev/null &&
  [ "$(grep -c '' $T/worm.txt)" -gt 3 ]
check app-worm $? "worm in front, on the pad: $(grep -o 'worm .*' $T/worm.txt 2>/dev/null | sed 's/  */ /g')"
grep -q 'desk: front=sysmon tasks=sh 1,worm,sysmon,' $T/kernel.log && grep -q 'System monitor' $T/sysmon.txt 2>/dev/null
check app-sysmon $? "second app; switching panned to its picture"
# the script pauses worm (shot "worm"), resumes it, switches away and back:
# worm must have moved on, and paused itself when it lost the front
moved=$(compare -metric AE $T/worm.png $T/paused.png null: 2>&1)
grep -q 'paused' $T/worm.txt 2>/dev/null && grep -q 'paused' $T/paused.txt && [ "${moved:-0}" -gt 0 ] 2>/dev/null
check app-switch $? "worm moved on ($moved px changed) and paused itself in the back"
grep -q 'desk: front=sysmon tasks=sh 1,sysmon,$' $T/kernel.log
check app-close $? "CLOSE ended worm: $(grep -o 'desk: front=.*' $T/kernel.log | tail -1)"
# the real-time clock: read at boot through the ARM7, then set from setup
y0=$(sed -n 's/.*setting system clock to \(20[0-9][0-9]\)-.*/\1/p' $T/kernel.log | head -1)
grep -q 'registered as rtc0' $T/kernel.log && [ -n "$y0" ]
check rtc $? "rtc0 via the ARM7; system clock from it at boot: $(grep -o 'setting system clock to [^ ]*' $T/kernel.log | head -1 | cut -d' ' -f5)"
grep -q 'Settings' $T/setup.txt 2>/dev/null && grep -q "^ *$y0-[01][0-9]-[0-3][0-9] " $T/setup.txt
check app-setup $? "$(grep -o '20[0-9][0-9]-[^ ]* [^ ]*' $T/setup.txt 2>/dev/null | head -1)"
y1=$((${y0:-0} + 1))
# DeSmuME's clock ignores date writes (rtc.cpp: always host time), so here
# the system time moves and the driver must notice the chip didn't take it
grep -q "UTC $y1\$" $T/date.txt 2>/dev/null && grep -q 'clock chip refused' $T/setyear.txt &&
  grep -q "clock didn't take the new time" $T/kernel.log && grep -q " $y0  0.000000 seconds" $T/date.txt
check clock-set $? "system time to $y1; the emulator's clock chip kept $y0 and the driver said so"
grep -q 'driver "Moose test: DeSmuME CompactFlash" (MPCF)' $T/kernel.log &&
  grep -q 'dldi: 32768 sectors (16 MB)' $T/kernel.log && grep -q 'dldi: dldi1' $T/kernel.log
check dldi $? "the patched DLDI driver, called by the kernel: $(grep -o 'dldi: [0-9]* sectors.*' $T/kernel.log)"
grep -q '^hello from the card$' $T/sd.txt 2>/dev/null && grep -q '^written by moose$' $T/sd.txt
check sd-rw $? "read a file from the card; wrote one, dropped the caches, read it back"
img=$(python3 -I /emu/fatimg.py cat $T/card.img moose.txt 2>&1)
[ "$img" = "written by moose" ]
check sd-image $? "the card image, read on the host: moose.txt = '$img'; $(python3 -I /emu/fatimg.py ls $T/card.img | tr '\n' ' ')"
grep -q '^/ # df$' $T/dpad.txt 2>/dev/null && grep -q '^Filesystem' $T/dpad.txt
check dpad-desk $? "desk's terminal, D-pad and A: $(grep -m1 '^/ # df' $T/dpad.txt 2>/dev/null); then $(grep -m1 -o '^Filesystem' $T/dpad.txt 2>/dev/null)"
# no 128 KB block free (fragtest): a 75 KB program must still start, from
# a run of free pages, and again with the file cache in the gaps. Then the
# allocator's edges: the cache dropped for a block, a refusal, no lost
# pages, and all of memory taken without anything being killed
grep -q '^fragtest 1: started' $T/frag.txt 2>/dev/null && grep -q '^fragtest 2: started' $T/frag.txt
check frag-start $? "$(grep -E '^(in pieces|fragtest [12]|cache)' $T/frag.txt 2>/dev/null | tr '\n' ';')"
lost=$(sed -n 's/^fragtest 5: 200 times 76 KB: \(-*[0-9]*\) KB .*/\1/p' $T/frag.txt 2>/dev/null)
grep -q '^fragtest 3: .*: yes' $T/frag.txt 2>/dev/null && grep -q '^fragtest 4: .*refused' $T/frag.txt &&
  [ "${lost:-999}" -le 16 ] && grep -q '^fragtest 6: .*KB left$' $T/frag.txt &&
  grep -q '^fragtest 7: 40 times' $T/frag.txt; fb=$?
! grep -qi 'out of memory' $T/kernel.log; [ $? = 0 ] && [ $fb = 0 ]
check frag-blocks $? "$(grep '^fragtest [3-7]' $T/frag.txt 2>/dev/null | tr '\n' ';')"
# https: net hands an https address to nets, which loads and finds no WiFi;
# tlsbench secures two made-up sites over memory and moves 64 KB from each
grep -q '^net: .*wifi join' $T/tls.txt 2>/dev/null && [ "$(grep -c '^tlsbench .*secured [0-9]* ms, then [0-9]* KB/s$' $T/tls.txt)" = 2 ]
check tls $? "$(grep '^net:\|^tlsbench' $T/tls.txt 2>/dev/null | tr '\n' ';')"
# the browser, from the card: its start page, a link chosen, opening it
# without WiFi, and typing an address
grep -q 'Moose Web' $T/web.txt 2>/dev/null && grep -q 'FrogFind' $T/web.txt
check web-home $? "web from /opt/bin: $(grep -m1 -o 'Moose Web.*' $T/web.txt 2>/dev/null | head -c 40); $(grep -c '' $T/web.txt 2>/dev/null) rows"
tail -1 $T/weblink.txt 2>/dev/null | grep -q 'http://frogfind.com/'
check web-link $? "Down twice: $(tail -1 $T/weblink.txt 2>/dev/null)"
tail -1 $T/webnet.txt 2>/dev/null | grep -q 'not connected'
check web-net $? "A without WiFi: $(tail -1 $T/webnet.txt 2>/dev/null)"
head -1 $T/webedit.txt 2>/dev/null | grep -q '^ *info.cern.ch_'
check web-edit $? "Start, then typing: $(head -1 $T/webedit.txt 2>/dev/null)"
# the editor, from the card: its file list, a new file typed and saved
grep -q '\[new file\]' $T/edit.txt 2>/dev/null && grep -q 'note.txt' $T/edit.txt && head -1 $T/edit.txt | grep -q '/home'
check edit-list $? "edit from /opt/bin: $(head -1 $T/edit.txt 2>/dev/null | sed 's/  */ /g'); $(grep -c 'note.txt' $T/edit.txt 2>/dev/null) note.txt"
sed -n 2,3p $T/edittype.txt 2>/dev/null | tr -s ' ' | tr '\n' '|' | grep -q '^ *hello from edit *| *line two *|$' && head -1 $T/edittype.txt | grep -q 'moose.txt \*'
check edit-type $? "typed: $(sed -n 2,3p $T/edittype.txt 2>/dev/null | tr -s ' ' | tr '\n' '|'); $(head -1 $T/edittype.txt 2>/dev/null | tr -s ' ')"
tail -1 $T/editsave.txt 2>/dev/null | grep -q 'saved, 24 bytes'
check edit-save $? "Start: $(tail -1 $T/editsave.txt 2>/dev/null | tr -s ' ')"
saved=$(python3 -I /emu/fatimg.py cat $T/card.img moose/home/moose.txt 2>&1)
[ "$saved" = "hello from edit
line two" ] && grep -q 'moose.txt *24 B' $T/editlist.txt 2>/dev/null
check edit-file $? "moose/home/moose.txt on the card: '$(echo "$saved" | tr '\n' '|')'; listed: $(grep -o 'moose.txt *[0-9]* B' $T/editlist.txt 2>/dev/null | tr -s ' ')"
# the file manager, from the card: a folder made, a file copied into it,
# renamed, opened in edit and back, and a folder deleted
head -1 $T/files.txt 2>/dev/null | grep -q '^ */home .* free' && grep -q 'moose.txt *24 B' $T/files.txt && grep -q 'note.txt' $T/files.txt
check files-list $? "files from /opt/bin: $(head -1 $T/files.txt 2>/dev/null | tr -s ' '); $(grep -o 'moose.txt *24 B' $T/files.txt 2>/dev/null | tr -s ' ')"
head -1 $T/filescopy.txt 2>/dev/null | grep -q '^ */home/docs ' && grep -q 'moose.txt *24 B' $T/filescopy.txt && grep -q 'copied moose.txt here' $T/filescopy.txt
check files-copy $? "new folder docs, copy, paste: $(head -1 $T/filescopy.txt 2>/dev/null | tr -s ' '); $(tail -1 $T/filescopy.txt 2>/dev/null | tr -s ' ')"
head -2 $T/filesedit.txt 2>/dev/null | tr '\n' '|' | grep -q '/home/docs/copy.txt.*| *hello from edit' &&
  grep -q 'copy.txt *24 B' $T/filesrename.txt 2>/dev/null && grep -q 'copy.txt *24 B' $T/filesback.txt 2>/dev/null && grep -q 'Select back' $T/filesedit.txt
check files-edit $? "renamed, opened in edit: $(head -1 $T/filesedit.txt 2>/dev/null | tr -s ' '); back: $(grep -o 'copy.txt *24 B' $T/filesback.txt 2>/dev/null | tr -s ' ')"
copied=$(python3 -I /emu/fatimg.py cat $T/card.img moose/home/docs/copy.txt 2>&1)
homels=$(python3 -I /emu/fatimg.py ls $T/card.img moose/home 2>&1 | tr '\n' ' ')
[ "$copied" = "hello from edit
line two" ] && grep -q 'deleted old' $T/filesdel.txt 2>/dev/null && ! grep -q 'old/' $T/filesdel.txt &&
  echo "$homels" | grep -q 'DOCS ' && ! echo "$homels" | grep -q 'OLD '
head -1 $T/fileslink.txt 2>/dev/null | grep -q '^ */home ' && grep -q 'docs/' $T/fileslink.txt
check files-link $? "up to /, then A on home (a link to the card): $(head -1 $T/fileslink.txt 2>/dev/null | tr -s ' '); $(grep -o 'docs/' $T/fileslink.txt 2>/dev/null)"
check files-card $? "on the card: docs/copy.txt = '$(echo "$copied" | tr '\n' '|')'; moose/home: $homels; $(tail -1 $T/filesdel.txt 2>/dev/null | tr -s ' ')"
note=$(python3 -I /emu/fatimg.py cat $T/card.img moose/home/note.txt 2>&1)
grep -q '^/home$' $T/opt.txt 2>/dev/null && grep -q '^hello1: uClibc printf works' $T/opt.txt &&
  [ "$note" = /home ] && python3 -I /emu/fatimg.py ls $T/card.img moose/opt/bin | grep -q '^HELLO1 '
check home-opt $? "HOME=$(grep -m1 '^/home$' $T/opt.txt); moose/home/note.txt on the card: '$note'; ran $(grep -o '^hello1: uClibc printf works' $T/opt.txt) from /opt/bin"
grep -q 'sd card unmounted' $T/kernel.log && grep -q 'POWERED OFF VIA ARM7' $T/emu.log &&
  [ "$mark_up" = dirty ] && [ "$mark_off" = clean ]
check poweroff $? "poweroff: card marked $mark_up while mounted, $mark_off after; $(grep -ohE 'POWERED OFF VIA ARM7 SPI POWER DEVICE|still running.*' $T/emu.log $T/kernel.log | head -1)"
[ "$(grep -c 'bottom screen back to the keyboard' $T/kernel.log)" -ge 4 ] && tail -1 $T/desk6.txt | grep -q '^/ #'
check desk-script $? "desk -s: script ran to 'quit', console back"
[ "$(grep -c 'bottom screen back to the keyboard' $T/kernel.log)" -ge 3 ] && tail -1 $T/desk5.txt | grep -q '^/ #'
check desk-quit $? "QUIT: console prompt and keyboard back"
check draw-handback $? "keyboard redrawn after draw (pixel now $back_px)"
[ $RESULT = 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
} | tee $T/result.txt

kill $EMU 2>/dev/null
grep -q '^RESULT: PASS' $T/result.txt
