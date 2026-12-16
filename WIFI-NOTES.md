# WiFi notes (research, 2026-12-16)

**Decisions (Rich, 2026-12-16):** no GBA-slot RAM expansion, so the TCP/IP stack is lwIP in user space, not the kernel's. The first network to join is open (no WEP). lwIP's source may be downloaded. Tools wanted: wget (fetch files), a text web browser, and IRC.

**Milestones:** 1. the radio starts and scans (`wifi scan`); 2. join, DHCP, ping (lwIP); 3. wget, then the browser and IRC.

**Milestone 1 status (2026-12-16): confirmed on Rich's DS Lite.** `wifi scan` listed the networks in range; `wifi` showed `radio: on, RF type 3` and the DS's MAC address. So the type 3 power-up, channel tables and receive ring work on hardware.
- ARM7 (`boot/arm7/wifi.c`, protocol v4): reads the flash's WiFi data, powers the chip up (RF types 2 and 3), sets up the receive ring, and scans passively: about 200 ms a channel on the channels the flash enables, recording beacons heard on their own channel (BSSID, channel, raw RSSI, capability, SSID). The scan is stepped once a frame and the ring is drained while the main loop waits for vblank, so input keeps working. Every chip busy-wait has a limit and turns into an error code.
- Kernel (`mach-nds/wifi.c`): `/dev/wifi`, text commands `scan` and `status`. Its ~3 KB of buffers are made on first use.
- `wifi` command (5 KB, no stdio: stdio made it 23 KB, all of it in RAM).
- Emulator: DeSmuME's WiFi is off, so the radio "comes up" with no beacons and the scan reports 0 networks; boottest checks that it answers and that everything after still works. Free at boot: 964 KB.
- Unverified until hardware: the type 3 init and channel tables, `W_MODE_WEP = 0x0a`, the RX filter 0x0181/0x000b, the RSSI byte. The type 2 (original DS) branch can't be tested here (Rich has a DS Lite).

These are the facts gathered before designing WiFi for Moose Linux. Sources are listed at the end.

## Memory: why the network stack is the hard part

- Trial build (2026-12-16) of mainline 7.3.9 with IPv4, TCP, UDP, packet and Unix sockets, no IPv6, and everything optional switched off (BPF syscall, netlink extras, multicast, advanced routing, schedulers):
  - About **975 KB of network code**: `net/core` 397 KB, `net/ipv4` 415 KB.
  - BPF's packet filter alone is 86 KB and can't be turned off.
  - The kernel's end moved from 0x021a7354 to 0x0227169c, past the device tree at 0x02240000. That would leave about 60 KB free at boot, against about 960 KB today.
- **Two ways around it:**
  1. **GBA-slot RAM expansion** (Phase 5, "ds-plus"): with the extra RAM the mainline stack fits, and standard tools work.
  2. **No expansion:** a small TCP/IP stack (lwIP) in user space, with only a thin kernel driver that passes frames to and from the ARM7. Only programs built for it get network access: a `wifi` tool plus a few clients.

## The hardware (GBATEK)

- **Only the ARM7 reaches it.**
  - Power: POWCNT2 (0x04000304) bit 1.
  - Registers at 0x04808000 and up; MAC RAM at 0x04804000–0x04805F5F holds the RX ring and TX buffers.
  - WEP keys go in 0x04805F80/FA0/FC0/FE0.
  - The chip ignores 8-bit writes.
  - Interrupt: ARM7 IF bit 24. It fires only when W_IF & W_IE goes from zero to non-zero, so the handler must clear everything.
- **Calibration data is in the firmware flash, read over SPI:**
  - MAC address at 0x36; RF type at 0x40 (2 = original DS, RF9008/RF2958; 3 = DS Lite, Mitsumi MM3218).
  - Config values at 0x44; baseband init at 0x64; RF init at 0xCE and up.
  - Channel tables differ by RF type, so the driver has to branch on 0x40 everywhere.
- **Init:** power on; W_IE = 0; wake the baseband; MAC register defaults; the 16 config values; RF init; baseband init; RX ring; RX filter; W_MODE_RST = 1.
- **TX:** a 12-byte TX header plus the 802.11 frame in MAC RAM; LOCn = (offset/2) | 0x8000; set W_TXREQ_SET.
  - Rates: 1 or 2 Mbit/s only.
  - Hardware computes the FCS. With WEP it also computes the ICV, but software writes the IV.
- **RX:** a frame is waiting while WRCSR ≠ READCSR. Each has a 12-byte RX header (length at +8), then the frame, padded to 4 bytes.
- **Saved WFC access points** (the DS's own WiFi settings) are in the firmware flash at 0x3FA00/3FB00/3FC00, with the SSID, WEP keys and IP settings. They could be used as defaults.

## Prior art

- **dswifi** (Stephen Stair, MIT): the ARM7 does init, a passive scan (beacons), open or shared-key authentication, association, WEP keys and IVs, and the RX/TX rings in main RAM. The ARM9 converts 802.11 to and from Ethernet with LLC/SNAP. The ARM7 file is about 1,200 lines.
- **BlocksDS dswifi** (MIT, maintained, modular): its ARM7 driver is split into baseband, rf, flash, mac, rx and tx queues, and 802.11 auth, assoc and probe modules. The ring design is worth copying: RX 12 KB and TX 24 KB in uncached RAM, entries with a length word written last, and a wrap marker.
- **DSLinux** (GPL): a 2.6 `nds` net driver using Wireless Extensions (iwconfig essid/channel/WEP), FIFO commands, and shared buffers flushed by hand. Its ARM7 side was adapted from dswifi. Users reported open networks only and DHCP that rarely worked, and the code has known rough edges.

## Testing

- **desmume-cli 0.9.13 can't emulate WiFi.** It's off by default; the command-line front end has no switch for it, and the experimental build option is for the Windows front end.
- **melonDS** has an emulated access point (libslirp "Indirect" mode) and might work with homebrew drivers. Unverified, and it would be a new download.
- **Otherwise the testing is on hardware:** Rich's DS Lite (RF type 3) and his network.

## Sources

- GBATEK: https://problemkaputt.de/gbatek-ds-wireless-communications.htm and its sub-pages (I/O map, initialization, flowcharts, hardware headers, RF chip, firmware WiFi calibration data).
- dswifi: https://github.com/devkitPro/dswifi (v0.4.2 `arm7/source/wifi_arm7.c`, `arm9/source/wifi_arm9.c`).
- BlocksDS dswifi: https://github.com/blocksds/dswifi, https://blocksds.skylyrac.net/dswifi/md_documentation_2library__design.html
- DSLinux: https://github.com/ipwndev/DSLinux (`drivers/net/wireless/nds.c`, `arch/arm/mach-nds/arm7/wifi.c`); user guide https://hauk.redbrick.dcu.ie/wifids.html
- DeSmuME: `desmume/src/wifi.cpp` on GitHub (TASEmulators/desmume); melonDS FAQ https://melonds.kuribo64.net/faq.php
