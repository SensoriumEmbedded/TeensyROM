# DMA Timing vs Phi2 (Common_Defs.h)

### Note: Timing values as of 12/22/2026
Every DMA byte is timed against one Phi2 cycle: the firmware latches a cycle counter at the Phi2 falling edge and waits fixed nanosecond offsets from it. The DMA values are all offsets from Phi2 falling; the R/W delay and the two data values are measured from a second latch taken just before Phi2 rises.

Nominal Phi2 periods: PAL about 1015 nS (half about 507 nS), NTSC about 978 nS (half about 489 nS). The 50% duty cycle is an assumption, not a value in the header.

## Timing values

All times in nS, from the `Def_nS_*` constants in [Common_Defs.h](../../Source/Teensy/MinimalBoot/Common/Common_Defs.h). Rise and fall positions assume a 50% duty cycle.

| Value | Measured from | PAL | NTSC | NTSC C128 | Purpose |
| --- | --- | --- | --- | --- | --- |
| nS_DMAAssert | Phi2 fall | 40 | 40 | 40 | Assert DMA after the falling edge |
| nS_DMABAWait | Phi2 fall | 200 | 200 | 200 | Sample BA, decide whether to steal the cycle |
| nS_DMASetup | Phi2 fall | 454 | 430 | 460 | Drive the address, and a write's data, near Phi2 rising |
| nS_DMARWDelay | Re-latch at setup | 30 | 30 | 30 | Take R/W low on a DMA write |
| nS_DMADataSetup | Re-latch at setup | 390 | 404 | 374 | Latch the data bus on a DMA read |
| nS_DMADataHold | Re-latch at setup | 430 | 424 | 394 | Release the data bus on a DMA write |
| nS_KSenseSample | Re-latch at setup | 250 | 250 | 250 | Kernal Replace HIRAM sense (C128): sample ROMH in the stolen cycle |
| Phi2 period (nominal) | | 1015 | 978 | 978 | Reference |

Derived positions, from Phi2 fall in the same cycle:

| Event | PAL | NTSC | NTSC C128 |
| --- | --- | --- | --- |
| Setup, before Phi2 rises (half cycle minus setup) | about 53 | about 59 | about 29 |
| R/W low on a write (setup + R/W delay) | 484 | 460 | 490 |
| Read latch (setup + data setup) | 844 | 834 | 834 |
| Write release (setup + data hold) | 884 | 854 | 854 |
| Write release, before next Phi2 fall | about 131 | about 124 | about 124 |

## Timeline

![PAL DMA timing against one Phi2 cycle](images/DMA_Phi2_Timing.svg)

DMA is asserted and BA checked while Phi2 is low. The address, and a write's data, go out about 53 nS before Phi2 rises, and a write takes R/W low 30 nS after that. The bus is read about 337 nS after the rise, or released after a write about 377 nS after it. NTSC has the same shape with 10 to 30 nS less on each value.

## How DMAByte() uses them

1. The caller latches `StartCycCnt` at Phi2 falling, then `DMAByte()` waits `nS_DMABAWait` and reads BA. If BA is low it returns and retries on the next cycle.
2. It presets the address bits, then waits `nS_DMASetup` with `WaitUntil_nS`, which converts the value to cycles once, so the drive lands within a few nS of the value whatever code ran before it. The per-pass conversion used here until 11/11/2026 landed 9 to 20 nS late, by an amount that changed with each build's code layout, and on an NTSC C64 the write window is about 25 nS wide (below).
3. It re-latches `StartCycCnt`. This is why `nS_DMARWDelay`, `nS_DMADataSetup` and `nS_DMADataHold` are measured from setup, not from the falling edge.
4. A read waits `nS_DMADataSetup` and samples the data port. A write drives the data with the address, waits `nS_DMARWDelay`, takes R/W low, waits `nS_DMADataHold`, then releases the bus.

Limits found in testing (comments in Common_Defs.h): a setup that is too early disturbs the VIC cycle (screen noise) and one too late gives write errors. On an NTSC C64 (Kawari) with the wait that converts once, the Teensy reads Phi2 high from a setup of about 415, earlier than the 50% assumption puts it, and writes fail from 440. Values measured before 11/11/2026 were taken with the coarse wait and drove about 14 nS later than they say; the PAL setup was raised by 14 to keep that drive point. The NTSC C128 set was re-measured with that wait in November 2026. A C128 whose U55 was replaced with a 74LS245 is clean from 379 to 449 (REU transfers and lone writes), but one with its factory 74F245 is clean only around 460-480, so the setup is 460 for factory machines; the LS245 machine drops about one REU page in 21,000 rounds there. An LS245 at U55 is the fix for a C128 that needs DMA without errors. On NTSC a data hold of 455 or more overruns the Phi2 fall and collapses. On PAL it collapses at 485. The NTSC C128 set exists because the C64 NTSC set gave intermittent write errors on a C128.

**R/W low has its own early limit, and it corrupts RAM the DMA isn't writing.** Until 12/22/2026 a write took R/W low before it drove the address. The VIC is still finishing its phase 1 read then, and on an NTSC C64 (250407) with R/W low between 400 and 425 nS after Phi2 fell, the RAM took it for a write: bits changed in the cells the VIC was refreshing (`$3F00-$3FFF` in VIC bank 0, `$7F00-$7FFF` in bank 1), whatever address the DMA was writing. At the shipped setup of 430 that was a few wrong bytes in thousands of 8K REU reads. DMA reads never did it. With R/W low 10 nS or more after the address the same machine is clean across the band. At a delay of 60 it began to fail at setups of 480 to 495, and at 30 it did not, which is why the delay is 30. With it at 30, that machine's early limit is a setup of 380: from there down every bit of the refreshed cells can change, which a delay of 60 also prevents.

The set is chosen at runtime in IOHandlers.h (PAL by default, NTSC or NTSC C128 once the machine is detected). Non-DMA values such as `nS_DataSetup`, `nS_DataHold` and `nS_VICStart` are timed from the rising or falling edge directly and are not covered here; their windows are in [Timing-Margins.md](Timing-Margins.md).
