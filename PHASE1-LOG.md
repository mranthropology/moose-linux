# Phase 1 log

## 2026-12-15: Interrupts, timer, keypad

On DeSmuME, DS mode (`out/phase1-timer-keypad.png`):
- the kernel takes timer interrupts at 100 Hz;
- `sleep` works;
- `/proc/uptime` advances;
- the shell reacts to the A button.

At boot, init prints:
```
uptime: 4.26 1.03
  16:        430  NDS   5 Edge   nds-timer2
/ #
/ #          <- A pressed twice by the harness (KEYS="6:x 7:x")
```

### Where the code lives
- `kernel/src/arch/arm/mach-nds/` is the source of truth for machine code from Phase 1 on:
  - `docker/build-boot.sh` copies it into the work tree before each build;
  - `docker/mkpatch.sh` regenerates `kernel/patches/0003-ARM-nds-irq-timer-drivers.patch` from it, relative to the tree after patch 0001, so a fresh `./build.sh` gets it too. Run it after editing:
    `docker run --rm -v dsl-work:/home/build/work -v "$PWD/kernel:/kernel" -v "$PWD/docker:/scripts:ro" dsl-build /scripts/mkpatch.sh`
- The drivers sit in `mach-nds/` for now. For upstreaming they'd move to `drivers/irqchip/`, `drivers/clocksource/` and `drivers/input/keyboard/` with DT bindings.

### Drivers (all probed from the device tree, `kernel/dts/nds-ds.dts`)
- **`irq.c`: interrupt controller** (`nintendo,nds-irq`, IME/IE/IF at `0x04000208`):
  - one-cell interrupt specifiers;
  - `handle_level_irq`, with ack done by writing 1 to IF;
  - registered with `set_handle_irq`.
  - The IRQ exception uses the kernel's own vectors at 0 (ITCM), not the BIOS handler.
- **`timer.c`: timers** (`nintendo,nds-timer` at `0x04000100`):
  - **Clocksource and `sched_clock`:** timers 0+1 cascaded into a 32-bit counter at the 33.513982 MHz bus clock. It wraps every 128 s. Reads go high, low, high, so a carry between the two halves can't give a torn value.
  - **Clockevent:** timer 2 at F/64 (523,656 Hz, about 2 µs resolution, 125 ms maximum), periodic and oneshot. The hardware always reloads, so the IRQ handler stops it in oneshot mode.
  - Timer 3 is left free.
- **`keypad.c`: buttons** (`nintendo,nds-keypad`, KEYINPUT at `0x04000130`):
  - polled every 20 ms with the input core's poller. The keypad IRQ fires only on press, so it can't report releases.
  - Placeholder keymap until there's an on-screen keyboard: A=Enter, B=Backspace, Select=Tab, Start=Esc, D-pad=arrows, R=Ctrl, L=Shift. It can be changed at run time with `EVIOCSKEYCODE`.
  - X/Y, touch and the lid are on the ARM7 (Phase 2, IPC FIFO).

### Harness
- `KEYS="t:key ..." ./emu.sh` taps keys into the DeSmuME window with xdotool at the given second. DeSmuME's default bindings: A=`x`, B=`z`, Select=`Shift_R`, Start=`Return`, D-pad=arrow keys, R=`w`, L=`q`. Confirmed for A; the rest come from DeSmuME's defaults and haven't been tested.
- Init now runs `free -k`, then `sleep 1`, and prints uptime and timer interrupts on every boot. A boot that hangs on `sleep` means the timer is broken.

### Size
Kernel `_end` went from `0x02157abc` to `0x02159adc`: 8 KB for all three drivers. 1,596 KB free at the prompt.

### Not done / next
- `lpj=33000` is still in the bootargs. Calibration would work now, but skipping it saves boot time.
- ~~Caches and the MPU are off~~: wrong, see the next entry. They were already on.
- Plan items left in Phase 1:
  - a BlocksDS loader (`boot.nds`), instead of the direct-boot stub;
  - a CI-style boot test that checks for the prompt (the harness pieces exist);
  - the profiler.

