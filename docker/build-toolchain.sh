#!/bin/bash
# Runs inside the dsl-build container. Builds crosstool-ng, then an ARM946E-S
# no-MMU toolchain: GCC + uClibc-ng (no threads) + elf2flt, FLAT binaries.
# Modeled on Nugget Linux's docker/build-toolchain.sh (m68k) and crosstool-ng's
# armv6-nommu-linux-uclibcgnueabi sample. Installs to ~/work/x-tools.
set -e
CTNG=1.29.0
W=/home/build/work
mkdir -p $W/src $W/toolchain
if [ ! -x $W/ct-ng/bin/ct-ng ]; then
  cd $W/src
  [ -f crosstool-ng-$CTNG.tar.xz ] || wget -q https://github.com/crosstool-ng/crosstool-ng/releases/download/crosstool-ng-$CTNG/crosstool-ng-$CTNG.tar.xz
  rm -rf crosstool-ng-$CTNG && tar xf crosstool-ng-$CTNG.tar.xz && cd crosstool-ng-$CTNG
  ./configure --prefix=$W/ct-ng >/dev/null && make -j$(nproc) >/dev/null && make install >/dev/null
fi
export PATH=$W/ct-ng/bin:$PATH
cd $W/toolchain
rm -rf .build .config
ct-ng armv6-nommu-linux-uclibcgnueabi >/dev/null
# Retarget the sample from ARMv6 to the DS's ARM946E-S (ARMv5TE).
sed -i -e '/^CT_ARCH_SUFFIX=/d' -e '/^CT_TARGET_VENDOR=/d' .config
cat >> .config <<'CFG'
CT_ARCH_SUFFIX=""
CT_ARCH_CPU="arm946e-s"
CT_ARCH_TUNE="arm946e-s"
CT_TARGET_VENDOR="nds"
# CT_ARCH_USE_MMU is not set
# CT_ARCH_BINFMT_ELF is not set
CT_ARCH_BINFMT_FLAT=y
CT_ARCH_FLOAT_SW=y
# CT_ARCH_FLOAT_HW is not set
CT_ARCH_FLOAT="soft"
CT_THREADS_NONE=y
# CT_THREADS_LT is not set
# CT_THREADS_NATIVE is not set
# CT_CC_LANG_CXX is not set
# CT_DEBUG_GDB is not set
CT_PREFIX_DIR="${CT_TOP_DIR}/../x-tools/${CT_HOST:+HOST-${CT_HOST}/}${CT_TARGET}"
CT_LOCAL_TARBALLS_DIR="/home/build/work/src"
CT_SAVE_TARBALLS=y
CT_LOG_PROGRESS_BAR=n
CT_LOG_EXTRA=y
# GNU mirrors first: crosstool-ng aborts on a bad checksum rather than trying
# the next mirror, and gmplib.org served CI a bad gmp-6.3.0.tar.xz (2026-12-15)
CT_GMP_MIRRORS="$(CT_Mirrors GNU gmp) https://gmplib.org/download/gmp"
CT_MPFR_MIRRORS="$(CT_Mirrors GNU mpfr) https://www.mpfr.org/mpfr-${CT_MPFR_VERSION}"
CT_MPC_MIRRORS="$(CT_Mirrors GNU mpc) https://www.multiprecision.org/downloads"
CFG
ct-ng olddefconfig >/dev/null
grep -E '^CT_(ARCH_CPU|ARCH_TUNE|ARCH_FLOAT|ARCH_BINFMT|ARCH_USE_MMU|TARGET_VENDOR|GCC_VERSION|UCLIBC_NG_VERSION|LINUX_VERSION|BINUTILS_VERSION|THREADS|TARGET)=|^# CT_ARCH_USE_MMU' .config
grep -q '^CT_ARCH_BINFMT_FLAT=y' .config || { echo "FAIL: FLAT not selected"; exit 1; }
grep -q '^CT_ARCH_USE_MMU=y' .config && { echo "FAIL: MMU still on"; exit 1; }
grep -q '^CT_ARCH_FLOAT_SW=y' .config || { echo "FAIL: not soft float"; exit 1; }
grep -q '^CT_ARCH_CPU="arm946e-s"' .config || { echo "FAIL: CPU not arm946e-s"; exit 1; }
cp .config /out/ct-ng.config
ct-ng build.$(nproc)
rm -rf .build    # reclaim disk once built (several GB); then on the Mac: colima ssh -- sudo fstrim -av
ls $W/x-tools/*/bin/ | head -40
