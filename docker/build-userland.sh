#!/bin/bash
# Runs inside the dsl-build container after build-toolchain.sh. Builds a FLAT
# BusyBox for the ARM946 and stages a ROMfs root in ~/work/rootfs.
# Modeled on Nugget Linux's userland/build-userland.sh.
set -e
BB_VER=${BB_VER:-1.38.0}
W=/home/build/work
U=/userland
GCC=$(ls $W/x-tools/*/bin/*-gcc | head -1)
CROSS=${GCC%gcc}
FLTHDR=$(ls $W/x-tools/*/bin/*flthdr | head -1)
echo "toolchain: $CROSS"
mkdir -p $W/src
# fetch FILE URL...: tries each URL in turn, with retries and a timeout, and
# only keeps a complete download. busybox.net refuses GitHub's CI runners,
# so BusyBox also comes from Buildroot's source mirror (checksum pinned).
fetch() {
	f=$1; shift
	[ -s "$f" ] && return 0
	for u in "$@"; do
		wget -q --tries=2 --timeout=30 --waitretry=5 -O "$f.part" "$u" && mv "$f.part" "$f" && return 0
		echo "download failed: $u"
	done
	rm -f "$f.part"; echo "FAIL: download $f"; exit 1
}
BB_SHA=34f9ea6ff8636f2c9241153b9114eefa9e65674a45318ae1ef95bb5f31c53bb2
fetch $W/src/busybox-$BB_VER.tar.bz2 https://busybox.net/downloads/busybox-$BB_VER.tar.bz2 \
	https://sources.buildroot.net/busybox/busybox-$BB_VER.tar.bz2
[ "$BB_VER" != 1.38.0 ] || echo "$BB_SHA  $W/src/busybox-$BB_VER.tar.bz2" | sha256sum -c --quiet ||
	{ echo "FAIL: BusyBox checksum"; rm -f $W/src/busybox-$BB_VER.tar.bz2; exit 1; }
rm -rf $W/busybox && mkdir -p $W/busybox && cd $W/busybox
tar xf $W/src/busybox-$BB_VER.tar.bz2 && cd busybox-$BB_VER
SYSROOT=$W/sysroot-xip   # docker/build-uclibc.sh: uClibc for XIP (GOT at r10)
XIPFLAGS="-fpic -msingle-pic-base -mpic-register=r10 -mno-pic-data-is-text-relative -specs=$SYSROOT/usr/lib/xip.specs"
[ -d $SYSROOT ] || { echo "FAIL: run build-uclibc.sh first"; exit 1; }
printf 'CONFIG_CROSS_COMPILER_PREFIX="%s"\nCONFIG_SYSROOT="%s"\n' "$CROSS" "$SYSROOT" > /tmp/cross.frag
/home/build/work/linux-7.3.9/scripts/kconfig/merge_config.sh -m -Q -O . $U/busybox-nommu-base.config $U/nds.frag /tmp/cross.frag >/dev/null
yes "" | make ARCH=arm oldconfig >/dev/null
grep -E '^CONFIG_(CROSS_COMPILER_PREFIX|EXTRA_CFLAGS|EXTRA_LDFLAGS|STATIC|SH_IS_HUSH)=' .config
make ARCH=arm -j$(nproc) busybox_unstripped busybox.links > /out/busybox-build.log 2>&1 || { tail -40 /out/busybox-build.log; exit 1; }
file busybox_unstripped
file busybox_unstripped | grep -q BFLT || { echo "FAIL: not bFLT"; exit 1; }
# XIP: must be GOT-PIC, not RAM-loaded, and have no absolute relocations in text
file busybox_unstripped | grep -q gotpic || { echo "FAIL: busybox is not GOT-PIC"; exit 1; }
file busybox_unstripped | grep -q " ram" && { echo "FAIL: busybox would load to RAM"; exit 1; }
N=$(${CROSS}readelf -rW busybox_unstripped.gdb | awk '/^Relocation section .\.rel\.text/{t=1;next} /^Relocation section/{t=0} t&&/R_ARM_ABS32/' | wc -l)
[ "$N" = 0 ] || { echo "FAIL: $N absolute relocations in busybox text"; exit 1; }
# One contiguous block per process for data+bss+stack: keep it under 32 KB (Nugget).
$FLTHDR -s 10240 busybox_unstripped >/dev/null
$FLTHDR busybox_unstripped | tee /out/busybox-flthdr.txt
per=$($FLTHDR busybox_unstripped | awk '/Data Start/{ds=strtonum($3)} /BSS End/{be=strtonum($3)} /Stack Size/{st=strtonum($3)} END{print be-ds+st}')
echo "busybox per-process RAM: $per bytes (data + bss + stack)"
cp busybox_unstripped /out/busybox
R=$W/rootfs
rm -rf $R && mkdir -p $R/{bin,sbin,etc,proc,dev,root,tmp,sd}
# /home and /opt live on the SD card (folder "moose" there); without a card
# the links point nowhere
ln -s /sd/moose/home $R/home
ln -s /sd/moose/opt $R/opt
cp busybox_unstripped $R/bin/busybox
while read -r p; do
  case "$p" in ""|/bin/busybox) continue;; esac
  mkdir -p "$R${p%/*}"; ln -sf /bin/busybox "$R$p"
done < busybox.links
ln -sf /bin/busybox $R/sbin/init
# Phase 0 boot tests (userland/tests): boot with init=/bin/hello0 or /bin/hello1
${CROSS}gcc -mcpu=arm946e-s -Os -nostdlib -ffreestanding -Wl,-elf2flt -Wl,--build-id=none -o $R/bin/hello0 $U/tests/hello0.c
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o $R/bin/hello1 $U/tests/hello1.c
rm -f $R/bin/*.gdb
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o $R/bin/mputest $U/tests/mputest.c
# fragtest: the boot test's check that programs start when free memory is in
# pieces; the test puts it on its own card image, it isn't in the release
mkdir -p /out/testbin
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o /out/testbin/fragtest $U/tests/fragtest.c
rm -f /out/testbin/*.gdb
# draw: both screens + stylus from user space (Phase 8 milestone 1)
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o $R/bin/draw $U/apps/draw.c
# wifi: the radio through /dev/wifi (scan, join, status)
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o $R/bin/wifi $U/apps/wifi.c
# net: lwIP 2.2.1 (BSD licence) as the TCP/IP stack, in user space: the
# kernel's own stack is ~1 MB, too big for the DS (WiFi milestone 2).
# ~62 KB of code, so it goes on the SD card (out/sd/moose/opt/bin, /opt/bin
# on the DS) instead of the ROMfs, which stays in RAM all the time.
LWIP=STABLE-2_2_1_RELEASE
LWIP_SHA=ce0b7461c0ad9602c376f0bf07c5eb7253b48c7bf66f011c6bf3e2a96731c539
fetch $W/src/lwip-$LWIP.tar.gz https://github.com/lwip-tcpip/lwip/archive/refs/tags/$LWIP.tar.gz
echo "$LWIP_SHA  $W/src/lwip-$LWIP.tar.gz" | sha256sum -c --quiet || { echo "FAIL: lwIP checksum"; rm -f $W/src/lwip-$LWIP.tar.gz; exit 1; }
rm -rf $W/lwip /out/sd && mkdir -p $W/lwip /out/sd/moose/opt/bin && tar -C $W/lwip --strip-components=1 -xzf $W/src/lwip-$LWIP.tar.gz
L=$W/lwip/src
LWIP_C=
for f in core/{init,def,dns,inet_chksum,ip,mem,memp,netif,pbuf,raw,stats,sys,tcp,tcp_in,tcp_out,timeouts,udp} \
         core/ipv4/{acd,dhcp,etharp,icmp,ip4,ip4_addr,ip4_frag} netif/ethernet; do
  LWIP_C="$LWIP_C $L/$f.c"
done
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall -Wno-address $XIPFLAGS -I$U/net -I$L/include -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o /out/sd/moose/opt/bin/net $U/net/net.c $U/net/netlib.c $LWIP_C
# nets: net again with https (BearSSL 0.6, MIT licence; the checksum is the
# one Buildroot pins). Random numbers and the time come from tls.c, so the
# library's own ways to them are off. Small code, but fast where it counts.
BEAR_SHA=6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14
fetch $W/src/bearssl-0.6.tar.gz https://bearssl.org/bearssl-0.6.tar.gz https://sources.buildroot.net/bearssl/bearssl-0.6.tar.gz
echo "$BEAR_SHA  $W/src/bearssl-0.6.tar.gz" | sha256sum -c --quiet || { echo "FAIL: BearSSL checksum"; rm -f $W/src/bearssl-0.6.tar.gz; exit 1; }
B=$W/bearssl
rm -rf $B && mkdir -p $B/ds && tar -C $B --strip-components=1 -xzf $W/src/bearssl-0.6.tar.gz
BEARFLAGS="--sysroot=$SYSROOT -mcpu=arm946e-s -w $XIPFLAGS -DBR_USE_URANDOM=0 -DBR_USE_UNIX_TIME=0 -I$B/inc -I$B/src"
ls $B/src/*.c $B/src/*/*.c | xargs -P$(nproc) -I{} sh -c 'case {} in
  */i31_montmul.c|*/i31_muladd.c|*/ec_p256_m31.c|*/ec_c25519_m31.c|*/chacha20_ct.c|*/poly1305_ctmul.c|*/sha2small.c|*/ghash_ctmul.c|*/aes_ct.c|*/aes_ct_enc.c|*/aes_ct_ctr.c) O=-O2;;
  *) O=-Os;; esac; '"${CROSS}gcc $BEARFLAGS"' $O -c {} -o '$B'/ds/$(basename {} .c).o' || { echo "FAIL: BearSSL"; exit 1; }
