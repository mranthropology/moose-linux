# Moose Linux

Current mainline Linux on the Nintendo DS: a modern successor to
[DSLinux](https://www.dslinux.org/) (uClinux 2.6.14). Linux **7.3.9** boots on
a real DS Lite (4 MB of RAM, no MMU) from a slot-1 flashcart to a BusyBox
shell, with a small touch desktop, SD card storage and WiFi.

![Shell prompt](out/phase1-caches-mpu.png)

This is a hobby project and experimental. Back up your SD card before
trying it. Not affiliated with or endorsed by Nintendo.

## What works

Tested on a DS Lite with a DSpico flashcart; everything also runs in DeSmuME.

- **Kernel:** interrupts, timers, caches and the MPU, ARM7 companion
  firmware (touch, X/Y, lid, real-time clock, power-off), a hardware-scrolled
  console on the top screen.
- **Input:** an on-screen keyboard on the bottom screen, by stylus or by
  D-pad and A. Start is Enter, B Backspace, Select Tab, X space, Y `/`, L and
  R latch Shift and Ctrl. At the shell prompt the keyboard's arrow keys edit
  the line: Left and Right move in it, Up and Down bring back earlier
  commands (the last 50, kept in `~/.ash_history`).
- **Desktop (`desk`):** a PDA-style home screen in LCD greens: a grid of
  icons on the bottom screen, the clock and status on the top, and a button
  strip (HOME, TASK, CLOSE, OFF). Terminals, task switching, and small apps:
  a system monitor, a worm game, a clock and date setup.
- **Storage:** the flashcart's SD card through its DLDI driver, mounted at
  `/sd` (FAT32). `/home` and `/opt` live on the card; `poweroff` (or desk's
  OFF button) unmounts it cleanly and switches the DS off.
- **WiFi (open networks):** `wifi scan`, `wifi join NAME`. The kernel's own
  TCP/IP stack doesn't fit in 4 MB, so networking is a user program built on
  [lwIP](https://savannah.nongnu.org/projects/lwip/): `net up` (DHCP),
  `net ping HOST`, `net get URL` (downloads; https:// too, over TLS 1.2 with
  [BearSSL](https://bearssl.org/)). The DS's radio is
  802.11b only, with no WPA; WEP isn't supported yet.
- **Web browser (`web`, desk's Web icon):** plain http:// pages as text,
  links chosen with the D-pad, an address bar and simple search forms.
  https links open through [FrogFind](http://frogfind.com/), which fetches
  them and sends back simple pages.
- **Text editor (`edit`, desk's Edit icon):** opens on a list of the files
  in `/home`; type with the keyboard (stylus, or D-pad and A), Y switches the
  D-pad to moving the cursor, Start saves. Long
  lines wrap; files up to 47 KB.
- **File manager (`files`, desk's Files icon):** browse folders, with sizes
  and free space; open text files in the editor; rename, copy, cut and paste,
  delete (files and empty folders), new folder.

- **Solitaire (`cards`, desk's Cards icon):** played on the touch screen:
  drag cards with the stylus, or use the D-pad and A. Undo, and the game is
  kept on the card between sittings. Its rules follow
  [Nugget Linux](https://github.com/ActionRetro/nugget-linux)'s Solitaire.
- **WiFi panel (`wifiset`, desk's WiFi icon):** lists the networks in range;
  tap one to join it. Open networks only, as with the `wifi` command.
- **Calculator (`calc`), Doubles (`doubles`, a 2048) and Facets (`facets`,
  match three):** for the stylus or the D-pad, also after Nugget Linux's. The
  two games are kept on the card between sittings. The games are
  on the home screen's second page, behind **More**.

About 900 KB of RAM is free at the shell prompt.

## Running it on a DS

You need a DS or DS Lite and a slot-1 flashcart whose loader applies DLDI
patches (a DSpico with Pico Loader is tested).

1. Build (below), or take `moose-linux-ds.nds` from a CI run's artifact.
2. Copy `moose-linux-ds.nds` to the card and start it from the flashcart's
   menu.
3. Copy the programs in `out/sd/moose/opt/bin/` (`net`, `web`, `edit`, `files`,
   `cards`, `wifiset`, `calc`, `doubles`, `facets`) into `moose/opt/bin/` on the card (Moose creates the folder on first
   boot). They run from the card, so they only use RAM while they run.

[`HARDWARE-TEST.md`](HARDWARE-TEST.md) walks through everything step by step.

## Build and test

Needs Docker (colima, OrbStack or Docker Desktop). The work tree lives in the
Docker volume `dsl-work` (case-sensitive), or in `$WORKVOL` if set.

```bash
./toolchain.sh            # crosstool-ng toolchain, once (about 15-30 min)
PREPARE_ONLY=1 ./build.sh # fetch and patch Linux 7.3.9
./userland.sh             # uClibc (XIP), BusyBox, apps, lwIP + net, ROMfs
./boot.sh                 # kernel, DTB, stubs -> out/moose-linux-ds.nds
./test-boot.sh            # boot in DeSmuME and check it; exit 0 = pass
```

The build downloads Linux, BusyBox, uClibc-ng, lwIP and crosstool-ng from
their upstream sites.

`./emu.sh` boots with periodic screenshots in `out/shots/`. In this
desmume-cli build only `x` (A) and `z` (B) arrive as themselves; the boot
test drives the other buttons with `padtest`, which writes them to the
keypad's input device. DeSmuME's command-line build can't emulate WiFi, so
the test only checks that WiFi fails cleanly; the radio is tested on
hardware.

CI (`.github/workflows/boot-test.yml`) runs the same steps from scratch on
every push and uploads `out/test/` and the built image as an artifact.

## Layout

| Path | What |
|---|---|
| `kernel/patches/` | patches on top of Linux 7.3.9, applied in order |
| `kernel/src/arch/arm/mach-nds/` | machine code: IRQs, timer, keypad, ARM7 link, keyboard, DLDI storage, WiFi; `docker/mkpatch.sh` turns it into patch 0003 |
| `kernel/configs/`, `kernel/dts/` | config fragments and the device tree |
| `boot/` | ARM9 boot stub, ARM7 companion firmware (`boot/arm7`, including the WiFi driver), test DLDI driver, `.nds` packer |
| `userland/apps/` | `desk` and its apps, `draw`, `wifi` |
| `userland/net/` | `net`, and netlib: lwIP settings, DHCP, DNS and the HTTP client |
| `userland/web/` | `web`, the text browser: the HTML-to-text renderer and the desk app |
| `userland/edit/` | `edit`, the text editor (a desk app) |
| `userland/files/` | `files`, the file manager (a desk app) |
| `userland/cards/` | `cards`, Solitaire (a desk app that draws on the touch screen) |
| `userland/touch/` | `wifiset`, `calc`, `doubles` and `facets`, small apps for the touch screen |
| `userland/doom/` | an experiment: Doom, from the console; not in the normal build |
| `userland/` | BusyBox config, uClibc XIP support, test programs |
| `docker/` | build image and the scripts that run inside it |
| `emu/` | headless DeSmuME image, screen-to-text decoder, FAT image maker, boot test |

## Documentation

- [`PORT-PLAN.md`](PORT-PLAN.md): the phased plan
- [`PHASE0-LOG.md`](PHASE0-LOG.md), [`PHASE1-LOG.md`](PHASE1-LOG.md),
  [`PHASE2-LOG.md`](PHASE2-LOG.md), [`PHASE4-LOG.md`](PHASE4-LOG.md),
  [`PHASE8-LOG.md`](PHASE8-LOG.md): what was done, what broke, and why
- [`WIFI-NOTES.md`](WIFI-NOTES.md): the WiFi hardware, design and status
- [`HARDWARE-TEST.md`](HARDWARE-TEST.md): running and testing on a DS

## License and credits

GPL-2.0 ([`COPYING`](COPYING)), like the kernel it patches. Components
downloaded at build time keep their own licenses: Linux and BusyBox
(GPL-2.0), uClibc-ng (LGPL-2.1), lwIP (BSD-3-Clause), BearSSL
(MIT). The root certificates' names and keys come from Mozilla's list.

The BusyBox base config, the ROMfs/FLAT approach and the Docker build layout
follow [Nugget Linux](https://github.com/ActionRetro/nugget-linux) (GPL-2.0).
So does kernel patch 0007, which lets programs start when free memory is in
pieces.
The WiFi driver follows GBATEK's hardware documentation and was cross-checked
against the MIT-licensed [dswifi](https://github.com/blocksds/dswifi) and the
earlier DSLinux driver. The 4x6 glyph table comes from the kernel's
public-domain `font_mini_4x6.c`.
