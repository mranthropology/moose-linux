# Headless DS emulator for boot tests: DeSmuME on a virtual X display.
FROM debian:trixie
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      desmume xvfb x11-apps imagemagick xdotool procps bc python3-minimal \
    && rm -rf /var/lib/apt/lists/*
RUN useradd -m emu
USER emu
WORKDIR /home/emu
