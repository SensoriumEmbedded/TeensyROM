// SPDX-License-Identifier: MIT
// What launching a GEOS boot disk from the TR needs of its image: the boot file with the disk driver swapped for
// the TR's, and the disk's own auto-configuration kept from probing a drive that is not there.
#pragma once
#include "Geos128Boot.h"
#include "GeosDiskPatch.h"

#define GEOS_DRIVER_AREA     0x9000
#define GEOS_DRIVER_SIZE     0xd80
#define GEOS_VECTOR_WORDS    24
#define GEOS_JUMP_SLOTS      0x30
#define GEOS_JUMP_COUNT      10
#define GEOS_TYPE_BYTE       0x4e
#define GEOS_JUMP_OPCODE     0x4c
#define GEOS_AUTO_EXEC       14
#define GEOS_SYSTEM_FILE     4
#define GEOS_CONFIG_NAME     "CONFIG"
#define GEOS_VLIR            1
#define GEOS_PROBE_RECORD    0
#define GEOS_DRIVER_RECORD   4
#define GEOS_BASIC_START     0x0801
#define GEOS_MEMORY_END      0x10000
#define GEOS_MAX_FILE_BLOCKS 3200
#define GEOS_DEVICE_8        8
#define GEOS128_SHARED_RAM_END 0x2000   // the C128 boot ROM's loader runs in the RAM below, which both banks share
#define GEOS128_IO_START       0xd000   // and writes bank 1 with I/O mapped in from here up
// The block device's page: beside GeoRAM, or beside the REU, whose registers repeat across $DF00-$DFFF
#define GEOS_REGS_BESIDE_GEORAM 0xdf
#define GEOS_REGS_BESIDE_REU    0xde

enum GeosDriverVector { VecInitForIO, VecDoneWithIO, VecExitTurbo, VecPurgeTurbo, VecEnterTurbo, VecChangeDiskDevice,
                        VecNewDisk, VecReadBlock, VecWriteBlock, VecVerWriteBlock, VecCount = 10 };
enum GeosDriverJump { JumpSendTSBytes = 6, JumpGetDOSError = 7, JumpReadLink = 9 };
enum TRDriverEntry { EntrySendTSBytes = 10, EntryGetDOSError, EntryReadLink };

// A TR disk driver as tools/geos/trdrive.py emits it: code assembled at Base, the offsets of the words that hold
// addresses inside it, and the offsets of its routines in TRDriverEntry order
struct GeosDiskDriver
{
   const uint8_t *Code;
   uint16_t Size, Base;
   const uint16_t *Relocations;
   uint16_t RelocationCount;
   const uint16_t *Entries;
};

static uint16_t GeosWord(const uint8_t *At) { return At[0] | At[1] << 8; }

static void GeosPutWord(uint8_t *At, uint16_t Value)
{
   At[0] = Value & 0xff;
   At[1] = Value >> 8;
}

// GCC turns a memcpy of a whole const array it can see into a copy of the array in .rodata, which is DTCM
static inline void GeosCopyFromFlash(uint8_t *To, const uint8_t *From, size_t Size)
{
   __asm__("" : "+r"(From));
   memcpy(To, From, Size);
}

static bool GeosInDriverArea(uint16_t Address) { return Address >= GEOS_DRIVER_AREA && Address < GEOS_DRIVER_AREA + GEOS_DRIVER_SIZE; }

// Whether a stock disk driver's tables start here: the vectors and the jump slots all point into the driver, and
// the type byte names a 1541, 1571 or 1581
FLASHMEM static bool GeosIsDriverAt(const uint8_t *At)
{
   uint8_t Type = At[GEOS_TYPE_BYTE];

   for (int i = 0; i < GEOS_VECTOR_WORDS; i++)
   {
      if (!GeosInDriverArea(GeosWord(At + 2 * i))) return false;
   }
   for (int i = 0; i < GEOS_JUMP_COUNT; i++)
   {
      const uint8_t *Slot = At + GEOS_JUMP_SLOTS + 3 * i;
      if (Slot[0] != GEOS_JUMP_OPCODE || !GeosInDriverArea(GeosWord(Slot + 1))) return false;
   }
   return Type >= 1 && Type <= 3;
}

// Offset of the stock driver's image in a boot file, or -1
static int32_t GeosFindDriver(const uint8_t *Data, uint32_t Size)
{
   for (uint32_t At = 0; At + GEOS_DRIVER_SIZE <= Size; At++)
   {
      if (GeosIsDriverAt(Data + At)) return At;
   }
   return -1;
}

