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
