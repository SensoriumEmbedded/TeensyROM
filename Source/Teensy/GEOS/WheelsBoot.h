// SPDX-License-Identifier: MIT
// What Wheels needs beyond GEOS to start from the TR. Its system files carry the 1541 or 1571 driver of the disk they
// shipped on, and Toolbox holds a driver for every drive: the 1581's gets the TR's transport, and both Toolbox and
// the boot file use that one.
#pragma once
#include "GeosBoot.h"

#define WHEELS_PROBE_RECORD  0
#define WHEELS_DRIVER_RECORD 4
#define WHEELS_TYPE_1581     3
#define WHEELS_ANY           0x100
#define WHEELS_RTS           0x60

// The turbo code that lets go of the serial bus: from its first instruction on, nothing in the 1581 driver is used
// but by its turbo code, which the TR replaces. Before it lies the routine ExitTurbo keeps the drive's state with.
static const uint16_t WheelsTurboRelease[] PROGMEM =
{
   0x20, WHEELS_ANY, WHEELS_ANY, 0xa5, 0x8e, 0x8d, 0x00, 0xdd, 0x2c, 0x00, 0xdd, 0x10, 0xfb, 0x60,
};

// ExitTurbo: txa : pha : jsr leave the drive's turbo loop : jsr keep the state : pla : tax : rts
static const uint16_t WheelsExitTurbo[] PROGMEM =
{
   0x8a, 0x48, 0x20, WHEELS_ANY, WHEELS_ANY, 0x20, WHEELS_ANY, WHEELS_ANY, 0x68, 0xaa, 0x60,
};
#define WHEELS_EXIT_LEAVE 3

// Toolbox's drive detection, for the device in a variable: is one there, is it a CMD, a 1541/1571 or a 1581
static const uint16_t WheelsDetect[] PROGMEM =
{
   0xad, WHEELS_ANY, WHEELS_ANY, 0x20, WHEELS_ANY, WHEELS_ANY, 0x30, 0x13, 0x20, 0xae, 0xff,
   0x20, WHEELS_ANY, WHEELS_ANY, 0xd0, 0x0a, 0x20, WHEELS_ANY, WHEELS_ANY, 0xd0, 0x05,
   0x20, WHEELS_ANY, WHEELS_ANY, 0xf0, 0x01, 0x60, 0x20, 0xae, 0xff, 0x20, 0xab, 0xff, 0xa9, 0x00, 0x60,
};
enum WheelsDetectWord { DetectDevice = 1, DetectListen = 4, DetectCmd = 12, Detect1541 = 17, Detect1581 = 22 };

// What the TR puts over it. Device 8 is the TR's 1581. A real 1581 reads as absent, since its driver is the TR's.
// The absent path stays where the stock one is: Wheels 64's record has a sector boundary in it, and only one sector
// may change, so a write cut short leaves one detection or the other.
static const uint8_t WheelsTRDetect[] PROGMEM =
{
   0xad, 0x00, 0x00,       // lda device
   0xc9, 0x08, 0xf0, 0x00, // cmp #8 : beq the detection's own lda #3 : rts
   0x20, 0x00, 0x00,       // jsr listen
   0x30, 0x0f,             // bmi absent
   0x20, 0xae, 0xff,       // jsr UNLSN
   0x20, 0x00, 0x00,       // jsr is it a CMD
   0xd0, 0x06,             // bne done
   0x20, 0x00, 0x00,       // jsr is it a 1541 or 1571
   0xf0, 0x02, 0xea,       // beq absent
   0x60,                   // done: rts
   0x20, 0xae, 0xff, 0x20, 0xab, 0xff, 0xa9, 0x00, 0x60,
};
enum WheelsTRDetectAt { TRDetectDevice = 1, TRDetectBranch = 6, TRDetectListen = 8, TRDetectCmd = 16, TRDetect1541 = 21 };
static const uint8_t WheelsIs1581[] PROGMEM = { 0xa9, WHEELS_TYPE_1581, 0x60 };

FLASHMEM static bool WheelsMatches(const uint8_t *At, const uint16_t *Pattern, uint32_t Count)
{
   for (uint32_t i = 0; i < Count; i++)
   {
      if (Pattern[i] != WHEELS_ANY && Pattern[i] != At[i]) return false;
   }
   return true;
}