// The TR's driver goes over the stock driver's code from InitForIO up to ReadBlock, provided no vector or jump slot
// it leaves alone points there, and every vector it implements is pointed at its own routines. Replaced routines
// outside that run stay where they are, unused: GEOS 128 keeps NewDisk after ReadBlock.
FLASHMEM static bool GeosReplaceTransport(uint8_t *Driver, const struct GeosDiskDriver *With)
{
   uint16_t Start = GeosWord(Driver + 2 * VecInitForIO), End = GeosWord(Driver + 2 * VecReadBlock);
   uint8_t *Code = Driver + (Start - GEOS_DRIVER_AREA);

   if (End <= Start || (size_t)(End - Start) < With->Size) return false;
   for (int i = VecCount; i < GEOS_VECTOR_WORDS; i++)
   {
      uint16_t Other = GeosWord(Driver + 2 * i);
      if (Other >= Start && Other < End) return false;
   }
   for (int i = 0; i < GEOS_JUMP_COUNT; i++)
   {
      uint16_t Target = GeosWord(Driver + GEOS_JUMP_SLOTS + 3 * i + 1);
      bool Repointed = i == JumpSendTSBytes || i == JumpGetDOSError || i == JumpReadLink;
      if (!Repointed && Target >= Start && Target < End) return false;
   }
   memcpy(Code, With->Code, With->Size);
   for (uint16_t i = 0; i < With->RelocationCount; i++)
   {
      uint8_t *Word = Code + With->Relocations[i];
      GeosPutWord(Word, GeosWord(Word) + Start - With->Base);
   }
   for (int i = 0; i < VecCount; i++) GeosPutWord(Driver + 2 * i, Start + With->Entries[i]);
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpSendTSBytes + 1, Start + With->Entries[EntrySendTSBytes]);
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpGetDOSError + 1, Start + With->Entries[EntryGetDOSError]);
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpReadLink + 1, Start + With->Entries[EntryReadLink]);
   return true;
}

// CONFIGURE's drive-type probe, which asks each IEC device what drive it is
static const uint8_t GeosStockProbe[] PROGMEM = { 0xa9, 0xe5, 0x85, 0x03, 0xa9, 0x80, 0x85, 0x02, 0x20 };
// What the TR puts over it: drive A, at device 8, is a 1581, and no other drive is there
static const uint8_t GeosTRProbe[] PROGMEM = { 0xa9, 0x00, 0xae, 0x89, 0x84, 0xe0, 0x08, 0xd0, 0x02, 0xa9, 0x03, 0x60 };

// Finds Pattern once in Body; NULL when it is absent or ambiguous
FLASHMEM static uint8_t *GeosFindOnce(uint8_t *Body, uint32_t Length, const uint8_t *Pattern, uint32_t Size)
{
   uint8_t *Found = NULL;

   for (uint32_t i = 0; i + Size <= Length; i++)
   {
      if (memcmp(Body + i, Pattern, Size)) continue;
      if (Found) return NULL;
      Found = Body + i;
   }
   return Found;
}

FLASHMEM static uint32_t GeosBytesInBlock(const uint8_t *Block) { return Block[0] ? GEOS_DATA_PER_BLOCK : (Block[1] > 1 ? Block[1] - 1 : 0); }

// A file's bytes along its sector chain from At; What names it in a refusal
FLASHMEM static bool GeosReadChain(struct GeosDisk *Disk, struct GeosTS At, const char *What, uint8_t *Out,
                                   uint32_t Capacity, uint32_t *Length)
{
   uint8_t Block[GEOS_SECTOR_SIZE];

   *Length = 0;
   for (int Blocks = 0; At.Track; Blocks++)
   {
      uint32_t Used;
      if (Blocks > GEOS_MAX_FILE_BLOCKS || At.Track > Disk->Format->Tracks)
      {
         snprintf(Disk->Error, sizeof Disk->Error, PSTR("%s's chain is broken"), What);
         return false;
      }
      if (!GeosReadTS(Disk, At.Track, At.Sector, Block)) return false;
      Used = GeosBytesInBlock(Block);
      if (*Length + Used > Capacity)
      {
         snprintf(Disk->Error, sizeof Disk->Error, PSTR("%s is too large"), What);
         return false;
      }
      memcpy(Out + *Length, Block + 2, Used);
      *Length += Used;
      At = (struct GeosTS){ Block[0], Block[1] };
   }
   return true;
}

