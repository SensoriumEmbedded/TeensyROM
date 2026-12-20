# GDOS64 on the TeensyROM+

## What it is
* Starts [GDOS64](https://bitbucket.org/mkgit64/area6510/src/master/releases/geos-gdos64/), Markus Kanet's present-day GEOS, with a USB mouse and no disk drive. The desktop is up in about 16 seconds.
  * GDOS64 itself is not included: you download it, and a tool in this repo makes the SD card files from it.
* **TR+ only**: GDOS64 runs from a 16 MB REU that the TR+ keeps on the SD card. See [REU size](REU_SD.md).
* GDOS64 is a C64 program. On a C128 it runs in C64 mode.
* GDOS64's own page warns that it might be unstable and lose data. Keep a copy of anything you need.
* For GEOS itself, see [GEOS 64](GEOS64_Usage.md) and [GEOS 128](GEOS128_Usage.md).

## Making the SD card files
You do this once, on a computer with [Node.js](https://nodejs.org/) 24 or later and [VICE](https://vice-emu.sourceforge.io/) 3.x.

1. Download a GDOS64 1.03 release disk from [the GDOS64 release page](https://bitbucket.org/mkgit64/area6510/src/master/releases/geos-gdos64/d81/): `gdos64en-1.03.d81` (English) or `gdos64de-1.03.d81` (German).
2. Download or clone this repository, and from its folder run:
   ```
   node tools/gdos64/make-starter.mjs gdos64en-1.03.d81
   ```
   * The tool starts GDOS64 in VICE, twice, and VICE closes by itself. Leave its window alone. It takes about half a minute.
   * If VICE's `x64sc` is not on your `PATH`, add `--vice` and the path to it.
   * The files go in a folder named `gdos64`; `--out` and a folder name puts them somewhere else.
3. Copy the two files to the SD card:

| File | What it is | Where it goes |
|--|--|--|
| `gdos64.reu` | The 16 MB REU: GDOS64 installed and ready to start, and its disk | Anywhere on the SD card |
| `gdos64.prg` | The program that starts it | Anywhere on the SD card |

## Starting GDOS64
1. Plug a USB mouse into the TeensyROM's USB host port.
2. In the Settings menu (`F8`, page 2), set Special IO to `REU+USB Mouse/Disk` and TR+ REU Size to `16MB (SD)`.
3. In the file browser, highlight `gdos64.reu` and press `<Shift-R>` to make it the REU's file.
4. Select `gdos64.prg`.

Steps 2 and 3 are kept, so after the first time only step 4 is left, unless you chose [another REU file](#your-files) or REU size in between.

Some C64 software expects a smaller REU. Set TR+ REU Size back to `Auto (RAM)` for it, and to `16MB (SD)` again before the next GDOS64 start.

## Your files
* **My Computer** opens the drives. Drive A is the REU disk, named `REUDISK`: 12 MB, with GDOS64 on it and the rest free.
* `gdos64.reu` is the REU, not a copy of it: what you save is still there the next time.
* The TR+ writes changes to the card in the background. Wait a few seconds after saving before turning the power off.
* **Choose another REU file before you start anything else that uses the REU**, GEOS 64 and GEOS 128 included, or set Special IO to something without one. Whatever runs with `gdos64.reu` chosen writes over GDOS64 in it: GDOS64 then shows its title and a garbled desktop, and the file has to be replaced.
  * Highlight another `.reu` file in the file browser and press `<Shift-R>`, and choose `gdos64.reu` again before the next GDOS64 start.
* To back up, copy `gdos64.reu` to your computer. To start over, put a newly made one on the card.

## Mouse
* The tool adds a **TR USB Mouse** driver and makes it the one GDOS64 starts with.
* The left button clicks and drags, the right button opens menus, and the middle button does what GDOS64 gives it.
* The wheel scrolls the window under the pointer by a page a notch. Wheel scrolling is a GeoDesk setting, which the tool turns on.
* GEOS's own TR mouse drivers don't work here, nor this one in GEOS: GDOS64's drivers are in another format.

## Date and time
* GDOS64 starts with the date and time of the TeensyROM's real-time clock, adjusted by the Time Zone setting.
  * Set the clock and time zone in the Settings menu (`F8`, page 6). See [General Usage](General_Usage.md#the-settings-menu).
* GDOS64 looks for clocks on disk drives and some other devices at start-up. It finds none, and keeps the time the TeensyROM gave it.

## Messages
From the tool:

| Message | Meaning |
|--|--|
| `could not run VICE (x64sc)` | VICE is not installed or not on your `PATH`. Use `--vice` with the path to `x64sc`. |
| `not a D81 image` | The download is not the D81 itself. Use the page's **Open raw** or download button, not a saved copy of the page. |
| `not a GDOS64 release disk: it has no Setup program` | A D81 of something else, such as one of the GDOS64 source disks. |
| `... is not as GDOS64 1.03 has it` | Another version of GDOS64, which this tool does not know. |

On the C64:

| What you see | Meaning |
|--|--|
| The GDOS64 text screen, then nothing, or a message and `READY.` | The REU is missing or has no GDOS64 in it. Check Special IO, that TR+ REU Size is `16MB (SD)`, and that `gdos64.reu` is the file chosen with `<Shift-R>`. |
| The title screen, then a garbled desktop | Another program ran with `gdos64.reu` as its REU and wrote over it. Put a backup or a newly made one on the card. See [Your files](#your-files). |
| The pointer does not move | Special IO is `512KB REU`, which has no mouse. Set it to `REU+USB Mouse/Disk`. |

 <br>

[Back to main ReadMe](/README.md)
