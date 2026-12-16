# Phase 2 log: input and the first hardware build (DS Lite)

## 2026-12-15: ARM7 firmware, touch, on-screen keyboard

**Retarget:** the test hardware is a DS Lite with a slot-1 flashcart; no DSi. Phase 2 now targets the DS/DS Lite; the DSi is deferred (`PORT-PLAN.md`).

### ARM7 companion firmware (`boot/arm7/`, replaces `stub7.S`)
- Freestanding C plus a small `start.S`, built with the same Debian cross GCC as the kernel, `-mcpu=arm7tdmi -marm`. **No BlocksDS/libnds**, and no libgcc: Debian's is ARMv5, and the build fails on any ARMv5 instruction (`blx`, `clz`, `ldrd`, ...). 452 bytes.
- Polls once a frame, paced by VCOUNT, with no IRQs:
  - touchscreen ADC through the SPI touch controller (commands 0xD4/0x94, 12-bit, read twice after pen-down);
  - KEYXY: X, Y, pen, hinge.
- Sends one 32-bit word per change over the IPC FIFO. Protocol v1 is in `boot/arm7/arm7.h`:
  - HELLO (type 1): the protocol version;
  - INPUT (type 2): X, Y, pen and lid flags, plus 12-bit ADC x/y.
- It uses the no$gba message sequence too: `arm7: firmware v1 running` lands in `kernel.log`.

### Linux (`mach-nds/arm7.c`, DT node `nintendo,nds-arm7`)
- FIFO receive IRQ 18; the handler drains the FIFO.
- Input device `nds-arm7`: BTN_TOUCH plus ABS_X/Y in pixels, X = `KEY_SPACE`, Y = `KEY_SLASH`, `SW_LID`.
- **Touch calibration** comes from the firmware user settings that the loader leaves at 0x027FFC80, inside the top 64 KB the kernel never uses. Pixels = linear interpolation between the two calibration points.
  - Those points' screen positions are **1-based**. Without the `-1`, every tap read one pixel off: (100,50) became (101,51).
  - With it, taps read exactly.
- Logs `pen down at x,y (adc ...)` at info level. That only goes to the debug log; the screen stays at loglevel 5.

### On-screen keyboard (`mach-nds/osk.c`)
- **Bottom screen setup:** engine B, mode 5, BG3 as a 256×256 16-bit bitmap in VRAM bank C (VRAMCNT_C = 0x84), POWCNT1 bit 9.
  - First try: BG3CNT = 0x0084 showed a 128×128 bitmap, stretched. The size bits (14-15) must be 1 for 256×256: **0x4084**.
- **Layout:** 5 rows of 24 px, keys in 8 px units, 32 per row. Labels use the console's 4×6 font at 2×.
  - Rows: digits + DEL, TAB/qwerty/`\`, CTRL/asdf/RET, SHIFT/zxcv/SHIFT, then ESC/SPACE/arrows.
- **Behaviour:**
  - A tap presses, lifting releases; the pressed key turns orange.
  - SHIFT and CTRL latch for one key (shown blue). SHIFT redraws the labels in their shifted forms.
  - EV_REP gives auto-repeat while the stylus is held.
- The input device is `nds-osk`. The console's keyboard handler types what it sends, so nothing in userland is needed.
- A name clash cost one build: a `KEY_H` row-height macro silently redefined the `h` keycode.
- **Cost:** kernel image +16 KB; free memory at the prompt 1,604 → 1,568 KB.

### Test harness
- `emu/run.sh` takes `KEYS="7:tap@X,Y"`, and `boottest.sh` has a `tap X Y` helper. Both move the mouse to the bottom screen (window offset 272,300) and click.
- 3 new checks, 14 in all:
  - `arm7-link`: the HELLO arrived;
  - `touch`: taps at (100,50) and (200,60) read back exactly;
  - `osk-typing`: tap `echo hi` + RET; the screen must show `/ # echo hi` then `hi`.
- **Not testable in DeSmuME:** X, Y and the lid. A KEYXY trace in the ARM7 firmware showed the value stuck at 0x7F with every key pressed (`s`, `a`, BackSpace, others), while the pen bit in the same register works. This desmume-cli build doesn't feed those bits. They wait for hardware.

### Hardware build
- `mknds.py` now fills the header fields that ndstool sets and some loaders read: device capacity (4 MB for 3.1 MB), ROM transfer settings at 0x60/0x64, and the secure-area delay at 0x6E. There's still no Nintendo logo.
- `HARDWARE-TEST.md`: how to run it, what each failure looks like (black / red / green / stuck text), what to try, and what to report. mputest should **fault** on hardware, since the MPU blocks user-mode I/O.

## 2026-12-15: First boot on real hardware (DS Lite, slot-1 flashcart)

The CI-built `dslinux-ds.nds` was run from a flashcart. **It boots to the `/ #` prompt.** The on-screen keyboard draws correctly on the bottom screen. The top screen's display glitches are a fault in that DS's LCD, not the image.

What the top screen shows:
- Every sysinit line ran:
  - banner;
  - `free`: 2156 KB total, 532 used, **1580 free**;
  - `uptime: 4.36`;
  - interrupts: **441 timer** and **1 nds-arm7**, the HELLO, so the IPC FIFO link to the ARM7 firmware works on hardware.