// Writes Data back over the chain GeosReadChain read it from
FLASHMEM static bool GeosRewriteChain(struct GeosDisk *Disk, struct GeosTS At, const uint8_t *Data)
{
   uint8_t Block[GEOS_SECTOR_SIZE];

   for (uint32_t Done = 0; At.Track; Done += GEOS_DATA_PER_BLOCK)
   {
      if (!GeosReadTS(Disk, At.Track, At.Sector, Block)) return false;
      memcpy(Block + 2, Data + Done, GeosBytesInBlock(Block));
      if (!GeosWriteTS(Disk, At.Track, At.Sector, Block)) return false;
      At = (struct GeosTS){ Block[0], Block[1] };
   }
   return true;
}

// A file's bytes, found by name in the directory and followed along its sector chain
FLASHMEM static bool GeosReadFile(struct GeosDisk *Disk, const char *Name, uint8_t *Out, uint32_t Capacity, uint32_t *Length)
{
   struct GeosTS Chain[GEOS_MAX_DIR_SECTORS], At = { 0, 0 };
   uint8_t Block[GEOS_SECTOR_SIZE];
   struct GeosDirScan Scan;
   int Count;

   if (!GeosReadDirectory(Disk, Chain, &Count, &Scan)) return false;
   for (int i = 0; i < Count && !At.Track; i++)
   {
      if (!GeosReadTS(Disk, Chain[i].Track, Chain[i].Sector, Block)) return false;
      for (int e = 0; e < GEOS_ENTRIES_PER_DIR; e++)
      {
         const uint8_t *Slot = Block + e * GEOS_DIR_ENTRY_SIZE;
         if (!(Slot[SlotType] & CBM_TYPE_MASK) || !GeosSlotNamed(Slot, Name)) continue;
         At = (struct GeosTS){ Slot[SlotFirst], Slot[SlotFirst + 1] };
         break;
      }
   }
   if (!At.Track) return GeosFail(Disk, PSTR("the boot file is not on the disk"));
   return GeosReadChain(Disk, At, PSTR("the boot file"), Out, Capacity, Length);
}

static bool GeosNameContains(const uint8_t *Name, const char *Part)
{
   size_t Length = strlen(Part);

   for (size_t i = 0; i + Length <= GEOS_NAME_SIZE; i++)
   {
      if (!memcmp(Name + i, Part, Length)) return true;
   }
   return false;
}

// Whether Slot is the target's stock CONFIGURE, set up for the TR now or before: its probe answers what the TR has
// and the 1581 driver it installs for drive A is the TR's. The driver goes first, so a write cut short leaves the
// stock probe, and next time the driver no longer looks stock and the file is put aside instead.
FLASHMEM static bool GeosSetUpConfigure(struct GeosDisk *Disk, const uint8_t *Slot, uint8_t *Scratch, uint32_t Capacity,
                                        bool *Ours, bool *Changed)
{
   const char *Name = Disk->Target->ConfigureName;
   uint8_t Index[GEOS_SECTOR_SIZE], *Driver, *At;
   struct GeosTS Probe, Driven;
   uint32_t ProbeLength, DriverLength;
   uint16_t ReadBlock;

   *Ours = false;
   if (Slot[SlotStructure] != GEOS_VLIR || !GeosSlotNamed(Slot, Name)) return true;
   if (!GeosReadTS(Disk, Slot[SlotFirst], Slot[SlotFirst + 1], Index)) return false;
   Probe = (struct GeosTS){ Index[2 + 2 * GEOS_PROBE_RECORD], Index[3 + 2 * GEOS_PROBE_RECORD] };
   Driven = (struct GeosTS){ Index[2 + 2 * GEOS_DRIVER_RECORD], Index[3 + 2 * GEOS_DRIVER_RECORD] };
   if (!Probe.Track || !Driven.Track) return true;
   if (!GeosReadChain(Disk, Probe, Name, Scratch, Capacity, &ProbeLength)) return false;
   if (GeosFindOnce(Scratch, ProbeLength, GeosTRProbe, sizeof GeosTRProbe)) return *Ours = true;
   At = GeosFindOnce(Scratch, ProbeLength, GeosStockProbe, sizeof GeosStockProbe);
   if (!At || At + sizeof GeosTRProbe > Scratch + ProbeLength) return true;

   Driver = Scratch + ProbeLength;
   if (!GeosReadChain(Disk, Driven, Name, Driver, Capacity - ProbeLength, &DriverLength)) return false;
   if (DriverLength <= GEOS_TYPE_BYTE || !GeosIsDriverAt(Driver)) return true;
   ReadBlock = GeosWord(Driver + 2 * VecReadBlock);
   if (ReadBlock < GEOS_DRIVER_AREA || ReadBlock > GEOS_DRIVER_AREA + DriverLength) return true;
   if (!GeosReplaceTransport(Driver, Disk->Target->DiskDriver)) return true;
   GeosCopyFromFlash(At, GeosTRProbe, sizeof GeosTRProbe);
   if (!GeosRewriteChain(Disk, Driven, Driver) || !GeosRewriteChain(Disk, Probe, Scratch)) return false;
   *Changed = true;
   return *Ours = true;
}

