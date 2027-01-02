# Phase 8 log: desktop

## 2026-12-15: Milestone 1, groundwork

The chosen layout is PDA-style: the front app full screen on the top screen; launcher, task switcher and keyboard on the bottom. Milestone 1 is the kernel groundwork any desktop needs, plus `/bin/draw`, a small program that uses all of it.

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

## 2026-12-15: First hardware run of `draw`

On the test DS Lite:
- **Confirmed:** X types a space and Y a `/`, so the ARM7 input work is now checked on hardware. Both screens map, the bars and the pad draw, and strokes follow the stylus.
- **Runaway line:** every few strokes, the stroke ends in a straight line to the nearest screen edge (top right one time, left another).
  - **Cause:** classic DS touchscreen behaviour. As the stylus lifts, KEYXY still reads "pressed" for a moment while the ADC returns garbage, and the driver clamps that to an edge.
- **Freeze:** right after a runaway, nothing responds and the top marker stays at the last real position. Unexplained so far: either `draw` is stuck or the whole system is.
- **Not a bug:** the dark marks on the top screen are a fault in the test unit; they show all the time.

**Changes:**
- **ARM7 firmware filter** (`boot/arm7/main.c`):
  - Each sample takes three X and three Y conversions; the first of each is discarded. The other two must agree within 32 ADC units, and readings near the rails are rejected.
  - A good sample is held one frame and sent only if the pen is still down in the next one. A bad sample while the pen is down repeats the held one.
  - A release counts only after two frames up, so a one-frame flicker can't split a tap in two. One emulator run typed `draww` before this was added.
  - Cost: one frame (16 ms) of latency on presses and releases.
- **`draw` diagnostics:**
  - A heartbeat block steps in the top-left corner every 250 ms.
  - B or Start quits, even if touch stops.
  - On SIGSEGV, SIGBUS, SIGILL, SIGTERM or SIGINT, it restores `KD_TEXT` and says so.
  - It counts jumps over 48 px between reports and writes the last 32 reports to `/tmp/draw.log`.
- **Boot test:** a check that a button quits `draw` was dropped. Once the test has used mouse taps, DeSmuME stops getting `xdotool` key presses reliably: one run delivered `z` as Select, another delivered nothing. The A-button check works only because it runs before any taps.

**Results:** 19/19 checks pass, three times in a row on the final build, and the heartbeat block is visible in the screenshot. On hardware, the runaway line should be gone. If the freeze stays, the heartbeat and B will tell whether `draw` or the system is stuck.

## 2026-12-15: Freeze persists; diagnostic modes