- **`cr=0005507d`**, against `0001107d` in DeSmuME. The extra bits are:
  - 0x40000 ITCM enable;
  - 0x10000 DTCM enable;
  - 0x4000 round-robin cache replacement.

  The **flashcart loader left them on**, and the kernel's ARM946 setup only ORs bits in. I-cache, D-cache and MPU are on, and V is clear.
- **The MPU works.** mputest's user-mode read of 0x04000130 faulted:
  - the process was killed with SIGSEGV (`mputest exit 139`);
  - the kernel printed `Unhandled fault: vector exception (0x000) at 0x00000000`.
  - The message is cosmetic. The ARM946 has no fault status or address registers, so `nommu_early_abort` reports FSR = 0 and FAR = 0.

**Found by this test: the kernel depends on the loader's ITCM.** Low vectors (V clear) put the exception vectors at 0x00000000, which on the DS is only backed by ITCM. Here the loader left ITCM enabled. A loader that doesn't would break every IRQ and exception. DeSmuME maps ITCM at 0 whatever the enable bit says, so the emulator can't show this. Fix: stub9 sets the TCM regions itself (ITCM on at 0, DTCM off), so boot doesn't depend on the loader.

**Follow-up the same day:** touch accuracy is good, and `uname`, `ls`, `top` and others were typed and run on the on-screen keyboard. **That meets the Phase 2 exit: typing at a shell on a DS Lite.**

Still unconfirmed on hardware: X (space), Y (`/`) and the lid switch.

### ITCM fix (same day)
- `stub9.S` now sets the TCMs itself before jumping to the kernel:
  - ITCM region register (c9, c1, 1) = 0x20: base 0, size field 16 = 512 << 16 = 32 MB, mirroring the 32 KB;
  - c1 bit 18 set (ITCM on);
  - bits 16, 17 and 19 cleared (DTCM off, TCM load modes off).
- DeSmuME now reads `cr=0004107d`. Hardware should read `0004507d`; bit 14, round-robin replacement, is still the loader's choice and harmless.
- New boot-test check `tcm`: ITCM on, DTCM off. 15 checks; CI run 49648762644 passes.
- Not yet re-run on the DS Lite.

## 2026-12-15: Hardware-scrolled console (`mach-nds/fb.c`)

First of the near-term items from the revised Phase 8 (after Nugget's desktop notes).

**Before:** `simple-framebuffer` on engine A's VRAM display mode (bank A at 0x06800000, 16 bpp). It can't pan, so fbcon used `SCROLL_REDRAW` and redrew every character on screen for each new line.

**Now:** the driver `nintendo,nds-fb` replaces it.
- **Display setup:** engine A in BG mode 5. BG2 is a rotation/scaling **8-bit 512×512 bitmap** (`BG2CNT` = bitmap \| size 3).
  - It sits in VRAM banks **A + B**, mapped as engine-A BG memory at 0x06000000 (`VRAMCNT_A` = 0x81, `VRAMCNT_B` = 0x89). Bank B was unused.
  - Rows are 512 bytes apart and only the left 256 pixels show.
- **Panning:** `fb_pan_display` writes BG2Y (20.8 fixed point). The driver advertises `FBINFO_HWACCEL_YPAN | FBINFO_READS_FAST`, `ypanstep` 1 and `yres_virtual` 512.
  - fbcon then picks `SCROLL_PAN_MOVE`: each line is a register write, plus one copy back to the top every 53 lines (512 / 6-px font).
  - **This needs `CONFIG_FRAMEBUFFER_CONSOLE_LEGACY_ACCELERATION`.** Without it, `updatescrollmode_accel` is compiled out and fbcon always redraws.
- **Colour:** fbcon's 16 colours go through `fb_setcolreg` into the engine-A BG palette at 0x05000000 (BGR555). As a side effect, red and blue are no longer swapped, as they were with simplefb's `x1r5g5b5`.
- VRAM is cleared with 32-bit writes; the DS ignores byte writes to VRAM.
- `FB_SIMPLE` is off.

**Measured:** a new boot-time benchmark, `seq 1 300` timed with `/proc/uptime` (`scroll-bench`, check `scroll-speed`, 16 checks), in DeSmuME:

| | 300 lines | per line |
|---|---|---|
| simplefb, 16 bpp, redraw | 1.55 s | 5.2 ms |
| nds-fb, 8 bpp, hardware pan | 0.78 s | 2.6 ms |

- **Panning confirmed:** a temporary log of pan calls showed the offset stepping 6 px per line, 240 → 162 → 84 → 6 → 246, wrapping every 53 lines.
- What's left per line is seq, the tty layer, drawing one row of glyphs, and the cursor.
- DeSmuME's timing is approximate; the hardware figure is still to come.

### On hardware (DS Lite, same day)
- Boots to the prompt with the new console. Text renders cleanly and the colours are right.
- **`cr=0004507d`**: ITCM on and DTCM off, as stub9 now sets them. 0x4000 (round-robin replacement) still comes from the loader.
- **`scroll-bench: 300 lines 3.28 4.08`**: 0.80 s, about 2.7 ms a line, the same as DeSmuME's 0.78 s. DeSmuME's timing is a fair guide here.
- Free memory 1572 KB. `uname -a`: `Linux (none) 7.3.9 #58 ... armv5tel GNU/Linux`; no hostname is set.
- mputest is still blocked by the MPU (exit 139). Its `Unhandled fault: vector exception (0x000) at 0x00000000` line is the kernel's generic message: the ARM946 has no fault status or address registers, so `nommu_early_abort` passes zeros.