// Keeps GEOS's configuration files from probing a drive that is not there: the stock CONFIGURE is set up to find
// the TR and run, and every other one stops being auto-executed. Scratch holds CONFIGURE's records meanwhile.
// Returns whether anything changed.
static inline bool GeosPrepareConfigure(struct GeosDisk *Disk, uint8_t *Scratch, uint32_t Capacity, bool *Changed)
{
   struct GeosTS Chain[GEOS_MAX_DIR_SECTORS];
   uint8_t Block[GEOS_SECTOR_SIZE];
   struct GeosDirScan Scan;
   int Count;

   *Changed = false;
   if (!GeosReadDirectory(Disk, Chain, &Count, &Scan)) return false;
   for (int i = 0; i < Count; i++)
   {
      bool Retyped = false;
      if (!GeosReadTS(Disk, Chain[i].Track, Chain[i].Sector, Block)) return false;
      for (int e = 0; e < GEOS_ENTRIES_PER_DIR; e++)
      {
         uint8_t *Slot = Block + e * GEOS_DIR_ENTRY_SIZE, Type = Slot[SlotGeosType];
         bool Ours;
         if (!(Slot[SlotType] & CBM_TYPE_MASK)) continue;
         if (Type != GEOS_AUTO_EXEC && Type != GEOS_SYSTEM_FILE) continue;
         if (!GeosNameContains(Slot + SlotName, GEOS_CONFIG_NAME)) continue;
         if (!GeosSetUpConfigure(Disk, Slot, Scratch, Capacity, &Ours, Changed)) return false;
         Type = Ours ? GEOS_AUTO_EXEC : GEOS_SYSTEM_FILE;
         if (Slot[SlotGeosType] == Type) continue;
         Slot[SlotGeosType] = Type;
         Retyped = true;
      }
      if (!Retyped) continue;
      if (!GeosWriteTS(Disk, Chain[i].Track, Chain[i].Sector, Block)) return false;
      *Changed = true;
   }
   return true;
}

// BASIC "10 SYS 2061" and the stub it runs: the screen colors and drive 8 the stock GEOS start-up file sets, then
// the boot file's entry. The stock file would LOAD the boot file from the drive; here it arrives in the same PRG.
static const uint8_t GeosBasicLine[] = { 0x0b, 0x08, 0x0a, 0x00, 0x9e, '2', '0', '6', '1', 0x00, 0x00, 0x00 };
static const uint8_t GeosBootStub[] =
{
   0xa9, 0x0e, 0x8d, 0x20, 0xd0,    // lda #$0e : sta $d020
   0xa0, 0x06, 0x8c, 0x21, 0xd0,    // ldy #$06 : sty $d021
   0xa9, GEOS_DEVICE_8, 0x85, 0xba, // lda #8 : sta $ba
   0x4c, 0x00, 0x00,                // jmp entry
};

#define GEOS_PM_BIT     0x80

static uint8_t GeosBcd(uint8_t Value)
{
   return (Value / 10) << 4 | Value % 10;
}

// The hour byte that leaves CIA 1's TOD holding Hour: a 6526 flips AM/PM when hour 12 is written to it
static uint8_t GeosTodHour(uint8_t Hour)
{
   uint8_t Hour12 = Hour % 12 ? Hour % 12 : 12;
   bool Pm = (Hour >= 12) != (Hour12 == 12);

   return GeosBcd(Hour12) | (Pm ? GEOS_PM_BIT : 0);
}

