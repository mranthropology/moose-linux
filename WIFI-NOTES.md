# WiFi notes (research, 2026-12-16)

**Decisions (2026-12-16):** no GBA-slot RAM expansion, so the TCP/IP stack is lwIP in user space, not the kernel's. The first network to join is open (no WEP). lwIP's source may be downloaded. Tools wanted: wget (fetch files), a text web browser, and IRC.

**Milestones:** 1. the radio starts and scans (`wifi scan`); 2. join, DHCP, ping (lwIP); 3. wget, then the browser and IRC.

**Milestone 1 status (2026-12-16): confirmed on the test DS Lite.** `wifi scan` listed the networks in range; `wifi` showed `radio: on, RF type 3` and the DS's MAC address. So the type 3 power-up, channel tables and receive ring work on hardware.
- ARM7 (`boot/arm7/wifi.c`, protocol v4): reads the flash's WiFi data, powers the chip up (RF types 2 and 3), sets up the receive ring, and scans passively: about 200 ms a channel on the channels the flash enables, recording beacons heard on their own channel (BSSID, channel, raw RSSI, capability, SSID). The scan is stepped once a frame and the ring is drained while the main loop waits for vblank, so input keeps working. Every chip busy-wait has a limit and turns into an error code.
- Kernel (`mach-nds/wifi.c`): `/dev/wifi`, text commands `scan` and `status`. Its ~3 KB of buffers are made on first use.
- `wifi` command (5 KB, no stdio: stdio made it 23 KB, all of it in RAM).
- Emulator: DeSmuME's WiFi is off, so the radio "comes up" with no beacons and the scan reports 0 networks; boottest checks that it answers and that everything after still works. Free at boot: 964 KB.
- Unverified until hardware: the type 3 init and channel tables, `W_MODE_WEP = 0x0a`, the RX filter 0x0181/0x000b, the RSSI byte. The type 2 (original DS) branch can't be tested here (the test hardware is a DS Lite).

**Milestone 3, part 1: `net get` (2026-12-16, not yet on hardware).** HTTP/1.0 GET over lwIP's raw TCP API: Host header, `Connection: close`, up to 5 redirects (absolute or same-server), Content-Length or close-delimited bodies, 4 KB write buffer, progress each second, a half-written file is removed on failure, `-` prints to the screen. https is refused with a message (TLS is a later project). The header parser is tested on the host (out/gettest, not in CI) by feeding replies in pieces of every size from 1 to 80 bytes. `net` is now 68 KB.

**Milestone 2 (2026-12-16): confirmed on the test DS Lite.** After one fix (the ARM7 dispatcher didn't pass JOIN/LEAVE on to wifi.c: "no answer from the ARM7 (-110)"), `wifi join` joined an open network, `net up` got an address by DHCP, and `net ping` reached Google by name, so transmit, the 0x0581 filter, DNS and both rings work on hardware.
- ARM7 v5: open-system authentication and association (4 tries, ~250 ms apart; rates IE 1/2 basic plus 5.5/11, as BlocksDS does, since APs reject b-only-1/2 clients), management frames from the joined BSSID (auth/assoc responses, deauth/disassoc -> "lost"), RX filter 0x0581 once joining. Data: From-DS frames with LLC/SNAP become Ethernet in an RX slot; Ethernet frames from a TX slot go out To-DS at 2 Mbit/s from MAC RAM offset 0 (LOC3).
- Rings: 5 RX and 2 TX slots of 1536 bytes in main RAM (made at the first join, ~12 KB). Length written last hands a slot over; the ARM9 writes back/invalidates around each handover; FIFO "RING" hints, plus a 20 ms recheck.
- Kernel: /dev/wifi `join NAME` (scans, picks the strongest AP with that name, refuses encrypted ones), `leave`; /dev/wifinet: one Ethernet frame per read/write, poll(), one opener.
- `net` (lwIP 2.2.1, NO_SYS, IPv4, DHCP, DNS, raw ICMP, TCP compiled in for milestone 3): `net up` saves the lease in /tmp/net.lease; `net ping HOST [N]`. 62 KB of code, so it's on the card (out/sd/moose/opt/bin) rather than in the ROMfs.
- Free at boot in the emulator: 948 KB (was 964); ~8 KB is the bigger kernel driver, the rest not pinned down. Test floor now 940.
- Unverified until hardware: everything that transmits (TX header, LOC3, TXREQ value), the 0x0581 filter passing our auth/assoc responses and data, the hardware sequence numbers, AP acceptance of our assoc request.
