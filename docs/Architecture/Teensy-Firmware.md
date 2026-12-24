# Teensy Firmware

C/C++ firmware for the Teensy 4.1, built via Arduino IDE + Teensyduino. See [Overview.md](Overview.md) for how this relates to the C64-side code, and [Constraints.md](Constraints.md) before touching anything on the hot path.

## Directory map

```
Source/Teensy/
├── Teensy.ino, TeensyROM.h      main firmware entry point + config/budgets
├── BusSnoop.ino                 ISR-adjacent bus snoop helpers
├── D64.ino, DriveDirLoad.ino    disk-image / directory-listing loading
├── FileParsers.ino              CRT/PRG parsing into RAM_Image/CrtChips[]
├── FileTransfer.ino             host<->device file transfer support
├── FlashUpdate.ino              self-flashing firmware updater (SD/USB .hex)
├── IOHandlers.ino               IO-handler init/dispatch glue
├── MainMenuItems.h              table of built-in menu ROM/PRG includes
├── RemoteControl.ino            Teensy-initiated IRQ command protocol into C64
├── SerUSBIO.ino                 USB-serial command console/protocol (~1000 lines)
├── ServiceTCP.ino                Ethernet TCP -> same command parser as SerUSBIO
├── MeatloafComm.ino             serial protocol to a "Meatloaf" IEC companion device
├── nfcScan.ino                  NFC tag scanning (PN532)
├── Unzip.ino, Unzip/Unzip.h     .zip extraction into a folder beside it (SD/USB); the header is pure C, host-tested
├── Settings/                    the settings catalog: one table of every user setting, see [Settings-Catalog.md](Settings-Catalog.md)
├── StartupHooks.c               Teensyduino core startup-hook overrides (boot-time work that can't wait for setup()); USB name strings
├── src/PN532/                   vendored PN532 NFC reader library
├── Flash/                       Teensyduino in-app flash-update helper (FlashTxx, FXUtil)
├── MinimalBoot/                 separate minimal-boot sketch, see below
└── TRMenuFiles/                 ROMs/ (embedded C64 .h byte arrays), Pics/, SIDs/, Text_PETSCII/
```

## Entry point / boot flow