// One run of a boot file's start-up code that sets the date or the time. It is found by its bytes, since the stock
// file fixes the values it sets, and Set makes it set Now instead without changing its length.
struct GeosClockRun
{
   const uint8_t *Pattern;
   uint8_t Size;
   void (*Set)(uint8_t *Run, const struct GeosDate *Now);
};

// Both GEOS versions start CIA 1's clock with the same code. Its alarm-bit clear keeps CRB's other bits, which leaves
// no room for the seconds, so the patched code stores the value GEOS's FirstInit gives CRB. GEOS 128 has run FirstInit
// by then and GEOS 64 runs it right after.
#define GEOS_START_CLOCK                                                              \
   0xad, 0x0f, 0xdc, 0x29, 0x7f, 0x8d, 0x0f, 0xdc, /* clear the alarm-set bit */      \
   0xa9, 0x81, 0x8d, 0x0b, 0xdc,                   /* hour 1 PM */                    \
   0xa9, 0x00, 0x8d, 0x0a, 0xdc,                   /* minute 0 */                     \
   0x8d, 0x09, 0xdc, 0x8d, 0x08, 0xdc              /* second and tenths 0; the tenths start the clock */
#define GEOS_FIRST_INIT_CRB 0x00

FLASHMEM static void GeosSetTime(uint8_t *Run, const struct GeosDate *Now)
{
   const uint8_t Time[] =
   {
      0xa9, GEOS_FIRST_INIT_CRB, 0x8d, 0x0f, 0xdc,
      0xa9, GeosTodHour(Now->Hour), 0x8d, 0x0b, 0xdc,
      0xa9, GeosBcd(Now->Minute), 0x8d, 0x0a, 0xdc,
      0xa9, GeosBcd(Now->Second), 0x8d, 0x09, 0xdc,
      0x8d, 0x08, 0xdc,                            // the tenths take the second's last digit
      0xea,
   };

   memcpy(Run, Time, sizeof Time);
}

static const uint8_t Geos64StartDate[] = { 0xa9, 0x17, 0x8d, 0x18, 0x85, 0xa9, 0x03, 0x8d, 0x17, 0x85, 0xa9, 0x5c, 0x8d, 0x16, 0x85 };
static const uint8_t Geos64StartClock[] = { GEOS_START_CLOCK };

FLASHMEM static void Geos64SetDate(uint8_t *Run, const struct GeosDate *Now)
{
   Run[1] = Now->Day;
   Run[6] = Now->Month;
   Run[11] = Now->Year;
}

static const struct GeosClockRun Geos64ClockRuns[] PROGMEM =
{
   { Geos64StartDate, sizeof Geos64StartDate, Geos64SetDate },
   { Geos64StartClock, sizeof Geos64StartClock, GeosSetTime },
};

// GEOS 128 sets the clock and then the date in one run
static const uint8_t Geos128StartUp[] =
{
   GEOS_START_CLOCK,
   0xa9, 0x5c, 0x8d, 0x16, 0x85,                   // year 92
   0xa9, 0x03, 0x8d, 0x17, 0x85,                   // month 3
   0xa9, 0x17, 0x8d, 0x18, 0x85,                   // day 23
};

FLASHMEM static void Geos128SetClock(uint8_t *Run, const struct GeosDate *Now)
{
   uint8_t *Date = Run + sizeof Geos64StartClock;

   GeosSetTime(Run, Now);
   Date[1] = Now->Year;
   Date[6] = Now->Month;
   Date[11] = Now->Day;
}

static const struct GeosClockRun Geos128ClockRuns[] = { { Geos128StartUp, sizeof Geos128StartUp, Geos128SetClock } };

// GDOS64 starts from GD.FBOOT, a PRG of its own. The run takes in the loop behind its clock code, whose lda #0 repeats
// a value A already has: the two bytes that the seconds need.
static const uint8_t Gdos64StartDate[] PROGMEM = { 0xa9, 0x16, 0x8d, 0x16, 0x85, 0xa9, 0x01, 0x8d, 0x17, 0x85, 0xa9, 0x01, 0x8d, 0x18, 0x85 };
static const uint8_t Gdos64StartClock[] PROGMEM =
{
   0xa9, 0x81, 0x8d, 0x0b, 0xdc,                   // hour 1 PM
   0xa9, 0x00, 0x8d, 0x0a, 0xdc,                   // minute 0
   0x8d, 0x09, 0xdc, 0x8d, 0x08, 0xdc,             // second and tenths 0; the tenths start the clock
   0xa9, 0x30, 0x85, 0x01,                         // IO out
   0xa2, 0x06, 0xa9, 0x00, 0x9d, 0xf1, 0x8f, 0xca, 0x10, 0xfa,
   0xa9, 0x00, 0x8d, 0xc5, 0x88,
};

