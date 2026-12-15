# DSLinux modernization

Porting DSLinux (uClinux 2.6.14 for the Nintendo DS) to a current mainline
kernel. Linux **7.3.9** boots on an emulated DS (4 MB) to a BusyBox shell,
with interrupts, timers, buttons, caches and the MPU working.

- [`PORT-PLAN.md`](PORT-PLAN.md): the phased plan
- [`PHASE0-LOG.md`](PHASE0-LOG.md), [`PHASE1-LOG.md`](PHASE1-LOG.md), [`PHASE2-LOG.md`](PHASE2-LOG.md): what was done, what broke, and why
- [`HARDWARE-TEST.md`](HARDWARE-TEST.md): running the image on a DS Lite with a flashcart

![Shell prompt](out/phase1-caches-mpu.png)

## Layout

| Path | What |
|---|---|
| `kernel/patches/` | patches on top of Linux 7.3.9, applied in order |
| `kernel/src/arch/arm/mach-nds/` | machine code (IRQ, timer, keypad); `docker/mkpatch.sh` turns it into patch 0003 |
| `kernel/configs/`, `kernel/dts/` | config fragments and the device tree |
| `boot/` | ARM9 boot stub, ARM7 companion firmware (`boot/arm7`), and the `.nds` packer |
| `userland/` | BusyBox config, uClibc XIP support, test programs |
| `docker/` | build image and the scripts that run inside it |
| `emu/` | headless DeSmuME image, screen-to-text decoder, boot test |

## Build and test

Needs Docker (colima, OrbStack or Docker Desktop). The work tree lives in the
Docker volume `dsl-work` (case-sensitive), or in `$WORKVOL` if set.

```bash
./toolchain.sh            # crosstool-ng toolchain, once (about 15-30 min)
PREPARE_ONLY=1 ./build.sh # fetch and patch Linux 7.3.9 (./build.sh does a full Phase 0 build)
./userland.sh             # uClibc (XIP), BusyBox, ROMfs
./boot.sh                 # kernel, DTB, stubs -> out/dslinux-ds.nds
./test-boot.sh            # boot in DeSmuME and check it; exit 0 = pass
```

`./emu.sh` boots with periodic screenshots in `out/shots/`; `KEYS="6:x"` taps
buttons (A=`x`, B=`z`, Start=`Return`, D-pad=arrows).

CI (`.github/workflows/boot-test.yml`) runs the same steps from scratch on
every push and uploads `out/test/` as an artifact.

## Credits

The BusyBox base config, the ROMfs/FLAT approach and the Docker build layout
follow [Nugget Linux](https://github.com/ActionRetro/nugget-linux) (GPL-2.0).
Kernel patches are GPL-2.0, like the kernel. The 4x6 glyph table comes from
the kernel's public-domain `font_mini_4x6.c`.
