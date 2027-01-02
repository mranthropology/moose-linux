# First hardware test: DS Lite + slot-1 flashcart

Nothing here can harm the DS: the image only runs in RAM and writes nothing to the
flashcart or the console. To get out, hold the power button.

## Run it

1. Copy `out/moose-linux-ds.nds` to the flashcart's microSD card. CI also builds it:
   the `boot-test` artifact of the latest run on GitHub.
2. Launch it from the flashcart menu like any homebrew `.nds`.

## What you should see

| Stage | Top screen | Bottom screen |
|---|---|---|
| Boot stub (a split second) | Solid **green** | Whatever the menu left |
| Kernel | Text appears; a few lines, then the init output | Keyboard appears with "Moose Linux" at the top |
| Ready | `Moose Linux (mainline 7.3.9) on the Nintendo DS`, memory, uptime, interrupt counts, then a `/ #` prompt | On-screen keyboard |

**mputest** (memory-protection check) no longer runs at boot; it passed on a DS Lite twice. To run it by hand, type `mputest`. On the DS the MPU should stop it: the kernel prints `Unhandled fault: vector exception (0x000) at 0x00000000` (the ARM946 can't report the real cause or address) and it exits with 139. "no fault, read 0x…" would mean the protection isn't working.

## Things to try at the prompt

1. **On-screen keyboard:** tap `e c h o`, `SPACE`, `h i`, `RET`. You should get `hi`.
   - Tap `SHIFT` and then a letter, which should come out uppercase. `CTRL` then `c` should give `^C`.
   - Holding the stylus on a key should repeat it.
2. **Buttons:**
   - Start = Enter, B = Backspace, Select = Tab, L = Shift, R = Ctrl.
   - **D-pad typing:** the D-pad moves a green highlight over the on-screen keys (the first press shows it, on `g`), and A types the highlighted key. Holding the D-pad keeps it moving; holding A repeats the key. Esc and the arrow keys are on the on-screen keyboard.
   - **X = space, Y = `/`.** These two can't be tested in the emulator, so they're the new part.
3. **Command history:** run a few commands, then tap the keyboard's `^` (Up) key: the last command comes back, ready to edit or run with `RET`. `^` again goes further back, `v` (Down) forward; `<` and `>` move within the line. In desk's terminals too. With the SD card, the history is kept in `/home/.ash_history`, so it's still there after a power-off.
4. **Touch accuracy:** tap the edge keys (`` ` ``, `DEL`, `ESC`, `>`) and check that the right key lights up orange.
5. Optional: `cat /proc/interrupts` shows `nds-arm7` counting up while you tap.
6. Optional: `dmesg | grep cr=` should show `cr=0004507d` (ITCM on, DTCM off, set by our boot stub).
7. **Both screens from a program:** type `draw` and press `RET`.
   - The top screen turns into colour bars, and the bottom into a dark drawing pad with a red X box in its top right corner.
   - Draw on the pad with the stylus: yellow lines should follow it, and a white square on the top screen should follow along.
   - A white block steps along the top-left corner of the top screen every quarter second while `draw` runs.
   - Tap the red X, or press **B** or **Start**. The console and the keyboard should come back, with four `draw:` lines.
   - **If it freezes,** note whether the white block is still stepping, then press B. Then run `cat /tmp/draw.log` (the last 32 touch reports) and photograph it.
   - **The line `draw: VRAM byte writes: ...` is the main thing to report.** It says what the DS does with 8-bit writes to video memory; the emulator says `ignored`.

## The desktop: `desk`

Type `desk` and press `RET`.
- **Top screen:** a terminal with a shell, the front task.
- **Bottom screen:** task tabs, a line with free memory and the clock, the same keyboard as the console's (24 px higher), and along the bottom the button strip: **HOME**, **TASK**, **CLOSE**, **OFF**.
- **HOME** shows the home screen: icons on the bottom screen, the clock and status on the top. Apps start from there.
- Try:
  1. Type `ls` and `RET` on the keyboard. The output appears on the top screen.
  2. Tap **HOME**, then **Term** for a second terminal, type `top`, then tap the `sh 1` tab. The first terminal should be just as you left it. Tap `sh 2` again and `top` is still running.
  3. **CLOSE** ends the front task. On the home screen, **Exit** ends the desktop and brings the console back.
5. From the home screen, open **Sysmon**: CPU and memory graphs, and each process with its RAM. Open **Worm**: steer with the D-pad or by tapping the touch pad on the side you want to turn to; A starts and pauses. Switch tabs mid-game and come back: worm pauses itself.
6. **The clock:** run `date` at the console. It should show the time your DS's own settings hold, not 2000. In desk, open **Setup** from the home screen:
   - D-pad left/right (or the keyboard's arrow keys) choose a field, up/down change it, A or RET sets it.
   - It should say "Clock set". If it says "the clock chip refused it", report that.
   - Then switch the DS off and on and run `date` again: the new time should have stuck. `hwclock` reads the clock chip directly.
7. **The SD card (DSpico).** First, **back up the SD card** on a computer: the card driver is new, and a bug could damage the card's file system.
   - At boot, one line before the prompt says either "sd card on /sd: N KB free" or "no sd card".
   - Run `dmesg | grep dldi`. It should name the DSpico's driver and the card's size. If it says "no driver patched in", Pico Loader didn't patch it: report that and stop here.
   - `ls /sd` should list the card's files. `cat` a small text file from it.
   - Only after the backup: `echo hello > /sd/moose.txt`, then `sync`. Switch off, put the card in a computer, and check `moose.txt` is there and says hello.
8. **Your own files.** At boot the line should end "; /home and /opt on it". Then:
   - `echo $HOME` says `/home`. `echo hi > $HOME/note.txt`, and after `poweroff` the card has `moose/home/note.txt`.
   - `cp /bin/hello1 /opt/bin/` and then `hello1` runs it from the card (it prints one line and waits; press Ctrl and C to stop it).
9. **Switching off.** Type `poweroff` at a shell, or in desk tap **OFF**, then **SURE?** within 3 seconds. The DS should switch itself off after a second or two. Switch it on and boot Moose again: the "Volume was not properly unmounted" message should be gone. If it still appears once, that's the mark left by an earlier power switch; after one clean power-off it should stay away.
10. **WiFi scan** (needs the new build: the ARM7 firmware is v4; `dmesg | grep protocol` should say `protocol v4`). Make sure WiFi isn't switched off on the DS, and stand within range of your network. Then:
    - `wifi scan`: after "scanning..." it should take 2 to 3 seconds and list the networks it heard: bssid (the access point's address), channel, signal (a raw number: higher is stronger), `open` or `wep`, and the name. Your network should be there. Phones' WPA networks show as `wep` for now (the DS sees only "encrypted").
    - `wifi`: should then say `radio: on, RF type 3` and a MAC address. That's your DS's own address, the same as in its WiFi settings.
    - Touch and the buttons should keep working while it scans.
    - If it says `didn't start (error N)`, or `no answer from the ARM7`, or the list is empty, note which. Run `dmesg | tail`, take a photo, and try `wifi scan` a second time.
11. **Joining your network and ping** (ARM7 firmware v5: `protocol v5` in dmesg). First copy the new `net` program to the card: on the computer, copy `out/sd/moose/opt/bin/net` into the card's `moose/opt/bin` folder (the folder Moose made for `/opt`). It lives on the card, not in the ROM, so it only uses RAM while it runs.
    - `wifi join NAME` (your network's name exactly as `wifi scan` shows it; spaces are fine). It looks for up to 10 seconds, going through the channels again if it has to, then should say `NAME: joined, channel N, access point ...`. The name is saved in `moose/wifi.conf`, so next time plain `wifi join` is enough.
    - `wifi` should now also show `joined: NAME`.
    - `net up`: "asking for an address (DHCP)..." then `address 192.168..., gateway ..., dns ...` within a few seconds.
    - `net ping 192.168.1.1` (your gateway's address from `net up`), then `net ping example.com` (needs DNS). Each line should say `reply in N ms`.
    - If join fails, the message says where: "no answer from the network", "refused" with a code, or "no network named". If `net up` says "no address from DHCP", or ping gets no replies, note it: that points at the data path (frames in or out). `wifi leave` disconnects.
12. **Downloading with `net get`** (copy the new `out/sd/moose/opt/bin/net` to the card's `moose/opt/bin` again). Joined first (`wifi join`), then:
    - `cd /home` (on the card), then `net get http://example.com/`: it should print `saved index.html: N bytes ...` and `cat index.html` shows the page's HTML.
    - `net get http://example.com/ -` prints the page instead of saving it.
    - A bigger file, to see the speed, for example `net get http://ipv4.download.thinkbroadband.com/1MB.zip` (1 MB; it shows KB so far each second). Expect something like 50 to 150 KB/s.
    - For `https://`, see step 18.
13. **The web browser** (new build, and copy both `out/sd/moose/opt/bin/web` and `net` to the card's `moose/opt/bin`). Join first with `wifi join NAME` in a terminal, then in desk open **Web** from the home screen. If two other apps are open, close one first: desk has room for two (it says so). If an app can't start, desk says why for a few seconds, for example "web: not enough free memory".
    - The start page should show **Moose Web**, a search field and three links. Press Down to move between them (the chosen one turns white on blue, and the bottom line shows where it goes), Left and Right to page.
    - Choose **FrogFind** and press A. The bottom line should go through "getting an address", "looking up frogfind.com" and "loading", then show FrogFind's page.
    - Choose the search field there, press A, type a search with the keyboard (the D-pad and A type, as in a terminal), then Start. Results should load. Open one: FrogFind asks for one "Continue >" first, then the page comes as text.
    - B goes back; Start lets you type an address, such as `info.cern.ch`.
14. **The text editor** (new build, and copy `out/sd/moose/opt/bin/edit` to the card's `moose/opt/bin`). Open **Edit** from the home screen.
    - It should list the files in `/home`, with `[new file]` at the top (white on blue: chosen). Up and Down choose, A opens, B goes to the folder above.
    - Press A on `[new file]`, type a name such as `todo.txt` (D-pad and A type, as in a terminal), then Start.
    - Type a few lines with the keyboard, by stylus or with the D-pad and A on the green highlight (as in a terminal). RET starts a new line. The keyboard's arrow keys move the cursor (the blue block).
    - Press **Y**: the D-pad now moves the cursor instead (holding it repeats), and A starts a new line. Y again goes back to typing; the bottom line says which.
    - B deletes back, X deletes forward, L and R move a page. A line longer than the screen should wrap.
    - The top line shows the name, `*` while there are unsaved changes, and the line and column. Start saves: "saved, N bytes", and the `*` goes.
    - Select goes back to the list; the file should be there with its size. With unsaved changes, Select asks first (press it again to leave without saving).
    - In a terminal, `cat /home/todo.txt` shows what you typed. After `poweroff` the card has `moose/home/todo.txt`.
    - If you tap CLOSE (or OFF) with unsaved changes, they're kept in `todo.txt~`.
15. **The file manager** (new build, and copy `out/sd/moose/opt/bin/files` and `edit` to the card's `moose/opt/bin`). Open **Files** from the home screen.
    - It opens in `/home`: folders first (blue, ending in `/`), then files with their sizes. The top line shows the folder and the card's free space.
    - Up and Down choose (held, they repeat), L and R page, A opens a folder, B goes to the folder above.
    - A on a text file opens it in the editor; Select there comes back to the list.
    - X opens the menu: **open**, **rename**, **copy**, **cut**, **paste here**, **delete**, **new folder**. Up/Down and A choose; B closes it. Greyed items don't apply to the chosen entry.
    - Try: **new folder** `docs`, then choose `todo.txt`, **copy**, open `docs`, X, **paste here**. Then **rename** the copy, and **delete** it (it asks: A yes, B no).
    - A name that's already in the folder is refused rather than overwritten. Folders can be cut and pasted (moved), but not copied, and only empty ones can be deleted.
    - Copy something big (a `net get` download) and watch the "copying: N KB" line; note how long it took.
16. **The home screen** (new build; the card programs don't change). In desk, tap **HOME**:
    - Top screen: a big clock, the date, free memory, the card's free space and the open tasks, dark on pale green. The clock should keep time.
    - Bottom screen: eight icons. Tap one to open it; an app that's already open comes to the front (its name is underlined on the home screen).
    - The D-pad moves a highlight over the icons and A opens the highlighted one. B goes back to the task in front, Select to the next category.
    - Tap the right end of the title bar (or **HOME** again) to step through the categories: All, Tools, Net, System, Games.
    - **TASK** goes back to the front task; in a task, it switches to the next one. **CLOSE** on the home screen only explains itself.
    - Close the last task: desk goes home by itself. Worm pauses when you go home.
    - Report how the colors look on the real LCD, and whether any icon is hard to read.
17. **Starting apps with memory in pieces** (confirmed on a DS Lite with v0.3.1). The home screen's memory line now ends with "largest N": the biggest single piece of free memory, in KB.
    - Open and close Web, Edit and Files many times, in any order, with a terminal or two open. Each should open every time. Web needs a piece of about 92 KB.
    - If one says it's out of memory, report the memory line from the home screen.
    - Join WiFi and load a few pages too: the kernel now keeps less memory back for itself (64 KB, was 162), and the emulator can't test the radio.
- Two apps can run at once (their pictures live in spare video memory); desk asks you to close one before a third.
- The buttons type into the front terminal: the D-pad and A through the green highlight on desk's keyboard, Start Enter, B Backspace, Select Tab, X space, Y `/`. L and R latch Shift and Ctrl. Apps in front (worm, setup) still get the D-pad and A directly.
18. **https with `net get`** (saving a page confirmed on a DS Lite, 2027-01-01; the wrong-name site and the last point below not yet) (copy the new `opt` folder to the card's `moose` again: it has `net`, `nets` and `share/certs.bin`). Set the clock first (Setup), since certificates have dates. Joined (`wifi join`), then `cd /home` and:
    - `/opt/bin/nets noise`: times the router's answers, to see whether they are unpredictable enough for random numbers. It should say at least 2 bits each; please note the numbers.
    - `net get https://example.com/`: it should print `secured in N ms (...)` and then `saved index.html`. Note N. A DS Lite took 982 ms for www.google.com; the emulator says 1 to 4 seconds.
    - `net get https://en.wikipedia.org/wiki/Nintendo_DS nds.html`: 720 KB, to see the speed (36 KB/s on a DS Lite). The same with `/dev/null` for the file name leaves out writing to the card.
    - `net get https://expired.badssl.com/` and `net get https://wrong.host.badssl.com/`: both must be refused, each with its reason (the first is confirmed on a DS Lite).
    - The first one again from a terminal on the desk with an app open, to see that it fits in memory.
19. **Solitaire on the touch screen** (confirmed working on a DS Lite, 2027-01-01). Copy `out/sd/moose/opt/bin/cards` to the card's `moose/opt/bin` and open **Cards** from the home screen.
    - Drag cards about, a long run of them too. Does the card keep up with the stylus, and does it flicker or tear?
    - Tap small targets: one card in a long column, **UNDO**, **NEW** (tap twice). Does the right one answer?
    - Tap a card, then where it goes. Tap one twice: it goes to its foundation if it can.
    - Play with the D-pad, A and B alone; then Y (undo), X (to the foundation), L or R (turn a card).
    - Tap **HOME**, then **TASK**: the table should come back as it was. **CLOSE** it and open it again, and after a power-off too: the same game goes on.
20. **Joining with many networks about** (new build: `protocol v6` in dmesg; the card programs don't change). Confirmed working on a DS Lite, 2027-01-01.
    - `wifi leave`, then `wifi join`, ten times over. Count how many join the first time. Before this build it often said "no network named ... in range" although `wifi scan` showed it.
    - `wifi join` with a name that isn't there: it should give up after about 10 seconds.
21. **Four small touch-screen apps** (confirmed working on a DS Lite, 2027-01-01). Copy `wifiset`, `calc`, `doubles` and `facets` from `out/sd/moose/opt/bin/` to the card's `moose/opt/bin`, and the new `moose-linux-ds.nds`.
    - **Home screen:** the twelfth icon is now **More**: it goes to a second page, with Doubles and Facets, and back.
    - **WiFi:** it looks for networks by itself. Are the bars sensible, and the names whole? Tap an open network: does it join, and say so? Then open Web, and go back to WiFi: **LEAVE**, and **JOIN** with the name it remembers. The panel should still answer HOME and CLOSE while it's joining.
    - **Calc:** does each tap count once, and is it quick enough? `1/3=`, then `x3=` should give 1.
    - **Doubles:** stroke across the board each way, and use the D-pad. Do the tiles slide smoothly?
    - **Facets:** drag a gem onto its neighbour; tap one and then the other; A and then the D-pad. Is the fall smooth, or does it stutter when many fall?
    - **CLOSE** both games and open them again: the same game goes on.
22. **Doom's bigger levels** (not yet tried on a DS). Needs `userland/doom` built, and the new `moose-linux-ds.nds`.
    - `doom -warp 6 -bench 1200`: does it finish, and with what figures? Broken walls, missing rooms or a crash as the level loads would point to video memory bank D.
    - `doom`, from E1M1 into E1M2 through the exit: does E1M2 load?
    - Is there tearing? Does Start+Select get back to the prompt?

## What to report

- Which flashcart and menu, for example R4 with Wood, YSMenu or TWiLight Menu++.
- Where it stopped, if it did:
  - **Black screens:** the loader didn't start it. The `.nds` header is the suspect.
  - **Solid red:** the ROMfs wasn't loaded where expected.
  - **Solid green and stuck:** the kernel didn't start, or crashed before the console came up.
  - **Text that stops**, or `Kernel panic`: a photo of the top screen.
- A photo of both screens at the prompt, and what the keyboard and X/Y did.
- What `draw` did, and a photo of its three `draw:` lines.
- For WiFi: a photo of `wifi scan` and of `wifi`, and whether your network was in the list.
- For joining: photos of `wifi join`, `net up` and `net ping`.
- For downloads: what `net get` printed, and the speed.
- For the browser: photos of a loaded page and of anything that looks wrong, and how long FrogFind's pages took.
- For the editor: whether typing keeps up, and a photo of anything that looks wrong.
- For Solitaire: how dragging feels, any flicker, and whether the cards are big enough to hit and read.
- For the file manager: what worked, any message that looked wrong, and how fast a big copy went.