Second hardware run with the firmware filter: the same runaway line and freeze. **The heartbeat block stopped too**, and `draw` ran fine until the first touch. So `draw` stops running, not just touch input. And because it restores the console on fatal signals, a plain user-mode crash is unlikely. The suspects are a kernel crash (its message can't show while the console is in `KD_GRAPHICS`) or a hang. Plain shell use with the keyboard, without an evdev reader, has never frozen.

New modes, to narrow it down on hardware:
- `draw -e`: no graphics, console in text mode. Prints each touch change and button event with its event timestamp, and B or Start quits. If touch plus an evdev reader is enough to hang, any oops prints on the top screen. Checked in DeSmuME: two taps printed as `pen 1 at 60,30` / `pen 0 at 60,30` and so on.
- `draw -n`: full graphics and touch reading, but nothing is drawn on touch (the heartbeat still runs). This separates drawing from input.

## 2026-12-15: Freeze found: a line-drawing bug in `draw`

**Hardware bisect:** `draw -e` (events only) and `draw -n` (screens and touch, no drawing) both ran fine under touch. Only regular `draw`, which draws on touch, froze.

**Reproduced in DeSmuME with no touch:** three more modes were added. `-l` draws lines only and `-m` moves the marker only. `-s` makes up its own strokes, 60 reports a second, kept inside the screen. Under `-s`, a small scribble was followed by a line to the left edge, and the heartbeat stopped within a second.

**Cause:** `bot_line`'s Bresenham loop updated the error term after the X step, then used the updated value for the Y test. The algorithm needs both tests to use the value from before the step (`e2 = 2 * e`). With that bug, some diagonal lines step past their end point, never meet it, and run on forever off-screen. `bot_dot` drops the off-screen pixels, which leaves the straight "runaway line" to an edge. `draw` stays in the loop, so the heartbeat stops and B isn't read.
- The kernel and the rest of the system were fine. It looked like a whole-system freeze because `draw` held both screens.
- The emulator's horizontal drag in the boot test never hit the bug. Real strokes jitter, which makes diagonal segments.

**Correction:** the earlier explanation, garbage ADC readings as the pen lifts, was wrong for this symptom. The firmware filter added for it (agreeing double conversions, a one-frame hold, a two-frame release) stays as a precaution. Libraries for the DS filter pen-lift readings for the same reason. It costs 16 ms of latency, and whether it does anything on the test unit is unverified.

**Fix and test:**
- `e2` computed once per step.
- New check `draw-synth` runs `draw -s -t 3`, whose made-up jittery strokes include diagonal lines, and expects it to quit on its own after at least 100 reports. It got 115; the old code froze. 20/20 checks pass.

## 2026-12-15: Milestone 1 confirmed on hardware

DS Lite, build 19:22. `draw` ran with free scribbling and no freeze, then quit with B. The console and keyboard came back:
- `fb0 at 0x6000000, fb1 at 0x6200000`: MPU region 3 and the direct mmap of both screens work on real hardware.
- **`VRAM byte writes: ignored (0x1234)`**: the same as DeSmuME. 8-bit stores to VRAM are dropped, so drawing code must write 16 or 32 bits at a time. That's a rule for the app library.
- `1216 touch reports, 1 strokes, 0 jumps over 48 px`: one continuous stroke, no split taps and no bad readings.
- Free memory at boot is 1512 KB, against 1572 KB before milestone 1.

Milestone 1 is done. Next is milestone 2: the desktop core.

## 2026-12-15: Milestone 2, desktop core (`/bin/desk`)

`desk` is one process that owns both screens (`userland/apps/desk.c`, about 950 lines, 49 KB).

**Layout (PDA style):**
- **Top screen:** the front task, full screen, 8 bpp.
- **Bottom screen:**
  - y 0–23: one tab per task (up to 4). Tap a tab to bring its task to the front.
  - y 24–71: `+TERM` (a new terminal), `INFO`, `CLOSE` (the front task), `QUIT`.
  - y 72–191: a keyboard with the kernel keyboard's layout. Shift and Ctrl latch, as on the kernel's. Taps act on the press only.
- **Buttons** keep their console meanings. Key presses are written to the front terminal's pty.

**Terminals:**
- Each is `/bin/sh -sh` on its own Unix98 pty.
  - `vfork`, then `setsid`, `TIOCSCTTY` and `exec`.
  - `TIOCSWINSZ` sets the size to 64×32. The environment has `TERM=vt102`.
- **Text grid:** each terminal keeps a 64×32 grid (character and colour per cell), so a background terminal keeps updating and a switch redraws it from the grid. This is NugDesk's "the desktop keeps the window picture", as a text grid: 4 KB a terminal.
- **Escape codes:** CR/LF/BS/TAB, deferred wrap, and CSI `A B C D G d H f J K m` (16 foreground colours; blue is lightened for `ls`).
- **Scrolling** pans the top screen like fbcon: each new line is one `FBIOPAN_DISPLAY`. At the bottom of the 512-line VRAM it redraws at the top.
- **Text** goes on with halfword writes only (a 4-pixel glyph row is two halfwords), as the hardware result requires.

**Tasks and shutdown:**
- **Info:** uptime, free memory and the task list, refreshed every second while in front.
- **CLOSE and QUIT** hang the terminal up the way a terminal closing does: close the pty master, then send SIGHUP and SIGCONT to the shell's process group. QUIT waits up to 2 s, then sends SIGKILL.
  - The first version only sent SIGHUP and waited without a limit, and QUIT never returned.
- **On exit:** fb1 is closed, so the kernel keyboard comes back. `KD_TEXT`, plus a flush of the console's input, since the buttons also typed into it. Fatal signals restore the console too.

**Kernel and init:** `CONFIG_UNIX98_PTYS=y`, and inittab mounts `devpts` on `/dev/pts`.

**Memory:**
- Free at boot: 1436 KB, against 1508 KB before. `desk` is 49 KB in the ROMfs; ptys add about 20 KB to the kernel.
- With `desk` and two shells running, Info shows 1180 KB free.
- The 49 KB is mostly stdio (`snprintf`/`fscanf` for Info). It's a candidate for Nugget's no-stdio rule in milestone 3.

**Boot test:** 24 checks, all passing.
- `desk-term`: `echo hi` typed into desk's terminal.
- `desk-switch`: a second terminal shows `two`; its tab back to the first shows `hi` and not `two`.
- `desk-info`: Info lists `sh 1` and `sh 2` with free memory.
- `desk-quit`: the console prompt is back and fb1 went back to the keyboard.
- Screenshot: `out/test/desk-pair.png`.

**Not done yet:**
- Hardware.
- App protocol over pipes (milestone 3).
- Key repeat.
- Scrollback.
- Reverse video and background colours.
- `desk` from init at boot.
- **Test flake, fixed:** one local run typed `drrrraw --s`. The kernel keyboard auto-repeats after 250 ms, and the test's 200 ms taps plus the firmware's two-frame release (~33 ms) landed right at that threshold. Taps in the test now last 100 ms, and 3/3 runs pass. On hardware, a slow tap on the console keyboard could repeat the same way; if that shows up, raise the OSK's `REP_DELAY`.

## 2026-12-15: Milestone 2 confirmed on hardware

`desk` works on the DS Lite (build 19:43). Milestone 2 is done. Next is milestone 3: the app protocol over pipes, an SDK without stdio, and apps.

## 2026-12-16: Milestone 3, apps (protocol, library, sysmon, worm, scripted input)

**The app protocol** (`userland/sdk/desk.h`), after NugDesk:
- An app is its own program. desk starts it with two pipes: fd 3 carries events from desk (8-byte records), and fd 4 carries drawing commands to desk. Nothing waits for a reply.
- **Commands:** `FILL`, `TEXT` (4×6 font), `BLIT` (up to 1 KB of pixels), `TITLE` (the tab's name) and `INPUT` (keyboard or touch pad).
- **Events:** `KEY` (characters from the keyboard; buttons pressed and released), `TOUCH` (pad mode only: pen down, moves, up), `SHOW` (in front or not) and `QUIT`.
- **Batches:** the library sends each batch in one write under `PIPE_BUF`, so desk applies it whole. Apps draw a change and then call `dk_wait()`.
- **Palette:** one shared 256-colour palette. 0–15 are the terminal's colours, then a 6×6×6 cube (`DK_RGB`) and 24 greys (`DK_GREY`).

**App pictures live in VRAM, and a switch is one register write:**
- The top screen is a 512×512 bitmap. Terminals use the left half. The right half holds two 256×192 app pictures, at rows 0 and 192.
- desk draws an app's commands into its picture whether or not it's in front. Bringing an app forward pans the screen to its picture (`fb.c` now pans in x too: `BG2X`, `xres_virtual` 512), so apps never redraw for a switch and use no main RAM for their picture.
- The limit this sets: two apps at once. Another app needs a spare VRAM bank (bank D could add more).
- Terminal clears now touch only the left half.

**The library** (`userland/sdk/libdesk.c`), with Nugget's rules:
- No stdio, no malloc: a 2 KB command buffer, plus small helpers (`dk_read`, `dk_num`, `dk_fmt`, `dk_cat`, `dk_ms`, `dk_rand`).
- The build fails if `printf`, `fopen`, `malloc` or `vfprintf` turns up in the apps.

**Apps** (`userland/apps/bundle`): one multi-call binary, `/bin/apps`, 11 KB. `/bin/sysmon` and `/bin/worm` link to it.
- **sysmon:**
  - CPU use and memory in use over the last 2 minutes;
  - user processes with their RAM: statm's "data" field, which for a FLAT program is its data + bss + stack. "size" would count code that runs in place from ROM; that read 932 KB for init.
  - Kernel threads are left out.
- **worm:** an original take on the worm genre.
  - Steer with the D-pad, or by tapping the touch pad on the side to turn to. A or Start starts and pauses. The worm speeds up as it grows.
  - It asks desk for the pad (`dk_input(DK_PAD)`), and pauses itself when it loses the front.
  - Each step sends only the cells that changed.
- **RAM per app:** 12 KB each in sysmon's list (10.9 KB data + bss + stack). desk itself is 28 KB.

**desk:**
- The launcher is now `+TERM`, `SYSMON`, `WORM`, `CLOSE`, `QUIT`. The built-in Info page is gone; sysmon replaces it.
- `CLOSE` on an app sends `QUIT`, then SIGKILL after 2 s. An app that sends nonsense is killed.
- Hardware buttons go to an app raw (pressed and released); a shell still gets bytes.
- desk's file descriptors are now close-on-exec, so shells and apps no longer inherit the screens.

**Scripted input:**
- `desk -s FILE` runs `tap X Y`, `press BUTTON`, `type TEXT`, `enter`, `wait MS`, `log TEXT`, `state` and `quit`.
- `log` and `state` write to `/dev/kmsg`, so the boot test waits for desk's own log lines instead of sleeping and guessing.
- `/bin/desktest` (a link to desk) runs `/etc/desk.test`.

**Boot test: 29 checks, all passing.**
- `desk-sysmon` (replaces `desk-info`);
- `app-worm`: worm in front on the touch pad, drawing;
- `app-sysmon`: a second app, and switching panned to its picture;
- `app-switch`: worm moved on after resuming, and paused itself when sent to the back;
- `app-close`: CLOSE ended worm;
- `desk-script`: the script ran to `quit`.
- Screenshot: `out/test/apps-pair.png`.

**Memory:** 1424 KB free at boot (was 1436: the bigger ROMfs). With desk, two shells and sysmon running, 1104 KB free.

**Not done yet:**
- Settings (what it controls is open).
- Hardware.
- Apps can't draw on the bottom screen.
- No app-to-app or file-picking support.
- The ARM7 firmware build prints an assembler warning ("unterminated string"), which this milestone didn't cause.

## 2026-12-16: Settings: the date and clock (`setup`, `rtc0`)

The date and clock came first.

**ARM7 firmware v2** (`boot/arm7`): the DS's clock chip (Seiko S-35180) is wired only to the ARM7.
- The firmware bit-bangs its 3-wire serial line through the RTC register: the command byte high bit first, data bytes low bit first, as libnds does. At start it puts the chip in 24-hour mode.
- **The link now runs both ways.** The ARM9 sends `RTC_GET`, or `RTC_DATE` then `RTC_TIME` to set the clock. The ARM7 answers with `DATE` and `TIME` words (BCD), checked once a frame. Protocol in `arm7.h`.
- **A fix found on the way:** when the FIFO to the ARM9 was full, an input word was dropped but still counted as sent. A lost pen release made the key under it repeat. Changes are now retried until they get through, and clock replies wait for room.

**Kernel** (`mach-nds/arm7.c`):
- An RTC class driver on the same link: `rtc0`, 2000–2099. Requests time out after 0.5 s.
- **Setting checks the read-back:** if the chip doesn't hold what was written (±2 s), it returns `-EIO` and logs "clock didn't take the new time".
- `RTC_HCTOSYS` sets the system time from the clock at boot. Config also adds `RTC_INTF_DEV`; BusyBox gets `hwclock`.
- **Cost:** the kernel grew 16 KB (`_end` 0x02161c54 → 0x02165c8c). Free at boot is still 1424 KB, about the same.
- The clock holds local time, as the DS's own settings set it. Linux reads it as UTC, with no time zone configured.

**`setup`** (in the apps bundle):
- Big digits for the date and time, plus a small line on the 4×6 grid. Left/right choose a field, up/down change it; days are kept valid for the month.
- A or RET sets the system time (`clock_settime`) and the chip (`RTC_SET_TIME`); B or DEL undoes the edit.
- The status line says whether the chip took the time.
- **desk changes:**
  - The launcher has two rows: `+TERM` `SYSMON` `WORM` `SETUP`, then `CLOSE` `QUIT`.
  - Tapping an app that's already running brings it forward instead of starting another copy.
  - Still only two apps at a time (VRAM slots).

**Keyboard repeat delay: 250 → 400 ms** (`osk.c`). The input core's 250 ms doubled emulator taps (`eccho`, `draaw`). That's a stylus held a moment longer than a key press, which also happens with a slow tap on hardware.

**DeSmuME limit:**
- Its clock ignores date and time writes and always returns the host's time (`rtc.cpp`: the write case stores nothing).
- So in the emulator, setting the clock moves the system time, the read-back shows the old time, and the driver reports the refusal. The boot test checks exactly that.
- **Whether the chip really takes the time can only be checked on hardware.**

**Boot test: 33 checks, all passing, three runs in a row.**
- `arm7-link` (protocol v2);
- `rtc`: rtc0 registered, and the system clock set from it at boot;
- `app-setup`: setup shows the boot date;
- `clock-set`: year up one, then A. `date` shows the new year; `hwclock` and the kernel show the emulator's chip refused it.
- Screenshot: `out/test/setup-pair.png`.

## 2026-12-16: Milestone 3 and the clock confirmed on hardware

The test DS Lite, build 08:31:
- **Clock:** `date` at boot matches the DS's clock. SETUP said "Clock set". The changed date survived a power cycle, so the ARM7's write sequence works on the real chip.
- **Apps:** switching between tabs feels smooth, and sysmon refreshes at a good rate.
- **Keyboard:** the 400 ms repeat delay feels right.

Milestone 3 is done. Worm on the touch pad wasn't reported on.

## 2026-12-16: Typing with the D-pad and A

Button typing on the on-screen keyboard was requested. It's in both keyboards: the kernel's, at the console, and desk's.
- **Keys:**
  - The D-pad moves a green highlight over the keys. The first press shows it, on `g`. Moves wrap around the row, and up or down picks the key under the middle of the current one.
  - A types the highlighted key, like a tap: Shift and Ctrl latch, and holding repeats.
  - Taps don't move the highlight.
- **The button map changed (by request):** A types, Start is Enter. B is still Backspace and Select still Tab; L and R still latch Shift and Ctrl. Esc and the arrows are only on the on-screen keyboard now.
- **Kernel:**
  - The keypad reports A as `BTN_A` and the D-pad as `BTN_DPAD_*`, which the console's keyboard handler ignores.
  - `osk.c` adds an input handler on the keypad that moves the highlight and presses the key.
- **desk:**
  - The same highlight, when a shell is in front.
  - Apps in front (worm, setup) still get A and the D-pad as their own buttons; Start reaches them as `DK_K_START`.
  - `desk -s` script names follow the new map.
  - `draw` now quits with Start instead of Esc.
- **Testing: DeSmuME's keyboard map is scrambled in this build.**
  - A probe showed Return arriving as Up, Right as R, and most keys as nothing, inconsistently from run to run. Only `x` (A) is reliable.
  - So the test has a helper, `padtest` (a desk link). It writes button presses into the keypad's input device, which the kernel delivers like the hardware. By default it presses left, left, A, right, A, Start.
- **Boot test: 41 checks, all passing.**
  - `keypad`: the emulator's A shows the highlight, green on `g`.
  - `dpad-console`: `padtest` at the console types `df` and runs it.
  - `dpad-desk`: desk's script does the same in a terminal.

## 2026-12-16: D-pad typing confirmed on hardware

The test DS Lite, build c36cd26: typing with the D-pad and A works. Worm still plays with the D-pad.

## 2027-01-01: Programs start when free memory is in pieces

Adapted from Nugget Linux's work on the same problem on the Mac Plus (its `nugdesk` branch). Kernel patch 0007.
- **The problem:** without an MMU a program's code is one piece of RAM, and the kernel only looked for an aligned power-of-two block: 128 KB for `net`'s 75 KB or `web`'s 91 KB. On the first hardware test of the apps, they could fail to open with plenty of memory free.
- **The fix, in order:** an aligned block if there is one; else any run of free pages that is long enough; else drop the clean file cache and look again.
- **No out-of-memory killer there:** the allocation holds a lock the killer's victim needs in order to exit, so it could hang. The program gets "out of memory" instead.
- **Smaller reserve:** `min_free_kbytes` is 64, set in `inittab`. The kernel chose 162.
- **`FreeRun` in `/proc/meminfo`:** the longest run of free pages. The home screen shows it as "largest".

**Measured in the emulator** with `userland/tests/fragtest.c`, which breaks up memory until no 128 KB block is left:

| | Before | After |
|---|---|---|
| Start `net`, 520 KB free | fails | starts |
| The same with the file cache filling the gaps | fails | starts |
| KB left when a single page is refused (reserve 162, then 64) | not measured | 160, then 64 |

200 rounds of taking and freeing 76 KB lost no memory. A 2 MB request is refused cleanly, and taking all of memory killed nothing.

Boot test: 60 checks, all passing (new: `frag-start`, `frag-blocks`). 972 KB free at boot. Not yet on hardware: step 17 of `HARDWARE-TEST.md`, which includes WiFi with the smaller reserve.

## 2027-01-01: Memory fixes confirmed on hardware

The test DS Lite, v0.3.1 (build 45af67b): apps open every time, and WiFi still works with the kernel's reserve at 64 KB.

## 2027-01-01: https for `net get`

A test, to see what secure connections cost on the DS. The browser is unchanged: it still sends https links through FrogFind.
- **`nets`:** `net` built again with [BearSSL](https://bearssl.org/) 0.6 (MIT). `net` starts it for an `https://` address, or a redirect to one, so `net` itself stays small.
- **TLS 1.2 only:** BearSSL has no TLS 1.3, and its last release is from 2018. ECDHE with ChaCha20 or AES-GCM; signatures with SHA-1 or MD5 are refused.
- **Certificates:** `opt/share/certs.bin` has the name and key of each of Mozilla's 148 roots (65 KB). Only the ones a server's chain names are read from it. The site's name and the dates are checked, so the clock has to be right. There's no check for revoked certificates.
- **Random numbers:** the kernel's pool, hashed with the arrival times of WiFi frames and a seed kept on the card (`moose/seed`), which is replaced before each use. Without a seed, `nets` first times 128 answers from the router. `nets noise` measures how unpredictable those times are. That can only be learned on a real DS.
- **Long headers:** netlib now keeps only the headers it uses. Four of the first sites tried send more than the 2 KB it had room for.

**Cost**, from the emulator with `tlsbench` (both ends in memory, only the DS's side timed; the emulator's timing is approximate):

| | EC certificates, ChaCha20 | RSA certificates, AES-128 |
|---|---|---|
| Securing the connection | 3.4 s | 1.1 s |
| Then decrypting | 582 KB/s | 129 KB/s |

Memory: 145 KB of code, 47 KB of data and stack, and 24 KB for the connection, besides what lwIP takes. About 5.6 KB of stack is used, of 16.

**Tests:** `tls-test.sh` runs the same code on the build computer against made-up servers. It refuses an expired certificate, one not valid yet, the wrong name, an unknown authority, a SHA-1 signature, data changed on the way, a page cut short and a TLS 1.3-only server. Of 17 real sites tried that way, all 17 were secured and 14 gave their page; the New York Times, NPR and Reddit refused the request itself. Four of badssl.com's bad certificates were refused.

Boot test: 61 checks (new: `tls`). One run in three failed on an older kernel bug, fixed in the next entry.

Not yet on hardware: step 18 of `HARDWARE-TEST.md`.

## 2027-01-01: No program killed when memory runs out

The boot test's `fragtest`, which takes all of memory on purpose, was sometimes killed by the out-of-memory killer. v0.3.1 has this bug too.
- **The cause:** patch 0007 kept the killer out of the memory a program asks for, but not out of the three small records the kernel makes of each mapping. Now and then a record needs a new page, and there was none left.
- **Worse than it looked:** one of the three is made while holding the lock that the killer's victim needs to exit, so the DS could have hung. That was found by reading the code; it has not been seen.
- **The fix, in patch 0007:** all three refuse instead, and the program gets "out of memory".
- **The test:** `fragtest` now also runs out of memory 40 times, with a different number of mappings each time, to meet that moment.

With the old kernel the new test was killed. With the new one, two full boot tests passed, 61 checks each. 972 KB free at boot, as before. Not yet on hardware.

## 2027-01-01: Apps can draw on the touch screen; Solitaire

Until now an app's picture was on the top screen only, and the bottom gave it a blank touch pad, so nothing it drew could be touched.

**desk and the library** (`userland/sdk/desk.h`):
- **`dk_input(DK_BOTTOM)`:** the app gets the bottom screen down to the button strip, 256x168, without desk's tabs or keyboard. Touch events carry the position in that picture, and every button goes to the app.
- **`dk_screen(DK_LOWER)`:** the drawing after it goes there, in the same 256 colors as on top.
- **No copy is kept:** one would take 42 KB. The app draws it all again on `DK_EV_SHOW`, and desk drops what it draws there while it isn't in front.
- **`dk_text2()`:** 8x12 text, on either screen.
- `desk -s` gains `drag X0 Y0 X1 Y1`.

**An old bug in desk, fixed:** when a read ended inside a picture command's first 9 bytes, desk kept the commands it had already done in its buffer. They were done again, and once the buffer was full the app was cut off. No app had sent enough pictures in a row to meet it.

**Solitaire** (`userland/cards/cards.c`, `/opt/bin/cards`): Klondike, one card turned at a time. The rules follow Nugget Linux's Solitaire; the layout, drawing and controls are new.
- 18 KB of code, 9 KB of data and stack. It's on the card, so it uses no RAM until it's opened.
- It keeps no picture either. Any part of the table is made from the cards, 1 KB at a time, and sent finished, so a dragged card doesn't flicker over the others.
- The game is saved as text in `/home/cards.sav`.

**Tests**, which `test-boot.sh` runs beside the boot test:
- `emu/cardstest.sh`: an almost won game played to the end in the emulator, with taps and drags from a script. 8 checks.
- `userland/tests/cardstest.c`: the same program built for the build machine, playing 100 made-up games. After each step it checks that no card is lost and that what's on the screen is what drawing it all afresh gives; then it undoes the game back to the deal.

Boot test: 60 checks and the 8 new ones, all passing. 972 KB free at boot, as before.

**On hardware:** it works on the test DS Lite (step 19 of `HARDWARE-TEST.md`).

Merged with https and the memory fix: 61 checks and the 8 for the cards pass, and `tls-test.sh` too. 972 KB free at boot. The merged build has not been on a DS yet.

**On the test DS Lite**, the merged build: `nets noise` timed 256 answers in 1623 ms, 3409 to 63084 us apart, the commonest low byte 4 times, so about 6 bits each (2 are needed).

## 2027-01-01: wifi join finds the network the first time

On the test DS Lite, `wifi join` often said "no network named ... in range" of a strong network that `wifi scan` had just listed. Two faults in the ARM7's scan:
- **The list was full.** It holds 16 networks, and any heard after that were dropped. Channels are gone through in order, so with enough neighbours on the lower ones, a network on channel 9 had no room. The scan that showed it listed exactly 16.
- **One short listen.** Each channel gets 200 ms, once: one or two beacons. Missing them was the end of it.

**Now** (ARM7 protocol v6):
- **`wifi join`** tells the ARM7 the name. Only networks with that name are recorded, and the channels are gone through up to four times, about 10 seconds, until there is one. Where the first pass finds it, it takes no longer than before.
- **`wifi scan`** keeps the 16 strongest.
- **A scan asked for during another** starts it over. It used to be answered with "no networks".
- `wifi` says "looking for NAME..." while it looks, not afterwards.

Which of the two it was each time isn't known. `boot/arm7/wifitest.c` checks both, with made-up networks, on the build computer: the emulator has no radio. With any one part of the fix taken out, it fails. `build-boot.sh` runs it on every build.

Boot test: 61 checks and the 8 for the cards, all passing. 972 KB free at boot.

**On hardware:** it works on the test DS Lite (step 20 of `HARDWARE-TEST.md`).

## 2027-01-01: a WiFi panel, a calculator and two games

Four more apps for the touch screen, in `userland/touch`, each 14 to 17 KB of code and 8 to 10 KB of data and stack, run from the card:
- **`wifiset`**, desk's WiFi icon, is new. It runs the `wifi` command and reads what it prints, so a 10-second search doesn't freeze it and both remember the same network. Names appear once, the strongest first; encrypted ones are marked LOCK, since the radio can't join them yet.
- **`calc`, `doubles` and `facets`** follow Nugget Linux's Calculator, Doubles and Facets (GPL-2.0), with new drawing. Different from Nugget's calculator: a second operator replaces the first (5 + x 3 is 15), and sums carry on from the whole number, not the ten digits shown (1 / 3 x 3 is 1). Games and best scores are saved.

**Drawing** is shared, in `userland/sdk/paint.c`: an app has one function that draws everything, and any part of the screen is made from it in finished 1 KB pieces, as in Solitaire. Slides and falls go by the clock, so a slow moment drops frames and not speed.

**Home screen:** 14 icons don't fit 12 places. With more than 12, the last place is More, for the next page. The first ones stayed where they were.

**Memory:** the icons took the ROM image over a 4 KB step, and free memory at boot to 968 KB. The boot test's 2.6 KB script was in every image; it's now on the test's own card (`/sd/desktest`). 972 KB again.

**Tests:** each app has one for the build computer (`userland/tests/*test.c`, on `fakedesk.h`), which plays it with made-up input and checks the rules and that no change is left undrawn, mid-slide too. `emu/touchtest.sh` uses all four in the emulator. Boot test 61, cards 8, touch 8, all passing, and `tls-test.sh`. The emulator has no radio, so the WiFi panel's list has only been tried with made-up networks.

**On hardware:** all four work on the test DS Lite (step 21 of `HARDWARE-TEST.md`).

## 2027-01-01: `net get` without a file name

First try of https on the test DS Lite: www.google.com was secured in 982 ms (ECDSA, ChaCha20), and expired.badssl.com was refused as expired. But `net get https://example.com` ended without a word.

- **The bug:** the file's name was worked out after a pass through the network loop, but the headers and the page can come in the same pass, always so for a small page over https. The name was then still NULL when the file was to be created. Plain http had it too. Now the name is chosen when the file is created, which also names it after a redirect's target, not its source.
- **Why no test found it:** every one of `tls-test.sh`'s downloads gave a file name. Four now don't.
- **Read-only folder:** run from `/`, which can't be written to, it only said "couldn't create the file". Now: "this folder is read-only: cd /home and try again".

**Tests:** `tls-test.sh` passes with the five new checks, and fetches the real example.com.

**On hardware:** with the fix, the test DS Lite saves a page over https (step 18 of `HARDWARE-TEST.md`). example.com (577 bytes) took 3.9 s in all. The Wikipedia page (720 KB) came at 36 KB/s, far below the 567 KB/s the emulator gives for decrypting ChaCha20, so the limit is probably the radio, the TCP window (4 packets) or writing to the card. No plain http speed has been noted to compare it with.

## 2027-01-01: Doom, and video memory for programs

An experiment in `userland/doom`: the GBADoom engine, run from the console. No sound. It isn't in the normal build, and the engine and the WAD aren't in this repository.

- **The WAD stays on the card.** The GBA reads it in place from the cartridge. Here sprites and flats go through a 96 KB cache in RAM, and wall columns through 160 KB of the top screen's video memory that isn't shown.
- **First version, on the test DS Lite:** E1M1 at 65.3 frames/s over 1200 frames, the longest 91 ms. It plays well, but ran out of memory twice.

**Bank D:** the kernel now maps the DS's video memory bank D (128 KB, unused until now) after the top screen's own, at 0x06040000. `/dev/fb0` reports it in `smem_len`, and a program can `mmap()` it. Like all video memory it takes no byte writes. Doom keeps the fixed part of each level there.

Also for memory: the status bar's faces are read when needed, and a leak of each level's list of things is fixed.

**Result, in the emulator:** all nine shareware levels run. E1M1 to E1M8 in one go, with free memory split into small pieces, needs at most 199 of Doom's 260 KB. E1M6, the biggest, runs at 42 frames/s, E1M1 at 61.

**Tests:** the same pictures as on the build computer, and with any cache sizes (`cachetest.sh`). 20,000 frames of random play on each level, twice, on the build computer. Moose's own checks: 77, all passing. 972 KB free at boot, as before; the boot test wants 970.

**On hardware:** bank D and the bigger levels have not been tried yet (step 22 of `HARDWARE-TEST.md`). Tearing is likely: a frame is copied while the screen is being drawn.