${CROSS}ar rcs $B/ds/libbearssl.a $B/ds/*.o
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall -Wno-address $XIPFLAGS -DNET_TLS -I$U/net -I$L/include -I$B/inc -Wl,-elf2flt=-s16384 -Wl,-move-rodata -Wl,--build-id=none -o /out/sd/moose/opt/bin/nets $U/net/{net,netlib,https,tls}.c $LWIP_C $B/ds/libbearssl.a
mkdir -p /out/sd/moose/opt/share
cp $B/LICENSE.txt /out/sd/moose/opt/share/bearssl-license.txt
python3 -I /scripts/mkcerts.py /out/sd/moose/opt/share/certs.bin /usr/share/ca-certificates/mozilla/*.crt
# tlsbench: https's cost, for the boot test
bash $U/tests/tls/mkchain.sh /tmp/chain
python3 -I /scripts/mkcerts.py /tmp/chain/certs.bin /tmp/chain/root.pem /usr/share/ca-certificates/mozilla/*.crt
rm -rf /out/testbin/tls && mkdir -p /out/testbin/tls && cp /tmp/chain/{certs.bin,ec.crt,eci.crt,ec.pk8,rsa.crt,rsai.crt,rsa.pk8} /out/testbin/tls/
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall $XIPFLAGS -I$B/inc -Wl,-elf2flt=-s32768 -Wl,-move-rodata -Wl,--build-id=none -o /out/testbin/tlsbench $U/tests/tls/tlsbench.c $U/net/tls.c $B/ds/libbearssl.a
rm -f /out/testbin/*.gdb
# web: the text browser, a desk app on netlib, also on the card. 16 KB of
# stack (FLAT's default is 4 KB) for its address handling.
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall -Wno-address $XIPFLAGS -I$U/net -I$L/include -Wl,-elf2flt=-s16384 -Wl,-move-rodata -Wl,--build-id=none -o /out/sd/moose/opt/bin/web $U/web/web.c $U/web/page.c $U/net/netlib.c $U/sdk/libdesk.c $LWIP_C
# edit and files: the text editor and the file manager, desk apps on the card too
for a in edit files; do
  ${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o /out/sd/moose/opt/bin/$a $U/$a/$a.c $U/sdk/libdesk.c
done
rm -f /out/sd/moose/opt/bin/*.gdb
# On the DS (no MMU) a program from the card is loaded into two unbroken
# pieces of free RAM: its code, and its data + bss + stack. The kernel takes
# an aligned power-of-two block if there is one, else any run of pages (patch
# 0007). Long runs still get scarce, so the apps keep big buffers in separate
# malloc'd blocks; fail if one grows. nets, with TLS in it, is let off: it
# only loads for https.
for a in net nets web edit files; do
  $FLTHDR /out/sd/moose/opt/bin/$a | awk -v a=$a '
    /Data Start/{ds=strtonum($3)} /Data End/{de=strtonum($3)} /BSS End/{be=strtonum($3)}
    /Stack Size/{st=strtonum($3)} /Reloc Count/{rc=strtonum($3)}
    function blk(n,  b){b=4096; while (b<n) b*=2; return b}
    END{x=be-de+st; if (rc*4>x) x=rc*4; d=de-ds+x+16;
      printf "%s: code %d KB (block %d KB), data+stack %d KB (block %d KB)\n", a, ds/1024, blk(ds)/1024, d/1024, blk(d)/1024;
      if (blk(ds) > (a == "nets" ? 262144 : 131072) || blk(d) > 65536) {print "FAIL: " a "'"'"'s blocks are over 128 KB code / 64 KB data"; exit 1}}' || exit 1
done
# desk: the desktop (Phase 8 milestone 2). Its font is the kernel's MINI4x6.
F=$W/linux-7.3.9/lib/fonts/font_mini_4x6.c
{ echo "/* Generated from linux-7.3.9 lib/fonts/font_mini_4x6.c (GPL-2.0). */"
  echo "static const unsigned char font4x6[1536] = {"
  grep -E '^\s0x[0-9a-fA-F]{2},' $F | sed 's/,.*/,/'
  echo "};"; } > /tmp/font4x6.h
