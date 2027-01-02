# REU size, and REUs larger than RAM (TR+ only)

The TR+ REU (Special IO **512KB REU**, **REU+USB Mouse/Disk**, and the REU beside Retro Replay, Super Snapshot V5 and Final Cartridge III 101%) is normally as large as the free RAM allows: 128K to 512K. **TR+ REU Size** in the TeensyROM settings page (`F8`, page 2, `b/B`) sets its size instead, up to the 16M the REU's 24 address bits reach, as on the 16M REUs of the Ultimate and other recent devices.

| Setting | The REU |
|---|---|
| `Auto (RAM)` (default) | As much RAM as fits: 128K, 256K or 512K |
| `128K (RAM)`, `256K (RAM)`, `512K (RAM)` | That size, in RAM; the next size down that fits if there is not enough |
| `1MB (SD)` to `16MB (SD)` | That size, kept in a file on the SD card |

The setting is used each time the REU starts. It does not change GeoRAM's size.

## In RAM

The REU loads the pre-load/save image chosen with `<Shift-R>` in the file browser when it starts, and changes only its copy. The Alt button saves the REU to a new, numbered file beside the image. A smaller size than Auto gives is useful for software that expects a 1700 (128K) or a 1764 (256K).

## On the SD card

**Not REU cycle compliant.** A transfer that needs a page not in RAM holds the C64 while the TR+ reads it from the SD card, so it takes longer than on a real REU. Software that depends on exact REU timing should use a size that fits in RAM. See [Timing](#timing-not-reu-cycle-compliant).

The REU **is** the file: the image chosen with `<Shift-R>` if that is on the SD card, else `/reu.reu`. It is not a copy loaded at the start. **What the C64 stores goes into the file as it runs, with no save, so keep a copy of an image you want to start from again.** Choosing another image is like changing disks, which suits software that keeps its data in the REU, such as GDOS64 or a GEOS RAM drive. Everything that uses the REU uses the chosen file: an REU test, or a game started with GDOS64's image chosen, writes over what is in it. Only the GEOS and Wheels menu items check for GDOS64's image, and do not start with it.

RAM holds as much of the file as fits, in 8K pages: about 500K with the REU alone, less beside a freezer cartridge.

* **Making the file.** If the file is missing or smaller than the REU, it is made or extended to that size with zeros when the REU starts, which takes a few seconds for 16M. A file that is already larger is used as it is, and not cut.
* **Without the card.** If there is no SD card, or it has no room for the file, the file is left as it was (or not made at all) and the REU starts in RAM, as with `Auto (RAM)`. The settings page still shows the size chosen; the USB serial console says what the REU got.
* **When changes are saved.** A changed page is written to the file once it has gone a second without another change, or five seconds after its first unsaved change if it keeps changing. Pages are also written when RAM needs their room, when the Alt button is pressed (press and release it with the REU alone, hold it 700 ms beside a freezer cartridge), and when the TR menu or another program takes over. Turning the C64 off without any of those usually loses the last second or two of changes, and about seven seconds of them at worst. Press the Alt button, or return to the TR menu, first.
* **Errors.** If a page cannot be read from or written to the card, the transfer that needed it does not happen, and the REU's status register shows Fault (bit 5) instead of End of Block (bit 6). When the TR+ re-initializes the card, as a remote launch does, the REU's file is checked to be the same file on the same card before the REU uses it again; if it is not, every transfer that needs a page from the card faults.

### Timing: not REU cycle compliant

**An REU on the SD card is not REU cycle compliant.** A transfer that needs a page not in RAM holds the C64 while the TR+ reads it from the card: about a millisecond a page, more if the card is busy with a write, during which the C64's CPU does not run. Only a transfer whose pages are all in RAM takes the time it does on a real REU.

Software that keeps its working set within what fits in RAM runs as on a real REU. Software that streams from all of a large REU every frame, such as video players and demos, runs slower, with music and raster effects stalling at each wait. For software that depends on REU timing, use a `(RAM)` size.

### SD card wear

SD cards wear out with writing, and an REU on the card writes while the C64 runs. Each write is a whole 8K page, however little of it changed.

* Waiting a second for a page to settle keeps this low for ordinary use: a GEOS desktop or word processor changes a few pages, now and then.
* The file's directory entry is written once after each run of writes, not with every page.
* Software that changes the whole cache without pause costs up to about 100K a second, or 350M an hour, from the timed writes.
* Software that writes across more of the REU than RAM holds writes to the card as fast as it stores, since each page is written when its room is needed.

For software of the last two kinds that does not need a large REU, use a `(RAM)` size. Keep a backup of any image that matters.

## Remote control

[Write REU Memory](ControlComms.md#write-reu-memory-tr-only) writes into an REU of any size. To an REU on the SD card it writes through the pages in RAM, reading each page in from the card first if it is not there.