FLASHMEM static void Gdos64SetDate(uint8_t *Run, const struct GeosDate *Now)
{
   Run[1] = Now->Year;
   Run[6] = Now->Month;
   Run[11] = Now->Day;
}

FLASHMEM static void Gdos64SetTime(uint8_t *Run, const struct GeosDate *Now)
{
   const uint8_t StartClock[sizeof Gdos64StartClock] =
   {
      0xa9, GeosTodHour(Now->Hour), 0x8d, 0x0b, 0xdc,
      0xa9, GeosBcd(Now->Minute), 0x8d, 0x0a, 0xdc,
      0xa9, GeosBcd(Now->Second), 0x8d, 0x09, 0xdc,
      0x8d, 0x08, 0xdc,                            // the tenths take the second's last digit
      0xa9, 0x30, 0x85, 0x01,
      0xa2, 0x06, 0xa9, 0x00, 0x9d, 0xf1, 0x8f, 0xca, 0x10, 0xfa,
      0x8d, 0xc5, 0x88,
   };

   memcpy(Run, StartClock, sizeof StartClock);
}

static const struct GeosClockRun Gdos64ClockRuns[] PROGMEM =
{
   { Gdos64StartDate, sizeof Gdos64StartDate, Gdos64SetDate },
   { Gdos64StartClock, sizeof Gdos64StartClock, Gdos64SetTime },
};

// Sets the date and time a GEOS starts with. Leaves the body as it is, and returns false, for a boot file whose
// start-up code does not have each of the runs
FLASHMEM static bool GeosSetClock(uint8_t *Body, uint32_t Length, const struct GeosClockRun *Runs, uint8_t RunCount,
                                  const struct GeosDate *Now)
{
   for (uint8_t i = 0; i < RunCount; i++)
   {
      if (!GeosFindOnce(Body, Length, Runs[i].Pattern, Runs[i].Size)) return false;
   }
   for (uint8_t i = 0; i < RunCount; i++)
   {
      Runs[i].Set(GeosFindOnce(Body, Length, Runs[i].Pattern, Runs[i].Size), Now);
   }
   return true;
}

// Any other PRG does not have the runs, so its name does not matter
FLASHMEM static inline bool Gdos64SetClock(uint8_t *Prg, uint32_t Length, const struct GeosDate *Now)
{
   return GeosSetClock(Prg, Length, Gdos64ClockRuns, sizeof Gdos64ClockRuns / sizeof Gdos64ClockRuns[0], Now);
}

// GEOS 128 leaves "CBM" and $03E4 in bank 1 at $FFF5, and the C128 kernal resumes there on every reset until the
// power goes off. The TR menu runs in C64 mode and overwrites $03E4, so the next C128 program would crash.
static const uint8_t GeosResetKey[] = { 'C', 'B', 'M', 0xe4, 0x03 };

static bool GeosBreakResetKey(struct GeosDisk *Disk, uint8_t *Image, uint32_t Length)
{
   uint16_t Key = Disk->Target->ResetKey, Load = GeosWord(Image);
   uint32_t At = 2 + (uint32_t)(Key - Load);

   if (!Key) return true;
   if (Key < Load || At + sizeof GeosResetKey > Length || memcmp(Image + At, GeosResetKey, sizeof GeosResetKey))
   {
      return GeosFail(Disk, PSTR("the boot file's reset key is not where this version keeps it"));
   }
   Image[At] = 0;
   return true;
}

