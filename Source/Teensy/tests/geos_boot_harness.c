// SPDX-License-Identifier: MIT
// geos_boot_harness 64|128|wheels64|wheels128 IN.d81 OUT OUT.d81 [HOUR MINUTE SECOND]: builds the GEOS 64 boot PRG, or the GEOS 128 boot ROM
// and the boot image behind it, from the disk, sets up its CONFIGURE files, sets the clock to 2026-10-21 at
// that time (15:07:42 if not given), and writes both. Prints "changed=<0|1> clock=<0|1> mouse=<0|1>", the last whether
// the TR mouse driver on the disk was brought up to date, and for GEOS 128
// " boot=<offset>,<size>" where BOOT's image lies in OUT; exits 1 with the refusal on stderr. REGS_PAGE (hex) is the
// block device's page the GEOS 128 boot ROM is built for, beside GeoRAM if not set. ORIGINAL is the disk IN.d81 was
// copied from. With CUT_AFTER set, the power goes at the block write after that many: OUT.d81 is the disk as it was
// left, and the exit code is 3.
//
// geos_boot_harness gdos IN.prg OUT.prg HOUR MINUTE SECOND: sets the clock in a GDOS64 start program. Prints "clock=<0|1>".
#include <stdlib.h>

#include "../GEOS/GeosTargets.h"

#define MAX_IMAGE 822400
#define MAX_PRG   (128 * 1024)
#define POWER_CUT 3

static uint8_t Image[MAX_IMAGE + 1], OriginalImage[MAX_IMAGE + 1], Prg[MAX_PRG];
static size_t Size;
static const char *OutPath;
static long WritesLeft = -1;

static void SaveImage(void)
{
   FILE *File = fopen(OutPath, "wb");
   fwrite(Image, 1, Size, File);
   fclose(File);
}

// Like the SD card's file, a block past the image's end can be neither read nor written
static bool ReadBlock(void *Context, uint32_t Offset, uint8_t *Block)
{
   if (Offset + GEOS_SECTOR_SIZE > Size) return false;
   memcpy(Block, (uint8_t *)Context + Offset, GEOS_SECTOR_SIZE);
   return true;
}

static bool WriteBlock(void *Context, uint32_t Offset, const uint8_t *Block)
{
   if (Offset + GEOS_SECTOR_SIZE > Size) return false;
   if (!WritesLeft)
   {
      SaveImage();
      exit(POWER_CUT);
   }
   if (WritesLeft > 0) WritesLeft--;
   memcpy((uint8_t *)Context + Offset, Block, GEOS_SECTOR_SIZE);
   return true;
}

static int SetGdosClock(char **argv)
{
   struct GeosDate Now = { 26, 10, 21, (uint8_t)atoi(argv[4]), (uint8_t)atoi(argv[5]), (uint8_t)atoi(argv[6]) };
   FILE *File = fopen(argv[2], "rb");

   if (!File) return 2;
   Size = fread(Prg, 1, sizeof Prg, File);
   fclose(File);
   printf("clock=%d\n", Gdos64SetClock(Prg, Size, &Now));
   File = fopen(argv[3], "wb");
   fwrite(Prg, 1, Size, File);
   fclose(File);
   return 0;
}

int main(int argc, char **argv)
{
   if (argc == 7 && !strcmp(argv[1], "gdos")) return SetGdosClock(argv);

   struct GeosDate Now = { 26, 10, 21, 15, 7, 42 };
   static struct GeosDisk Disk, Original;
   uint32_t Length, BootSize = 0;
   const uint8_t *Boot = NULL;
   const struct GeosLauncher *Launcher;
   const char *RegsPage = getenv("REGS_PAGE"), *OriginalPath = getenv("ORIGINAL"), *CutAfter = getenv("CUT_AFTER");
   bool Is128, Changed, Refreshed, ClockSet, Built;
   FILE *File;

   if ((argc != 5 && argc != 8) || !(File = fopen(argv[2], "rb"))) return 2;
   Launcher = !strcmp(argv[1], "64") ? &Geos64Launcher : !strcmp(argv[1], "128") ? &Geos128Launcher
            : !strcmp(argv[1], "wheels64") ? &Wheels64Launcher : &Wheels128Launcher;
   Is128 = Launcher->Machine == GeosC128;
   OutPath = argv[4];
   if (CutAfter) WritesLeft = atol(CutAfter);
   if (argc == 8)
   {
      Now.Hour = atoi(argv[5]);
      Now.Minute = atoi(argv[6]);
      Now.Second = atoi(argv[7]);
   }
   Size = fread(Image, 1, sizeof Image, File);
   fclose(File);

   Disk.Target = &Launcher->Target;
   Disk.Context = Image;
   Disk.Read = ReadBlock;
   Disk.Write = WriteBlock;
   GeosDiskOpen(&Disk, Size);
   if (OriginalPath)
   {
      if (!(File = fopen(OriginalPath, "rb"))) return 2;
      Original.Target = Disk.Target;
      Original.Context = OriginalImage;
      Original.Read = ReadBlock;
      GeosDiskOpen(&Original, fread(OriginalImage, 1, sizeof OriginalImage, File));
      fclose(File);
   }
   Built = GeosRefreshDriver(&Disk, &Refreshed) && Disk.Target->PrepareDisk(&Disk, OriginalPath ? &Original : NULL, Prg, sizeof Prg, &Changed) && (Is128 ? GeosBuildC128Boot(&Disk, &Now, RegsPage ? (uint8_t)strtol(RegsPage, NULL, 16) : GEOS_REGS_BESIDE_GEORAM,
                                     Prg, sizeof Prg, &Boot, &BootSize, &ClockSet)
                 : GeosBuildBootPrg(&Disk, &Now, Prg, sizeof Prg, &Length, &ClockSet));
   if (!Built)
   {
      fprintf(stderr, "%s\n", Disk.Error);
      return 1;
   }
   printf("changed=%d clock=%d mouse=%d", Changed, ClockSet, Refreshed);
   if (Is128)
   {
      Length = (uint32_t)(Boot - Prg) + BootSize;
      printf(" boot=%u,%u", (unsigned)(Boot - Prg), (unsigned)BootSize);
   }
   printf("\n");
   File = fopen(argv[3], "wb");
   fwrite(Prg, 1, Length, File);
   fclose(File);
   SaveImage();
   return 0;
}