// Finds Pattern once in Body; NULL when it is absent or ambiguous
FLASHMEM static uint8_t *WheelsFindOnce(uint8_t *Body, uint32_t Length, const uint16_t *Pattern, uint32_t Count)
{
   uint8_t *Found = NULL;

   for (uint32_t i = 0; i + Count <= Length; i++)
   {
      if (!WheelsMatches(Body + i, Pattern, Count)) continue;
      if (Found) return NULL;
      Found = Body + i;
   }
   return Found;
}
#define WHEELS_FIND(Body, Length, Pattern) WheelsFindOnce(Body, Length, Pattern, sizeof Pattern / sizeof Pattern[0])

FLASHMEM static bool WheelsIs1581Driver(const uint8_t *Driver, uint32_t Length)
{
   return Length > GEOS_TYPE_BYTE && Length <= GEOS_DRIVER_SIZE && GeosIsDriverAt(Driver) && Driver[GEOS_TYPE_BYTE] == WHEELS_TYPE_1581;
}

FLASHMEM static bool WheelsHasTransport(const uint8_t *Driver, const struct GeosDiskDriver *With)
{
   uint16_t Start = GeosWord(Driver + 2 * VecInitForIO) - With->Entries[VecInitForIO];
   return GeosWord(Driver + 2 * VecReadBlock) == Start + With->Entries[VecReadBlock] &&
          GeosWord(Driver + 2 * VecWriteBlock) == Start + With->Entries[VecWriteBlock];
}

// Where the TR's code goes: over the stock turbo code, or, once a write of it was cut short, where the vectors in the
// record's first sector already point
FLASHMEM static uint8_t *WheelsTransportPlace(uint8_t *Driver, uint32_t Length, const struct GeosDiskDriver *With)
{
   uint8_t *Code = WHEELS_FIND(Driver, Length, WheelsTurboRelease);

   if (Code || !WheelsHasTransport(Driver, With)) return Code;
   return Driver + GeosWord(Driver + 2 * VecInitForIO) - With->Entries[VecInitForIO] - GEOS_DRIVER_AREA;
}

// Wheels' driver keeps ExitTurbo and PurgeTurbo, which save the drive's state in the RAM expansion; only their word
// with the drive goes
FLASHMEM static bool WheelsReplaceTransport(uint8_t *Driver, uint32_t Length, const struct GeosDiskDriver *With)
{
   uint8_t *Code = WheelsTransportPlace(Driver, Length, With);
   uint16_t Exit = GeosWord(Driver + 2 * VecExitTurbo) - GEOS_DRIVER_AREA, Leave, Start;

   if (!Code || Code + With->Size > Driver + Length) return false;
   if (Exit + sizeof WheelsExitTurbo / sizeof WheelsExitTurbo[0] > Length) return false;
   if (!WheelsMatches(Driver + Exit, WheelsExitTurbo, sizeof WheelsExitTurbo / sizeof WheelsExitTurbo[0])) return false;
   Leave = GeosWord(Driver + Exit + WHEELS_EXIT_LEAVE) - GEOS_DRIVER_AREA;
   if (Leave >= Code - Driver) return false;

   Driver[Leave] = WHEELS_RTS;
   Start = GEOS_DRIVER_AREA + (Code - Driver);
   GeosPlaceCode(Driver, Start, With);
   for (int i = 0; i < VecCount; i++)
   {
      if (i != VecExitTurbo && i != VecPurgeTurbo) GeosPutWord(Driver + 2 * i, Start + With->Entries[i]);
   }
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpGetDOSError + 1, Start + With->Entries[EntryGetDOSError]);
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpReadLink + 1, Start + With->Entries[EntryReadLink]);
   return true;
}

// Where in the detection the branch to "lda #3 : rts" of its 1581 test lands, or NULL if it cannot reach one
FLASHMEM static uint8_t *WheelsFind1581Answer(uint8_t *Detect, const uint8_t *End)
{
   const uint8_t *Reach = Detect + TRDetectBranch + 1 + 127;

   for (uint8_t *At = Detect + sizeof WheelsTRDetect; At + sizeof WheelsIs1581 <= End && At <= Reach; At++)
   {
      if (!memcmp(At, WheelsIs1581, sizeof WheelsIs1581)) return At;
   }
   return NULL;
}