## 2026-12-15: Caches and MPU

### They were already on
- The stub turns caches and the MPU off, but the kernel's own `__arm946_setup` (`proc-arm946.S`) turns them back on. The boot log shows `cr=0001107d`: I-cache, D-cache and MPU enabled (`out/phase1-caches-mpu.png`; init now prints the `CPU:` lines from `dmesg`).
- The regions it sets up suit the DS as they are:

| Region | Range | Cached | Kernel | User |
|---|---|---|---|---|
| 0 (background) | all 4 GB: I/O, VRAM, BIOS, mirrors | no | rw | none |
| 1 | `CONFIG_DRAM_BASE`/`SIZE`: main RAM incl. the ROMfs | I+D, write-buffered | rw | rw (and execute) |
| 2 | `CONFIG_FLASH_MEM_BASE`/`SIZE`: GBA slot, 32 MB | I+D | rw | read-only |

- Consequences for later phases:
  - The ARM7 shared area at `0x027FF000` is a main-RAM mirror outside region 1. It's uncached and kernel-only, which is what IPC wants.
  - User code can't touch VRAM. On real hardware, a program that mmaps `/dev/fb0` and writes to it directly will fault. The console isn't affected.

### Fixed
1. **Mainline bug in `arm946_flush_kern_cache_all`**: patch `0004-ARM-arm946-fix-D-cache-index-loop.patch`, written as an upstream-style commit.
   - The clean+invalidate-by-index loop puts the segment at bit 29 and the line index at bit 4. The ARM946E-S wants segment [31:30] and index from bit 5, which is what libnds `DC_FlushAll` uses on the DS.
   - The inner loop also only ends on a borrow from the whole register. For segments 1–3 it runs on through every lower value: about 10⁸ iterations per full flush, and segments 2–3 are never cleaned.
   - The fix walks 4 segments × `CACHE_DENTRIES` lines.
   - Worth sending upstream once it's tested on hardware. It's moot if ARM946 support is removed in 7.5.
2. **D-cache size.** The DS/DSi ARM946E-S has a 4 KB D-cache (8 KB I-cache); the kernel assumed 8 KB. `CPU_DCACHE_SIZE` has no prompt, so `mach-nds/Kconfig` re-declares it with `default 0x00001000 if ARCH_NDS`. It's read before `mm/Kconfig`, so that default wins.
3. **Stub D-cache clean.** Before turning caches off, the stub now cleans and invalidates the whole D-cache by index, then drains the write buffer. On hardware, the loader's last writes of the kernel, DTB and ROMfs may still be in dirty lines.
4. **Stub clears the V bit.** Firmware leaves high vectors on (`0xFFFF0000` = BIOS). The kernel clears V in `paging_init()`, but any exception before that went to the BIOS. The kernel's earlier `cr=0001307d` print showed V still set at `setup_processor()`.

### What the emulator can't tell us
- **MPU permissions:** `/bin/mputest` reads KEYINPUT from user mode. DeSmuME doesn't enforce MPU permissions, so it reads `0x03ff` with no fault. On hardware this should be SIGSEGV/SIGBUS. The message says so.
- **Cache behaviour and speed:** DeSmuME doesn't model the cache (no incoherency, no timing difference), so there's no speedup to measure and cache maintenance bugs won't show. Both need real hardware (Phase 2).

### Watch
- The ROMfs is 501 KB of its 512 KB window (`mputest`, `hello0` and `hello1` included). The next userland addition needs a bigger window (1 MB, moved to an aligned address) or the test programs dropped. `mknds.py` fails the build if it overflows.

## 2026-12-15: Automated boot test

`./test-boot.sh` (or `./test-boot.sh --build` to rebuild userland, kernel and `.nds` first) boots the image in headless DeSmuME and exits 0 on pass, 1 on fail. Results go to `out/test/`: `result.txt`, plus `boot` and `keys` screens as `.png` and `.txt`.

