# Wheels on the TeensyROM

## What it is
* Starts Wheels 64 or Wheels 128, version 4.4, from your own disk image on the SD card, with a USB mouse, and no disk drive.
  * Wheels itself is not included: you supply the disk images.
* Wheels 64 runs on a C64, or on a C128 in C64 mode. Wheels 128 needs a C128.
* Runs on the TR and the TR+, with firmware later than 0.9.1.
* The USB mouse is not a 1351 mouse: only Wheels, with the TR mouse driver the TeensyROM adds, sees it.
* GEOS itself starts the same way: see [GEOS 64](GEOS64_Usage.md) and [GEOS 128](GEOS128_Usage.md) on the TeensyROM.

## Starting Wheels
1. Make a D81 from your Wheels master disks, and put it in `/WHEELS64` or `/WHEELS128` on the SD card. See [SD card setup](#sd-card-setup).
2. Plug a USB mouse into the TeensyROM's USB host port.
3. On a TR+, set Special IO to `512KB REU` or `REU+USB Mouse/Disk` if you want the REU. See [RAM expansion](#ram-expansion-georam-or-reu).
4. In the main menu, press `F1` (Teensy Memory), open **Desktop Environments**, and select **Wheels 64** or **Wheels 128 +C128**.
5. Wheels asks for the RAM expansion, its boot-up settings and the input driver. Press `Return` for the first two, and answer **YES** to `TR USB MOUSE`.

## SD card setup
Wheels was sold on 1541 and 1571 disks, and the TeensyROM starts it from a D81 that holds everything. [`tools/geos/wheelsdisk.py`](../tools/geos/wheelsdisk.py) makes one from images of the master disks. It needs Python 3 and nothing else:

```
python3 tools/geos/wheelsdisk.py WHEELS64.D81 side1.d64 side2.d64
python3 tools/geos/wheelsdisk.py WHEELS128.D81 master.d71
```

* Copy the D81 to `/WHEELS64` or `/WHEELS128`, under any file name ending in `.D81`. Don't end the name in `-TR`: that name is kept for the copy described below, and is skipped.
* The image must hold `Toolbox 64` and `SYSTEM1`, or `Toolbox 128` and `128SYSTEM1`.
* If the folder holds more than one Wheels disk, the first one found is used. Only the first 8 `.D81` files in the folder are checked.
* The first launch makes a copy with `-TR` added to the name, sets it up for the TeensyROM, and starts from it. Wheels saves to that copy and your original is not changed. To start over, delete the `-TR` copy.

### A CMD native partition
With an output name ending in `.dnp`, `wheelsdisk.py` puts the same files in a CMD native partition of 16 MB:

```
python3 tools/geos/wheelsdisk.py WHEELS128.DNP master.d71
```

The TeensyROM does not start Wheels from one: it is for drives and programs that mount `.dnp` images.

### If you don't have Wheels
Wheels is no longer sold, and [Click Here Software's site](https://cbmfiles.com) lists it as coming soon. These pages are not the TeensyROM project's, which has no part in the files there:
* [Wheels 64 v4.4](https://commodore.software/downloads/download/436-geos-upgrades/11894-wheels-64-v4-4-fixed-dmackey)
* [Wheels 128 v4.4](https://commodore.software/downloads/download/823-c128-operating-systems/15757-wheels-128-v4-4-1571-master)
* [Wheels 64/128 manual](https://commodore.software/downloads/download/211-application-manuals/6682-wheels-64-128-manual)

## RAM expansion: GeoRAM or REU
Wheels needs a RAM expansion, and uses whichever the TeensyROM gives it. The **Special IO** setting in the Settings menu (`F8`) chooses it:

| Special IO | RAM expansion | Boards |
|--|--|--|
| `512KB REU` or `REU+USB Mouse/Disk` | REU | TR+ only |
| anything else | GeoRAM | TR and TR+ |

Each is loaded from the SD card at launch and saved with the Alt button as for GEOS. See [RAM expansion in the GEOS 64 guide](GEOS64_Usage.md#ram-expansion-georam-or-reu).

With an `(SD)` REU size, the REU's file is the REU itself if it is on the SD card, and changes as Wheels runs: see [REU size, and REUs larger than RAM](REU_SD.md#on-the-sd-card).

## Drives
* The TeensyROM's disk is drive A, at device 8. Toolbox shows it as a CBM 1581.
* Toolbox looks for 1541, 1571 and CMD drives at the other devices as it always did. It reports a real 1581 as no drive, because the TeensyROM's driver has the place of Wheels' own 1581 driver.

## Date and time
Wheels starts with the date and time of the TeensyROM's real-time clock, to within a minute. See [Date and time in the GEOS 64 guide](GEOS64_Usage.md#date-and-time).

## Messages
The messages are those of [GEOS 64](GEOS64_Usage.md#messages), with the Wheels folder and files in place of GEOS's, and these:

| Message | Meaning |
|--|--|
| Wheels 128 needs a C128 | The TeensyROM is in a C64. |
| `<name>-TR.D81` has no desktop; remove it to start over | The `-TR` copy has lost its Toolbox. Delete it. |
| `<name>-TR.D81`: Toolbox is not one the TR knows | This Toolbox is not from a version of Wheels the TeensyROM can start. The same goes for "Toolbox's 1581 driver" and "Toolbox's drive detection". |

 <br>

[Back to main ReadMe](/README.md)
