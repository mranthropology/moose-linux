# Phase 2 log: input and the first hardware build (DS Lite)

## 2026-12-15: ARM7 firmware, touch, on-screen keyboard

**Retarget:** Rich has a DS Lite with a slot-1 flashcart and no DSi. Phase 2 now targets the DS/DS Lite; the DSi is deferred (`PORT-PLAN.md`).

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

Rich ran the CI-built `dslinux-ds.nds` from a flashcart. **It boots to the `/ #` prompt.** The on-screen keyboard draws correctly on the bottom screen. The top screen's display glitches are a fault in that DS's LCD, not the image.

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

**Follow-up the same day:** touch accuracy is good, and Rich typed and ran `uname`, `ls`, `top` and others on the on-screen keyboard. **That meets the Phase 2 exit: typing at a shell on a DS Lite.**

Still unconfirmed on hardware: X (space), Y (`/`) and the lid switch.

### ITCM fix (same day)
- `stub9.S` now sets the TCMs itself before jumping to the kernel:
  - ITCM region register (c9, c1, 1) = 0x20: base 0, size field 16 = 512 << 16 = 32 MB, mirroring the 32 KB;
  - c1 bit 18 set (ITCM on);
  - bits 16, 17 and 19 cleared (DTCM off, TCM load modes off).
- DeSmuME now reads `cr=0004107d`. Hardware should read `0004507d`; bit 14, round-robin replacement, is still the loader's choice and harmless.
- New boot-test check `tcm`: ITCM on, DTCM off. 15 checks; CI run 49648762644 passes.
- Not yet re-run on the DS Lite.
