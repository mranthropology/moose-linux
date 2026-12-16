# Phase 4 log: storage

## 2026-12-16: The flashcart's SD card through DLDI

**What a DS game sees of an SD card:** nothing standard. Every flashcart has its own card protocol. Homebrew carries a 16 KB **DLDI stub**: a header ("Chishm" magic) plus empty space. When the flashcart's loader starts the `.nds`, it copies its own SD driver into that space and relocates it to run there. Homebrew then calls the driver's six functions (startup, inserted, read sectors, write sectors, clear status, shutdown).

**Kernel side (all new code, after DSLinux's idea):**
- `mach-nds/dldi_stub.S`: the 16 KB stub in the kernel's `.data`, so it sits in the `.nds` at its run address.
  - Until something patches it, its functions all fail and its name says "Moose Linux: no driver patched in".
- `mach-nds/dldi.c`: a blk-mq block driver, `/dev/dldi`, partitions `/dev/dldi1` and up.
  - Reads the stub's header, logs the driver's name, type and size.
  - Gives the card's slot to the ARM9 in EXMEMCNT. Loaders such as Pico Loader hand both slots to the ARM7.
  - Calls the driver with interrupts off, 8 sectors (4 KB) at a time. Buffers that aren't 4-byte aligned go through a bounce sector. Caches are written back around each call in case a driver uses DMA.
  - DLDI has no "how big is the card" call. The size comes from the card's partition table, or its FAT boot sector if it has none.
- Config: `BLOCK`, MS-DOS partitions, `VFAT` (codepage 437, iso8859-1). No GPT, no I/O schedulers.
- DT node `dldi@4000204` (EXMEMCNT).

**Userland:** `/etc/sdmount` at boot mounts the card's first partition (or the whole card) on `/sd`, `vfat` with `flush` and `noatime`. Dirty data is written within 3 s, not 30. It prints "sd card on /sd: N KB free", or "no sd card (see: dmesg | grep dldi)". The plan's `/home` and `/opt` can come later as directories on the card.

**Testing it without a flashcart: our own DLDI driver.**
- DeSmuME emulates a GBA-slot CompactFlash adapter backed by a disk image (`--cflash-image`).
- `boot/dldi-mpcf/` is a ~900-byte DLDI driver for it, written from DeSmuME's register map (`slot2_mpcf.cpp`). It's built like a real DLDI driver: linked at 0xBF800000, every pointer relocated by the patcher.
- `boot/dldipatch.py` patches a driver into a `.nds`, using the same algorithm as devkitPro's `dlditool`.
- `boot.sh` now makes two images:
  - `moose-linux-ds.nds`: unpatched, for hardware. The flashcart patches its own driver in.
  - `moose-linux-ds-mpcf.nds`: the test driver patched in. The boot test runs this one.
- `emu/fatimg.py` makes a 16 MB card image (MBR, one FAT16 partition, `hello.txt`) and reads files back out. dosfstools isn't in the images, and macOS's `fsck_msdos` passes the image clean.

**Memory: the cost and the fix.**
- With no storage, 1380 KB is free at boot. The first build had 756 KB.
- The kernel grew 236 KB: the block layer is 151 KB of code, FAT 50 KB, NLS 11 KB.
- Slab grew 356 KB. 256 KB of that was iomap's write-back pools: 2 pools × 32 reserved entries, each with room for 256 bio vectors (4 KB). They're taken at boot by any kernel with `CONFIG_BLOCK`, though FAT never uses iomap.
- **New kernel patch 0006** reserves 2 entries per pool on `CONFIG_BASE_SMALL` kernels, the same as the block layer's own `fs_bio_set`. Written to be sent upstream.
- Result: **992 KB free at boot** with the card mounted. Storage costs about 390 KB in all. The boot test's floor drops from 1200 to 950 KB.
- The printk ring grows from 4 KB to 8 KB. The extra driver messages pushed the cache line out of the 4 KB ring.

**Boot test: 37 checks, all passing.**
- `sd-mount`: the card is mounted at boot, 15310 KB free.
- `dldi`: the kernel found the patched driver, sized the card (32768 sectors) and its partition.
- `sd-rw`: from desk's terminal, read `hello.txt`; write `moose.txt`; `sync`; drop the caches; read it back.
- `sd-image`: after the run, `fatimg.py` on the host finds `moose.txt` in the card image with the right text.
- The unpatched image boots normally: the log says no driver was patched in, and `/sd` stays empty.

**Open, on hardware (DSpico):**
- Whether Pico Loader patches homebrew's DLDI stub by itself. Its source lists a "DLDI patch blacklist", which suggests it does.
- The DSpico driver is Thumb code built to run on either CPU. The kernel calls it with `blx`, which switches to Thumb.

## 2026-12-16: The DSpico reads and writes; a clean power-off

**On the test DS Lite with a DSpico and a 256 GB card:**
- Pico Loader patched its own driver into the stub with no help: `driver "DSpico DLDI" (PICO), 2048 bytes, read/write`.
- The kernel sized the card from its partition table: 499,744,768 sectors (244,016 MB). It mounted the FAT32 partition: "sd card on /sd: 244135200 KB free".
- `ls /sd` lists the card (`Games`, `_pico`, `VERSIONS.txt`, `_picoboot.nds`), quickly. A file written with `echo … > /sd/…` and `sync` was on the card when read on a computer.
- **Two problems:**
  - **Slow boot, 336 KB free at the prompt, 568 KB of cache.** Without `usefree`, Linux ignores FAT32's stored free-cluster count. The first `df` scans the whole allocation table, about 30 MB on this card.
  - **"Volume was not properly unmounted."** Linux marks the card in use while it's mounted read-write, and the DS's power switch cuts the power with no unmount.

**Fixes:**
- `usefree` added to the mount options. FAT32's stored count is used, so there's no scan.
- **Power-off, end to end:**
  - ARM7 firmware v3 has a POWEROFF request. It writes the power management chip's system-off bit (register 0, bit 6) over SPI.
  - The kernel's ARM7 driver registers as the machine's power-off handler and sends that request. After 1 s it logs that the firmware may be too old.
  - init's shutdown action `/etc/sdoff`:
    1. stops every process;
    2. unmounts `/sd`, or remounts it read-only if that fails, which also clears the in-use mark;
    3. reads the first sector back from the card.
  - `poweroff` at a shell does all this.
  - desk has an **OFF** button next to CLOSE and QUIT. The row is now three 85-pixel buttons. Tap it once and it turns into SURE?; a second tap within 3 s ends the tasks and signals init to power off.

**DeSmuME detail:** it writes the card image through a stdio buffer and holds the last write until its next access to the card. Reading the sector back pushes the clean mark out to the image.

**Boot test: 38 checks, all passing.** New: `poweroff`. The shell types `poweroff`; the card image reads "dirty" while mounted and "clean" afterwards (`fatimg.py dirty`); DeSmuME logs "SYSTEM POWERED OFF VIA ARM7 SPI POWER DEVICE". `arm7-link` now expects protocol v3. desk's OFF button isn't driven by the test; it goes the same way as `poweroff` (SIGUSR2 to init).

## 2026-12-16: Storage and power-off confirmed on hardware

The test DS Lite, DSpico, 256 GB card, build c73fa2f:
- **Boot:** no pause before "sd card on /sd" (`usefree`).
- **Memory at the prompt:** 928 KB free, 100 KB cache (was 336 KB free with the FAT scan; 984 KB in the emulator).
- **Power-off:** `poweroff` switches the DS off. So does desk's OFF button: one tap shows SURE?, the second switches off.
- **Clean unmount:** on the next boot the "Volume was not properly unmounted" warning is gone.

Phase 4's DS storage is done: the SD card reads, writes and unmounts cleanly. Open: `/home` and `/opt` on the card for user data and packages.

## 2026-12-16: /home and /opt on the card

- **On the card:** a folder `moose`, with `moose/home` and `moose/opt/bin`. `/etc/sdmount` creates them at boot if they're missing.
- **In the ROMfs:** `/home` and `/opt` are links to `/sd/moose/home` and `/sd/moose/opt`. Without a card they point nowhere.
- **`/etc/profile`,** read by login shells (the console's and desk's terminals):
  - `PATH` includes `/opt/bin`, so programs there run by name.
  - `HOME=/home` when the card is there.
  - Hush then reads `$HOME/.profile` from the card, for your own settings.
  - The working directory stays `/`, so the prompt and the tests are unchanged.
- **Programs on the card** are FLAT binaries like the rest. They can't run in place from FAT, so the kernel loads each one into RAM.
- **Hush in this build doesn't expand `~`.** Use `$HOME`.
- **Boot test: 39 checks, all passing.** New: `home-opt`. desk's terminal:
  1. copies `hello1` to `/opt/bin` and runs it by name;
  2. writes `$HOME/note.txt`;
  3. the host finds `moose/home/note.txt` in the card image, and `HELLO1` in `moose/opt/bin`.

  `fatimg.py` can now walk subdirectories.
- **Memory:** 956–964 KB free at boot. Creating the folders on a fresh card costs 20–30 KB of cache and slab. The floor is now 920 KB.
