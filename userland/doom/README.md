# Doom on Moose Linux (experiment)

The [GBADoom](https://github.com/doomhack/GBADoom) engine (GPL-2.0), run from
the console. Not part of the normal build or the releases. There is no sound
yet, and saving hasn't been tried.

- `edit.py`: the changes to the engine, made to a copy of its source
- `moose.c`: everything that touches the machine: screen, buttons, timing, and
  reading the WAD from the card through small caches

## Building

Neither the engine nor the game's data is in this repository.

1. Get GBADoom at commit `7763f5f9adf18f83a59093bc1ab786fe2c36591f`. Copy its
   `source` and `include` folders to `out/doom/orig/`, leaving out
   `source/iwad` and `source/libtimidity`.
2. Build its `tools/GbaWadUtil` (Qt) and convert a WAD you have, from
   GBADoom's own `GbaWadUtil` folder:
   `GbaWadUtil -in doom1.wad -out doom.wad`. Put the result at
   `out/doom/doom.wad`. Only the shareware WAD has been tried.
3. `userland/doom/rebuild.sh` builds `out/doom/doom`, and `out/doom/doom-host`
   for testing on the build computer. It needs the `dsl-build` image and the
   work volume of a normal Moose build.

On the card: `doom` goes to `moose/opt/bin/`, `doom.wad` to `moose/opt/share/`.
The bigger levels need a kernel with video memory bank D (2027-01-01 or later).

## Testing

- `cachetest.sh`: random play draws the same pictures whatever the cache sizes
- `emu.sh NAME 'COMMANDS' [SECONDS]`: runs commands on Moose in the emulator
  (`ROM=/out/moose-linux-ds-mpcf.nds` picks the normal test ROM)
- `doom -warp 6 -bench 1200`: the biggest level, 1200 frames, then the speed
  and memory figures
