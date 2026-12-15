#!/bin/bash
# In the dsl-emu container: boot /out/$ROM in DeSmuME, read the top screen as
# text (screen2text.py), and check that the system came up. Exit 0 = pass.
# Results: /out/test/{boot,keys}.txt and .png, /out/test/result.txt,
# /out/test/kernel.log (kernel messages from the nocash debug console).
#   BOOT_TIMEOUT  seconds to wait for the shell prompt (default 40)
#   MIN_FREE_KB   lowest acceptable "free" at boot (default 1200)
ROM=${ROM:-dslinux-ds.nds}
BOOT_TIMEOUT=${BOOT_TIMEOUT:-40}
MIN_FREE_KB=${MIN_FREE_KB:-1200}
T=/out/test
mkdir -p $T && rm -f $T/*
export DISPLAY=:99 SDL_AUDIODRIVER=dummy PATH=$PATH:/usr/games

Xvfb :99 -screen 0 800x600x24 >/dev/null 2>&1 &
sleep 2
# Line-buffered: the kernel's debug console (nocash) prints to stdout.
stdbuf -oL desmume-cli --disable-sound /out/$ROM > $T/emu.log 2>&1 &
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
prompts() { grep -c '^/ #' $T/$1.txt; }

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
  grep -q '^mputest exit' $T/boot.txt && tail -1 $T/boot.txt | grep -q '^/ #' && { booted=0; break; }
done
B=$T/boot.txt
{
echo "boot screen after ${i}s:"; sed 's/^/  | /' $B; echo
check prompt $booted "shell prompt after init (${i}s)"
! grep -qE 'Kernel panic|Oops|Unable to handle|BUG:' $B; check no-panic $? ""
grep -q 'DSLinux (mainline' $B; check banner $? ""

up=$(sed -n 's/^uptime: \([0-9.]*\).*/\1/p' $B)
awk -v u="${up:-0}" 'BEGIN{exit !(u >= 1.0)}'; check timer-sleep $? "uptime ${up:-none} s after sleep 1"
irqs=$(awk '/nds-timer2/{print $2}' $B)
[ "${irqs:-0}" -gt 0 ] 2>/dev/null; check timer-irq $? "${irqs:-0} timer interrupts"

cr=$(sed -n 's/.*cr=\([0-9a-f]*\).*/\1/p' $B)
if [ -n "$cr" ]; then
  [ $(( 0x$cr & 0x1005 )) = $((0x1005)) ]; check caches-mpu $? "cr=$cr: I-cache, D-cache, MPU on"
  [ $(( 0x$cr & 0x2000 )) = 0 ]; check low-vectors $? "cr=$cr: V bit clear"
else
  check caches-mpu 1 "no cr= line"
fi

free=$(awk '$1=="Mem:"{print $4}' $B)
[ "${free:-0}" -ge "$MIN_FREE_KB" ] 2>/dev/null; check free-memory $? "${free:-?} KB free (floor $MIN_FREE_KB)"

# 2. Input: A is Enter, so one press should add one prompt line
if [ $booted = 0 ]; then
  n0=$(prompts boot)
  press x; sleep 1.5; screen keys
  n1=$(prompts keys)
  [ "$n1" -gt "$n0" ]; check keypad $? "A pressed: prompts $n0 -> $n1"
else
  check keypad 1 "skipped, no prompt"
fi
# 3. Debug channel: kernel messages reach the host without the screen
grep -vE '^(ALSA lib|Failed to Initialize|Microphone init|DeSmuME [0-9]|/usr/games)' $T/emu.log > $T/kernel.log
grep -q 'Linux version 7' $T/kernel.log; check debug-log $? "$(grep -c . $T/kernel.log) lines in kernel.log"
! grep -qE 'Kernel panic|Oops|Unable to handle|BUG:' $T/kernel.log; check no-panic-log $? ""
[ $RESULT = 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
} | tee $T/result.txt

kill $EMU 2>/dev/null
grep -q '^RESULT: PASS' $T/result.txt