FLASHMEM static bool WheelsReplaceDetection(uint8_t *Body, uint32_t Length)
{
   uint8_t *At = WHEELS_FIND(Body, Length, WheelsDetect), *Answer;
   uint16_t Device, Listen, Cmd, Is1541;

   if (!At || !(Answer = WheelsFind1581Answer(At, Body + Length))) return false;
   Device = GeosWord(At + DetectDevice);
   Listen = GeosWord(At + DetectListen);
   Cmd = GeosWord(At + DetectCmd);
   Is1541 = GeosWord(At + Detect1541);
   GeosCopyFromFlash(At, WheelsTRDetect, sizeof WheelsTRDetect);
   GeosPutWord(At + TRDetectDevice, Device);
   GeosPutWord(At + TRDetectListen, Listen);
   GeosPutWord(At + TRDetectCmd, Cmd);
   GeosPutWord(At + TRDetect1541, Is1541);
   At[TRDetectBranch] = Answer - (At + TRDetectBranch + 1);
   return true;
}

static const uint16_t WheelsTRDetected[] PROGMEM =
{
   0xad, WHEELS_ANY, WHEELS_ANY, 0xc9, 0x08, 0xf0, WHEELS_ANY, 0x20, WHEELS_ANY, WHEELS_ANY, 0x30, 0x0f,
};

// Where record Record of Toolbox starts
FLASHMEM static bool WheelsToolboxRecord(struct GeosDisk *Disk, uint8_t Record, uint8_t *Track, uint8_t *Sector)
{
   d64_entry_t Entry;
   uint8_t Index[GEOS_SECTOR_SIZE];
   int Found = d64_find(&Disk->Image, Disk->Target->DeskTopName, &Entry);

   if (Found < 0) return GeosFailed(Disk, PSTR("the image could not be read"));
   if (!Found) return GeosFail(Disk, PSTR("Toolbox is not on the disk"));
   if (d64_block_read(&Disk->Image, Entry.track, Entry.sector, Index)) return GeosFailed(Disk, PSTR("the image could not be read"));
   *Track = Index[2 + 2 * Record];
   *Sector = Index[3 + 2 * Record];
   return *Track || GeosFail(Disk, PSTR("Toolbox is not one the TR knows"));
}

// Gives the copy's Toolbox the TR's drive: the transport in its 1581 driver, then the answer its detection gives.
// A write cut short is made good the next time.
FLASHMEM static bool WheelsPrepareToolbox(struct GeosDisk *Disk, struct GeosDisk *Original, uint8_t *Scratch, uint32_t Capacity, bool *Changed)
{
   const struct GeosDiskDriver *With = Disk->Target->DiskDriver;
   const char *Name = PSTR("Toolbox");
   uint8_t Track, Sector, *Driver, Block[GEOS_SECTOR_SIZE];
   uint32_t Length;

   (void)Original;
   *Changed = false;
   if (!GeosCheckDisk(Disk)) return false;
   if (!WheelsToolboxRecord(Disk, WHEELS_DRIVER_RECORD, &Track, &Sector)) return false;
   if (!GeosReadChain(Disk, Track, Sector, Name, Scratch, Capacity, &Length)) return false;
   if (!WheelsIs1581Driver(Scratch, Length)) return GeosFail(Disk, PSTR("Toolbox's 1581 driver is not one the TR knows"));
   Driver = Scratch + Length;
   memcpy(Driver, Scratch, Length);
   if (!WheelsReplaceTransport(Driver, Length, With)) return GeosFail(Disk, PSTR("Toolbox's 1581 driver is not one the TR knows"));
   if (memcmp(Driver, Scratch, Length))
   {
      // GeosRewriteChain leaves the first sector for last, but WheelsTransportPlace needs its vectors after a cut
      if (!GeosRewriteBlock(Disk, Track, Sector, Driver, Block)) return false;
      if (!GeosRewriteChain(Disk, Track, Sector, Driver)) return false;
      *Changed = true;
   }

   if (!WheelsToolboxRecord(Disk, WHEELS_PROBE_RECORD, &Track, &Sector)) return false;
   if (!GeosReadChain(Disk, Track, Sector, Name, Scratch, Capacity, &Length)) return false;
   if (WHEELS_FIND(Scratch, Length, WheelsTRDetected)) return true;
   if (!WheelsReplaceDetection(Scratch, Length)) return GeosFail(Disk, PSTR("Toolbox's drive detection is not one the TR knows"));
   if (!GeosRewriteChain(Disk, Track, Sector, Scratch)) return false;
   *Changed = true;
   return true;
}

