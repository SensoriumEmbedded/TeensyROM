# Special IO: services side by side

Special IO is now **On** or **Off**. While it is On, the services picked on the settings page run together, as one handler (Multi IO). The picks are a set in EEPROM, one bit per service, so a new combination needs no new handler.

TDrive isn't in this firmware yet. A mask bit, cfg bits, EEPROM bytes and IO registers are reserved for it (marked below), so it can be added as one more service without moving anything. Until then no board offers it and the page has no row for it.

## On the settings page

```
▐a▌Special IO:On  ▐f▌USB Mouse In:Off
▐b▌      MIDI:Passport/Sent
▐c▌ SwiftLink:On  ▐g▌ Kernal Repl:Off
▐d▌       REU:--
▐e▌    GeoRAM:--  ▐i▌       Debug:Off

    ▐q▌    USB Keyboard Out: Off
    ▐r▌  Untested IO combos: Hide
  ▐s/S▌        TR+ REU Size: Auto (RAM)
    ▐t▌RR/FC3-101/SS TR+REU: On
```

- **a** (or **A**) switches Special IO On or Off. Off runs no Special IO; the rows below turn dark grey but keep their settings, so On brings them back.
- **b-i** and **q** step one row to its next setting (h is kept for TDrive and does nothing yet): MIDI Off, Datel/Siel, Sequential, Passport/Sent, Namesoft IRQ; SwiftLink Off, On (a terminal), Web (with the browser); the REU Off and On (its size is TR+ REU Size, s/S, autosize unless set); the rest Off and On. A setting that can't run beside the rest, or that would leave a set no one has tested while untested sets are hidden, is skipped, and `--` marks a row with no setting but Off that is offered. Each step is saved. While Special IO is Off, b-i, q and r change nothing.
- The services at the top take b-i, down the left column and then the right. j-p are kept for services still to come, so the rows further down start at q.
- **r** (Untested IO combos) is Hide or Allow: whether sets that fit but haven't been run on hardware are offered (see Tested sets below). Hide while the set is an untested one clears it.
- On a TR the REU and Kernal Replace always show `--`.
- Kernal Replace still loads the file picked with Shift-K below.
- **s/S** and **t** are the TR+ REU size and the REU beside the freezer cartridges, which sat at b/B and c before the Multi IO rows took those keys. The User Interface/Other settings keep their page on **+**.
- Debug logs the IO accesses as before and answers none, so it runs beside anything. Its USB MIDI monitor stays off while MIDI is on, since both use the USB MIDI ports.
- **q** (USB Keyboard Out) is Off or On: the C64 types on whatever the TeensyROM's micro-USB port is plugged into ([USB_Keyboard.md](USB_Keyboard.md)). Its registers sit in the REU's repeats, so it goes beside any set, but beside another service it is an untested set until one has been run on hardware. An Arduino IDE build has no keyboard USB type, so there the row shows `--`.

The firmware sends the ten fields (`rsstMultiIO`); the page holds the keys and labels.

## The Special IO list

The a/A list is just None (Off) and Multi IO (On). The other handlers stay in the firmware for programs and launches that ask for them by name (GEOS). Multi IO came with `eepSettingsVer` 0x6417, which resets the settings once, so the Multi IO bytes start clear. They carry no layout version of their own: a set that a later layout leaves is read as nothing picked wherever it holds a bit this layout reserves (see below), so it runs nothing rather than something else.

A Special IO is saved by its number, so new entries only go at the end of the selectable list. Right after USB Mouse comes `IOH_UsbKbd`, the number PR 124 gave USB Keyboard Out, in every build; a build without the keyboard USB type (an Arduino IDE build) runs it as None. Multi IO follows it, so its number is the same in both.

## The saved set

EEPROM 4235-4240 belong to MPE.TRH.

