# Phase 8 log: desktop

## 2026-12-15: Milestone 1, groundwork

Rich chose a PDA-style layout: the front app full screen on the top screen; launcher, task switcher and keyboard on the bottom. Milestone 1 is the kernel groundwork any desktop needs, plus `/bin/draw`, a small program that uses all of it.

### What changed

**Programs can reach video memory** (`mach-nds/nds.c`).
- `proc-arm946.S` gives user mode only RAM (read/write) and the ROMfs (read).
- An early initcall adds **MPU region 3**: 0x06000000–0x063FFFFF, the background VRAM of both 2D engines. User mode gets read/write, uncached, no execute.
- I/O registers, palettes, sprite VRAM and the LCDC area stay privileged. This is the DSLinux trade: any program can write to the screens, but not to hardware registers or the kernel.

**Both screens can be mmap()ed.**
- `FB_NDS` selects `FB_PROVIDE_GET_FB_UNMAPPED_AREA`. That is the no-MMU path: `mmap()` of a framebuffer returns its real address (direct mapping, `MAP_SHARED`).
- `/dev/fb0` (top) maps at 0x06000000 and `/dev/fb1` (bottom) at 0x06200000.

**The bottom screen is `/dev/fb1`** (`mach-nds/osk.c`).
- **Format:** 256×192, 16 bpp BGR555, bit 15 set for an opaque pixel, rows 512 bytes apart. The DT `sub-bg` window grew to all of VRAM C (128 KB).
- **Hand-over:** when a program opens it, the keyboard releases any held key, clears Shift/Ctrl, stops drawing and ignores touches. When the last program closes it, the keyboard redraws itself.
  - A spinlock covers touches (IRQ context) against the hand-over.
  - The redraw runs with interrupts off for a few ms.
  - fbcon's own opens (`user == 0`) don't count.
- **Numbering:** fb.o links before arm7.o, so the top screen is always fb0.
- **Caveat:** a `mmap()` holds the file open, so a program must `munmap()` before the keyboard comes back. Exiting does both.

**Touch, buttons and lid for programs:** `CONFIG_INPUT_EVDEV=y`. The `nds-arm7` input device already reported `ABS_X`/`ABS_Y`/`BTN_TOUCH` in pixels, X/Y and `SW_LID`. Programs find it by name (`EVIOCGNAME`) under `/dev/input/event*`.

**`/bin/draw`** (`userland/apps/draw.c`):
- Maps both screens and puts the console in `KD_GRAPHICS`. It also pans fb0 back to 0, since the console may have panned it.
- Sets palette entries 16–32 (`FBIOPUTCMAP`) for colour bars on top.
- Draws stylus strokes on the bottom screen, and a marker on top that follows the stylus.
- Probes 8-bit VRAM writes off-screen.
- Tap the red X, or `-t SECONDS`, to quit. On exit, `KD_TEXT` makes fbcon redraw (and reset its pan) and restore its palette.

### Results (DeSmuME)
- 19/19 boot checks pass. Three are new:
  - `draw-run`: the MPU and fb1 lines are in the kernel log, `draw` exits by tap, and it reports `fb0 at 0x6000000, fb1 at 0x6200000`;
  - `draw-stylus`: a stylus drag leaves a yellow line on the bottom screen (255,230,32) and the white marker on top;
  - `draw-handback`: the kernel log shows the screen handed to `draw` and back, and the stroke is gone (the keyboard redrew).
- The console is intact after `draw` exits (`out/test/draw-pair.png`).
- **VRAM byte writes: `ignored (0x1234)` in DeSmuME.** Hardware may differ; `HARDWARE-TEST.md` asks for it. Drawing code writes 16 or 32 bits at a time either way.
- **Memory:** free at boot went from 1584 to 1508 KB.
  - `draw` is 25 KB in the ROMfs, which lives in RAM.
  - The kernel grew 16 KB (evdev and the drivers).
  - The rest shows up as "used" and isn't traced yet.
  - Each small static uClibc program costs over 20 KB (`hello1` 22 KB, `mputest` 22 KB): the case for Nugget's no-stdio, multi-call app rule.

### Not covered
- Hardware: the MPU region, real stylus strokes, byte writes.
- What `draw` does if the console is on another VT: it falls back to `/dev/tty0`. Not tested.
- No `/dev/fb1` palette or panning: the bottom screen is direct colour, fixed.
