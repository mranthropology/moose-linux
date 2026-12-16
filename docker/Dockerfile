# Moose Linux build image: kernel + crosstool-ng userland toolchain.
# Debian's arm-linux-gnueabi GCC defaults to ARMv5TE, which matches the ARM946E-S.
# The official Debian image, from Amazon's public registry rather than
# Docker Hub (whose anonymous pulls failed in CI on 2026-12-16).
FROM public.ecr.aws/debian/debian:trixie
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      build-essential bc bison flex cpio kmod python3 xz-utils wget ca-certificates \
      libssl-dev libelf-dev gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi \
      autoconf automake libtool libtool-bin texinfo help2man gawk unzip rsync git file patch \
      libncurses-dev python3-dev curl \
    && rm -rf /var/lib/apt/lists/*
RUN useradd -m build
USER build
RUN mkdir -p /home/build/work
WORKDIR /home/build

# ROMfs images for the root filesystem; zstd/pkg-config for crosstool-ng binutils
USER root
RUN apt-get update && apt-get install -y --no-install-recommends genromfs libzstd-dev pkg-config zlib1g-dev && rm -rf /var/lib/apt/lists/*
USER build
