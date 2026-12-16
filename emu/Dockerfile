# Headless DS emulator for boot tests: DeSmuME on a virtual X display.
# The official Debian image, from Amazon's public registry rather than
# Docker Hub (whose anonymous pulls failed in CI on 2026-12-16).
FROM public.ecr.aws/debian/debian:trixie
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      desmume xvfb x11-apps imagemagick xdotool procps bc python3-minimal \
    && rm -rf /var/lib/apt/lists/*
RUN useradd -m emu
USER emu
WORKDIR /home/emu
