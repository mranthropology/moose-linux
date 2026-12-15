# Phase 0 log

## 2026-12-10: Kconfig check (no build yet)

### Upstream state
- Latest tags: `v7.3` (release), `v7.4-rc6`.
- `config CPU_ARM946E` and its CPU support files are **still present in both v7.3 and master (7.4-rc6)**. The removal series has not merged for 7.4, so 7.5 is the likely release that drops it.

### No platform can select it
- `CPU_ARM946E` is a promptless `bool`. Something has to `select` it.
- Since **Linux 5.18** (commit `2f618d5ef5dd`, "ARM: remove support for NOMMU ARMv4/v5", Arnd Bergmann, March 2022), `arch/arm/Kconfig` has:
  ```
  config ARM_SINGLE_ARMV7M
          def_bool !MMU
          select CPU_V7M
  ```
  Turning off the MMU now always means Cortex-M (ARMv7-M). No ARMv4/v5 no-MMU platform is selectable.
- Before that (5.17 back to 4.19), the only place that selected `CPU_ARM946E` was `INTEGRATOR_CM946ES` in `mach-integrator`, and it depended on `ARCH_MULTI_V5 && !MMU`. Multiplatform requires an MMU, so even that couldn't be selected. The commit message says these "have not actually been selectable for a long time".
- The commit itself is small: `arch/arm/Kconfig` +13/−21 plus one-line changes in a few `mach-*` Kconfig files.

### What this means for the plan
- There's **no "last good" kernel** to pin to. ARM946 no-MMU hasn't been buildable in mainline for years, so every kernel, LTS or not, needs the same work:
  1. Restore a Kconfig path for no-MMU ARMv5: partly revert `2f618d5ef5dd` so `ARM_SINGLE_ARMV7M` is one choice among others, not forced.
  2. Add `ARCH_NDS` (non-multiplatform) that selects `CPU_ARM946E`.
  3. Fix whatever has rotted in the shared no-MMU ARMv5 code paths since it was last built.
- **7.3.x stays the right pin.** It's the newest release that still has `proc-arm946.S` and friends. Older kernels don't spare us the Kconfig work, only some of the bit-rot.
- The 5.17 tree is a useful **reference** for what the no-MMU ARMv4/v5 Kconfig looked like just before removal.