// The boot file as GEOS starts from it, load address first: the disk driver's transport replaced, any reset key
// broken, and the clock set to Now where the start-up code is one the target knows
FLASHMEM static inline bool GeosBuildBootImage(struct GeosDisk *Disk, const struct GeosDate *Now, uint8_t *Out, uint32_t Capacity,
                                      uint32_t *Length, bool *ClockSet)
{
   const struct GeosTarget *Target = Disk->Target;
   int32_t Driver;

   if (!Target->BootFile) return GeosFail(Disk, PSTR("this version has no boot file to start from"));
   if (!GeosReadFile(Disk, Target->BootFile, Out, Capacity, Length)) return false;
   if (*Length < 2 + GEOS_DRIVER_SIZE) return GeosFail(Disk, PSTR("the boot file is too short"));
   Driver = GeosFindDriver(Out + 2, *Length - 2);
   if (Driver < 0 || !GeosReplaceTransport(Out + 2 + Driver, Target->DiskDriver))
   {
      return GeosFail(Disk, PSTR("the boot file's disk driver is not one the TR can replace"));
   }
   if (!GeosBreakResetKey(Disk, Out, *Length)) return false;
   *ClockSet = GeosSetClock(Out + 2, *Length - 2, Target->ClockRuns, Target->ClockRunCount, Now);
   return true;
}

// One PRG that starts GEOS 64: the boot image placed where its load address puts it, behind a BASIC line that
// jumps to the boot entry
static inline bool GeosBuildBootPrg(struct GeosDisk *Disk, const struct GeosDate *Now, uint8_t *Out, uint32_t Capacity,
                                    uint32_t *Length, bool *ClockSet)
{
   const uint32_t Prologue = 2 + sizeof GeosBasicLine + sizeof GeosBootStub;
   uint32_t ImageSize, BodySize, Load, Place;

   if (!GeosBuildBootImage(Disk, Now, Out, Capacity, &ImageSize, ClockSet)) return false;
   BodySize = ImageSize - 2;
   Load = GeosWord(Out);
   Place = 2 + Load - GEOS_BASIC_START;
   if (Load < GEOS_BASIC_START + Prologue - 2 || Place + BodySize > Capacity || Load + BodySize > GEOS_MEMORY_END) return GeosFail(Disk, PSTR("the boot file does not fit in memory"));

   memmove(Out + Place, Out + 2, BodySize);
   memset(Out, 0, Place);
   GeosPutWord(Out, GEOS_BASIC_START);
   memcpy(Out + 2, GeosBasicLine, sizeof GeosBasicLine);
   memcpy(Out + 2 + sizeof GeosBasicLine, GeosBootStub, sizeof GeosBootStub);
   GeosPutWord(Out + Prologue - 2, Disk->Target->BootEntry);
   *Length = Place + BodySize;
   return true;
}

// The C128 boot ROM, its ROML chip then its ROMH chip, followed by the boot image it pulls through BOOT a page at a
// time from the block device at RegsPage. Image and ImageSize say where that image starts, without its load address,
// for TRBlockMount.
static inline bool GeosBuildC128Boot(struct GeosDisk *Disk, const struct GeosDate *Now, uint8_t RegsPage, uint8_t *Out,
                                     uint32_t Capacity, const uint8_t **Image, uint32_t *ImageSize, bool *ClockSet)
{
   uint8_t *Roml = Out, *Romh = Out + GEOS128_BOOT_CHIP_SIZE, *File = Out + 2 * GEOS128_BOOT_CHIP_SIZE;
   uint32_t Length, Pages, Load;

   if (!GeosBuildBootImage(Disk, Now, File, Capacity - 2 * GEOS128_BOOT_CHIP_SIZE, &Length, ClockSet)) return false;
   Load = GeosWord(File);
   Pages = (Length - 2 + GEOS_SECTOR_SIZE - 1) / GEOS_SECTOR_SIZE;
   if (Load < GEOS128_SHARED_RAM_END || Load + Pages * GEOS_SECTOR_SIZE > GEOS128_IO_START)
   {
      return GeosFail(Disk, PSTR("the boot file does not fit in memory"));
   }

   memset(Out, 0, 2 * GEOS128_BOOT_CHIP_SIZE);
   GeosCopyFromFlash(Roml, Geos128BootRoml, sizeof Geos128BootRoml);
   GeosCopyFromFlash(Romh + GEOS128_BOOT_VECTORS, Geos128BootVectors, sizeof Geos128BootVectors);
   GeosPutWord(Roml + GEOS128_BOOT_PARAMS, Load);
   GeosPutWord(Roml + GEOS128_BOOT_PARAMS + 2, Pages);
   GeosPutWord(Roml + GEOS128_BOOT_PARAMS + 4, Disk->Target->BootEntry);
   for (size_t i = 0; i < sizeof Geos128BootPageAt / sizeof Geos128BootPageAt[0]; i++) Roml[Geos128BootPageAt[i]] = RegsPage;
   *Image = File + 2;
   *ImageSize = Length - 2;
   return true;
}