| Address | Name | Bits |
|---|---|---|
| 4241 | `eepAdMultiIOMask1` | $01 MIDI, $02 SwiftLink, $04 REU (TR+), $08 GeoRAM, $10 USB Mouse In; $20 TDrive (reserved for it); $C0 reserved |
| 4242 | `eepAdMultiIOMask2` | $01 Debug, $02 Kernal Replace (TR+), $04 USB Keyboard Out; $F8 reserved |
| 4243 | `eepAdMultiIOCfg1` | $07 MIDI: 0 Datel/Siel, 1 Sequential, 2 Passport/Sent, 3 Namesoft IRQ, 4-7 reserved. $18 SwiftLink: 0 Turbo/Modem with the browser, $08 no browser, $10/$18 reserved. $E0 reserved for TDrive |
| 4244 | `eepAdMultiIOCfg2` | $0F REU / GeoRAM size: 0 autosize, 7-14 = 128 KB-16 MB (2^(10+value) bytes), 1-6 and 15 unused. $80 untested sets allowed (key r). $70 reserved |
| 4245 | `eepAdTDriveSD` | reserved for TDrive |
| 4246 | `eepAdTDriveUSB` | reserved for TDrive |

In the firmware the two mask bytes are one 16-bit `IOSMask` (`RegMultiIOBits` in Menu_Regs.h) and the two cfg bytes one `IOSCfg` (`RegMultiIOCfgMasks`). No board offers TDrive's bit yet, so a set saved with it runs nothing.

