# USBHost_t36 (vendored, pinned)

A copy of Paul Stoffregen's [USBHost_t36](https://github.com/PaulStoffregen/USBHost_t36) library, pinned to upstream commit [`f943c4b`](https://github.com/PaulStoffregen/USBHost_t36/commit/f943c4b1d4ffdea53b4fd007931453e22b970732) (2025-09-29). The main firmware builds against this copy instead of the one bundled with Teensyduino. MinimalBoot doesn't use USB host yet; the copy lives under `MinimalBoot/Common/` so it can.

## Why

Teensyduino 1.60 shipped a rewrite of USBHost_t36's enumeration error handling (upstream [`fde482e`](https://github.com/PaulStoffregen/USBHost_t36/commit/fde482e) "Improve error handling" and [`1e2c91e`](https://github.com/PaulStoffregen/USBHost_t36/commit/1e2c91e) "Restructure enumeration to recover from errors"). Since then some USB devices are no longer recognized on the TeensyROM host port; going back to Teensyduino 1.59 fixes it. `f943c4b` is the last upstream commit before those two. Teensyduino 1.61 (the core this repo builds against) bundles the rewritten version, and 1.62 has no USBHost_t36 changes.

Compared with the copy bundled in 1.61, this one lacks CP2105 dual-serial support, the fix for a Raspberry Pi Pico-through-hub enumeration hang ([PJRC forum](https://forum.pjrc.com/index.php?threads/connecting-pico-to-teensy-4-1-usb-host-through-usb-hub-crashes-except-for-one-specific-hub-and-certain-ports.77469/)), and one new Serial example.

## How it's wired in

- Arduino compiles only a sketch's root and its `src/` folder, so the main sketch compiles this copy through one-line wrapper files, one per library `.cpp`, in `Source/Teensy/src/USBHost_t36/`. Each library file stays its own translation unit. A second set in `Source/Teensy/MinimalBoot/StandaloneHost/src/USBHost_t36/`, which nothing compiles in place, is copied into a standalone extension host's `src/` by `tools/build-firmware.mjs --host-profile standalone --host-usbhost`. Outside `src/` so that MinimalBoot and every other host link the same objects as before: ld orders its long-call veneers by input object, so even empty wrappers change their bytes. Both sets list the same files.
- `Teensy.ino` includes `"MinimalBoot/Common/USBHost_t36/USBHost_t36.h"`, and `src/PN532/PN532_UHSU.h` includes `"../../MinimalBoot/Common/USBHost_t36/USBHost_t36.h"`.
- Don't write `#include <USBHost_t36.h>` (or a bare `"USBHost_t36.h"`) anywhere in the tree. arduino-cli would then also compile Teensyduino's copy, and the link fails with multiple-definition errors.
- To confirm this copy is the one in use:
  - **`npm run build:*`:** build with `--keep-work` and check that the build root's `main/libraries/` has no `USBHost_t36` folder. The vendored sources compile under `main/sketch/src/USBHost_t36/` instead.
  - **Arduino IDE:** with verbose compile output on, there should be no `Using library USBHost_t36` line.
- Only the top-level `.cpp`/`.h` files and `utility/` are here, identical to upstream at `f943c4b` except for the local modifications listed below. `examples/` is left out: nothing builds them, and a wrapper for one would put it in the firmware.
- **To use it in MinimalBoot:** add the same wrappers under `Source/Teensy/MinimalBoot/src/USBHost_t36/`, each wrapped in `#if !defined(VM_HOST_PROFILE)` (the extension host is built from the MinimalBoot tree; a standalone host built with `--host-usbhost` gets its own copy), and include `"Common/USBHost_t36/USBHost_t36.h"`. Measure the build before and after: MinimalBoot must keep 24,000 bytes free for local variables, and the library's static objects cost RAM1 even before any USB code runs.

## Updating or removing it

The copy tracks tag `tr-pin-f943c4b` in the fork, [SensoriumEmbedded/USBHost_t36](https://github.com/SensoriumEmbedded/USBHost_t36).

- **To move to a fixed version:** replace this folder's contents from that commit (same file set, still no `examples/`) and update this README.
- **Once a Teensyduino release TeensyROM builds against has the fix upstream:** delete this folder and the wrappers, and change the two includes back to `<USBHost_t36.h>`.

**Local modifications** (reapply these when replacing the contents):

- `utility/USBFilesystemFormatter.h`: `#include "USBHost_t36.h"` changed to `#include "../USBHost_t36.h"`. A quoted include is looked up next to the including file first, and inside `utility/` that finds nothing. As a normal library it then falls back to the library's own folder on the include path, but vendored into the sketch there is no such path. arduino-cli would then add Teensyduino's copy to find the header, and the link fails with multiple definitions.
- `iso_out.h`, `iso_out_frames.h`, `iso_out_engine.h` and the `USBHOST_ISO_OUT` blocks in `ehci.cpp`: isochronous OUT, which the library lacks and a USB audio device needs. Only a standalone host built with `--host-usbhost-iso` compiles them.

## License

MIT, as stated in each file's header (Copyright Paul Stoffregen).