### How it reads the screen
fbcon draws the 4×6 font on a fixed 64×32 grid, so `emu/screen2text.py` matches each cell of the screenshot against the font's glyphs and gets the exact text:
- the glyph table `emu/font4x6.txt` is extracted from the kernel's `lib/fonts/font_mini_4x6.c` (public domain);
- no OCR is involved;
- `0` and `O` share a glyph and both read as `0`;
- unknown cells, such as the cursor, read as `?`.

It also works as a general "what's on the screen" tool for the harness.

### Checks (`emu/boottest.sh`)
| Check | Passes when |
|---|---|
| prompt | init's last line (`mputest exit`) is followed by `/ #` within `BOOT_TIMEOUT` (40 s; it takes about 5 s) |
| no-panic | no `Kernel panic`, `Oops`, `Unable to handle`, `BUG:` |
| banner | `DSLinux (mainline` shown |
| timer-sleep | `uptime` ≥ 1.0 s after init's `sleep 1` (a broken timer hangs here, then the prompt check fails) |
| timer-irq | `nds-timer2` count > 0 in `/proc/interrupts` |
| caches-mpu | `cr=` has I-cache, D-cache and MPU bits (`0x1005`) |
| low-vectors | `cr=` V bit (`0x2000`) clear |
| free-memory | `free` ≥ `MIN_FREE_KB` (1200) |
| keypad | pressing A (Enter) adds a prompt line |

### Verified
- The current image passes all 9 checks; exit 0.
- An image with the ROMfs magic overwritten fails 8 checks. The screen shows "Unable to mount root fs" and the test stops after 1 s; exit 1.
- `MIN_FREE_KB=4000` fails only free-memory; exit 1.

### Limits
- DeSmuME only (DS mode). It can't check MPU enforcement or caches; see the previous entry.
- Not wired into a CI service; the project has no remote repo yet. It runs anywhere with Docker.
- The checks depend on the inittab's boot-time lines (`free`, `uptime`, `dmesg`, `mputest`). Change them together.

## 2026-12-15: GitHub repo and CI

- Repo: **github.com/mranthropology/dslinux-modernization** (private).
- `.github/workflows/boot-test.yml` runs on every push to `main`, on pull requests and on demand:
  1. free disk space;
  2. restore or build the toolchain;
  3. fetch and patch Linux (`PREPARE_ONLY=1 ./build.sh`);
  4. `./userland.sh`, `./boot.sh`;
  5. `./test-boot.sh`;
  6. upload `out/test/`, the `.nds` and the config as the `boot-test` artifact.
- The work tree is a host directory (`WORKVOL=$PWD/work`) in place of the Docker volume, so the toolchain (368 MB: `x-tools` + `src`) can go in the Actions cache. It's keyed on `docker/build-toolchain.sh` and `docker/Dockerfile`, so changing either rebuilds it.

### First green run (run 3)
| Step | Time |
|---|---|
| Toolchain from scratch (2-core runner) | 40 min |
| Fetch + patch Linux | 21 s |
| uClibc + BusyBox + ROMfs | 52 s |
| Kernel + DTB + stubs + `.nds` | 1 min 49 s |
| Boot test | 23 s, **9/9 PASS** |

**Reproducibility check:** the kernel, DTB and stubs in CI's from-scratch `.nds` are **byte-identical** to the local build. So patches 0001–0004 plus `kernel/src` reproduce the hand-edited work tree exactly. Only ROMfs bytes differ: the size is the same, and each FLAT header carries a build date.

### What broke on the way
1. **Run 1:** out of disk in crosstool-ng's final GCC build (13 GB free on the runner). Fix: delete preinstalled .NET/Android/GHC/CodeQL/Boost first, which gives 34 GB free.
2. **Run 2:** `gmplib.org` served `gmp-6.3.0.tar.xz` with a bad SHA-512, and crosstool-ng aborts instead of trying the next mirror. Three fixes:
   - GNU mirrors now come first for GMP, MPFR and MPC (`build-toolchain.sh`).
   - The failure was hidden by `./toolchain.sh | tail` without `pipefail`, so the job now uses `shell: bash` (`-eo pipefail`).
   - The empty result had been cached. The cache is now saved only after `gcc` and `elf2flt` are checked; the bad entry was deleted.

