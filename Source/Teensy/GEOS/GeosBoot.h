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
#define GEOS128_BANK_1_IO    0x7e     // MMU: RAM bank 1 under the I/O area
#define GEOS128_BANK_0_IO    0x3e
#define GEOS_AUTO_EXEC       14
#define GEOS_SYSTEM_FILE     4
#define GEOS_CONFIG_NAME     "CONFIG"
#define GEOS_VLIR            1
#define GEOS_PROBE_RECORD    0
#define GEOS_DRIVER_RECORD   4
#define GEOS_TR_RECORD       6
#define GEOS_CONFIGURE_CODE_MAX 0x1000
#define GEOS_INDEX_ENTRY(Record) (2 + 2 * (Record))
#define GEOS_BASIC_START     0x0801
#define GEOS_MEMORY_END      0x10000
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

// Code that goes into CONFIGURE's record 0, and how the stock code it replaces starts
struct GeosCodeRun
{
   uint16_t At;
   uint8_t Size;
   const uint8_t *Code;
   uint8_t StockSize;
   const uint8_t *Stock;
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

// A jump slot Wheels has no routine for
static const uint8_t GeosEmptySlot[] = { 0xea, 0xea, 0x60 };

FLASHMEM static bool GeosIsJumpSlot(const uint8_t *Slot)
{
   if (!memcmp(Slot, GeosEmptySlot, sizeof GeosEmptySlot)) return true;
   return Slot[0] == GEOS_JUMP_OPCODE && GeosInDriverArea(GeosWord(Slot + 1));
}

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
      if (!GeosIsJumpSlot(At + GEOS_JUMP_SLOTS + 3 * i)) return false;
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

// The TR's driver code, moved to run at Start in Driver
FLASHMEM static void GeosPlaceCode(uint8_t *Driver, uint16_t Start, const struct GeosDiskDriver *With)
{
   uint8_t *Code = Driver + (Start - GEOS_DRIVER_AREA);

   memcpy(Code, With->Code, With->Size);
   for (uint16_t i = 0; i < With->RelocationCount; i++)
   {
      uint8_t *Word = Code + With->Relocations[i];
      GeosPutWord(Word, GeosWord(Word) + Start - With->Base);
   }
}

// The TR's driver goes over the stock driver's code from InitForIO up to ReadBlock, provided no vector or jump slot
// it leaves alone points there, and every vector it implements is pointed at its own routines. Replaced routines
// outside that run stay where they are, unused: GEOS 128 keeps NewDisk after ReadBlock.
FLASHMEM static bool GeosReplaceTransport(uint8_t *Driver, const struct GeosDiskDriver *With)
{
   uint16_t Start = GeosWord(Driver + 2 * VecInitForIO), End = GeosWord(Driver + 2 * VecReadBlock);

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
   GeosPlaceCode(Driver, Start, With);
   for (int i = 0; i < VecCount; i++) GeosPutWord(Driver + 2 * i, Start + With->Entries[i]);
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpSendTSBytes + 1, Start + With->Entries[EntrySendTSBytes]);
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpGetDOSError + 1, Start + With->Entries[EntryGetDOSError]);
   GeosPutWord(Driver + GEOS_JUMP_SLOTS + 3 * JumpReadLink + 1, Start + With->Entries[EntryReadLink]);
   return true;
}

// What firmware 0.9.1 put over CONFIGURE's drive detection: a 1581 at device 8, and no other drive
static const uint8_t GeosOldProbe[] PROGMEM = { 0xa9, 0x00, 0xae, 0x89, 0x84, 0xe0, 0x08, 0xd0, 0x02, 0xa9, 0x03, 0x60 };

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

// A file's bytes along its sector chain from Track/Sector; What names it in a refusal
FLASHMEM static bool GeosReadChain(struct GeosDisk *Disk, uint8_t Track, uint8_t Sector, const char *What, uint8_t *Out,
                                   uint32_t Capacity, uint32_t *Length)
{
   d64_entry_t Start = { 0 };
   d64_file_t File;
   int Read;

   Start.track = Track;
   Start.sector = Sector;
   d64_file_open(&Disk->Image, &Start, &File);
   Read = d64_file_read(&Disk->Image, &File, Out, Capacity);
   if (Read < 0 && !Disk->Error[0]) snprintf(Disk->Error, sizeof Disk->Error, PSTR("%s's chain is broken"), What);
   if (Read < 0) return false;
   if (!d64_file_eof(&File))
   {
      snprintf(Disk->Error, sizeof Disk->Error, PSTR("%s is too large"), What);
      return false;
   }
   *Length = (uint32_t)Read;
   return true;
}