### Build environment (blocked)
- This Mac has **no Docker**, and the data volume has **2.7 GB free (100% full)**.
- A 7.3 tree is about 1.5 GB unpacked, plus build output and a toolchain. On macOS it also needs a case-sensitive volume (Nugget's note).
- Options:
  - Free space (10–15 GB recommended) and install a Docker runtime (Docker Desktop, OrbStack or colima).
  - Run the build on a Linux machine over SSH.
  - Create a GitHub repo for the project and run Phase 0 builds in a cloud session.

### Next build step (once an environment exists)
1. Fetch `v7.3` (tarball from kernel.org).
2. Apply a minimal Kconfig patch: make `ARM_SINGLE_ARMV7M` a choice, add a stub `ARCH_NDS` selecting `CPU_ARM946E`, `DRAM_BASE=0x02000000`, `DRAM_SIZE=0x00400000` (DS) or `0x01000000` (DSi).
3. `tinyconfig` + those options; build with `arm-linux-gnueabi-gcc` and record every error. That error list is the bit-rot inventory.

## 2026-12-15: Build kit ready (not run yet)

- Disk: 25 GB free now. Docker: not installed yet.
- Pin: **Linux 7.3.9**, the latest 7.3 stable on kernel.org.
- `kernel/patches/0001-ARM-nds-restore-nommu-armv5-path.patch`:
  - makes `ARM_SINGLE_ARMV7M` `def_bool !MMU && !ARCH_NDS`;
  - adds `arch/arm/mach-nds/` (Kconfig `ARCH_NDS` selecting `CPU_ARM946E`, `USE_OF`, `NO_IOPORT_MAP`, `SPARSE_IRQ`; a `DT_MACHINE_START` stub);
  - hooks it into `arch/arm/Makefile`.
  - Applies cleanly to the v7.3 `arch/arm/Kconfig` and `Makefile`.
- `kernel/configs/nds-phase0.config`: tinyconfig + no MMU, `ARCH_NDS`, DSi RAM (16 MB at `0x02000000`), FLAT binaries, `SLUB_TINY`, `BASE_SMALL`.
- `docker/Dockerfile` (Debian trixie + `gcc-arm-linux-gnueabi`), `docker/kbuild.sh`, `build.sh`.
  - The kernel source lives in a Docker volume (`dsl-work`), so macOS case-insensitivity doesn't matter.
  - The build uses `make -k` so every error is collected in one pass.
  - Results land in `out/`: `config-<ver>`, `build-<ver>.log`, `errors-<ver>.txt`.
- Run: `./build.sh` (or `./build.sh 6.18.68` to compare against the LTS).
- Untested: Debian's `gcc-arm-linux-gnueabi` package on an arm64 host image; fall back to crosstool-ng if it's missing.

## 2026-12-15: First build — 7.3.9 links

Environment: colima (`colima start --cpu 6 --memory 8 --disk 20 --vm-type vz`), docker context `colima`. Debian trixie's `gcc-arm-linux-gnueabi` 14.2 works on the arm64 image.

### Result
- **The no-MMU ARM946 kernel builds and links on 7.3.9** with tinyconfig + `nds-phase0.config`, with **no errors and no warnings** once two patches are applied.
- Bit-rot found: **one link error, and it isn't ARM-specific.**
  - `kernel/fork.c: free_signal_struct()` → undefined `mmdrop_async`.
  - Cause: a 7.3.y stable backport of `44926897b6c2` ("mm/vma: drop mm asynchronously in vma_start_read()") moved `mmdrop_async()` from `fork.c` (where it was static in v7.3) into `mm/mmap_lock.c`. In 7.3 that file still wraps most code in `#ifdef CONFIG_MMU`; mainline removed that wrapper with `47e725702b0b`. So every no-MMU 7.3.y kernel fails to link, on any architecture.
  - Fix: `kernel/patches/0002-mm-build-mmdrop_async-for-nommu.patch` moves it after the `CONFIG_MMU` block. Worth reporting to stable@ once confirmed against the latest 7.3.y.
- The ARM946 CPU code (`proc-arm946.S`, cache, MPU) compiled with **no** changes beyond the Kconfig path.

### The binary
- `vmlinux`: ELF32 ARM, `Tag_CPU_arch: v5TE`, Thumb-1, soft-float EABI. Entry/`stext` `0x02008000`, `PHYS_OFFSET=0x02000000`.
- Size: text 808,836 + data 539,288 + bss 157,008 = **1.5 MB** in RAM. Raw `Image` is 1.36 MB. Copies are in `out/` (`vmlinux`, `Image`, `System.map`, `config-7.3.9`).
- Symbols present: `__arm946_setup`, `cpu_arm946_proc_init`, `__mach_desc_NDS_DT`.

### Findings for Phase 1
- **Exception vectors are linked at `0xFFFF0000` (high vectors).** On the DS ARM9 that's the BIOS ROM. Options:
  1. Map ITCM at `0x00000000` and use low vectors (clear CP15 control V bit). This is the likely route.
  2. Point the BIOS IRQ vector at the kernel through the DTCM handler slot.
  Decide when writing the boot path.
- 1.5 MB is a **tinyconfig floor without a console, filesystems or drivers**. The 4 MB DS target needs this measured again once a usable config exists; data (539 KB) looks large and is worth a look with `size -A` later.
- Phase 0 step 1 is done. Remaining Phase 0 items: crosstool-ng uClinux toolchain + FLAT BusyBox, the memory budget, and a first boot attempt on melonDS.

## 2026-12-15: Userland toolchain + FLAT BusyBox

### Toolchain (`./toolchain.sh` → `docker/build-toolchain.sh`)
- crosstool-ng **1.29.0**, starting from its `armv6-nommu-linux-uclibcgnueabi` sample, retargeted to `arm946e-s`.
- Result: `arm-nds-linux-uclibcgnueabi-*` with GCC **16.2.0**, binutils **2.47**, uClibc-ng **1.0.54**, Linux 7.1 headers, soft float, **no threads**, FLAT output via `elf2flt`/`flthdr`. Config saved to `out/ct-ng.config`.
- Build time about 16 minutes on 6 colima CPUs.
- Gotchas:
  - binutils is configured `--with-zstd`, so the image needs `libzstd-dev` and `pkg-config`. The first attempt failed without them; both are now in the Dockerfile.
  - **Disk:** the GCC build grew colima's VM disk until the Mac had 1.4 GB free. Deleting `.build` and running `colima ssh -- sudo fstrim -av` brought it back to 15 GB. The script now removes `.build` itself; run the fstrim after big builds.
- Built without threads, so there's no separate thread-free uClibc build as Nugget needs. Revisit if a package needs pthreads.

### BusyBox (`./userland.sh` → `docker/build-userland.sh`)
- BusyBox **1.38.0**, from Nugget's `busybox-nommu-base.config` (hush shell, 128 applets) plus `userland/nds.frag`.
- Output: `BFLT executable - version 4 gotpic` (`Has-PIC-GOT`, so the text can run in place). The ELF is `Tag_CPU_arch: v5TE`, Thumb-1.
- Text 400 KB, shared and loaded once from ROMfs.
- **Per-process RAM** (data + bss + stack):
  - 67 KB without `-Wl,-move-rodata`: elf2flt leaves `.rodata` in the per-process data section.
  - **22 KB with it**, under Nugget's 32 KB target. The fix is in `nds.frag`.
  - What's left: about 1 KB data, 10.5 KB bss (8 KB is uClibc's fixed stdio buffers), 10 KB stack (`flthdr -s 10240`).