### Cached runs
With the toolchain restored from cache, a run takes about **4 minutes**:
- restore 7 s, then fetch and patch, userland, kernel and the boot test (9/9 PASS);
- the disk cleanup (3 min) now runs only when the toolchain has to be built.

## 2026-12-15: Kernel log to the host, and a ROMfs window that fits

### Debug channel (`arch/arm/mach-nds/nocash.c`, `CONFIG_NDS_NOCASH_CONSOLE`)
- **What DeSmuME supports (probed with a test ROM):** only the no$gba "message" sequence (`mov r12,r12; b 1f; .hword 0x6464,0; .asciz "text"`). The no$gba I/O ports (0x04FFFA10/18/1C) do nothing.
  - The text is printed to stdout with no newline added.
  - `%r0%`-style tokens are expanded; a lone `%` prints as is.
  - 130+ characters per message work.
  - It works with the default console type; `--console-type DEBUG` isn't needed.
- **How the driver works:**
  - The text has to sit inline after the instruction, so the stub lives in `.data`: each 120-byte chunk is copied in, then `flush_icache_range`, then the call.
  - On hardware the sequence is a no-op plus a branch.
- **Why it isn't a `struct console`:** consoles only get messages that pass the global console loglevel. With `loglevel=5`, a console saw just one warning line, and 7.3.9 has no per-console loglevel.
  - So the driver reads the printk ring buffer directly with a `kmsg_dump_iter`.
  - A deferrable timer drains new records every 50 ms.
  - A kmsg dumper drains the rest on panic or oops. It uses a trylock there, since the code that died may hold the lock.
  - The first drain, at `console_initcall`, replays the 4 KB buffer from "Linux version" on.
  - The screen stays at loglevel 5.
- **Harness:**
  - `emu/run.sh` and `emu/boottest.sh` run DeSmuME under `stdbuf -oL`.
  - The boot test writes `out/test/kernel.log` (stdout minus emulator noise) and adds two checks: `debug-log` (the "Linux version" line arrived) and `no-panic-log`. 11 checks now.
- **Verified:**
  - A normal boot gives 74 lines, from "Linux version" to "random: crng init done".
  - An image patched to boot with `init=/nonexis` captures `Kernel panic - not syncing: Requested init /nonexis failed (error -2)`. `no-panic-log` fails and the test exits 1, as it should.
  - The screen-only checks would have had nothing to go on there: they show a panic but not why.

### ROMfs window (`0005-mtd-physmap-do-not-round-plain-windows.patch`)
- **Cause of the old 512 KB limit:** `physmap-core.c` sizes every window `BIT(fls64(size) - 1)`, i.e. rounded down to a power of two.
  - That rule is only needed for GPIO-extended windows. It arrived when gpio-addr-flash.c was merged into physmap-core.c (v5.1); before that, physmap used the resource size.
  - The patch uses the exact resource size when there are no address GPIOs. It's upstreamable.
- **The window is now sized to the image:**
  - `build-boot.sh` rounds the ROMfs size up to 4 KiB and passes it to the DTS through `cpp` (`ROMFS_SIZE`).
  - The DTS computes the second memory bank from it.
  - `mknds.py` caps the ROMfs at 1 MiB, up from a fixed 512 KiB.
  - RAM is given up only for what the ROMfs uses: today 504 KB (0x7e000), which gives 8 KB back.
- **Verified:**
  - The real image boots (11/11).
  - A copy padded to 720 KB boots too (11/11): window 0xb4000, free memory 1380 KB, down exactly 224 KB.
  - So the real limit on userland is now the free-memory floor in the boot test (1200 KB), not the window.
- CI run 49636171436 passes 11/11, which confirms 0005 applies on a fresh tree.