[ $(grep -c '^\s*0x' /tmp/font4x6.h) = 1536 ] || { echo "FAIL: font4x6.h"; exit 1; }
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall -I/tmp $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o $R/bin/desk $U/apps/desk.c
# cards: Solitaire, a desk app on the card that draws on the touch screen
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall -I/tmp $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o /out/sd/moose/opt/bin/cards $U/cards/cards.c $U/sdk/libdesk.c
rm -f /out/sd/moose/opt/bin/cards.gdb
$FLTHDR /out/sd/moose/opt/bin/cards | awk '/Data Start/{ds=strtonum($3)} /BSS End/{be=strtonum($3)} /Stack Size/{st=strtonum($3)}
  END{printf "cards: code %d KB, data+stack %d KB\n", ds/1024, (be-ds+st)/1024; if (ds > 32768 || be-ds+st > 32768) {print "FAIL: cards is over 32 KB code or data"; exit 1}}'
# its rules and drawing, for the build machine: test-boot.sh runs it
gcc -O2 -Wall -Wextra -Werror -I/tmp -o /out/testbin/cardstest $U/tests/cardstest.c
# the small touch-screen apps (userland/touch), on the card too, and their
# tests for the build machine
for a in wifiset calc doubles facets; do
  ${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall -I/tmp $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o /out/sd/moose/opt/bin/$a $U/touch/$a.c $U/sdk/paint.c $U/sdk/libdesk.c
  rm -f /out/sd/moose/opt/bin/$a.gdb
  $FLTHDR /out/sd/moose/opt/bin/$a | awk -v a=$a '/Data Start/{ds=strtonum($3)} /BSS End/{be=strtonum($3)} /Stack Size/{st=strtonum($3)}
    END{printf "%s: code %d KB, data+stack %d KB\n", a, ds/1024, (be-ds+st)/1024; if (ds > 32768 || be-ds+st > 32768) {print "FAIL: " a " is over 32 KB code or data"; exit 1}}'
  gcc -O2 -Wall -Wextra -Werror -I/tmp -o /out/testbin/${a}test $U/tests/${a}test.c -lm
done
# desk apps (Phase 8 milestone 3): one multi-call binary on the app library
# (userland/sdk), no stdio; /bin/sysmon, worm and setup are links to it
${CROSS}gcc --sysroot=$SYSROOT -mcpu=arm946e-s -Os -Wall $XIPFLAGS -Wl,-elf2flt -Wl,-move-rodata -Wl,--build-id=none -o $R/bin/apps $U/apps/bundle/*.c $U/sdk/libdesk.c
for a in sysmon worm setup; do ln -sf /bin/apps $R/bin/$a; done
# desktest: desk driven by a script of input. The boot test puts it on its
# card image: here it would take RAM from everyone. Taps are
# bottom-screen pixels: launcher row 1 at y 36, x 25 (+TERM), 76 (SYSMON),
# 127 (WORM), 178 (SETUP), 230 (WEB); row 2 at y 60, x 25 (EDIT), 76 (FILES), 127 (CLOSE), 178 (QUIT), 230 (OFF);
# tabs at x 32, 96, 160, 224, y 12.
cat > /out/testbin/deskscript <<'SCRIPT'
wait 2500
icon worm
wait 1500
state
press a
wait 800
tap 128 156
wait 400
press a
log step worm
wait 2500
icon sysmon
wait 3000
state
log step sysmon
wait 2500
tap 96 12
wait 300
press a
wait 600
tap 160 12
wait 500
tap 96 12
wait 300
log step paused
wait 2500
strip close
wait 2500
state
icon setup
wait 1500
state
log step setup
wait 2500
press up
press a
wait 1000
log step setyear
wait 2500
tap 32 12
wait 500
type date; hwclock
enter
wait 2000
log step date
wait 2500
type clear; cat /sd/hello.txt; echo written by moose > /sd/moose.txt; sync; echo 3 > /proc/sys/vm/drop_caches; cat /sd/moose.txt; ls /sd
enter
wait 3000
log step sd
wait 2500
type clear; cp /bin/hello1 /opt/bin/; echo $HOME > $HOME/note.txt; cat $HOME/note.txt; hello1 & sleep 2; kill $!
enter
wait 4000
log step opt
wait 2500
type clear; fragtest /opt/bin/net /sd/fill.bin
enter
wait 20000
log step frag
wait 2500
type clear; net get https://example.com/; tlsbench /sd/tls
enter
wait 30000
log step tls
wait 2500
type clear
enter
wait 800
press a
press left
press left
press a
press right
press a
press start
wait 2500
log step dpad
wait 2500
tap 160 12
wait 600
strip close
wait 1500
icon web
wait 5000
log step web
wait 2500
press down
press down
wait 800
log step weblink
wait 2500
press a
wait 3000
log step webnet
wait 2500
press start
wait 500
type info.cern.ch
wait 800
log step webedit
wait 2500
press select
wait 500
strip close
wait 1500
icon edit
wait 4000
log step edit
wait 2500
press a
wait 300
type moose.txt
press start
wait 800
type hello from edit
enter
type line two
wait 800
log step edittype
wait 2500
press start
wait 1500
log step editsave
wait 2500
press select
wait 1500
log step editlist
wait 2500
strip close
wait 1500
icon files
wait 4000
log step files
wait 2500
press x
press down
press down
press down
press down
press down
press down
press a
wait 300
type docs
press start
wait 1000
press down
press x
press down
press down
press a
wait 300
press up
press a
wait 1000
press x
press down
press down
press down
press down
press a
wait 1500
log step filescopy
wait 2500
press x
press down
press a
wait 300
type copy.txt
press start
wait 1000
log step filesrename
wait 2500
press a
wait 3000
log step filesedit
wait 2500
press select
wait 2000
log step filesback
wait 2500
press b
wait 1000
press x
press down
press down
press down
press down
press down
press down
press a
wait 300
type old
press start
wait 1000
press x
press down
press down
press down
press down
press down
press a
wait 300
press a
wait 1000
log step filesdel
wait 2500
press b
wait 1000
press a
wait 1000
log step fileslink
wait 2500
quit
SCRIPT
[ $(wc -c < /out/testbin/deskscript) -lt 4096 ] || { echo "FAIL: deskscript is over desk's 4 KB script buffer"; exit 1; }
ln -sf /bin/desk $R/bin/desktest
ln -sf /bin/desk $R/bin/padtest
for b in desk apps; do
  $FLTHDR $R/bin/$b | awk -v b=$b '/Data Start/{ds=strtonum($3)} /BSS End/{be=strtonum($3)} /Stack Size/{st=strtonum($3)} END{print b " per-process RAM: " be-ds+st " bytes (data + bss + stack)"}'
done
syms=$(${CROSS}nm $R/bin/apps.gdb) && echo "$syms" | grep -q ' T sysmon_main$' || { echo "FAIL: no symbols for apps"; exit 1; }
echo "$syms" | grep -E ' (printf|fopen|malloc|vfprintf)$' && { echo "FAIL: apps pulled in stdio or malloc"; exit 1; }
echo "apps: no stdio, no malloc"
rm -f $R/bin/*.gdb
file $R/bin/hello0 $R/bin/hello1
file $R/bin/hello1 | grep -q " ram" && { echo "FAIL: hello1 would load to RAM"; exit 1; }
# min_free_kbytes: the kernel would keep 162 KB from programs; 64 is plenty for
# its own needs here (Nugget keeps 48 on the Mac Plus)
cat > $R/etc/inittab <<'TAB'
::sysinit:/bin/mount -t proc proc /proc
::sysinit:/bin/mount -t ramfs tmp /tmp
::sysinit:/bin/sh -c 'echo 64 > /proc/sys/vm/min_free_kbytes'
::sysinit:/bin/mkdir -p /dev/pts
::sysinit:/bin/mount -t devpts devpts /dev/pts
::sysinit:/bin/sh -c 'a=$(cut -d" " -f1 /proc/uptime); seq 1 300; b=$(cut -d" " -f1 /proc/uptime); echo "scroll-bench: 300 lines $a $b" > /tmp/bench'
::sysinit:/bin/echo 'Moose Linux (mainline 7.3.9) on the Nintendo DS'
::sysinit:/bin/sh /etc/sdmount
::shutdown:/bin/sh /etc/sdoff
::sysinit:/bin/sh -c 'sync; echo 3 > /proc/sys/vm/drop_caches; free -k'
::sysinit:/bin/sh -c 'sleep 1; echo uptime: $(cat /proc/uptime); grep -E "nds|NDS" /proc/interrupts'
::sysinit:/bin/sh -c 'dmesg | grep -E "cr=|CPU:"; cat /tmp/bench'
tty1::respawn:-/bin/sh
TAB
# The SD card (mach-nds/dldi.c): FAT, on its first partition or the whole card
cat > $R/etc/sdmount <<'SH'
#!/bin/sh
grep -q ' dldi$' /proc/partitions ||
  { echo "no sd card (see: dmesg | grep dldi)"; exit 0; }
mount -t vfat -o noatime,flush,usefree /dev/dldi1 /sd 2>/dev/null ||
  mount -t vfat -o noatime,flush,usefree /dev/dldi /sd 2>/dev/null ||
  { echo "no sd card (see: dmesg | grep dldi)"; exit 0; }
echo 300 > /proc/sys/vm/dirty_expire_centisecs
mkdir -p /sd/moose/home /sd/moose/opt/bin
set -- $(df -k /sd | tail -1)
echo "sd card on /sd: $4 KB free; /home and /opt on it"
SH
chmod 755 $R/etc/sdmount
# At poweroff (init's shutdown action), before init's own SIGTERM/SIGKILL:
# stop everything so nothing holds /sd, then unmount it, which clears the
# card's "in use" mark (or at least remount it read-only, which also does).
cat > $R/etc/sdoff <<'SH'
#!/bin/sh
grep -q ' /sd ' /proc/mounts || exit 0
kill -TERM -1; sleep 1; kill -KILL -1
sync
umount /sd 2>/dev/null || umount -r /sd
# Read the first sector back from the card itself, past the caches. In
# DeSmuME this also pushes out its last write (the clean mark), which it
# holds in a stdio buffer until the next access to the card.
echo 3 > /proc/sys/vm/drop_caches
for d in /dev/dldi1 /dev/dldi; do
  [ -e $d ] && dd if=$d of=/dev/null bs=512 count=1 2>/dev/null && break
done
echo "sd card unmounted" > /dev/kmsg
SH
# Login shells (the console's, desk's terminals) read this, then ~/.profile:
# with a card, home is /home and programs in /opt/bin run by name
cat > $R/etc/profile <<'SH'
export PATH=/bin:/sbin:/opt/bin
[ -d /home/ ] && export HOME=/home
SH
genromfs -f /out/rootfs.romfs -d $R -V nds-root
echo "rootfs: $(du -sk $R | cut -f1) KB, $(wc -l < busybox.links) applets; romfs $(stat -c %s /out/rootfs.romfs) bytes"