// Writes Data over the bytes a chain's block holds, and leaves the block in Block
FLASHMEM static bool GeosRewriteBlock(struct GeosDisk *Disk, uint8_t Track, uint8_t Sector, const uint8_t *Data, uint8_t *Block)
{
   if (d64_block_read(&Disk->Image, Track, Sector, Block)) return GeosFailed(Disk, PSTR("the image could not be read"));
   memcpy(Block + 2, Data, GeosBytesInBlock(Block));
   if (d64_block_write(&Disk->Image, Track, Sector, Block)) return GeosFailed(Disk, PSTR("the image could not be written"));
   return true;
}

// Writes Data back over the chain GeosReadChain read it from. The first block goes last: GeosIsTRDriver goes by it, so
// a driver whose write is cut short is still taken for the one it was.
FLASHMEM static bool GeosRewriteChain(struct GeosDisk *Disk, uint8_t Track, uint8_t Sector, const uint8_t *Data)
{
   uint8_t Block[GEOS_SECTOR_SIZE];

   if (d64_block_read(&Disk->Image, Track, Sector, Block)) return GeosFailed(Disk, PSTR("the image could not be read"));
   for (uint32_t Done = GEOS_DATA_PER_BLOCK; Block[0]; Done += GEOS_DATA_PER_BLOCK)
   {
      if (!GeosRewriteBlock(Disk, Block[0], Block[1], Data + Done, Block)) return false;
   }
   return GeosRewriteBlock(Disk, Track, Sector, Data, Block);
}