// Puts the 1581 driver WheelsPrepareToolbox set up where the boot file keeps the driver of the drive it shipped for
FLASHMEM static bool WheelsPlaceDriver(struct GeosDisk *Disk, uint8_t *Image, uint32_t Length, uint32_t Capacity)
{
   int32_t At = GeosFindDriver(Image + 2, Length - 2);
   uint8_t Track, Sector;
   uint32_t DriverLength;

   if (At < 0) return GeosFail(Disk, PSTR("the boot file's disk driver is not one the TR can replace"));
   if (!WheelsToolboxRecord(Disk, WHEELS_DRIVER_RECORD, &Track, &Sector)) return false;
   if (!GeosReadChain(Disk, Track, Sector, PSTR("Toolbox"), Image + Length, Capacity - Length, &DriverLength)) return false;
   if (!WheelsIs1581Driver(Image + Length, DriverLength)) return GeosFail(Disk, PSTR("Toolbox's 1581 driver is not one the TR knows"));
   memset(Image + 2 + At, 0, GEOS_DRIVER_SIZE);
   memcpy(Image + 2 + At, Image + Length, DriverLength);
   return true;
}

// Wheels starts the clock with GEOS's code. Wheels 64 tells PAL from NTSC between clearing the alarm bit and setting the
// hour, to run the clock from the right mains frequency.
#define WHEELS64_MAINS_CHECK                                                           \
   0x2c, 0x12, 0xd0, 0x10, 0xfb, 0xad, 0x12, 0xd0, 0xc9, 0x18, 0x90, 0xf9, 0xad, 0x11, 0xd0, 0x30, 0x03, \
   0xa2, 0x00, 0x2c, 0xa2, 0x01, 0x8e, 0xa6, 0x02, 0x29, 0x80, 0x8d, 0x0e, 0xdc, 0x8d, 0x0e, 0xdd
static const uint8_t Wheels64MainsCheck[] PROGMEM = { WHEELS64_MAINS_CHECK };
static const uint8_t Wheels64StartClock[] PROGMEM =
{
   0xad, 0x0f, 0xdc, 0x29, 0x7f, 0x8d, 0x0f, 0xdc,
   WHEELS64_MAINS_CHECK,
   0xa9, 0x81, 0x8d, 0x0b, 0xdc,
   0xa9, 0x00, 0x8d, 0x0a, 0xdc,
   0x8d, 0x09, 0xdc, 0x8d, 0x08, 0xdc,
};
static const uint8_t Wheels128StartClock[] PROGMEM = { GEOS_START_CLOCK };

// Wheels keeps the date twice
static const uint8_t Wheels64StartDate[] PROGMEM =
{
   0xa9, 0x01, 0x8d, 0x18, 0x85, 0x8d, 0x1a, 0xc0, 0xa9, 0x01, 0x8d, 0x17, 0x85, 0x8d, 0x19, 0xc0,
   0xa9, 0x63, 0x8d, 0x16, 0x85, 0x8d, 0x18, 0xc0,
};
static const uint8_t Wheels128StartDate[] PROGMEM =
{
   0xa9, 0x05, 0x8d, 0x18, 0x85, 0x8d, 0x1a, 0xc0, 0xa9, 0x0c, 0x8d, 0x17, 0x85, 0x8d, 0x19, 0xc0,
   0xa9, 0x62, 0x8d, 0x16, 0x85, 0x8d, 0x18, 0xc0,
};

// The check moves ahead of the alarm bit, so that the clock's code is in one piece
FLASHMEM static void Wheels64SetTime(uint8_t *Run, const struct GeosDate *Now)
{
   memcpy(Run, Wheels64MainsCheck, sizeof Wheels64MainsCheck);
   GeosSetTime(Run + sizeof Wheels64MainsCheck, Now);
}

FLASHMEM static void WheelsSetDate(uint8_t *Run, const struct GeosDate *Now)
{
   Run[1] = Now->Day;
   Run[9] = Now->Month;
   Run[17] = Now->Year;
}

static const struct GeosClockRun Wheels64ClockRuns[] PROGMEM =
{
   { Wheels64StartClock, sizeof Wheels64StartClock, Wheels64SetTime },
   { Wheels64StartDate, sizeof Wheels64StartDate, WheelsSetDate },
};
static const struct GeosClockRun Wheels128ClockRuns[] PROGMEM =
{
   { Wheels128StartClock, sizeof Wheels128StartClock, GeosSetTime },
   { Wheels128StartDate, sizeof Wheels128StartDate, WheelsSetDate },
};
