#!/bin/bash
# In the dsl-emu container: boot /out/$ROM in DeSmuME on Xvfb for $SECS seconds,
# saving screenshots every few seconds to /out/shots/.
ROM=${ROM:-moose-linux-ds.nds}
SECS=${SECS:-40}
mkdir -p /out/shots && rm -f /out/shots/*.png
Xvfb :99 -screen 0 800x600x24 >/dev/null 2>&1 &
export DISPLAY=:99 SDL_AUDIODRIVER=dummy PATH=$PATH:/usr/games
sleep 2
which desmume-cli desmume 2>/dev/null
EMU=$(command -v desmume-cli || command -v desmume)
# Line-buffered: the kernel's debug console (nocash) prints to stdout.
stdbuf -oL $EMU --disable-sound /out/$ROM > /out/emu.log 2>&1 &
P=$!
# KEYS="4:x 5:x": at each time (seconds after start), tap that X key name
# into the emulator window. DeSmuME's default SDL bindings: A=x B=z
# Select=Shift_R Start=Return D-pad=arrows R=w L=q X=s Y=a.
# "6:tap@100,50" taps the touchscreen at bottom-screen pixel (100,50).
if [ -n "$KEYS" ]; then
  ( start=$(date +%s.%N)
    for k in $KEYS; do
      at=${k%%:*}; key=${k#*:}
      now=$(date +%s.%N); d=$(echo "$at - ($now - $start)" | bc); [ "${d#-}" = "$d" ] && sleep $d
      W=$(xdotool search --name . 2>/dev/null | tail -1)
      xdotool windowfocus $W 2>/dev/null
      case $key in
        tap@*)  # tap@X,Y: stylus tap at bottom-screen pixel X,Y
          xy=${key#tap@}
          xdotool mousemove $((272 + ${xy%,*})) $((300 + ${xy#*,})) mousedown 1; sleep 0.2; xdotool mouseup 1 ;;
        *) xdotool keydown $key; sleep 0.15; xdotool keyup $key ;;
      esac
      echo "key $key at ${at}s" >> /out/emu.log
    done ) &
fi
STEP=${STEP:-5}
for t in $(seq $STEP $STEP $SECS); do
  sleep $STEP
  kill -0 $P 2>/dev/null || { echo "emulator exited at ${t}s"; break; }
  xwd -root -silent | convert xwd:- -crop 256x384+272+108 +repage /out/shots/t$(printf %06.2f $t).png
done
kill $P 2>/dev/null
tail -20 /out/emu.log
ls /out/shots
