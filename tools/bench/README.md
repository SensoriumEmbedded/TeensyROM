# Bench scripts

Drive a real TeensyROM from a host computer: reflash it, launch things, read and
poke the C64's memory. They were written to verify firmware without anyone at the
machine. Python 3, standard library only, on macOS, Linux or Windows: `termios` on the
first two, and on Windows `ctypes` and `winreg` (`winserial.py`), with no WSL or extra
drivers.

You need a TR or TR+ in a C64/C128, powered on at the menu with an SD card in it,
and a USB cable from the cartridge to the host. These scripts are the hands-free
route; `docs/General_Usage.md` lists the others, including the program-button one.

`tools/Debug/` holds the scope and bus-timing scripts. They are a separate stack:
their own port handling, and pyserial rather than the standard library.

## What talks, and what does not

Which image is running decides how much of this works. The **main image**
answers all of it. The **minimal image** answers reset, launch, version and the
firmware check, and fails other commands with `Busy!`. The **extension image
runs with USB disabled** and answers nothing at all, so a silent port after
launching an extension is success, not a hang.

`probe.py` asks the board whether it is main or minimal, and reports silence
otherwise -- which is the extension image or a hung board. The port name is no
help: main and minimal present the same USB device, both `usbmodem2101`-style
on macOS. (On firmware before minimal became Serial + MIDI, minimal enumerated
under the Teensy's serial number instead.)

The port is `$TR_PORT`, else the first `/dev/cu.usbmodem*` on macOS or
`/dev/ttyACM*` on Linux. On Windows it is the first COM port of a TeensyROM's USB
device (`16C0:048E`; `16C0:0489` for firmware from before the USB keyboard, or
`16C0:0483` for a minimal image from before it became Serial + MIDI), found in the registry; set `$TR_PORT` (`COM5`, any case) to pick
another. Do not hardcode it. After a reboot `$TR_PORT` is a
preference rather than a pin: the USB serial number changes across some firmware
changes, so a board that does not come back under its old name is picked up from
whatever node appeared beside it.

On Windows, run the scripts with `python` (or `py`), since `python3` may be the
Microsoft Store placeholder. The port opens exclusively there, so close any serial
monitor holding it first. While an extension image holds the board, its COM port is
still listed but does not open: a script gives up after 5 s and says nothing on the
board answers USB, where macOS and Linux open the port and hear nothing. Windows can
keep that script from exiting for about a minute more while it finishes with the
port. The scripts that assemble a C64 client call `acme` from `PATH`: `npm run
build:c64` fetches one under `tools/.cache/`, and the folder its `acme.exe` is in can
go on `PATH`.

`peek`, `poke` and everything built on them (`screen`, `keypress`, `colors`,
`fwupdate`'s prompt answering) use DMA and need a Fab 0.4 board (a TR+).

Do not use them on a C128 running GEOS 128 in 80 columns: a single one-byte
`peek.py` stops it, clock and mouse both, until a reset. That mode runs the 8502
at 2 MHz, which is the likely cause but has not been isolated. GEOS 64 on the
same C128 survives peeks and whole-bitmap reads. Check an 80-column screen with
a capture device instead.

## Scripts

| Script | Does |
|--------|------|
| `fwupdate.py <hex> [remote]` | Push a hex to the SD card, launch it, answer the C64's Y/N prompt by DMA, echo the updater until the board reboots, then check that the board came back on the main image reporting the hex's build stamp. On success it waits 10 s more before returning (`$TR_SETTLE` seconds when set), so the C64 is back at the menu for the next script's DMA. A file that is not Intel HEX is refused before anything is pushed; a hex this reader cannot fully decode is flashed and the board is still checked for the main image, without the stamp comparison. |
| `push.py <local>=<remote> ...` | Copy files to the SD card. Deletes the target first; the firmware will not overwrite. |
| `launch.py <path> [drive] [secs]` | Launch a file from the SD card and echo serial. |
| `hostinstall.py <local.trh> [remote]` | Push a `.TRH` extension host package to the SD card and install it. A package the firmware refuses comes back with the C64 still running and nothing erased; one it takes reboots the board, and the install record is read off the boot output -- exiting non-zero unless that record says the host was installed, since a failed erase or program reboots the same way. `npm run build:tr-plus` writes the stock host's package as `build/firmware/TeensyROM+_<ver>_VMBoot.TRH`; a `--host-sketch` build writes its own the same way. |
| `hostuninstall.py` | Remove the installed extension host: clear the tag so the slot stops reading as a host, then erase the rest of the slot, which reboots the board. Exits non-zero unless the record on the way back up says the host was removed with detail `$0` -- a failed erase reboots too, and a sector that would not erase still reports `$40`, with its status as the detail. A slot holding no host but not blank, which is what an install that failed part way leaves, is cleared the same way. With the slot already blank the C64 says so and the board stays up. There is no removal command over the wire: this resets the C64 to the menu and presses the keys a user would, `F8`, `0`, `u`, `y`, by DMA, so the removal runs on the C64's own request. |
| `hostcycle.py <local.trh>` | The install/remove round trip end to end against a real board, asserted and unattended: remove, refuse a second remove, install, remove, refuse again, reinstall. Every step runs whatever the ones before it did; it exits non-zero at the end, listing each step whose outcome did not match. |
| `exttest.py <path>` | Launch an extension and report how it ended, told apart by which image answers afterwards rather than by whether a serial node exists. No image answering is the success case for a resident module -- the main image's node goes away and the minimal image's usually stays behind, enumerated and serviced by nobody -- so look at the C64; the main image answering means the extension gave the machine back, and its record is printed *and read*, because a launch that faulted comes back the same way one that finished does; a port that never drops means nothing entered the image, and the screen carries the refusal. Exits 0 for a resident module or a record naming a normal finish (`hostops.FINISHED_NORMALLY`), and 1 for a launch nothing entered or a record that is a failure, absent, truncated or unrecognised -- the same positive match, and for the same reason, as `INSTALLED` and `REMOVED`. |
| `hostenter.py <path> [phrase]` | The other shape from `exttest.py`, for a host that hands the machine back: launch, the port drops, the host runs and resets, and the main image prints its `VmFail` record on the way back up. With a `phrase` that record is the assertion; without one the run reports what it saw and asserts nothing, because a launch that failed after the jump reboots the same way a good one does. A host that stays resident never gives the main image's port back, and what that looks like here depends on whether minimal's orphan node stayed behind: with no node, `REBOOT_TIMEOUT` seconds and then `the board did not come back`; with one -- the usual case -- the screen read that follows fails instead, `no reply -- DMA read is not compiled into this image, or this is not the main image`, which names the wrong diagnosis for a host that is running exactly as intended. Use `exttest.py` for those; it treats no image answering as the success it is. |
| `peek.py <hex addr> <len>` | Hex dump C64 memory. |
| `snooptap.py arm PAGE:FLAGS,... \| take \| stop \| peek` | Record the C64's bus cycles on chosen pages into a 1,024-entry ring (32,768 with `DbgSnoopTapBigRing`), each with its ARM cycle stamp, data and DMA state, and print them back. A trigger page that also records writes freezes the ring just after its first write, so the cycles leading up to a crash survive until they are taken. Arm it, let the program under test have the port, and take the ring once it lets go. Flag 16 adds the bus timing that caught isrPHI2 entering late or decoding an IO cycle after Phi2 fell, with the code it interrupted, and every DMA assert with why it fired; flag 32 times each recorded cycle on that page, GPIO reads to data drive or sample. Flag 64 records a page's cycles with the data bus and the levels of the selects, BA and /RESET, marks the firmware's steps around a reset and freezes the ring after it; `peek` prints the ring and changes nothing. Needs an image built with `DbgSnoopTap` in `TeensyROM.h`. |
| `spans.py [NMI period]` | `WriteC64Spans` against a C64 running `spanclient.a`: read-back across slice boundaries, the 1,024-slice refusal, what one slice costs with the C64 loop writing, only reading, and only reading with the screen blanked, and timer NMIs lost per job against slice size. Needs `acme` on `PATH`, and resets the C64 when done. |
| `reuspans.py [seconds]` | Host DMA writes beside C64 REU transfers. Runs `reuclient.a`, which stashes a page to the REU and fetches it back in a loop, first with no host jobs, then while the host writes `$6000` with `WriteC64Mem`, whole and 64 bytes at a time, sliced `WriteC64Spans` and `WriteC64Spans` locked to the client's `$D418` store, reading each back. The client also reads back every REU register it writes. Reports the C64's bad pages and register read-back misses per phase, and each writer's bad read-backs. A miss is counted on the first read-back, and a second read names it: what the transfer before (or the attempt before) left there means the write was lost, the value written means the first read was answered late, and anything else means the write landed with the wrong value. A lost write cannot show where the transfer before left the register as the write sets it: `$DF02` always, and `$DF04` and `$DF06` on the fetch, which shares its stash's REU address and bank. The client names the first 255 misses; the rest are only counted. Needs Special IO set to an REU, `acme` on `PATH`, and resets the C64 when done. The first-byte loss in `docs/Architecture/Known-Issues.md` makes it fail now and then. |
| `reuhammer.py [--quiet S] [--jobs S] [--sweep] [--tap PAGE:FLAGS] [MODE ...]` | The C64's IO2 reads beside host DMA jobs. Runs `reuhammer.a`, which writes `$DF02-$DF08` once and reads them back, one IO2 read every 9 cycles, with a CIA2 timer NMI storing to `$D418` every 200 cycles. A quiet phase with no jobs (60 s), then per MODE (`locked`, the default, or `unlocked`) 300 s of `WriteC64Spans` jobs back to back, 1 KiB to `$6000` in 33-byte slices, either locked to the `$D418` store or 200 µs apart. `--sweep` reads `$0000-$CFFF` after each job. Prints each phase's jobs, IO2 reads and wrong reads, split by a second read of the register (right, so the first was answered late, or wrong too), with the values the wrong reads found. `--tap` arms the snoop tap and takes its ring every second, to measure what the tap costs. Needs Special IO set to an REU, `acme` on `PATH`, and resets the C64 when done. |
| `dmahold.py [--holds S,...] [--control S] [--repeat N] [--burst [--burst-hold MS] [--burst-write]]` | Whether a C64 loses RAM while the TeensyROM holds it by /DMA, and after how long. While /DMA holds the 6510 nothing drives the address bus in phase 2, and on some machines the DRAM then writes one row's cells over another's. Launches a 20-byte program that masks interrupts and loops on a `JMP`, so only a hold can change RAM; then, per hold (0.01, 0.1, 1, 10 and 60 s), fills `$0002-$9FFF` and `$C000-$CFFF` by DMA, pauses the C64 with the remote pause, resumes it and compares. Runs with no pause (20 s), first and last, show what the DMA transfers do on their own. `--burst` makes each hold length a run of short holds instead, the pattern of a feature that holds the C64 many times a second: remote pauses of `--burst-hold` ms (5) back to back for that long, as fast as USB allows (about 90 a second from Windows); `--burst-write` adds a one-byte DMA write to `$A000` after each. Each fill byte is its row number rotated by its page number, so a row copied inside one DRAM chip names its source row in the report. Exits non-zero when a hold changed RAM, or when a run with no hold did or did not take its fill. Needs a TeensyROM+ on its main image, an SD card, Special IO set to None and the C64 at the menu, and resets the C64 when done. |
| `reuwrite.py [seconds]` | `WriteREU` against a C64 running `reuwclient.a`, which fetches what the host asks for from the REU into `$6000` with its own REU transfers. First checks the command is refused at the menu, where REU emulation is off. Then it writes patterns across bank boundaries, to the REU's last byte and over all of it but page 0, fetches every byte back, and repeats that with the client stashing and fetching REU page 0 in a loop through each write, so C64 transfers start in the middle of the host's copies. The USB flush after each `WriteC64Mem` or `ReadC64Mem` reply now and then costs the C64 an IO2 access, so the loop is stopped before each fetch is requested, and the client reads back the REU registers it set before every transfer. Then come the refusals past the end, a sender that stops part way, and the rate for 64 KiB. Needs Special IO set to an REU, `acme` on `PATH`, and resets the C64 when done. |
| `reustream.py [--first N] [--pages N] [--writes N] [--reads N] [--full] [--overwrite]` | The REU filled and read back by the C64, with the status register checked after every transfer. Runs `reustream.a`, which writes 256 bytes at a time and reads 8K at a time, over the whole REU or some of its 8K pages. Each run writes a pattern of its own. Counts transfers whose status is not the one a good transfer leaves, which includes a `$DF00` read the TR+ did not answer in time, and bytes that came back wrong, and prints the first of each. **It overwrites the REU**: one larger than RAM is kept in a file on the SD card, so it stops before writing to that without `--overwrite`. Leaves the board alone while the C64 works; 16M takes about a minute and a half. Between `isrwait.py arm` and `isrwait.py take` it shows what held up a late answer. Needs Special IO set to an REU, `acme` on `PATH`, and resets the C64 when done. |
| `regsweep.py <dwell secs> <value> ...` | The read margin of the Special IO handler chosen in Settings, per `docs/Architecture/Constraints.md`. Runs `regread.a`, which reads the REU's address and length registers back, checks that `$DF10-$DF1F` read `$FF` beside a TR page at `$DE00`, and checks the TR page's `TRM`/`TRB` IDs. Then, for each value, sets `nS_PLAprop` (`tp###`) and prints the wrong answers the C64 counted in `dwell` seconds, and restores the defaults (`td`) at the end. Needs `acme` on `PATH` and an image built with `Dbg_SerTimChg` in `TeensyROM.h`. |
| `buslatency.py` | How long a GPIO read and a USB controller register access take, and how long a GPIO read waits behind a USB access, as min and max CPU cycles from the board's cycle counter. The USB registers share the CPU's peripheral port with the GPIO `isrPHI2` reads, so this is the number that sets how long after a Phi2 rise a USB register access has to wait. Unmasked: each sample starts just after a Phi2 rise and one an exception interrupts is dropped, so the C64 can stay at the menu. Each row counts the samples kept and the tries that gave up after 100 µs without a window to sample in; the rest of the tries were interrupted. Measures with the USB link quiet. Needs an image built with `Dbg_SerBusLat` in `TeensyROM.h`. |
| `isrwait.py [secs] \| arm \| take [--stock] [--symbols FILE]` | Whether each `isrPHI2` interrupt starts and ends in time, under whatever the C64 is running. The stock Teensy core ends the interrupt with a `DSB`, which waits for memory writes already under way in the code it interrupted; one that is slow to finish keeps the interrupt open past the next Phi2 rise, and C64 cycles go unanswered. `build-firmware.mjs` takes the `DSB` out, and `--stock` puts it back for the run and times it; an Arduino IDE build keeps it and is always timed with it. Prints how many interrupts were late, overran, were doubled or found nothing to serve, how long they ran, and the worst and the first 32 with the code each interrupted, named with `--symbols` from `arm-none-eabi-nm -S -C` of the image's ELF. Exits non-zero on one more than half a cycle late, still open at the next rise, or entered twice for one rise, and on a wait over 78 nS at the `DSB`. REU transfers and host DMA jobs are left out. `arm` and `take` split it, so another script can hold the port in between. A clean run covers only that build under that load. Needs an image built with `Dbg_SerIsrWait` in `TeensyROM.h`. |
| `grants.py` | Service bit 20 end to end: packages `grants/module.cpp` and `grants/client.a` as `/VMS/GRANTS`, then launches one content file per slice size. The client grants a slice from a CIA2 timer NMI every 200 cycles, when it will end before the next tick, and counts the NMIs it loses; the module writes 4 KiB to `$4000` for 1.5 s and exits with its job count and that loss, which the main image prints on the way back. Each row also checks a sum the client takes over what it holds after the last job, and a slice that never fits, like a client that never grants (the first row), ends the job `VM_C64_NO_GRANT`. `grants.py 120 140` runs only those rows. Needs `acme` on `PATH` and a host serving bit 20 installed. |
| `tcpstress.py <IP> [--writes N] [--reads N]` | `WriteC64Mem` (4 KiB) and `ReadC64Mem` (8-16 KiB) over the TCP listener, shuffled on one connection, every read checked against what was written to `$2000-$9FFF`, and the whole region read back after the last command; then asks which image is running over that connection and a new one. Leave the C64 at a BASIC prompt with no program in memory. Needs the TCP listener on; uses no serial port. |
| `screen.py` | The C64 text screen. |
| `keypress.py [code]` | Put a key in the keyboard buffer (default `Y`; F1/F3/F5/F7 are `0x85`..`0x88`). |
| `type.py [--c128] '<text>'` | Type a line into the keyboard buffer, ten keys at a time; `\n` is RETURN. `--c128` for a C128 in 128 mode. |
| `colors.py` | Top row, its colour RAM and the VIC colour registers. |
| `listen.py [secs] [hex]` | Echo serial output, optionally sending bytes first. |
| `probe.py` | Which image is running -- main, minimal or silent -- and its build banner. |
| `ls.py [path] [drive]` | List a directory, to see that a push landed where it was aimed (first 1000 entries). |
| `reset.py` | Reset the C64 to the menu, and the board out of the minimal image. |
| `setclock.py [UTC time]` | Set the TR's real-time clock, to this computer's clock or an ISO 8601 UTC time such as `2026-10-16T17:00:00`. Only at the TR menu. |
| `hostops.py` | Installing and removing a host, and `run_step` -- driving anything that ends in a reboot and reading which of the two shapes came back. Also the phrases a reboot is judged by: `INSTALLED`, `REMOVED` and `FINISHED_NORMALLY`. Shared by the `host*.py` scripts and by `exttest.py`, whose exit status is `finished_normally()`'s answer, so a phrase edited here moves that verdict; and by `test_bounds.py`, which patches its timeouts to test them, and `test_protocol.py`, which pins the phrases against the firmware's own `VmFail::describe()`. |
| `trlink.py` | The shared library the above are built on. |
| `winserial.py` | `trlink.py`'s serial port on Windows: the COM port through `kernel32`, and the TeensyROM's COM ports from the registry. |
| `protocol.py` | Every value that goes on the wire, named once. |
| `c64.py` | C64 memory locations, and screen codes as text. |
| `hexfile.py` | Reads a firmware hex: the two image regions, and the build stamp in the main one. |
| `test_*.py` | Tests against a fake board on a pty, a fake `kernel32` and registry, and the firmware's own definitions; no hardware. Windows has no pty, so the tests that need one skip there. |

## Recipes

Reflash without the program button (build for **your** cartridge: `--target tr-plus` for a TR+):

    python3 tools/bench/fwupdate.py "build/firmware/TeensyROM+_<version>_full.hex"

That ends by asking the rebooted board which image it came up as and comparing
its banner with the build stamp compiled into the hex, because answering the Y/N
prompt is the step that silently does nothing when the screen is not what the
script expects, and the board then keeps running the old firmware and says so
nowhere. The minimal image can carry the same stamp, so a board that fell back
to it is a failed update however its banner reads.

The stamp is `SOURCE_DATE_EPOCH`, which the build sets to the HEAD commit time
for a clean tree unless the environment already holds one, so it identifies a
commit and not a build. A tree with uncommitted edits to the image sources is
stamped with its own build time instead, and its version string ends in `*`,
so two local iterations are told apart without a commit.

Run the hello extension (`npm run build:hello` writes `build/extensions/`):

    python3 tools/bench/push.py build/extensions/HELLO.crt=/HELLO.crt \
        build/extensions/VMS/HELLO/manifest.vmi=/VMS/HELLO/manifest.vmi \
        build/extensions/VMS/HELLO/engine.mvm=/VMS/HELLO/engine.mvm \
        build/extensions/VMS/HELLO/client.crt=/VMS/HELLO/client.crt
    python3 tools/bench/exttest.py /HELLO.crt

Blank version banner after a USB flash (black on black, not a regression): `colors.py`
shows text present and colour RAM row 0 all zeros. Fix it over serial with
`SetColorToken` (`0x64 0x22 0x02 0x04`) then `ResetC64Token` (`0x64 0xEE`).

## Limits

The fake board in `test_trlink.py` proves the framing and byte order, not what a
board does. `test_protocol.py` checks every constant in `protocol.py` against the
`Source/Teensy/` definition it came from, so a moved token fails a test rather
than a board. The fake drops and re-publishes its pty, under a new name, for
`fwupdate.py`'s post-reboot check and for `exttest.py`'s:
`test_trlink.ExtensionRun` runs `exttest.py` end to end across a real port
drop, so the arm a reboot alone cannot classify -- finished, faulted, or no
record at all -- is covered without hardware. Its other two arms are not, and
need a board that sits still: a module that stays resident, and a launch the
firmware refuses before the port ever drops.

`test_winserial.py` runs `winserial.py` and `trlink.Link` against a fake `kernel32`
and registry that answer the way Windows documents its calls answering, so it runs
on Linux CI too. It proves the port settings, the reads, writes and drops as
`Link` sees them, and which COM ports count as a board's; what `usbser.sys` really
does on a reboot needs a board.

`screen.py`, `colors.py`, `exttest.py`, `fwupdate.py` and everything built on
`hostops.py` -- `hostinstall.py`, `hostuninstall.py`, `hostcycle.py`,
`hostenter.py` -- read the screen through `petscii_row`. Screen codes 1-26 are
the unshifted letters and 65-90 the shifted ones, and which letters those are
depends on where the VIC is pointed, so `petscii_row` takes a `charset`. It
defaults to `LOWER_UPPER`, because that is where the menu puts the C64 at
startup: `MainMenu.asm`'s `TextScreenMemColor` writes `#$17` to `$d018`. Pass
`UPPER_GFX` for a screen a launched program has switched back to the power-on
charset, where 65-90 are graphics and read as `.`.

Both letter ranges decode, so a phrase asserted against the screen is no longer
restricted to lower-case glyphs. Fold case anyway -- `hostops.Outcome.said` does,
and `fwupdate.py` now does for its `Y/N` prompt -- since which case a glyph
carries is a property of the screen, and a launched program need not stay in the
charset the menu left behind. Nobody has read a real updater screen to settle
which one it uses, so folding case is what makes that question not matter.

    python3 -m unittest discover -s tools/bench
