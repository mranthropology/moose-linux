# Nintendo DS/DSi BusyBox fragment (on top of busybox-nommu-base.config).
# CROSS_COMPILER_PREFIX and SYSROOT are filled in by build-userland.sh.
# XIP PIC: text runs in place from the ROMfs, data is reached through the GOT
# at r10 (see docker/build-uclibc.sh).
CONFIG_EXTRA_CFLAGS="-mcpu=arm946e-s -fno-common -fpic -msingle-pic-base -mpic-register=r10 -mno-pic-data-is-text-relative"
# xip.specs: crt1/crti/crtn only, no non-PIC crtbegin/crtend
# --build-id=none: the toolchain adds a .note.gnu.build-id that elf2flt turns into a
# bogus relocation ("reloc outside program 0x554e47" = "GNU"); init fails with -ENOEXEC.
# -move-rodata: read-only data stays in the shared XIP text (reached via GOT entries)
CONFIG_EXTRA_LDFLAGS="-specs=/home/build/work/sysroot-xip/usr/lib/xip.specs -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none"
CONFIG_VI=y
CONFIG_MORE=y
# hwclock: read and set the real-time clock (rtc0) from the shell
CONFIG_HWCLOCK=y
# command line editing: Left/Right move in the line, Up/Down recall earlier
# commands (the keyboard's arrow keys); history kept in ~/.ash_history (on
# the card: /home), so it survives a power-off
CONFIG_FEATURE_EDITING=y
CONFIG_FEATURE_EDITING_MAX_LEN=256
CONFIG_FEATURE_EDITING_HISTORY=50
CONFIG_FEATURE_EDITING_SAVEHISTORY=y