- Root: `out/rootfs.romfs`, **445 KB** (genromfs), with `/sbin/init` → BusyBox, an inittab that mounts proc and a ramfs `/tmp`, and a shell on tty1.

### Memory budget, first numbers (DSi config, nothing booted yet)
| Item | Size |
|---|---|
| Kernel (tinyconfig + ARCH_NDS, no console/fs/drivers yet) | 1.5 MB |
| ROMfs root, run in place from RAM | 0.45 MB |
| BusyBox shell + init, two processes at 22 KB | ~0.05 MB |
| **Used** | **~2.0 MB** |
| Free on a stock 4 MB DS | ~2.0 MB, before console, romfs/MTD and input drivers are added |
| Free on a DSi (16 MB) | ~14 MB |

The kernel will grow once a console, MTD/ROMfs and input are enabled. The 4 MB DS target stays plausible, but the kernel's 539 KB data section needs a look.

### Phase 0 status
- [x] Kernel builds (7.3.9, ARM946, no MMU)
- [x] Toolchain + FLAT BusyBox + ROMfs
- [x] Memory budget (first pass)
- [x] First boot: done 2026-12-15 on DeSmuME, not melonDS (see below).

## 2026-12-15: First boot: BusyBox shell prompt

**Linux 7.3.9 boots on an emulated Nintendo DS (4 MB) to a BusyBox shell prompt** (`out/first-shell.png`):
```
DSLinux (mainline 7.3.9) on the Nintendo DS
/ # _
```
It runs `/sbin/init` from a ROMfs root on MTD, with BusyBox executing in place (XIP). No input yet: there's no keypad or IRQ driver, so the prompt can't be typed at.

### How to run it
- `./boot.sh`: kernel (tinyconfig + `nds-phase0.config` + `nds-boot.config`), DTB, ARM9/ARM7 stubs, then `boot/mknds.py` → `out/dslinux-ds.nds`.
- `SECS=8 STEP=2 ./emu.sh`: headless DeSmuME 0.9.13 (`desmume-cli`) under Xvfb in the `dsl-emu` image, with screenshots to `out/shots/tNNN.NN.png`.
- **Why not melonDS:** its Homebrew cask is disabled because it fails Gatekeeper, and we don't bypass Gatekeeper. DeSmuME in Docker is fine for now. Revisit for DSi mode.