Every power-up and reboot (`REBOOT` is a full MCU reset — see [Reboot-Display-Blanking.md](Reboot-Display-Blanking.md)) begins in the Teensyduino core's `ResetHandler` (`cores/teensy4/startup.c`), which brings the chip up — memory, clocks, peripherals — calls `usb_init()` to attach the USB device, deliberately waits until ~300ms after reset (≈280ms of that after `usb_init()`) for the host to enumerate, runs the C++ constructors, and then hands off to `main()` → `setup()`. Along the way the core calls three weak, empty hook functions a sketch can override: `startup_early_hook()`, `startup_middle_hook()`, `startup_late_hook()`. `StartupHooks.c` is where the full firmware defines them (MinimalBoot's are in `Min_UsbNames.c`); both currently override only the middle hook (the last point before `usb_init()`) to run `UsbNames_AppendUniqueID()`, so the USB product/serial strings already carry the chip ID the first time the host reads them. See [Constraints.md](Constraints.md#startup-hooks-run-before-the-c-runtime-exists) for what is and isn't usable inside a hook.

`Teensy.ino` is the main sketch (Arduino compiles the file matching the folder name first). `setup()` (~line 66): overclocks to 816 MHz, configures cartridge-port GPIO direction/buffers, asserts C64 reset, attaches interrupts — `isrExtResetDetect`, `isrButton`, and critically **`isrPHI2` on the PHI2 pin rising edge** (~line 129, the per-bus-cycle hot path, see [Constraints.md](Constraints.md)) — starts the USB host stack, restores EEPROM settings, builds the main menu (`SetUpMainMenuROM()`), and handles auto-launch. `loop()` (~line 220) polls `BtnPressed` and dispatches to `IOHandler[CurrentIOHandler]->PollingHndlr()`.

`MinimalBoot/MinimalBoot.ino` has a near-identical `setup()`/`loop()` shape (see below).

## Key subsystems

| Subsystem | Where |
|---|---|
| ROM/CRT/PRG parsing | `FileParsers.ino`, `D64.ino`, `DriveDirLoad.ino` |
| Cartridge/IO emulation | `MinimalBoot/Common/IO_Handlers/*.c` (below) + dispatch in `IOHandlers.ino` |
| Menu system (what the C64 sees) | `MainMenuItems.h` + `TRMenuFiles/ROMs/TeensyROMC64.h` — the latter is **compiled 6502 machine code** (`TeensyROMC64_bin[]`), not firmware source; produced by the C64-side build, see [C64-Software.md](C64-Software.md) |
| External comms (companion PC/mobile apps) | `SerUSBIO.ino` (USB serial, token protocol), `ServiceTCP.ino` (Ethernet, same parser) — see [docs/ControlComms.md](/docs/ControlComms.md) |
| Comms into the C64 | `RemoteControl.ino` (`DoC64IRQ()`, IRQ-based command handshake), on-cartridge register protocol — see [Comms-Protocol.md](Comms-Protocol.md) |
| IEC companion device | `MeatloafComm.ino` — chunked transfer with CRC32 ack |
| SD card | Arduino `<SD.h>`, used throughout `DriveDirLoad.ino`/`FileParsers.ino`/`IOH_REU.c` |
| PSRAM | Optional backing store selectable in `IOH_REU.c` (`USE_PSRAM` / `USE_RAM12`), mapped at fixed address `0x70000000` (`pPSRAM`) |
| RTC | `Teensy3Clock.get()/.set()` (Teensy 4.1 built-in RTC via TimeLib), in `IOH_TeensyROM.c` / `IOH_TR_BASIC.c`; holds UTC. `setup()` raises a clock behind the build date to it, after `RTCBackupCheck()` has read the 2019 default as a lost battery (`ClockDate.h`) |
| NFC | `nfcScan.ino` + `src/PN532/`, over `USBHostSerial` |
| MIDI | `IOH_MIDI.c`, `MinimalBoot/Common/UsbNames.c` (USB product/serial name strings, shared by both images, filled with the chip ID from each image's startup hook), handler-swap in `IOHandlers.ino` (`SetMIDIHandlersNULL`) |

## The IO_Handlers pattern

Each cartridge/IO type is one `.c` file under `MinimalBoot/Common/IO_Handlers/` (e.g. `IOH_REU.c`, `IOH_EasyFlash.c`, `IOH_GMod2.c`, `IOH_ActionReplay.c`, `IOH_MIDI.c` — roughly 25 total). Each defines a `stcIOHandlers` struct instance with a name plus a function-pointer table: `InitHndlr`, `IO1Hndlr`, `IO2Hndlr`, `ROMLHndlr`, `ROMHHndlr`, `PollingHndlr`, `CycleHndlr` (struct in `MinimalBoot/Common/IOHandlers.h:60-70`). All handler files are `#include`d into `IOHandlers.h` and registered in one dispatch array, `IOHandler[]` (`IOHandlers.h:105-147`), indexed by `enum enumIOHandlers`. `CurrentIOHandler` selects the active entry; `IOHandlerInit()` (`IOHandlers.ino`) swaps handlers. The array compiles conditionally per feature flag (`Fab04_REU`, `Fab04_Freezers`, `Fab04_KernalReplace`, `MinimumBuild`).

`isrPHI2` (the per-cycle ISR, see [Constraints.md](Constraints.md)) reads the decoded chip-select lines each bus cycle and dispatches straight into the *active* handler's `ROMLHndlr`/`ROMHHndlr`/`IO1Hndlr`/`IO2Hndlr`/`CycleHndlr` — this is the actual emulation mechanism, so a new cartridge/IO type is added by writing a new handler file, not by touching the ISR itself.

## MinimalBoot vs full firmware

`MinimalBoot/` is a separate, self-contained Arduino sketch (`MinimalBoot.ino`) sharing most logic with the main firmware via `MinimalBoot/Common/` (guarded by `#ifdef MinimumBuild`), including `ISRs.c`, IO handler headers, and `Fab04FeatureCtl.h` feature gating — a comment in `Common_Defs.h:2` warns "re-compile both minimal and full if anything changes here!"

**Purpose:** this is a dual-firmware system specifically for large-CRT support. Full firmware handles CRT files up to ~650KB; MinimalBoot strips out USB host support to free RAM, extending the ceiling to ~824KB held in RAM, beyond which banks swap in from SD at runtime (files in that range must load from SD, not USB; numbers in [Constraints.md](Constraints.md)) — see [docs/ControlComms.md](/docs/ControlComms.md) and [docs/CRT_Implementation.md](/docs/CRT_Implementation.md) for the user-facing framing.

**The switch trigger is dynamic exhaustion, not a size check.** `ParseChipHeader()` (`FileParsers.ino:97-` ) tries RAM1 first, then falls back to `malloc()` in RAM2 for each CRT chip/bank (`FileParsers.ino:120-128`). Only when that `malloc()` fails does it look for a MinimalBoot image already present in flash at a higher address (magic-number/vector-table sanity checks, `FileParsers.ino:135-157`) and reboot into it by writing `EEPROM.write(eepAdMinBootInd, MinBootInd_ExecuteMin)` followed by `RebootTR()` (`FileParsers.ino:165-168`) -- asserting the C64's own `/RESET` before the actual reboot so it doesn't see a glitch mid-transition. On the next boot, `Teensy.ino`'s `switch (EEPROM.read(eepAdMinBootInd))` (`Teensy.ino:189`) sees `MinBootInd_ExecuteMin` and boots straight into `MinimalBoot.ino`, which auto-launches the pending CRT (`eepAdCrtBootName`) rather than showing the menu (`MinimalBoot.ino:135-146`). If the user later launches something else from within minimal mode, `Min_SerUSBIO.ino:274` writes `MinBootInd_LaunchFull` so the *next* reboot returns to full firmware and launches it there instead (`Teensy.ino:206-209`). The ~650KB figure quoted elsewhere is the empirical result of this exhaustion point, not a hardcoded threshold in source.

A host app can query which mode is currently active via `FWCheckToken`. Only a restricted command set (`ResetC64Token`, `LaunchFileToken`, `VersionInfoToken`, `FWCheckToken`) is available while in minimal mode. Dual-boot hex combining (so both images ship in one `.hex`; a TeensyROM+ extension host is never part of it, and ships as its own `.TRH` package) is handled by `tools/build-firmware.mjs` — see [Build-System.md](Build-System.md).

**Why MinimalBoot includes Ethernet** despite the RAM cost of an otherwise memory-scarce build: it's specifically so a host app can remote-launch a command over the network while a large CRT is running in minimal mode, interrupting it and taking back system control — not because minimal-mode logic itself needs network access.

### EasyFlash beyond 1 MB

Native MinimalBoot reads EasyFlash CRTs (hardware type 32) of 64, 128 or 256 banks (1, 2 or 4 MB), read-only; EAPI writes are not supported. The main image and the extension host keep the original 1 MB path.

- **Banks and halves:** each accepted CHIP is 8 KB: ROML at `$8000`, ROMH at `$A000` or `$E000` (the same half). MinimalBoot's decoder covers 256 banks (`NumDecodeBanks`, `IOH_EasyFlash.c`); a half the file doesn't supply reads as erased flash (`$FF`) from a page allocated with the CHIP table.
- **Bank register:** MinimalBoot masks `$DE00` by the highest bank present: `$3F`, `$7F` or `$FF`, so ordinary 1 MB images keep six-bit wrapping. The main image and the extension host keep their fixed 64-bank decoder and `$3F` mask.
- **Which image runs it:** the main image keeps its static 128-entry DTCM CHIP table (`MinimalBoot/Common/CrtChips.h`). Its `ParseChipHeader` (`FileParsers.ino`) sends any EasyFlash with a bank of 64 or above to MinimalBoot through the same SD handoff as a file that outgrows RAM (`BootCrtFromSD`), even a small sparse file that would fit; a USB launch that needs MinimalBoot is refused with "Must run this crt from SD". MinimalBoot allocates its table on the RAM2 heap (`EnsureCrtChipTable`, `Min_DriveDirLoad.ino`): up to 512 unique EasyFlash halves, or 128 CHIPs for other types. The RAM cost is in [Constraints.md](Constraints.md#memory-budgets-are-hard-caps-not-soft-targets).
- **CHIP handling, matching the Ultimate's loader:** the packet-length field is ignored (the loader reads the CHIP's ROM size); CHIP types other than 0 (ROM) and 2 (flash) are skipped over by their ROM size; a later duplicate half replaces the earlier one in the same table slot.
- **Refused, with a reason:** a bank of 256 or above, a size other than 8 KB, an address other than those above, a truncated header or payload, an allocation failure. Messages show on the C64 screen in the main image and on serial in MinimalBoot.
- **SD swapping:** halves that don't fit in RAM are swapped in from SD as for any large CRT. The swap marker holds a 24-bit file offset, so a payload that would end beyond it (possible only with long runs of duplicate or skipped CHIPs) is refused at load. A bank that fails to read at runtime holds the C64 in reset and returns to the main menu (`EasyFlashSwapFailed`).
- **Tests:** `node --test Source/Teensy/tests/easyflash.test.js` compiles the production MinimalBoot loader and handlers natively against SD and register stand-ins, plus focused main-image checks for routing and the static-table limit. `Source/Teensy/tests/easyflash-fixtures.mjs` writes bank-identification CRTs; they are loader fixtures, not runnable C64 programs, and it refuses to overwrite a file:

  ```
  node Source/Teensy/tests/easyflash-fixtures.mjs --mib 2 --output ef2.crt
  node Source/Teensy/tests/easyflash-fixtures.mjs --mib 4 --sparse --reverse --output ef4-sparse-reverse.crt
  ```

  Each half starts with its bank number, half number and bank XOR `$5A`, then a deterministic pattern and a readable bank label; `--sparse` omits selected halves, `--reverse` puts bank zero last.

### The REU beyond RAM (TR+)

The TR menu's REU size setting (`rwRegMultiIOCfg2`, the low 4 bits of `eepAdMultiIOCfg2`: 0 is Auto, else 2^(10+value) bytes) sets the REU's size ([REU_SD.md](/docs/REU_SD.md)). Up to 512 KB (`rmio2RAMSizeMaxRAM`) it is a RAM-only REU, trimmed to the banks there are. Above that it is SD-backed whatever the heap has, so the setting alone says which: `REUSD.c`, included by `IOH_REU.c`. The contents are a file on the card (the `<Shift-R>` pre-load/save image, `eepAdREUFilename`, when it is on the SD card, else `/reu.reu`), and the banks are a cache of 8 KB pages.

- **Page table:** `REU_PageTbl` maps each page to its RAM, or `NULL` when it is not cached. RAM-only, it is `REU_Bank` itself; SD-backed, it is a table in `REU_Bank[0]` (2048 pointers for 16 MB fill the bank exactly), and banks 1 on are the slots. `DirectREU` indexes it per byte exactly as it indexed `REU_Bank`, so a cached transfer is the same loop.
- **The ISR side:** after asserting /DMA, `DirectREU` checks that every page the transfer touches is cached (`REUSDPagesCached`, at most 9 for 64 KB) and, for a stash or swap, marks them dirty. That is the only ISR work SD backing adds, once per transfer and inside the cycle /DMA already spends waiting for the 6510 to stop; RAM-only it is one load and branch.
- **A miss:** `DirectREU` leaves /DMA asserted, sets `DMA_State` to `DMA_S_ActiveReady` and `REUSD_MissPending`, and returns, like EasyFlash's bank swap. `PollingHndlr_REU` reads the pages in from thread mode, then runs the transfer by calling `DirectREU` with interrupts masked (`REUSDRunHeld`), which releases /DMA as the ISR would. If the host paused the C64 during the hold, the transfer still runs, and `REUSDRunHeld` then asks for the pause again. A miss while a host DMA job owns `DMA_State` (anything but `DMA_S_DisableReady`) faults at once rather than take /DMA from it, and so does a page the card cannot give: the status shows Fault, not End of Block.
- **Ordering:** only thread mode changes the table. Eviction (round-robin, never a page the same transfer needs) clears the old page's entry before writing it back and reusing the slot, and sets the new page's entry last, so a transfer the ISR starts in between finds the page missing rather than the wrong bytes. Thread mode clears dirty bits with interrupts masked (`MASKEDRUN`), before writing the page, so a transfer that writes it during the write-back leaves it dirty again.
- **Write-back:** a dirty page when it is evicted; all of them on `Save_REU` (the Alt button), on `FreeREU` and around `SDFullInit`'s `SD.begin` (`REUSDClose`/`REUSDReopen`, which, like the TR block device, refuses a file whose first sector or card serial changed); and in the background (`REUSDIdleWriteBack`), to limit what a power-off loses. In the background a page is held until it has gone `REUSD_QuietmS` without a change, or `REUSD_MaxHoldmS` from its first, which trades that loss against wear on the card.
- **Holding a page:** thread mode moves a dirty bit into `REUSD_Held` with the time, every 20 ms, so a bit set again is a new change; the ISR keeps no time and does no more than it did. A held page is as unsaved as a dirty one: `REUSDWriteBack` writes either, and everything that flushes goes through it. At most one page is written every 20 ms, and a card that refuses a write is left alone for `REUSD_CardWaitmS`.
- **Memory:** the dirty bits (256 bytes), hold times (256) and slot table (128) are static, in RAM1, because thread mode writes them while the C64 runs and then calls flash code ([Constraints.md](Constraints.md#a-write-to-ram2-just-before-a-flash-read-can-hold-the-isr-open)). The page table is too big for that, so `REUSDSetPage` follows each change with a `DSB`. The file path is on the heap, allocated before the banks, which take what the heap has left.
- **Tests:** `node --test Source/Teensy/tests/reu-sd.test.js` compiles `IOH_REU.c` natively against an in-memory card (`reu_sd_mocks.h`) and runs C64 transfers through the cache.

## File associations: full vs. MinimalBoot vs. shared

Confirmed directly from each sketch's `#include` list, not inferred:

- **Full-firmware-only** (siblings of `Teensy.ino`, no minimal counterpart): `BusSnoop.ino`, `D64.ino`, `DriveDirLoad.ino`, `FileParsers.ino`, `FileTransfer.ino`, `FlashUpdate.ino`, `IOHandlers.ino`, `MeatloafComm.ino`, `RemoteControl.ino`, `SerUSBIO.ino`, `ServiceTCP.ino`, `StartupHooks.c` (minimal's hook is `Min_UsbNames.c`), `Unzip.ino` with `Unzip/`, `nfcScan.ino`, plus `TeensyROM.h` and `MainMenuItems.h` (the embedded interactive-menu ROM table — `MinimalBoot.ino` does not include this; it has no interactive menu). `Flash/`, `Settings/` and `src/PN532/` are likewise full-only.
- **MinimalBoot-only** (siblings of `MinimalBoot.ino`): `Min_DriveDirLoad.ino`, `Min_RunTeensyApp.ino`, `Min_SerUSBIO.ino`, `Min_ServiceTCP.ino`, `Min_TeensyROM.h`, `Min_core_cm7.h`, `Min_UsbNames.c` (its startup hook; the name strings it fills are the shared `Common/UsbNames.c`). **The `Min_` prefix means "parallel, independently-written counterpart," not shared code** — despite the name similarity to a same-named full-FW file, each is its own implementation. `MinimalBoot.ino` doesn't include `USBHost_t36.h`, `Bounce.h`, or `MainMenuItems.h` — those subsystems are genuinely absent from this build, not just unused.
- **Truly shared, single source, compiled into both** (confirmed by both sketches' `#include` lists pointing at the same files, and a marker file literally named `___These files used by both main and minimal builds___` sitting in the directory): everything under `MinimalBoot/Common/` — `Common_Defs.h`, `DriveDirLoad.h`, `Fab04FeatureCtl.h`, `IOHandlers.h`, `ISRs.c`, `Menu_Regs.h`, `ChipSerial.h`, `UsbNames.c` (included from a `.c` file in each sketch, never from C++), and all `IO_Handlers/*.c` files. Not `DMAControl.c`: only the images with a DMA engine include it. There's no `Min_IOHandlers.ino` because none is needed — `MinimalBoot.ino` calls straight into the shared `Common/IOHandlers.h` dispatch table itself.

## Memory budgets (see [Constraints.md](Constraints.md) for the full list)

- `MaxRAM_ImageSize = 128` KB in full build (`TeensyROM.h:26`)
- MinimalBoot: `(440 - 8*Num8kSwapBuffers - EthernetDeduction)` KB = 208 KB (`Min_TeensyROM.h:58`)

<br>

[Back to Architecture Overview](Overview.md)
