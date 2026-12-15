# First hardware test: DS Lite + slot-1 flashcart

Nothing here can harm the DS: the image only runs in RAM and writes nothing to the
flashcart or the console. To get out, hold the power button.

## Run it

1. Copy `out/moose-linux-ds.nds` to the flashcart's microSD card. CI also builds it:
   the `boot-test` artifact of the latest run on GitHub.
2. Launch it from the flashcart menu like any homebrew `.nds`.

## What you should see

| Stage | Top screen | Bottom screen |
|---|---|---|
| Boot stub (a split second) | Solid **green** | Whatever the menu left |
| Kernel | Text appears; a few lines, then the init output | Keyboard appears with "Moose Linux" at the top |
| Ready | `Moose Linux (mainline 7.3.9) on the Nintendo DS`, memory, uptime, interrupt counts, then a `/ #` prompt | On-screen keyboard |

**mputest** runs at boot and reads hardware registers from user mode. On the DS
the memory protection unit should stop it, so expect it to be **killed** (a
fault message, or `mputest exit` with a non-zero code but no "no fault" line).
"no fault, read 0x…" means the protection isn't working on hardware.

## Things to try at the prompt

1. **On-screen keyboard:** tap `e c h o`, `SPACE`, `h i`, `RET`. You should get `hi`.
   - Tap `SHIFT` and then a letter, which should come out uppercase. `CTRL` then `c` should give `^C`.
   - Holding the stylus on a key should repeat it.
2. **Buttons:**
   - A = Enter, B = Backspace, Start = Esc, Select = Tab, D-pad = arrows, L = Shift, R = Ctrl.
   - **X = space, Y = `/`.** These two can't be tested in the emulator, so they're the new part.
3. **Touch accuracy:** tap the edge keys (`` ` ``, `DEL`, `ESC`, `>`) and check that the right key lights up orange.
4. Optional: `cat /proc/interrupts` shows `nds-arm7` counting up while you tap.
5. Optional: `dmesg | grep cr=` should show `cr=0004507d` (ITCM on, DTCM off, set by our boot stub).

## What to report

- Which flashcart and menu, for example R4 with Wood, YSMenu or TWiLight Menu++.
- Where it stopped, if it did:
  - **Black screens:** the loader didn't start it. The `.nds` header is the suspect.
  - **Solid red:** the ROMfs wasn't loaded where expected.
  - **Solid green and stuck:** the kernel didn't start, or crashed before the console came up.
  - **Text that stops**, or `Kernel panic`: a photo of the top screen.
- A photo of both screens at the prompt, and what the keyboard, X/Y and mputest did.
