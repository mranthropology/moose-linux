# Moose Linux: port plan

Drafted 2026-12-10, revised the same day with lessons from Nugget Linux. Status: research only, nothing built or tested.

## Goal

The project is **Moose Linux** (renamed from "DSLinux modernization" on 2026-12-15).

Run a current-generation mainline Linux kernel and a modern userland on the Nintendo DS/DS Lite (the DSi later), replacing DSLinux's uClinux 2.6.14 tree and its 2006-era toolchain. Build variants:

| Variant | Hardware | Contents |
|---|---|---|
| **dsi-full** | DSi, 16 MB | Shell, storage, sound, Wi-Fi, optional desktop |
| **ds-shell** | DS/DS Lite, stock 4 MB | BusyBox shell only (Nugget-style budget) |
| **ds-plus** | DS/DS Lite + slot-2 RAM cart | Close to dsi-full |

## Proof point: Nugget Linux

[Nugget Linux](https://github.com/ActionRetro/nugget-linux) runs mainline **Linux 7.3.5** on a stock 4 MB Mac Plus (68000, no MMU), booting from floppies into a shell, with networking and a Nano-X desktop. About 410 KB is still free with the desktop running. It's the closest working model for this project. Its structure and techniques are adopted throughout this plan and marked **[Nugget]**.

It, in turn, started from Colin Maykish's [Mackerel-08](https://github.com/crmaykish/mackerel-linux) 68000 port, whose board support is about 400 lines plus a serial driver. Starting from a working minimal port, not from scratch, is the pattern to copy.

## Constraints that shape everything

- **CPU support is leaving mainline, and has been unbuildable for years** (verified 2026-12-10; see `PHASE0-LOG.md`).
  - The ARM946 CPU code (`CPU_ARM946E`, `proc-arm946.S`) is still in v7.3 and 7.4-rc6. Deletion is now likely in 7.5.
  - Since **5.18** (commit `2f618d5ef5dd`), no-MMU ARM is forced to Cortex-M (`ARM_SINGLE_ARMV7M def_bool !MMU`). No platform can select ARM946, and in practice none could for some time before that.
  - So no kernel is a "last good" one. Every kernel needs a Kconfig patch restoring a no-MMU ARMv5 path, plus an `ARCH_NDS` that selects `CPU_ARM946E`, plus bit-rot fixes.
  - **Kernel pin: 7.3.x.** It's the newest release that still carries the ARM946 code. It's also the same base Nugget proves on no-MMU.
  - **[Nugget]** Keep all kernel changes as one patch (or a patch series) against a pinned commit, not a long-lived fork.
- **Expect bit-rot.** The shared no-MMU ARMv4/v5 code paths haven't been built in mainline since at least 2022. The first build's error list is the inventory of work.
- **Memory.**
  - DS: 4 MB main RAM. Nugget shows a mainline shell fits in 4 MB with careful work, so **ds-shell** is a real target, not a write-off.
  - DSi: 16 MB, four times the Mac Plus.
  - Slot-2 RAM carts: up to 32 MB on the slower 16-bit GBA bus.
  - **Target order changed 2026-12-15:** the DS/DS Lite comes first. It's the hardware on hand (a DS Lite with a slot-1 flashcart), and Phase 0–1 already run on 4 MB. The DSi is deferred until there's a DSi to test on; melonDS's DSi mode also needs BIOS, firmware and NAND dumps from a real DSi.
- **Two CPUs.** The ARM9 runs Linux. The ARM7 owns touch, sound, RTC, power, firmware flash and Wi-Fi, reachable only through the IPC FIFO. A companion ARM7 program is part of the port. Nugget has no equivalent, so this is new work with no template.
- **No fork().** Userland must be no-MMU friendly: vfork only, FLAT binaries.

## Architecture

```
SD card / flashcart
 └─ boot.nds  (BlocksDS loader: ARM9 stage + ARM7 companion firmware)
     ├─ reads image with libnds file I/O, progress bar on screen   [Nugget]
     ├─ takes over the machine; decompresses kernel + ROMfs
     │   using the kernel's own zlib                                [Nugget]
     ├─ DS only: unlocks slot-2 RAM, reports size in DTB
     ├─ starts ARM7 companion (stays resident)
     └─ jumps to kernel (r2 = DTB)

Linux 7.3.x (ARM9, no-MMU, MPU-based)
 ├─ mach-nds: irqchip, timers, MPU/cache/TCM setup
 ├─ mailbox driver over IPC FIFO  ──►  ARM7 companion
 │    ├─ input: touchscreen, X/Y, lid
 │    ├─ ALSA sound
 │    ├─ RTC, power/backlight
 │    └─ Wi-Fi (later)
 ├─ simple-framebuffer on VRAM (both screens) + fbcon
 ├─ keypad (KEYINPUT, ARM9 readable)
 ├─ root: ROMfs appended to the kernel, mounted in place via
 │   MTD_UCLINUX, so programs run from it without copies           [Nugget]
 │   (DS + slot-2 flashcart: ROMfs could sit in slot-2 space, XIP)
 └─ storage: DSi SD (SDMMC) / DS DLDI shim for /home and packages

Userland: thread-free uClibc-ng + BusyBox (FLAT via elf2flt)        [Nugget]
```

**Why ROMfs rather than initramfs [Nugget]:** an initramfs is unpacked into RAM, so its contents cost memory twice and every program's code is resident whether it runs or not. With ROMfs mounted in place, programs run where they sit. Code isn't copied per process, and a program costs nothing extra until it runs. On a DS/DS Lite with a slot-2 cart, putting the ROMfs in the cart's address space would take it out of main RAM entirely, as Mackerel-08 does from flash. That needs position-independent FLAT binaries on ARM. **Verified 2026-12-15:** BusyBox runs in place from the ROMfs, built as uClinux-ARM XIP PIC (GOT at `r10`, `-msingle-pic-base`); see `PHASE0-LOG.md`.

## Tooling

| Need | Choice | Notes |
|---|---|---|
| Build environment | **Docker** image (Debian), as Nugget | On macOS, the kernel tree needs a case-sensitive volume |
| DS homebrew SDK (loader + ARM7 firmware) | **BlocksDS** | Maintained successor to the devkitARM/libnds stack |
| Userland toolchain | **crosstool-ng** `arm-*-uclinux-uclibc(eabi)`: GCC (Nugget uses 16.2) + uClibc-ng + elf2flt, `CT_ARCH_USE_MMU` off, `CT_ARCH_BINFMT_FLAT=y`, soft float, `-mcpu=arm946e-s` | Nugget's `docker/build-toolchain.sh` is the template; it asserts the config so a wrong toolchain fails loudly |
| Lean C library | Second uClibc-ng build (`docker/build-uclibc.sh`): **XIP PIC** (`-fpic -msingle-pic-base -mpic-register=r10 -mno-pic-data-is-text-relative`), 512-byte stdio buffers, no threads | **[Nugget]** structure. The XIP flags are DS-specific: crosstool-ng's stock PIC is text-relative and breaks when text runs in place |
| Kernel cross compiler | Debian `arm-linux-gnueabi-` or the crosstool-ng toolchain | `-march=armv5te -mtune=arm946e-s` |
| FDPIC | Not used | FLAT is proven on no-MMU (Nugget, Mackerel). Revisit only if shared libraries become worth the cost |
| Emulators | **DeSmuME** headless in Docker (in use: `emu.sh`, Xvfb screenshots), **melonDS** (accurate, DSi mode), **BizHawk** (melonDS core + Lua), no$gba (debugger) | melonDS's Homebrew cask fails Gatekeeper and isn't bypassed; DeSmuME covers DS mode for now |
| Reference code | Old DSLinux tree (SVN / ipwndev/DSLinux), Nugget Linux, Mackerel-08 | All GPL |

## Phases

### Phase 0: Feasibility spike (go/no-go)
1. ~~Get a no-MMU ARM946 kernel to build on 7.3.x~~ **Done 2026-12-15:** 7.3.9 links with two small patches (Kconfig path + stub `ARCH_NDS`, and a 7.3.y `mmdrop_async` no-MMU fix). Tinyconfig image is 1.5 MB in RAM. See `PHASE0-LOG.md`.
2. ~~Bring up the Docker build image and crosstool-ng toolchain; build a FLAT BusyBox.~~ **Done 2026-12-15** (colima, crosstool-ng 1.29.0, GCC 16.2, BusyBox 1.38.0).
3. Write the **memory budget** up front, to verify after the first boot. **[Nugget]** method; for the DS:
   4 MB − kernel (~0.8–1.2 MB) − ROMfs (~0.3–0.5 MB) − framebuffers (VRAM, not main RAM) = roughly 2.3–2.9 MB for page cache, kernel heap and programs.
4. ~~Boot on melonDS with a hard-coded framebuffer console.~~ **Done 2026-12-15 on DeSmuME:** 7.3.9 reaches a BusyBox shell prompt from a ROMfs root on MTD, BusyBox running in place, 23 KB RAM per process. Kernel is 1.83 MB, the main memory problem. **Result: go.**
- **Exit:** kernel prints and reaches a BusyBox shell from ROMfs. If no kernel can be made to build, stop or fall back to modernizing the 2.6.14 tree in place.

### Phase 1: Minimal boot + test harness (emulator)
1. `boot.nds` loader with BlocksDS: progress bar, take over, decompress with the kernel's zlib, jump. **[Nugget]** stage-2 design.
2. ~~`arch/arm/mach-nds`: board file, IME/IE/IF interrupt controller, clocksource/clockevent on the hardware timers (cascade the 16-bit timers).~~ **Done 2026-12-15** (386 lines including the ARM9 keypad driver): sleep works, the timer runs at 100 Hz, and A/B/D-pad/L/R/Start/Select reach the shell. See `PHASE1-LOG.md`.
3. Device tree: `nintendo-dsi.dts` + shared `nds.dtsi`, a `simple-framebuffer` node on VRAM.
4. **Emulator test harness [Nugget `mame/`]:** scripted boot test, scripted key and touch input, screenshot capture and "screen stopped changing" detection, and a debug channel to the host (no$gba debug port or an emulator hook).
   **Mostly done 2026-12-15:** `./test-boot.sh` (11 checks, exit status, screen read as exact text from the console font), scripted button input, and a host debug channel (`nocash` driver: the whole kernel log, every level, to DeSmuME's stdout → `out/test/kernel.log`). Still to do: touch input (needs the ARM7).
5. **Kernel sampling profiler [Nugget `/proc/pcprof`]:** behind a config flag, for measuring only.
- **Exit:** a CI-runnable script boots the image in an emulator and checks the shell prompt.

### Phase 2: Real hardware + input (DS/DS Lite)
Retargeted 2026-12-15 from the DSi to a DS Lite with a slot-1 flashcart.
1. ~~**ARM7 companion firmware v1**, freestanding C built with the existing cross GCC (no BlocksDS): IPC FIFO protocol, touchscreen (SPI TSC, calibrated from the firmware user settings), X/Y buttons, lid switch. RTC and power later.~~ **Done 2026-12-15** (452 bytes). See `PHASE2-LOG.md`.
2. ~~**Linux side:** IPC FIFO driver (receive IRQ), input driver for touch, X/Y and the lid.~~ **Done** (`mach-nds/arm7.c`).
3. ~~**Emulator test:** stylus taps in the harness, checks that touch and X/Y reach Linux.~~ **Done** for touch and the keyboard (14 checks). DeSmuME's CLI never sets the ARM7's X/Y/lid bits, so those wait for hardware.
4. ~~**On-screen keyboard** on the bottom screen (sub-engine bitmap framebuffer).~~ **Done** (`mach-nds/osk.c`).
5. ~~**Real hardware:**~~ **Done 2026-12-15:** boots to the prompt from a slot-1 flashcart (`HARDWARE-TEST.md`). The direct-boot `.nds` from the flashcart. A `boot.nds` loader (BlocksDS, progress, decompression) only if the flashcart loader needs one.
- **Exit:** typing at a shell on a DS Lite. **Met 2026-12-15**: `uname`, `ls`, `top` typed on the on-screen keyboard on the test DS Lite. ITCM dependency fixed (stub9 sets the TCMs). Open: X/Y/lid aren't confirmed on hardware yet.
- Deferred: the DSi (`nintendo-dsi.dts`, SCFG, 16 MB) until there's hardware to test on.

### Phase 3: Memory tuning (the ds-shell variant)
Nugget's patch is about 6,400 added lines, and much of it is core kernel tuning rather than drivers. Budget for the same kind of work:
1. Kernel: `SLUB_TINY`, `BASE_SMALL`, no SYSFS/SYSCTL in ds-shell; review Nugget's changes to `mm/page_alloc.c`, `mm/slub.c`, `mm/nommu.c`, `fs/pipe.c`, `fs/binfmt_flat.c`, `drivers/tty`, the scheduler and TCP metrics. Port the ones that help.
2. Userland: set each binary's stack with `flthdr -s` so a process starts in at most **32 KB of contiguous memory**, since fragmentation is the real limit at 4 MB. Strip the BusyBox applet set. Write small tools in C, not shell.
3. Measure free RAM at the shell in emulator and on hardware; record it in the plan.
- **Exit:** ds-shell boots on a stock 4 MB DS Lite and runs BusyBox reliably.

### Phase 4: Storage
1. DSi: SD via the SDMMC controller. It's Toshiba TMIO-style; evaluate mainline `tmio_mmc`. Decide whether the ARM9 or the ARM7 drives it.
2. DS: block driver calling the DLDI driver the loader leaves in memory, ported from DSLinux. Isolate it. **Written 2026-12-16** (`mach-nds/dldi.c`, a new blk-mq driver, and a 16 KB stub), tested in DeSmuME with our own CompactFlash DLDI driver; see PHASE4-LOG.md. **Confirmed on hardware 2026-12-16** (DSpico, 256 GB card: read, write, clean power-off).
3. The root stays ROMfs (read-only, run in place). The SD card mounts at `/sd`; `/home` and `/opt` are links to `moose/home` and `moose/opt` on it, and `/opt/bin` is on the PATH (done 2026-12-16).
- **Exit:** persistent user data and add-on packages survive reboot.
- Cost: about 390 KB of RAM (block layer, FAT, buffers), after kernel patch 0006 took back 256 KB of iomap pools.

### Phase 5: DS + slot-2 (ds-plus variant)
1. Loader: slot-2 RAM unlock sequences (SuperCard, M3, G6, EZ, Opera Expansion Pak); pass the region as a second memory bank in the DTB.
2. Experiment: put the ROMfs in slot-2 space and run programs in place from there.
3. `nintendo-ds.dts`, `nintendo-ds-lite.dts`.

### Phase 6: Sound, power, polish
1. ALSA driver backed by the ARM7 mixer.
2. Backlight, power-off and sleep via the ARM7. Power-off done 2026-12-16 (ARM7 v3 POWEROFF, `poweroff`, desk's OFF; unmounts the SD card first).
3. Second-screen console or framebuffer.

### Phase 7: Networking
1. DS: Mitsumi Wi-Fi, WEP only, via the ARM7 plus a netdev shim (port from DSLinux).
2. DSi (DSi mode): Atheros SDIO Wi-Fi. Check whether mainline `ath6kl` fits; if so, WPA2.
3. Use config fragments so networking is a separate image variant. **[Nugget]** `macplus_net.config`.
- **Exit:** `dropbear` reachable over Wi-Fi.

### Phase 8 (optional): Desktop
Revised 2026-12-15 after reading Nugget's `desktop/README.md`, `userland/nugdesk.c` and its SDK docs.

**What Nugget learned.** Nugget shipped Nano-X first, then **replaced it on 2026-12-04 with NugDesk**: one program that draws straight to the framebuffer, with no window server.
- Apps are separate processes. Each gets two pipes and sends **batched drawing commands**; nothing waits for a reply, since a round trip was about 20 ms on a 68000.
- The desktop **keeps each window's picture**, so an uncovered or moved window redraws without asking the app.
- Its SDK rules:
  - an app's data + bss + stack stays under 32 KB, because no-MMU allocation rounds up to a power of two;
  - no stdio or malloc in the app library (Hello is 16 KB);
  - bundled apps share one multi-call binary;
  - "never flash": a change is drawn as one batch.
- Testing: a script mode for mouse and key input (`NUGDESK_SCRIPT`), and "when did the screen stop changing" timing.
- Their earlier Nano-X lessons still hold:
  - FIFOs instead of sockets, so no `CONFIG_UNIX`;
  - the pointer drawn by the kernel, so it keeps moving while the desktop is busy;
  - no big static arrays.

**Plan: a NugDesk-style desktop for Moose Linux, not Nano-X or X11.** Same model: one desktop process, apps over pipes with batched commands, and a small app library.

**What the DS has that the Plus didn't**, and should shape it:
- **656 KB of VRAM, mostly idle.** Today we use bank A (top screen) and bank C (bottom screen); the rest is free. Window pictures and back buffers can live in spare banks instead of main RAM. This is the biggest memory lever. At 16 bpp a full-screen picture is 96 KB, against 22 KB for a whole 1-bit Plus screen.
- **8 bpp paletted bitmaps** (BG mode 5, 256 colours) halve every picture: 48 KB a screen.
- **2D hardware:** 4 background layers and 128 sprites per engine, plus hardware scroll.
  - The terminal can scroll by moving a background instead of copying 96 KB.
  - Drag outlines, a text cursor or a held-key highlight can be sprites.
- **Two screens, one of them touch:**
  - The top screen shows output and windows. The bottom is for input: the keyboard, plus a strip of running apps.
  - There's no pointer to draw. The in-kernel on-screen keyboard plays the part of Nugget's kernel-drawn pointer: input that keeps working while userland is busy.

**Small steps that pay off before any desktop:**
1. ~~**Hardware-scrolled console.** Move the top screen from VRAM display mode to an engine-A bitmap background, and give the framebuffer driver hardware panning. Scrolling then costs a register write, not a 96 KB copy, so `top`, `ls` and `dmesg` would draw much faster.~~ **Done 2026-12-15** (`mach-nds/fb.c`): 8-bit 512×512 background in VRAM A+B; 300 lines of output went from 1.55 s to 0.78 s in DeSmuME.
2. ~~**Let a program take the bottom screen.**~~ **Done 2026-12-15**, differently: the bottom screen is `/dev/fb1`, and the keyboard steps aside while a program holds it open (not on `KD_GRAPHICS`, which belongs to the top screen's console). Part of milestone 1 below.
3. ~~**Scripted input for tests,**~~ **Done 2026-12-16:** `desk -s FILE` (milestone 3).

### Phase 9: Distribution
1. One build script producing every variant from config fragments, in Docker. **[Nugget]** `make-floppy.sh plus [set]`.
2. CI: build, then boot each image in the emulator harness from Phase 1.
3. Docs: install for DSi (TWiLight/Unlaunch) and DS (flashcart, optional slot-2).

## Long-term maintenance options (decide after Phase 2)

- **A. Freeze on 7.3.x as a pinned patch.** The Nugget model. Simplest.
- **B. Carry ARM946 support forward** in later kernels by reverting the removal. Cost grows over time.
- **C. Upstream.** Unlikely to reverse a deliberate deprecation without a real user base and a maintainer.

## Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Restored no-MMU ARMv5 path has too much bit-rot on 7.3.x | Blocks project | Phase 0 go/no-go; an older tree (5.15 LTS or 5.17) has less rot but needs the same Kconfig work |
| 7.3.x isn't an LTS: no long-term stable fixes | Security and bug fixes stop | Acceptable for a hobby device; backport selectively |
| 4 MB too tight even with tuning | ds-shell dropped | DSi and ds-plus still work; Nugget suggests it's achievable |
| Position-independent FLAT for in-place execution on ARM is shaky | ROMfs costs more RAM | Run in place from main-RAM ROMfs first; slot-2 placement is optional |
| DLDI shim fragile / third-party DLDI licensing | DS storage unreliable | Prioritize DSi SD |
| Wi-Fi complexity | No networking | Defer; separate variant |
| ARM7 companion is all new work | Schedule | Mine DSLinux's ARM7 code; keep the protocol small |

## Open questions to answer first

1. ~~Has the removal merged?~~ Answered 2026-12-10: the CPU code is still in 7.4-rc6; the Kconfig path has been gone since 5.18.
2. ~~How much bit-rot?~~ Answered: one generic no-MMU link error, no ARM946-specific breakage at tinyconfig. More may appear as drivers and features are enabled.
3. Does crosstool-ng's ARM uClinux target produce working FLAT binaries for ARMv5 with current GCC?
4. Which emulator gives the best scripted-test hooks: DeSmuME Lua, BizHawk + melonDS, or melonDS directly?
5. Can the DSi ARM9 own the SDMMC controller directly (SCFG), and does `tmio_mmc` fit?
6. Does `ath6kl` support the DSi Wi-Fi chip revision?
7. Which of Nugget's core-kernel memory changes are architecture-independent and portable as-is? Partly answered 2027-01-01: programs from any run of free pages, dropping the file cache when needed, keeping the out-of-memory killer out of `do_mmap()`, and a smaller reserve, all in (patch 0007, `PHASE8-LOG.md`). Its `slub`, `pipe` and `binfmt_flat` changes haven't been tried.

## Sources

- DSLinux: https://www.dslinux.org/ · https://www.dslinux.org/wiki/UsingDSLinux.html · https://www.dslinux.org/wiki/CompilingDSLinux.html
- Mirrors/forks: https://github.com/ipwndev/DSLinux · https://github.com/huntsman33/dsix
- Nugget Linux (Mac Plus, mainline 7.3.5, no MMU, 4 MB): https://github.com/ActionRetro/nugget-linux, especially `PLAN.md`, `docker/`, `userland/build-userland.sh`, `floppy/stage2.c`, `patches/linux-7.3.5-macplus.patch`, `desktop/README.md`
- Mackerel-08 (the 68000 port Nugget started from): https://github.com/crmaykish/mackerel-linux · https://hackaday.io/project/183861-mackerel-68k-linux-sbcs
- No-MMU ARMv4/v5 removal: https://lists.infradead.org/pipermail/linux-arm-kernel/2022-March/724350.html · https://lore.kernel.org/linux-arm-kernel/20220316211315.2819835-1-arnd@kernel.org/T/ · https://phoronix.com/news/Linux-Drop-Old-ARM-2027 · https://phoronix.com/news/Clearing-Old-ARM-Code-Challenge · https://lwn.net/Articles/1101211/
- ARM FDPIC GCC series (not used, for reference): https://gcc.gnu.org/pipermail/gcc-patches/2019-August/528800.html

### Phase 8 milestones (PDA-style layout, chosen 2026-12-15)

A PDA-style layout was chosen over Nugget's overlapping windows: the front app full screen on top; launcher, task switcher and keyboard on the bottom. The structure follows NugDesk: one desktop process drawing straight to the screens, apps as separate small programs sending it batched drawing over pipes.

1. ~~**Groundwork.**~~ **Done 2026-12-15**, confirmed on a DS Lite. See `PHASE8-LOG.md`.
   - Both screens can be mapped by programs (`/dev/fb0`, `/dev/fb1`).
   - The keyboard hands the bottom screen over and takes it back.
   - Touch, keys and lid are readable through `/dev/input/event*`.
   - `/bin/draw` exercises all of it.
2. ~~**Desktop core:**~~ **Done 2026-12-15** (`/bin/desk`), confirmed on a DS Lite. Launcher on the bottom screen, full-screen apps on top, terminals on ptys, task switching, an Info page. See `PHASE8-LOG.md`.
3. ~~**SDK and apps:**~~ **Done 2026-12-16**, confirmed on a DS Lite (clock set and kept across a power cycle). See `PHASE8-LOG.md`.
   - Done: the app protocol and library (`userland/sdk`), `sysmon`, the game `worm`, scripted input (`desk -s`, `desktest`).
   - Done 2026-12-16: **settings** (`setup`): the date and time. The real-time clock reaches Linux through the ARM7 (protocol v2, `rtc0`), and the system time comes from it at boot.
   - Setting the clock chip is confirmed on hardware (DeSmuME ignores writes to its clock).