// A file's bytes, found by name in the directory and followed along its sector chain
FLASHMEM static bool GeosReadFile(struct GeosDisk *Disk, const char *Name, uint8_t *Out, uint32_t Capacity, uint32_t *Length)
{
   d64_entry_t Entry;
   int Found;

   if (!GeosCheckDisk(Disk)) return false;
   Found = d64_find(&Disk->Image, Name, &Entry);
   if (Found < 0) return GeosFailed(Disk, PSTR("the image could not be read"));
   if (!Found) return GeosFail(Disk, PSTR("the boot file is not on the disk"));
   return GeosReadChain(Disk, Entry.track, Entry.sector, PSTR("the boot file"), Out, Capacity, Length);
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

// A chain of its own for Data, on sectors GeosSetUpConfigure has made sure are free
FLASHMEM static bool GeosAddChain(struct GeosDisk *Disk, const uint8_t *Data, uint32_t Length, uint8_t *FirstTrack, uint8_t *FirstSector)
{
   uint8_t Block[GEOS_SECTOR_SIZE], Track = *FirstTrack, Sector = *FirstSector, NextTrack, NextSector;

   if (d64_alloc_next(&Disk->Image, &Track, &Sector)) return GeosFailed(Disk, PSTR("the image could not be written"));
   *FirstTrack = Track;
   *FirstSector = Sector;
   for (uint32_t Done = 0; Done < Length; Done += GEOS_DATA_PER_BLOCK, Track = NextTrack, Sector = NextSector)
   {
      uint32_t Left = Length - Done, Used = Left < GEOS_DATA_PER_BLOCK ? Left : GEOS_DATA_PER_BLOCK;

      NextTrack = Track;
      NextSector = Sector;
      if (Left > Used && d64_alloc_next(&Disk->Image, &NextTrack, &NextSector)) return GeosFailed(Disk, PSTR("the image could not be written"));
      memset(Block, 0, sizeof Block);
      Block[0] = Left > Used ? NextTrack : 0;
      Block[1] = Left > Used ? NextSector : Used + 1;
      memcpy(Block + 2, Data + Done, Used);
      if (d64_block_write(&Disk->Image, Track, Sector, Block)) return GeosFailed(Disk, PSTR("the image could not be written"));
   }
   return true;
}

FLASHMEM static bool GeosHolds(const uint8_t *Body, uint32_t Length, uint32_t At, const uint8_t *Bytes, uint32_t Size)
{
   return At + Size <= Length && !memcmp(Body + At, Bytes, Size);
}

// Whether a CONFIGURE's record 0 is the stock one with each run of code either still stock or already the TR's
FLASHMEM static bool GeosKnowsConfigure(const struct GeosTarget *Target, const uint8_t *Code, uint32_t Length, bool *OldProbe)
{
   *OldProbe = GeosHolds(Code, Length, Target->ConfigureRuns[0].At, GeosOldProbe, sizeof GeosOldProbe);
   for (uint8_t i = 0; i < Target->ConfigureRunCount; i++)
   {
      const struct GeosCodeRun *Run = &Target->ConfigureRuns[i];
      if (Run->At + Run->Size > Length) return false;
      if (i == 0 && *OldProbe) continue;
      // A write cut short can end inside a run, so the TR's code is told by its start, as the stock code is
      const uint8_t StartSize = Run->Size < Run->StockSize ? Run->Size : Run->StockSize;
      if (!GeosHolds(Code, Length, Run->At, Run->Stock, Run->StockSize) && !GeosHolds(Code, Length, Run->At, Run->Code, StartSize)) return false;
   }
   return true;
}

// The TR's driver has one routine for both vectors, where a stock disk drive's has two
FLASHMEM static bool GeosIsTRDriver(const uint8_t *Driver)
{
   return GeosWord(Driver + 2 * VecExitTurbo) == GeosWord(Driver + 2 * VecPurgeTurbo);
}

// CONFIGURE's record 4, if it holds a disk driver whose code the TR's can go over
FLASHMEM static bool GeosReadConfigureDriver(struct GeosDisk *Disk, const uint8_t *Index, uint8_t *Out, uint32_t Capacity,
                                             uint32_t *Length, bool *IsDriver)
{
   const uint8_t *First = Index + GEOS_INDEX_ENTRY(GEOS_DRIVER_RECORD);
   uint16_t ReadBlock;

   *IsDriver = false;
   if (!First[0]) return true;
   if (!GeosReadChain(Disk, First[0], First[1], Disk->Target->ConfigureName, Out, Capacity, Length)) return false;
   if (*Length <= GEOS_TYPE_BYTE || *Length > GEOS_DRIVER_SIZE || !GeosIsDriverAt(Out)) return true;
   ReadBlock = GeosWord(Out + 2 * VecReadBlock);
   *IsDriver = ReadBlock >= GEOS_DRIVER_AREA && ReadBlock <= GEOS_DRIVER_AREA + *Length;
   return true;
}

// The stock 1581 driver from the disk the copy was made from, for a copy that firmware 0.9.1 put the TR's driver over
FLASHMEM static bool GeosOriginalDriver(struct GeosDisk *Original, uint8_t *Out, uint32_t Length)
{
   uint8_t Index[GEOS_SECTOR_SIZE];
   uint32_t Found;
   d64_entry_t Entry;
   bool IsDriver;

   if (!Original || !GeosCheckDisk(Original) || d64_find(&Original->Image, Original->Target->ConfigureName, &Entry) != 1) return false;
   if (d64_block_read(&Original->Image, Entry.track, Entry.sector, Index)) return false;
   return GeosReadConfigureDriver(Original, Index, Out, GEOS_DRIVER_SIZE, &Found, &IsDriver) && IsDriver && Found == Length &&
          !GeosIsTRDriver(Out);
}

FLASHMEM static bool GeosRewriteIfChanged(struct GeosDisk *Disk, const uint8_t *First, const uint8_t *Now, const uint8_t *Wanted,
                                          uint32_t Length, bool *Changed)
{
   if (!memcmp(Now, Wanted, Length)) return true;
   *Changed = true;
   return GeosRewriteChain(Disk, First[0], First[1], Wanted);
}

// Makes CONFIGURE's record 6 the TR's driver, Wanted, adding the record if there is none. Done stays false, and
// nothing is written, when the disk has no room or a record 6 that is not the TR's.
FLASHMEM static bool GeosSetTRRecord(struct GeosDisk *Disk, const d64_entry_t *Entry, uint8_t *Index, uint8_t *Slot,
                                     const uint8_t *Wanted, uint32_t Length, uint8_t *Scratch, uint32_t Capacity, bool *Changed, bool *Done)
{
   uint8_t *First = Index + GEOS_INDEX_ENTRY(GEOS_TR_RECORD);
   const uint32_t Blocks = (Length + GEOS_DATA_PER_BLOCK - 1) / GEOS_DATA_PER_BLOCK;
   uint32_t Found;
   uint16_t FileBlocks;
   int Free;

   *Done = false;
   if (First[0])
   {
      if (!GeosReadChain(Disk, First[0], First[1], Disk->Target->ConfigureName, Scratch, Capacity, &Found)) return false;
      if (Found != Length || !GeosIsDriverAt(Scratch) || !GeosIsTRDriver(Scratch)) return true;
      return *Done = GeosRewriteIfChanged(Disk, First, Scratch, Wanted, Length, Changed);
   }
   Free = d64_blocks_allocatable(&Disk->Image);
   if (Free < 0) return GeosFailed(Disk, PSTR("the image could not be read"));
   if (First[1] || (uint32_t)Free < Blocks) return true;
   First[0] = Entry->track;
   First[1] = Entry->sector;
   if (!GeosAddChain(Disk, Wanted, Length, &First[0], &First[1])) return false;
   if (d64_block_write(&Disk->Image, Entry->track, Entry->sector, Index)) return GeosFailed(Disk, PSTR("the image could not be written"));
   FileBlocks = GeosWord(Slot + SlotBlocks) + Blocks;
   GeosPutWord(Slot + SlotBlocks, FileBlocks);
   return *Changed = *Done = true;
}

// Sets up the target's stock CONFIGURE: record 6 gets the TR's driver, record 4 keeps or gets back the stock 1581
// driver, and the code in record 0 installs the TR's for the TR's drive alone and asks the bus about the others.
// Record 0 goes last, so a write cut short leaves code that asks for no record 6. Ours is false for any other
// CONFIGURE, which stays as it was; one from firmware 0.9.1 that cannot be brought up to date still runs as it did,
// unless an earlier try was cut short.
FLASHMEM static bool GeosSetUpConfigure(struct GeosDisk *Disk, struct GeosDisk *Original, const d64_entry_t *Entry, uint8_t *Slot,
                                        uint8_t *Scratch, uint32_t Capacity, bool *Ours, bool *Changed)
{
   const struct GeosTarget *Target = Disk->Target;
   const char *Name = Target->ConfigureName;
   uint8_t Index[GEOS_SECTOR_SIZE], *First, *Code, *Wanted, *Stock, *TRDriver, *Driver, *Free;
   uint32_t CodeLength, DriverLength;
   bool OldProbe, IsDriver, Done, RunsAsItIs;

   *Ours = false;
   if (Slot[SlotStructure] != GEOS_VLIR || strcmp(Entry->name, Name)) return true;
   if (d64_block_read(&Disk->Image, Entry->track, Entry->sector, Index)) return GeosFailed(Disk, PSTR("the image could not be read"));
   First = Index + GEOS_INDEX_ENTRY(GEOS_PROBE_RECORD);
   if (!First[0]) return true;
   Code = Scratch;
   if (!GeosReadChain(Disk, First[0], First[1], Name, Code, Capacity, &CodeLength)) return false;
   if (CodeLength > GEOS_CONFIGURE_CODE_MAX || !GeosKnowsConfigure(Target, Code, CodeLength, &OldProbe)) return true;

   Wanted = Code + CodeLength;
   Stock = Wanted + CodeLength;
   TRDriver = Stock + GEOS_DRIVER_SIZE;
   Driver = TRDriver + GEOS_DRIVER_SIZE;
   Free = Driver + GEOS_DRIVER_SIZE;
   if (!GeosReadConfigureDriver(Disk, Index, Driver, Capacity - (Driver - Scratch), &DriverLength, &IsDriver)) return false;
   if (!IsDriver) return true;
   // With a record 6 beside the old probe, an upgrade was cut short, and record 4 may be part one driver, part the other
   RunsAsItIs = OldProbe && GeosIsTRDriver(Driver) && !Index[GEOS_INDEX_ENTRY(GEOS_TR_RECORD)];
   memcpy(Stock, Driver, DriverLength);
   if (GeosIsTRDriver(Driver) && !GeosOriginalDriver(Original, Stock, DriverLength))
   {
      *Ours = RunsAsItIs;
      return true;
   }
   memcpy(TRDriver, Stock, DriverLength);
   if (!GeosReplaceTransport(TRDriver, Target->DiskDriver)) return true;

   if (!GeosSetTRRecord(Disk, Entry, Index, Slot, TRDriver, DriverLength, Free, Capacity - (Free - Scratch), Changed, &Done)) return false;
   if (!Done)
   {
      *Ours = RunsAsItIs;
      return true;
   }
   if (!GeosRewriteIfChanged(Disk, Index + GEOS_INDEX_ENTRY(GEOS_DRIVER_RECORD), Driver, Stock, DriverLength, Changed)) return false;
   memcpy(Wanted, Code, CodeLength);
   for (uint8_t i = 0; i < Target->ConfigureRunCount; i++)
   {
      GeosCopyFromFlash(Wanted + Target->ConfigureRuns[i].At, Target->ConfigureRuns[i].Code, Target->ConfigureRuns[i].Size);
   }
   return *Ours = GeosRewriteIfChanged(Disk, First, Code, Wanted, CodeLength, Changed);
}

// Has GEOS's stock CONFIGURE run at start-up, set up for the TR, and every other configuration file stop being
// auto-executed, since it would look for a disk drive where the TR is. Original is the disk this one was copied
// from, or NULL. Scratch holds CONFIGURE's records meanwhile.
FLASHMEM static bool GeosPrepareConfigure(struct GeosDisk *Disk, struct GeosDisk *Original, uint8_t *Scratch, uint32_t Capacity, bool *Changed)
{
   d64_dir_t Dir;
   d64_entry_t Entry;
   int Result;

   *Changed = false;
   if (!GeosCheckDisk(Disk)) return false;
   if (d64_dir_first(&Disk->Image, &Dir)) return GeosFailed(Disk, PSTR("the image could not be read"));
   while ((Result = d64_dir_next(&Disk->Image, &Dir, &Entry)) > 0)
   {
      uint8_t *Slot = Dir.buf + Entry.dir_slot * GEOS_DIR_ENTRY_SIZE, Type = Slot[SlotGeosType], Before[GEOS_DIR_ENTRY_SIZE];
      bool Ours;
      if (!(Slot[SlotType] & CBM_TYPE_MASK)) continue;
      if (Type != GEOS_AUTO_EXEC && Type != GEOS_SYSTEM_FILE) continue;
      if (!GeosNameContains(Slot + SlotName, GEOS_CONFIG_NAME)) continue;
      memcpy(Before, Slot, sizeof Before);
      if (!GeosSetUpConfigure(Disk, Original, &Entry, Slot, Scratch, Capacity, &Ours, Changed)) return false;
      Slot[SlotGeosType] = Ours ? GEOS_AUTO_EXEC : GEOS_SYSTEM_FILE;
      if (!memcmp(Before, Slot, sizeof Before)) continue;
      if (d64_block_write(&Disk->Image, Entry.dir_t, Entry.dir_s, Dir.buf)) return GeosFailed(Disk, PSTR("the image could not be written"));
      *Changed = true;
   }
   return Result == 0 || GeosFailed(Disk, PSTR("the image could not be read"));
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

static const struct GeosClockRun Geos128ClockRuns[] PROGMEM = { { Geos128StartUp, sizeof Geos128StartUp, Geos128SetClock } };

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

FLASHMEM static bool GeosPlaceDriver(struct GeosDisk *Disk, uint8_t *Image, uint32_t Length, uint32_t Capacity)
{
   int32_t Driver = GeosFindDriver(Image + 2, Length - 2);

   (void)Capacity;
   if (Driver >= 0 && GeosReplaceTransport(Image + 2 + Driver, Disk->Target->DiskDriver)) return true;
   return GeosFail(Disk, PSTR("the boot file's disk driver is not one the TR can replace"));
}

// The boot file as GEOS starts from it, load address first: the disk driver's transport replaced, any reset key
// broken, and the clock set to Now where the start-up code is one the target knows
FLASHMEM static inline bool GeosBuildBootImage(struct GeosDisk *Disk, const struct GeosDate *Now, uint8_t *Out, uint32_t Capacity,
                                      uint32_t *Length, bool *ClockSet)
{
   const struct GeosTarget *Target = Disk->Target;

   if (!Target->BootFile) return GeosFail(Disk, PSTR("this version has no boot file to start from"));
   if (!GeosReadFile(Disk, Target->BootFile, Out, Capacity, Length)) return false;
   if (*Length < 2 + GEOS_DRIVER_SIZE) return GeosFail(Disk, PSTR("the boot file is too short"));
   if (!Target->PlaceDriver(Disk, Out, *Length, Capacity)) return false;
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
   GeosPutWord(Roml + GEOS128_BOOT_PARAMS + 6, Disk->Target->BootMemory);
   for (size_t i = 0; i < sizeof Geos128BootPageAt / sizeof Geos128BootPageAt[0]; i++) Roml[Geos128BootPageAt[i]] = RegsPage;
   *Image = File + 2;
   *ImageSize = Length - 2;
   return true;
}