### Boot path
- Direct-boot `.nds`. The ARM9 stub (`boot/stub9.S`):
  1. turns off interrupts;
  2. powers the 2D engine and maps VRAM bank A to LCDC (`0x06800000`);
  3. paints the top screen green if the ROMfs magic is in place, red if not (a bring-up check, kept on purpose);
  4. turns off caches and the MPU;
  5. jumps to the kernel with `r2` = DTB.
- The ARM7 stub just parks.
- Memory map: stub `0x02000000`, kernel `0x02008000`, DTB `0x02240000`, ROMfs `0x02280000` (512 KB window), top 64 KB untouched.
- Console: `simple-framebuffer` on VRAM A (256×192, x1r5g5b5) + fbcon with the 4×6 font (64×32 characters).
- No timer driver yet, so `lpj=33000` skips calibration and jiffies never advance. Anything that sleeps on time (`boot_delay=`, `sleep`) hangs.

### Problems found and fixed, in order
1. **`physmap-flash` EBUSY (-16):** the ROMfs range was inside System RAM. Fix: the DTS memory node is two banks with the ROMfs window left out.
2. **romfs rejected `mtd0` (EINVAL, silently: root mounts use `MS_SILENT`).** A temporary debug print showed a correct superblock (`-rom1fs-`, size 455,040) but an MTD of 262,144 bytes. MTD rounds a map window down to a power of two, so a 448 KB window became 256 KB. Fix: the ROMfs gets a 512 KB window at a 512 KB-aligned address (`0x02280000`).
3. **`binfmt_flat: reloc outside program 0x554e47` (-ENOEXEC).** 0x554e47 is "GNU": the toolchain adds `--build-id` by default, and elf2flt turns the `.note.gnu.build-id` section into a bogus relocation. Fix: link with `-Wl,--build-id=none`.
4. **Raw syscalls worked, uClibc programs didn't** (test programs `userland/tests/hello0.c` and `hello1.c`):
   - Crosstool-ng's uClibc is PIC that finds its data **PC-relative**. With text run in place from the ROMfs, data lives elsewhere, so programs jumped to garbage.
   - Non-PIC (uClibc rebuilt without `DOPIC`) **worked** (`hello1: uClibc printf works, pid 1`), but two catches turned up:
     - A single GOT relocation from libgcc's ARM EHABI unwinder (pulled in by uClibc's `sigrestorer.o` → `__aeabi_unwind_cpp_pr1`) makes elf2flt flag the binary `gotpic` **and silently drop all text relocations**. The program then jumped to unrelocated addresses. Fix: abort stubs for `__aeabi_unwind_cpp_pr0/1/2` in `libc.a` (`userland/nounwind.c`).
     - Non-PIC FLAT copies all of `.text` to RAM per process. BusyBox needed ~460 KB contiguous and failed with -ENOMEM on the 4 MB DS.
   - **Final fix: classic uClinux-ARM XIP.** `docker/build-uclibc.sh` rebuilds uClibc-ng with `-fpic -msingle-pic-base -mpic-register=r10 -mno-pic-data-is-text-relative`:
     - every data access goes through the GOT, based at `r10`, which `binfmt_flat` sets to the start of data;
     - `crt1.S` is patched to keep the kernel's `r10` and always take its GOT path;
     - `xip.specs` leaves out the non-PIC `crtbegin.o`/`crtend.o`;
     - the build fails if any libc or crt object has an absolute relocation in text.
   - BusyBox and `hello1` use the same flags. `build-userland.sh` fails unless BusyBox is GOT-PIC, not RAM-loaded, and has no absolute text relocations.
5. **Per-process data 68 KB → 23 KB** by adding back `-Wl,-move-rodata`. With GOT-only access, read-only data can stay in the shared XIP text, because the kernel relocates each GOT entry against text or data by address. At 68 KB, each exec needed a 128 KB contiguous block and the third process failed.

**Correction to the earlier entry:** "`gotpic` so the text can run in place" was wrong for the crosstool-ng uClibc. Its PIC is text-relative, so XIP only works with the r10 rebuild above.

