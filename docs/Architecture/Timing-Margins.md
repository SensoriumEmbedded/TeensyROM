# Bus timing margins (the `nS_*` knobs of `isrPHI2`)

### Note: values as of 12/2/2026, measured for the 0.9.0.2 beta, the first release with <5 nanosecond edge accuracy and whose reads are placed by those values rather than by the code before them.

`isrPHI2()` times every bus cycle with a handful of nanosecond constants in
[Common_Defs.h](../../Source/Teensy/MinimalBoot/Common/Common_Defs.h): how long after
the Phi2 rise to read the address, then the derived signals, when to latch a write's data,
and in the VIC half of the cycle when to read the VIC's address and how long to hold the
data. Each one has a window on each machine, between a value that reads or drives too
early and one that reads or drives too late. This doc records those windows, how they
were measured, and the room the release values leave on each side. The windows come from
[TReadmill](https://github.com/SensoriumEmbedded/treadmill), which swept each knob on each machine.

The DMA constants (`nS_DMA*`) are covered in [DMA-Phi2-Timing.md](DMA-Phi2-Timing.md).
The wait itself is `WaitUntil_nS` ([Constraints.md](Constraints.md)): since 11/24/2026 it
converts its value to cycles once and then spins, so a wait lands within a few nS of its
value whatever code ran before it. The old loop converted on every pass and exited up to
one pass, about 12 nS, late, by an amount each build's code layout decided, which is why
these windows were not worth recording before.

It was also found that some knobs, nS_PLAprop above all, were not acting on their WaitUntil_nS at all: the wait had run out by the time the code reached it, so the read landed wherever the code before it, the bus snoop check and its call, finished. That turned out to be lucky, since it put the select read inside the window on every machine measured. This release fixes it, so the two bus reads land where their values say.

## The values

Where each read, latch and drive sits in the cycle, which way each bus goes at that point,
and the passing window measured for each value over every machine (all times in nS; the
charts below give each machine's own):

![One Phi2 cycle: where isrPHI2 reads and drives each bus, with each value's passing window](images/Timing-Margins_cycle.svg)

The rule used: a value is accepted with at least 10 nS to the nearest edge on every
machine. `nS_RWnReady` and `nS_PLAprop` are placed as early as is safe, since everything
after them is time the IO handlers get. The charts below give the room on each machine.

## How the windows were measured

**Machines.** A C64C (PAL), a C64 (NTSC), a C64 with a Kawari in PAL and
in NTSC, two C128s in 64 mode (NTSC) and a C64 Ultimate in PAL and in NTSC, each with a TR+
plugged straight into the expansion port and powered for at least 30 minutes first.
The MinimalBoot image was measured on the same machines with idread, its counts read off
the screen by the video capture, since that image gives the harness no DMA to read memory
with (on the C64 Ultimate, through the Ultimate's own memory read instead).

**Builds.** A build with `Dbg_SerTimChg` takes a knob value over serial, so each value is
tried on the same image. A build with `DbgDoubleSample` (the bus counters) reads the
address, the derived signals and the VIC's address a second time later in the same half
cycle and counts the cycles where they changed: the edge is the first value with a count,
with no C64 program involved. Both debug defines vanish from the release images, proved by comparing the hex files. The soaks
at the release values run on the release images.

**The snoop tap** (`DbgSnoopTap`) stamps the cycle counter at each of the ISR's reads and drives
and keeps a ring of them, so it says where in the cycle a read landed and how long the code
between two reads took; it measured the floor and the stretch under the REU's bus snoop.

**Probes**, from [TReadmill](https://github.com/SensoriumEmbedded/treadmill): the REU's registers read back
beside host DMA jobs (the slowest read handler under the worst load), the menu's IO1
registers, idread (ROML and IO2 reads with a pattern that changes every pass, and an
EasyFlash bank write), vicrom (the VIC fetching its screen and sprites from ROMH, judged on
the picture), Jupiter Lander (its instructions page, the ship's shape judged from stills),
a hold walk under Jupiter Lander for `nS_VICDHold`'s upper side, and the REU loop started
by its `$FF00` write for `nS_DMAAssert`. Each row in a chart is the tightest edge any probe
found on that side.

**Reading the charts.** Times are nS from the Phi2 transition the knob is timed from (the cycle
chart above shows which); for nS_RWnReady and nS_PLAprop the value is also where the read lands. One key
serves all six:

![Key to the charts](images/Timing-Margins_key.svg)

## nS_RWnReady

![nS_RWnReady windows](images/Timing-Margins_nS_RWnReady.svg)

Reads the address and R/W signal. Too early and the bus still carries the last cycle's address;
the plain TR also sets its data buffer direction from R/W here. One machine has shown an edge
of this knob's own: on the C64 in NTSC, Jupiter Lander's ship is wrong at 71 and right from 75,
60 nS under the release value. A second C128, with an F245 bus transceiver, read the REU's registers
wrong beside host DMA jobs at two of the thirty values scanned, so its chart row ends at 99.

**The floor.** Below some value the wait has already run out when the ISR reaches it, so the
read lands at the end of the entry code (the cycle stamp, the late-entry check and two nS to
cycles conversions) whatever the value says, and a value is live only above it. The snoop tap
found the floor of its own build near 80 by stepping the knob from 60 to 0 and watching the
read's time stop moving, but that build runs more code before the first wait than the release
build does; on the release build the ship still changes between 43 and 63 and between 71 and
75, so its floor is below 43.

**Why 135.** This knob's job is to leave `nS_PLAprop` room for the code between the two
reads, which takes about 34 nS on a quiet bus and 58 to 64 nS while the REU's `$FF00` check
sits in the bus snoop, measured with the snoop tap. At 143 the gap to 178 was 35, so on a
quiet bus the select read was the knob's by a single nanosecond, and any build that adds a
few nS to that stretch hands the read back to the code. At 135 the gap is 43: the select
read is `nS_PLAprop`'s with 9 nS to spare on a quiet bus.

## nS_PLAprop

![nS_PLAprop windows](images/Timing-Margins_nS_PLAprop.svg)

Reads the derived signals: ROML, ROMH, IO1 and IO2, as the PLA and the IO decode settle.
Too early and a select is read before it settles, so a ROM or register read is served
wrong; too late and the handler drives its byte after the CPU has latched the bus.

**What changed.** At the shipped 150 the wait had run out before the ISR reached it, so the
read landed about 168 nS after the Phi2 rise on a quiet bus, 2 nS from the C64C's edge,
and about 30 nS later while the sample store watch held the bus
snoop. Two changes took that stretch out of the knob's way: the nS-to-cycles conversion
for `nS_PLAprop` now happens before the first wait, which absorbs it, and the store watch
moved to a slot `isrPHI2` calls after the handlers. With those in, the knob places the
read, and 178 was chosen. The window moved with the change (the "before" rows), which is
why the release value was measured on the release code and not carried over.

## nS_DataSetup

![nS_DataSetup windows](images/Timing-Margins_nS_DataSetup.svg)

When a C64 write's data is latched. Clean at its floor on every machine: by the time a
handler reaches `DataPortWaitRead()` the wait has already run out, so the latch is timed
by the handler, not by the knob. The late edge, 459 on the MinimalBoot image in NTSC, is
where the latch misses the CPU's data hold, 238 nS past the release value.

## nS_VICStart

![nS_VICStart windows](images/Timing-Margins_nS_VICStart.svg)

In the VIC half of the cycle, when the VIC's address and ROMH are read. Too early and the
address is not yet the VIC's; too late and the byte comes after the VIC has fetched. The
early edge is the close one: the C64C fetches wrong at 208 and right from 210.

## nS_VICDHold

![nS_VICDHold windows](images/Timing-Margins_nS_VICDHold.svg)

How long a VIC-cycle read keeps driving the data bus. Released too early the VIC latches
the wrong byte; held too long the drive runs into the CPU's half, which is what breaks
Ultimax carts on NTSC at a high value.

## nS_DMAAssert

![nS_DMAAssert windows](images/Timing-Margins_nS_DMAAssert.svg)

/DMA asserted after the write that starts a REU transfer (`DirectREU()`) or a Kernal
Replace sense (`KDS_Begin()`), the two places where `StartCycCnt` is latched right before
this wait, so it is live.

## The machines

The rows of the charts, by the number each machine carries on the bench. All were measured with a TR+
plugged straight into the expansion port; the C64 in NTSC also ran a plain TR.

| Row | Machine | Board | Standard | VIC | Notable parts |
| --- | --- | --- | --- | --- | --- |
| #24 | C64C Slimline | 250469 rev 4 | PAL | PAL VIC-II (8565) | |
| #14 | C64 Breadbin | 250407 rev B | NTSC | NTSC VIC-II (6567R8) |  |
| #2b | C64 Breadbin | 250425 | PAL and NTSC (Kawari) | Kawari mini | SIDKick, ROMbo, USB Keyboard board |
| #M1 | C128 Flat | 310379? | NTSC | NTSC VIC-IIe (8564) | 74LS245 at U55, (Replaces F245) |
| #29 | C128 Flat | 310379? | NTSC | NTSC VIC-IIe (8564) | 74F245 at U55 (Motorola MC74F245N) |
| #39 | C64 Ultimate Starlight Breadbin | FPGA | PAL and NTSC (System Mode) | FPGA | firmware 1.1.0 |

The C128s differ at U55, the bus transceiver between the expansion port and the data bus: the F245's
faster edges are what the second C128's sporadic wrong reads under DMA load are put down to, and the
one with an LS245 showed none.

## Re-measuring

The windows here are [TReadmill](https://github.com/SensoriumEmbedded/treadmill) runs. On a station
with the machine, `treadmill sweep <knob> --fw ref=<commit> --define Dbg_SerTimChg --both` finds one
knob's window, `--tests tests/sweep` does every knob, and `--tests tests/soak --soak 10` is the
acceptance soak on the release build; with `--define DbgDoubleSample` the bus counters find the edges
of `nS_RWnReady`, `nS_PLAprop` and `nS_VICStart` without a program's judgement, and the records and
charts come out of the run. Without a rig, a build with `Dbg_SerTimChg` takes a value over serial
(`tp###` and its siblings) while the REU's registers are read beside host DMA jobs. A change to
`isrPHI2`, or to a read handler's path to its data drive, moves the late edges, so measure again
after one: the values here were measured on the code that ships them.