SwiftLink without the browser takes Swift-Turbo No Web's 8 KB queue and refuses ATBROWSE, which leaves the RAM to the REU; with it (and for the SwiftLink Special IO and menu programs) it takes its 320 KB queue and the browser's buffers, as today. In both cases SwiftLink now reads from the network only what its queue has room for, so a full queue holds the host back instead of dropping bytes. The REU and GeoRAM take the saved size where one is set, never more than the board allows (512 KB here); autosize takes what RAM the rest of the set leaves. Beside SwiftLink, the REU leaves the RAM2 that Ethernet takes when SwiftLink first dials (about 96 KB), unless Ethernet is already up because the TCP listener runs: the menu shuts Ethernet down otherwise. An autosized REU takes what RAM is left: 128 KB beside Web, and 512 KB beside SwiftLink On, where 512 KB and Ethernet fit together with about 4.7 KB of RAM2 to spare (by the build's RAM2 free figure and the allocations in IOH_Swiftlink.c), dropping to 256 KB only if more than that is in use when the program starts. A saved size keeps its size: what RAM can't hold beside Ethernet's room goes in the REU's file on the SD card, as the sizes over 512 KB do ([REU_SD.md](REU_SD.md)), with as much of it cached in RAM as fits. It is then not REU cycle compliant, and it changes the file itself as it runs. With no SD card, or no room on it for the file, no REU runs, and the serial log says why.

The bytes are always read through `IOS_SavedMask` / `IOS_SavedCfg`: a reserved or unknown bit in the masks, or a set that can't run here, runs nothing; a reserved MIDI type reads as Datel, reserved SwiftLink bits are dropped, and an unused size reads as autosize.

## What fits

`IO_Handlers/IOServices.h` decides. The settings page, the handler and the host tests all use it.

Possible sets are the IO register compatibility list, as `eepAdMultiIOMask1` values in one table (`IOSPossibleSets`), so the check stays generic:

- Any MIDI + the Mouse. The REU shares the IRQ line (MIDI and the REU each clear it without asking the other), so it is out.
- SwiftLink + any of {REU, Mouse}.
- Any of {REU, Mouse}.
- GeoRAM + the Mouse.

The table also keeps these sets with TDrive's reserved bit added; no board offers it here. Passport MIDI could sit beside SwiftLink too, but that would need the MIDI type in the check, so it is left out. The second byte's services fit any of these: Debug answers no register, USB Keyboard Out sits in the REU's repeats, and Kernal Replace serves the KERNAL through the bus snoop.

A listed set must also fit the IO map as the handlers answer today (`IOS_Fits` on the running set: no register answered twice, nothing only one service can hold taken twice). The bus snoop (Kernal Replace owns it, the REU borrows it, `REUSnoopShare.c` chains the owner and the REU), the per-cycle callback and NMI (SwiftLink), the IRQ (MIDI, the REU), the RAM banks and the special button (REU, GeoRAM) and the drive (reserved for TDrive) each go to one service.

IO map, offsets in IO1 ($DE00) and IO2 ($DF00), following the Multi IO layout:

| Service | IO1 | IO2 |
|---|---|---|
| MIDI | Datel $04-$07, Sequential and Namesoft $00-$03, Passport $08-$09 | none |
| SwiftLink | $00-$03 ACIA, $07 Turbo232 speed | none |
| REU | none | $00-$0A, and repeats of them where nothing else answers |
| GeoRAM | $00-$FF window | $80-$FF page registers |
| USB Mouse | none | $30-$37, ID `TRM` at $33-$35 |
| USB Keyboard Out | none | $0B-$0E ([USB_Keyboard.md](USB_Keyboard.md)), where the REU only repeats |
| Multi IO descriptor | none | $38-$3D, whatever the set (below) |
| Multi IO command mailbox | none | $3E-$3F, whatever the set (below) |
| TDrive (reserved) | $0A-$FF | $40-$47, $80-$FF |
| Kernal Replace, Debug | none | none |

Every listed set fits this map. TDrive's row is the registers reserved for it.

### The descriptor

Multi IO answers six bytes at IO2 `$DF38-$DF3D` with any set, so a program can tell that Multi IO runs and what it runs (`IOS_DescFill`, `IOS_DescIO2`):

| Address | Holds |
|---|---|
| `$DF38`, `$DF39` | `T`, `R` ($54, $52): Multi IO is in effect |
| `$DF3A` | Mask1, as EEPROM 4241 |
| `$DF3B` | Mask2, as EEPROM 4242 |
| `$DF3C` | Cfg1, as EEPROM 4243 |
| `$DF3D` | Cfg2, as EEPROM 4244 |

The four bytes mirror the set that runs, in the EEPROM's layout, so they match EEPROM 4241-4244 in the usual case. They differ where what runs differs from what is saved: a menu program's own set, and a C128 launch without Kernal Replace. Writes do nothing.

In an IO2 page where one service answers (other than the REU, above), Multi IO still goes straight to that service's handler, past one compare for the descriptor's and the mailbox's eight addresses (`IO2Hndlr_MultiIODesc`).

### The command mailbox

Right after the descriptor, two registers let a C64 program send the TR the same two-byte `$64xx` commands it takes over USB serial, USB host serial and TCP, and read the replies (`IO_Handlers/IOMailbox.h`). Multi IO answers them with any set, as it does the descriptor. They go to the same `ProcessCommand()`: the mailbox is one more `CmdChannel`, so the tokens and the replies are the ones in [ControlComms.md](ControlComms.md), with two-byte tokens and replies low byte first (AckToken $64CC reads $CC, $64).

| Address | Read | Write |
|---|---|---|
| `$DF3E` | status: `$A0` with nothing pending, plus the bits below | any value: clear both directions and the lost bit |
| `$DF3F` | the next reply byte, `$00` when there is none | the next command byte |

| Status bit | Means |
|---|---|
| `$01` | a reply byte is waiting at `$DF3F` |
| `$02` | the command ring is full: wait before writing the next byte |
| `$04` | the TR is working on a command; more of its reply may come |
| `$08` | a byte was lost (a command byte written while full, or a reply byte the C64 didn't read in time) until the next clear |

The top nibble always reads `$A`, so `$DF38`=`T`, `$DF39`=`R` and `$DF3E & $F0 = $A0` tell a program that this build has the mailbox. Each ring holds 127 bytes; the TR polls the mailbox every pass of its main loop and drops a reply byte only after waiting 50 ms for the C64 to make room.

Only `$64xx` tokens are taken: any other byte where a token should start is dropped. Of those, the mailbox passes on what `ProcessCommand()` already answers while a Special IO runs and that makes sense from the C64 itself (`MBX_Allowed`):

| Token | Does |
|---|---|
| `$64EE` ResetC64Token | back to the TR menu, as the menu button does; replies "Reset cmd received" |
| `$6476` VersionInfoToken | replies AckToken, then the build info as text |
| `$6444` LaunchFileToken | replies AckToken; then send the drive type (0 USB, 1 SD, 2 TR) and the path, zero-terminated; AckToken again and the file launches |

Every other token gets FailToken ($9B7F) and "Not from the C64", and whatever was sent after it is dropped: pause (the C64 couldn't un-pause itself), the DMA and REU transfers (into or behind the program asking), and the rest, which answer "Busy!" over USB while a Special IO runs anyway.

A minimal sender and reader. Every command the mailbox takes replies, so wait for the first reply byte before treating a clear busy bit as the end: the TR sets busy only once its main loop has read the first byte.

```
send:   lda $df3e
        and #$02       ; command ring full?
        bne send
        stx $df3f      ; the command byte, from X
        rts

reply:  lda $df3e
        lsr            ; bit 0, a reply byte waiting, into carry
        bcc idle
        lda $df3f      ; the next reply byte: keep it
        jmp reply
idle:   and #$02       ; the busy bit, shifted down one
        bne reply      ; still working: more may come
        rts
```

Each read of `$DF3F` takes a byte, so read it once per byte with `LDA $DF3F`, never with `INC` or another read-modify-write, which reads it twice.

The commands run from Multi IO's polling, after every service's own (`MIO_MboxService`): a launch or a reset frees what the services hold, so nothing of theirs runs after it in that pass. Socket functions and a wider command set can come later through the same two registers.

## Tested sets

What fits is what could run. Only sets someone has run on hardware are offered by default (`IOS_SetStatus`: bit 0 possible, bit 1 tested; `IOS_Allowed`): no service or one, and the sets in `IOSTestedSets`. Debug only logs, so it doesn't count. No set of two or more services has been run on hardware yet, so the list is empty. With key r at Allow (`miocAllowUntested`, the top bit of `eepAdMultiIOCfg2`) every possible set is offered. The settings page, the saved set and menu launches all go by it, so a set comes apart only in tested steps. Add a set to the list once it has run on that board.

## How Multi IO runs

`IO_Handlers/IOH_MultiIO.c`. At start it builds a table of which service answers each IO1 and IO2 register from the same map, then each access goes to that service's own handler: one table read and one call more than the service alone. A page with one service in it goes straight to that service's handler instead, as its own Special IO would (`IOS_Direct`): SwiftLink + REU, for one, runs with no table on either page. With the REU in the set, IO2 goes to the REU's handler first whatever else is there: its eleven registers are answered with no table read, and only the rest of IO2 (its repeats, the mouse, the keyboard, the descriptor) goes through the table (`IO2Hndlr_MultiIOREUFirst`), as REU+USB Mouse/Disk answers the mouse from the REU's unused registers. A table step measured about 28 ns for SwiftLink. GeoRAM's IO2 always goes through the table, since its handler answers more of the page than the map gives it, and so does every page while Debug is on. With Debug on, a wrapper logs each access after its owner has answered. The cycle callback is SwiftLink's when it is in the set. Init and polling run every service in the set, SwiftLink before the REU, and Kernal Replace after the REU. A set that doesn't fit (an edited EEPROM, another build's bits) runs nothing and says so on the serial log.

## GEOS

GEOS 64 and GEOS 128 start with the REU on a TR+, as "REU+USB Mouse/Disk", and with GeoRAM on a TR (`GeosIOHandler`), whatever Special IO is set to. They are the only users of the TR block device, which stays in those two handlers.

## Programs launched from the menu

Menu entries that need a Special IO name a set (`MIO_SwiftLink`, `MIO_MIDIDatel`, `MIO_REU` and so on in Menu_Regs.h) and run as Multi IO with it. Each set is one row of `IOSMenuSets` in IOServices.h: its own services and cfg, and what it takes from the default set while Special IO is On. Sets that play well with others keep the default's Kernal Replace and Debug, and a terminal the default's REU too, if that still fits; the REU tests take nothing and run exactly their set. When the merge isn't allowed (it doesn't fit, or it is untested while those are hidden), the program's own set runs alone (`IOS_LaunchSet`, called from `MultiIO_Remap`). A C128 launch leaves Kernal Replace out.

## Not covered yet

- TDrive: its row on the page, its handlers and its menu programs come with TDrive itself.
- The cartridge services stay separate.
