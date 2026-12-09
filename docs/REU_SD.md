# REU size, and REUs larger than RAM (TR+ only)

The TR+ REU (Special IO **512KB REU**, **REU+USB Mouse/Disk**, and the REU beside Retro Replay, Super Snapshot V5 and Final Cartridge III 101%) is normally as large as the free RAM allows: 128K to 512K. A file named `reu.cfg` in the root of the SD card sets its size instead, up to the 16M the REU's 24 address bits reach, as on the 16M REUs of the Ultimate and other recent devices.

## /reu.cfg

A text file with one setting, the size. `#` starts a comment.

```
# a 16M REU
size=16M
```

| Setting | Value |
|---|---|
| `size` | Required. A power of 2 from 128K to 16M: `128K`, `256K`, `512K`, `1M`, `2M`, `4M`, `8M` or `16M`, or the same in bytes. Case and a space before the unit do not matter, and `KB`, `KiB`, `MB` and `MiB` mean the same as `K` and `M`: `512k`, `512 KB` and `16mb` all work. |

The file is read each time the REU starts. One that cannot be used (a setting other than `size`, a size that is not a power of 2) is reported on the USB serial console and ignored, and the REU is then what it is without one.

## A size RAM holds

The REU is that size, in RAM, as without `reu.cfg`. A smaller size than the default is useful for software that expects a 1700 (128K) or a 1764 (256K). It loads the pre-load/save image chosen with `<Shift-R>` in the file browser at the start, and the Alt button saves it, as without `reu.cfg`.

## A size larger than RAM

The REU is kept in a file on the SD card: the pre-load/save image chosen with `<Shift-R>` in the file browser if that is on the SD card, else `/reu.reu`. The file is the REU, not a copy loaded from it: what the C64 stores goes back into it, and it grows to the REU's size. RAM holds as much of it as fits, in 8K pages: about 500K with the REU alone, less beside a freezer cartridge.

* **Making the file.** If the file is missing or smaller than the REU, it is made or extended to that size with zeros when the REU starts, which takes a few seconds for 16M. A file that is already larger is used as it is, and not cut. If the card has no room for it, the file is left as it was (or not made at all), and the REU is the size that fits in RAM.
* **The contents are kept.** A page the C64 has changed is written to the file when RAM needs its room for another page, and every changed page is written when the REU is saved with the Alt button (press and release it with the REU alone, hold it 700 ms beside a freezer cartridge), or when the TR menu or another program takes over. Until then the C64 sees its writes, but the file may not have them: turning the C64 off without saving can lose anything written since the last save, up to all of RAM's pages.
* **Speed.** A transfer whose pages are all in RAM runs at full speed, cycle for cycle as a real REU's does. One that needs a page not in RAM holds the C64 while the TR+ reads it from the card: about a millisecond a page, during which the C64's CPU does not run. Software that keeps its working set within what fits in RAM runs as on a real REU. Software that streams from all of a large REU every frame, such as video players and demos, runs, but slower, with music and raster effects stalling at each wait.
* **Errors.** If a page cannot be read from or written to the card, the transfer that needed it does not happen, and the REU's status register shows Fault (bit 5) instead of End of Block (bit 6). When the TR+ re-initializes the card, as a remote launch does, the REU's file is checked to be the same file on the same card before the REU uses it again; if it is not, every transfer that needs a page from the card faults.

## Remote control

[Write REU Memory](ControlComms.md#write-reu-memory-tr-only) writes into an REU of any size. To an REU larger than RAM it writes through the pages in RAM, reading each page in from the card first if it is not there.