### Numbers (DS, 4 MB)
| Item | Size |
|---|---|
| Kernel `Image` (boot config: fbcon, MTD, ROMfs, procfs, devtmpfs) | 1.83 MB (`_end` at `0x02205ccc`) |
| ROMfs (BusyBox + test programs) | 479 KB in a 512 KB window |
| Kernel-managed RAM | 1,480 KB of 3,520 KB present; `Memory: 1240K/4032K available` earlier in the bring-up |
| BusyBox per process | 23.3 KB (data + bss + 10 KB stack); text 0 (XIP) |

Kernel size is now the main memory problem: 1.83 MB of a 4 MB machine. The Phase 1 boot config needs a `size -A` pass and trimming.

### Kept for Phase 1
- `CONFIG_DEBUG_USER` + `user_debug=31` in the bootargs: prints the user-space PC and registers on a fault.
- Exception vectors: low vectors at 0, which on the DS ARM9 is the ITCM mirror. That works in the emulator. The stub doesn't clean the D-cache before turning caches off; needed on hardware.

### Phase 0 result: **go**
- The restored no-MMU ARMv5 path needed two small kernel patches: Kconfig/mach, and the 7.3.y `mmdrop_async` fix.
- Mainline boots to user space on a 4 MB DS.
- Phase 1 starts with:
  - timer + IRQ controller drivers, so jiffies run and sleep works;
  - keypad input, so the shell is usable;
  - shrinking the kernel;
  - testing on real hardware (D-cache clean, a loader such as a flashcart `.nds`).

## 2026-12-15: Kernel trim

The options are in `kernel/configs/nds-boot.config`, below the "Size trims" marker. The shell still boots (`out/shell-after-trim.png`), and init now runs `free -k` at startup so every boot reports memory.

| | Before | After |
|---|---|---|
| `Image` | 1,918 KB | **1,324 KB** |
| In RAM (`_end` − `0x02008000`) | 2,076 KB | **1,343 KB** |
| `.data` | 473 KB | 71 KB |
| `.bss` | 170 KB | 43 KB |
| Kernel-managed RAM | 1,480 KB | **2,184 KB** |
| Free at the shell prompt | ~400 KB, BusyBox failing to start | **1,624 KB** |

### What it was
- **printk ring buffer: ~520 KB.** The default `LOG_BUF_SHIFT=17` gives a 128 KB `__log_buf`, but its static record tables (`_printk_rb_static_infos` 352 KB, `_descs` 48 KB) are sized from it too. `LOG_BUF_SHIFT=12` (4 KB) shrinks all three. Cost: only about the last 4 KB of kernel messages are kept.
- **PC input hardware, about 50 KB:** HID (pulled in by default with `INPUT`), PS/2 keyboard (`KEYBOARD_ATKBD`), mouse, mousedev, serio. `INPUT` and `INPUT_KEYBOARD` stay for the keypad driver.
- Small items, a few KB each:
  - `DEBUG_BUGVERBOSE`;
  - legacy and Unix98 PTYs (re-enable when there's networking or `script`);
  - console translations;
  - `INIT_STACK_NONE` in place of zeroing every stack frame;
  - the ftrace menu;
  - VT console binding;
  - TIOCSTI and ldisc autoload;
  - MTD map bank widths 1 and 2, CFI interleave 2, OF partitions.
- Tried, no effect: `ARM_UNWIND` off. It's the only unwinder choice that doesn't need frame pointers, so `UNWINDER_ARM` keeps it on (42 KB of `.ARM.unwind_idx`). Left as is: oops backtraces are worth it during bring-up. `PREEMPT_NONE` didn't stick either; removed.

### What's left
- 995 KB of text, nearly all core kernel:
  - scheduler ~115 KB, fs core + procfs ~340 KB, mm ~190 KB;
  - driver core + OF ~130 KB, VT + fbdev ~105 KB;
  - MTD ~40 KB.
- Further savings would mean dropping procfs or VT, or patching core code; not worth it yet.
- The bigger fixed costs on a 4 MB DS are now outside the kernel:
  - the ROMfs (512 KB window in RAM, which a slot-2 cart could take out of RAM);
  - the 64 KB left at the top.
