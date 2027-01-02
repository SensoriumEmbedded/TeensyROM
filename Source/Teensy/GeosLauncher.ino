// A GEOS menu item: finds the user's boot disk image in the launcher's folder on the SD card and puts
// the TR input driver on a copy of it, leaving the original untouched.

#include "GEOS/GeosBoot.h"
#include "GEOS/GeosTargets.h"

#define GEOS_TEMP_NAME     "PATCHING.TMP"
#define GEOS_BACKUP_TAG    ".BAK"
#define GEOS_COPY_TAG      "-TR"
#define GEOS_EXT_LENGTH    4
#define GEOS_MAX_IMAGES    8

// Only the D81 image, with the deskTop and the applications on one disk, is supported
#define GEOS_IMAGE_EXTENSION ".d81"

FLASHMEM static bool GeosFileRead(void *Context, uint32_t Offset, uint8_t *Block)
{
   File *Image = (File *)Context;
   return Image->seek(Offset) && Image->read(Block, GEOS_SECTOR_SIZE) == GEOS_SECTOR_SIZE;
}

FLASHMEM static bool GeosFileWrite(void *Context, uint32_t Offset, const uint8_t *Block)
{
   File *Image = (File *)Context;
   return Image->seek(Offset) && Image->write(Block, GEOS_SECTOR_SIZE) == GEOS_SECTOR_SIZE;
}

FLASHMEM static void GeosDiskOn(const struct GeosLauncher *Launcher, File *Image, struct GeosDisk *Disk)
{
   memset(Disk, 0, sizeof *Disk);
   Disk->Target = &Launcher->Target;
   Disk->Context = Image;
   Disk->Read = GeosFileRead;
   Disk->Write = GeosFileWrite;
   GeosDiskOpen(Disk, Image->size());
}

FLASHMEM static bool GeosHasImageExtension(const char *Name)
{
   size_t Length = strlen(Name);

   return Length > GEOS_EXT_LENGTH && !strcasecmp(Name + Length - GEOS_EXT_LENGTH, GEOS_IMAGE_EXTENSION);
}

FLASHMEM static bool GeosIsPatchedCopy(const char *Name)
{
   size_t Base = strlen(Name) - GEOS_EXT_LENGTH, TagLength = strlen(GEOS_COPY_TAG);
   return Base > TagLength && !strncasecmp(Name + Base - TagLength, GEOS_COPY_TAG, TagLength);
}

FLASHMEM static void GeosPath(char *Path, size_t Size, const struct GeosLauncher *Launcher, const char *Name)
{
   snprintf(Path, Size, PSTR("%s/%s"), Launcher->Folder, Name);
}

FLASHMEM static void GeosCopyName(char *CopyName, size_t Size, const char *Name)
{
   int Base = strlen(Name) - GEOS_EXT_LENGTH;
   snprintf(CopyName, Size, PSTR("%.*s" GEOS_COPY_TAG "%s"), Base, Name, Name + Base);
}

// The originals in the folder, listed before anything is written to it
FLASHMEM static uint8_t GeosListImages(const struct GeosLauncher *Launcher, char Names[][MaxItemNameLength])
{
   File Dir = SD.open(Launcher->Folder);
   uint8_t Count = 0;

   if (!Dir) return 0;
   for (File Entry = Dir.openNextFile(); Entry && Count < GEOS_MAX_IMAGES; Entry = Dir.openNextFile())
   {
      const char *Name = Entry.name();
      if (Entry.isDirectory() || IsDotfile(Name) || !GeosHasImageExtension(Name) || GeosIsPatchedCopy(Name)) continue;
      if (strlen(Name) >= MaxItemNameLength) continue;
      strcpy(Names[Count++], Name);
   }
   Dir.close();
   return Count;
}

FLASHMEM static bool GeosInspectFile(const struct GeosLauncher *Launcher, const char *Path, struct GeosBootDisk *Found,
                                     char *Error, size_t ErrorSize)
{
   File Image = SD.open(Path, FILE_READ);
   struct GeosDisk Disk;
   bool Inspected;

   if (!Image)
   {
      if (Error) snprintf(Error, ErrorSize, PSTR("the image could not be opened"));
      return false;
   }
   GeosDiskOn(Launcher, &Image, &Disk);
   Inspected = GeosInspect(&Disk, Found);
   if (!Inspected && Error) snprintf(Error, ErrorSize, PSTR("%s"), Disk.Error);
   Image.close();
   return Inspected;
}

FLASHMEM static bool GeosCopyFile(const char *From, const char *To)
{
   File Source = SD.open(From, FILE_READ), Target;
   uint8_t Buffer[GEOS_SECTOR_SIZE * 4];
   uint64_t Total = 0;
   bool Copied = true;
   int Length;

   SD.remove(To);
   Target = SD.open(To, FILE_WRITE);
   if (!Source || !Target) Copied = false;
   while (Copied && (Length = Source.read(Buffer, sizeof Buffer)) > 0)
   {
      Copied = Target.write(Buffer, Length) == (size_t)Length;
      Total += Length;
   }
   Copied = Copied && Total == Source.size();
   Source.close();
   Target.close();
   return Copied;
}

// TimeLib's year() and friends run from boot with no sync provider set, so the RTC is read directly
FLASHMEM static struct GeosDate GeosDateIn(uint32_t Seconds)
{
   int8_t Timezone = SettingGet(stgTimezone);
   tmElements_t Now;

   breakTime(Teensy3Clock.get() + Seconds + (int16_t)Timezone * 30 * 60, Now);
   return (struct GeosDate){ (uint8_t)(tmYearToCalendar(Now.Year) % 100), Now.Month, Now.Day, Now.Hour, Now.Minute, Now.Second };
}

FLASHMEM static struct GeosDate GeosToday()
{
   return GeosDateIn(0);
}

// From here to GDOS64's clock code takes 1.2 s, measured on an NTSC C128 in C64 mode, and the RTC is read in whole
// seconds, which loses half of one on average
#define GdosSecondsToClockStart 2

FLASHMEM void GdosStartClock(uint8_t *Prg, uint32_t Size)
{
   struct GeosDate Now = GeosDateIn(GdosSecondsToClockStart);

   if (Gdos64SetClock(Prg, Size, &Now)) SendMsgPrintfln(PSTR("Set the GDOS64 clock"));
}

FLASHMEM static bool GeosPatchFile(const struct GeosLauncher *Launcher, const char *Path, char *Error, size_t ErrorSize)
{
   File Image = SD.open(Path, FILE_WRITE_BEGIN);
   struct GeosDisk Disk;
   struct GeosDate Today = GeosToday();
   bool Patched;

   if (!Image)
   {
      snprintf(Error, ErrorSize, PSTR("the image could not be opened"));
      return false;
   }
   GeosDiskOn(Launcher, &Image, &Disk);
   Patched = GeosInstallDriver(&Disk, &Today);
   if (!Patched) snprintf(Error, ErrorSize, PSTR("%s"), Disk.Error);
   Image.close();
   return Patched;
}

FLASHMEM static void GeosBackupPath(char *Backup, size_t Size, const char *Copy)
{
   snprintf(Backup, Size, PSTR("%s" GEOS_BACKUP_TAG), Copy);
}

// A copy renamed aside and never put back means power dropped between the two renames of GeosPatchCopy
FLASHMEM static bool GeosRestoreCopy(const char *Copy)
{
   char Backup[MaxNamePathLength];

   GeosBackupPath(Backup, sizeof Backup, Copy);
   if (SD.exists(Copy))
   {
      SD.remove(Backup);
      return true;
   }
   return !SD.exists(Backup) || SD.rename(Backup, Copy);
}

// Patches a temporary copy and renames it into place, keeping the copy it replaces until the new one is in, so a
// failure never leaves a half-patched copy behind or loses the one GEOS saved to
FLASHMEM static bool GeosPatchCopy(const struct GeosLauncher *Launcher, const char *Name, const char *Source,
                                   const char *Copy, bool Patch)
{
   char Temp[MaxNamePathLength], Backup[MaxNamePathLength], Error[MaxNamePathLength + GEOS_ERROR_SIZE];
   bool Replacing = SD.exists(Copy);

   strcpy(Error, PSTR("the SD card could not be written"));
   GeosPath(Temp, sizeof Temp, Launcher, GEOS_TEMP_NAME);
   GeosBackupPath(Backup, sizeof Backup, Copy);
   if (Replacing) SD.remove(Backup);
   if (GeosCopyFile(Source, Temp) && (!Patch || GeosPatchFile(Launcher, Temp, Error, sizeof Error)) &&
       (!Replacing || SD.rename(Copy, Backup)))
   {
      if (SD.rename(Temp, Copy))
      {
         if (Replacing) SD.remove(Backup);
         return true;
      }
      if (Replacing && !SD.rename(Backup, Copy)) snprintf(Error, sizeof Error, PSTR("your disk is now %s"), Backup);
   }
   SD.remove(Temp);
   if (Patch) SendMsgPrintfln(PSTR("Could not add the mouse driver to\r\na copy of %s:\r\n%s"), Name, Error);
   else SendMsgPrintfln(PSTR("Could not make a copy of\r\n%s:\r\n%s"), Name, Error);
   return false;
}

FLASHMEM static bool GeosReady(const struct GeosLauncher *Launcher, const char *Name)
{
   SendMsgPrintfln(PSTR("%s boot disk:\r\n%s"), Launcher->Title, Name);
   return true;
}

FLASHMEM static bool GeosUse(const struct GeosLauncher *Launcher, const char *Name, char *BootName)
{
   strcpy(BootName, Name);
   return GeosReady(Launcher, Name);
}

// Whether the image is a boot disk, set up or not: only with none does the user need telling where to copy one.
// BootName gets the disk to start from: always a copy, since GEOS saves to the disk it starts from
FLASHMEM static bool GeosSetUpImage(const struct GeosLauncher *Launcher, const char *Name, char *BootName)
{
   char Source[MaxNamePathLength], CopyName[MaxItemNameLength + sizeof GEOS_COPY_TAG], Copy[MaxNamePathLength];
   char Error[GEOS_ERROR_SIZE];
   struct GeosBootDisk Found;
   bool NeedsDriver;

   GeosPath(Source, sizeof Source, Launcher, Name);
   GeosCopyName(CopyName, sizeof CopyName, Name);
   GeosPath(Copy, sizeof Copy, Launcher, CopyName);
   if (!GeosInspectFile(Launcher, Source, &Found, Error, sizeof Error))
   {
      SendMsgPrintfln(PSTR("%s:\r\n%s"), Name, Error);
      return false;
   }
   if (!Found.HasDeskTop) return false;
   NeedsDriver = !Found.HasDriver;

   if (!GeosRestoreCopy(Copy))
   {
      SendMsgPrintfln(PSTR("%s\r\nwas set aside and could not be put back"), CopyName);
      return true;
   }
   if (SD.exists(Copy))
   {
      // The copy is the disk GEOS saves the user's work to: one that cannot be read is left alone, not replaced
      if (!GeosInspectFile(Launcher, Copy, &Found, Error, sizeof Error))
      {
         SendMsgPrintfln(PSTR("%s:\r\n%s"), CopyName, Error);
         return true;
      }
      if (Found.HasDriver) return GeosUse(Launcher, CopyName, BootName);
      if (!Found.HasDeskTop)
      {
         SendMsgPrintfln(PSTR("%s\r\nhas no desktop; remove it to start over"), CopyName);
         return true;
      }
      if (!GeosPatchCopy(Launcher, CopyName, Copy, Copy, true)) return true;
      return GeosUse(Launcher, CopyName, BootName);
   }
   if (!GeosPatchCopy(Launcher, Name, Source, Copy, NeedsDriver)) return true;
   if (NeedsDriver) SendMsgPrintfln(PSTR("Added the TR USB mouse driver to\r\na copy of %s"), Name);
   else SendMsgPrintfln(PSTR("Made a copy of %s\r\nto start from"), Name);
   return GeosUse(Launcher, CopyName, BootName);
}

// The boot ROM and the boot image must outlast the launch in RAM_Image, which the RAM expansion handlers take as
// free unless a crt's chips are in it: so they are listed as a C128 crt's two chips, ending past the image.
FLASHMEM static bool GeosUseC128Boot(const uint8_t *ImageEnd, StructMenuItem *Item)
{
   CrtChips[0] = { RAM_Image, 0x8000, GEOS128_BOOT_CHIP_SIZE, 0 };
   CrtChips[1] = { RAM_Image + GEOS128_BOOT_CHIP_SIZE, 0xC000, GEOS128_BOOT_CHIP_SIZE, 0 };
   NumCrtChips = 2;
   ptrRAM_ImageEnd = (uint8_t *)ImageEnd;
   return SetC128Type(Item);
}

// GEOS needs the TR's registers for its disk and mouse, and the plain REU handler has none: either REU setting
// gets the REU that has them
FLASHMEM uint8_t GeosIOHandler()
{
#ifdef Fab04_REU
   if (IO1[rwRegNextIOHndlr] == IOH_REU || IO1[rwRegNextIOHndlr] == IOH_REU_TRPage) return IOH_REU_TRPage;
#endif
   return IOH_GeoRAM;
}

// Name is the copy GEOS starts from, OriginalName the disk it was made from
FLASHMEM static bool GeosStart(const struct GeosLauncher *Launcher, const char *Name, const char *OriginalName, StructMenuItem *Item)
{
   char Path[MaxNamePathLength], OriginalPath[MaxNamePathLength];
   struct GeosDisk Disk, Original;
   uint32_t Length = 0;
   const uint8_t *Boot = NULL;
   struct GeosDate Now = GeosToday();
   bool Changed, ClockSet, Built;
   File Image, OriginalImage;

   FreeCrtChips();
   GeosPath(Path, sizeof Path, Launcher, Name);
   Image = SD.open(Path, FILE_WRITE_BEGIN);
   if (!Image)
   {
      SendMsgPrintfln(PSTR("%s\r\ncould not be opened"), Name);
      return false;
   }
   GeosDiskOn(Launcher, &Image, &Disk);
   GeosPath(OriginalPath, sizeof OriginalPath, Launcher, OriginalName);
   OriginalImage = SD.open(OriginalPath, FILE_READ);
   if (OriginalImage) GeosDiskOn(Launcher, &OriginalImage, &Original);
   Built = GeosRefreshDriver(&Disk, &Changed) && Launcher->Target.PrepareDisk(&Disk, OriginalImage ? &Original : NULL, RAM_Image, RAM_ImageSize, &Changed) &&
           (Launcher->Machine == GeosC128
         ? GeosBuildC128Boot(&Disk, &Now, GeosIOHandler() == IOH_GeoRAM ? GEOS_REGS_BESIDE_GEORAM : GEOS_REGS_BESIDE_REU, RAM_Image, RAM_ImageSize, &Boot, &Length, &ClockSet)
         : GeosBuildBootPrg(&Disk, &Now, RAM_Image, RAM_ImageSize, &Length, &ClockSet));
   if (!Built) SendMsgPrintfln(PSTR("%s:\r\n%s"), Name, Disk.Error);
   Image.close();
   OriginalImage.close();
   if (!Built) return false;
   if (!TRBlockMount(Path, Boot, Boot ? Length : 0))
   {
      SendMsgPrintfln(PSTR("%s\r\ncould not be mounted"), Name);
      return false;
   }
   // HandleExecution copies a built-in item's Code_Image into RAM_Image unless it already points there
   Item->Code_Image = RAM_Image;
   if (Launcher->Machine == GeosC128) return GeosUseC128Boot(Boot + Length, Item);
   Item->ItemType = rtFilePrg;
   Item->Size = Length;
   return true;
}

#ifdef Fab04_REU
FLASHMEM static bool GdosSettingsReady(const char *ReuFile)
{
   switch (GdosCheckSettings(GeosIOHandler() == IOH_REU_TRPage, REUSizeSetting(), ReuFile))
   {
      case GdosNoReu:
         SendMsgPrintfln(PSTR("GDOS64 needs the REU. In Settings (F8),\r\npage 2, set Special IO to\r\nREU+USB Mouse/Disk"));
         return false;
      case GdosReuTooSmall:
         SendMsgPrintfln(PSTR("GDOS64 needs a 16MB REU. In Settings\r\n(F8), page 2, set TR+ REU Size to\r\n16MB (SD)"));
         return false;
      case GdosOtherReuFile:
         SendMsgPrintfln(PSTR("The REU file is not GDOS64's. Highlight\r\ngdos64.reu in /GDOS64 on the SD card\r\nand press Shift-R"));
         return false;
      case GdosReady:
         break;
   }
   return true;
}

// An REU file that is missing or cut short would start as zeros, or be extended with them
FLASHMEM static bool GdosReuFileComplete(const char *Path)
{
   File Reu = SD.open(Path, FILE_READ);
   bool Complete = Reu && Reu.size() >= GDOS_REU_SIZE;

   Reu.close();
   return Complete;
}

FLASHMEM static bool GdosLoadStartFile(StructMenuItem *Item)
{
   File Prg = SD.open(PSTR(GDOS_FOLDER "/" GDOS_START_FILE), FILE_READ);
   uint32_t Length = Prg ? Prg.size() : 0;
   bool Loaded = Length > 2 && Length <= RAM_ImageSize && Prg.read(RAM_Image, Length) == Length;

   Prg.close();
   if (!Loaded) return false;
   Item->Code_Image = RAM_Image;
   Item->ItemType = rtFilePrg;
   Item->Size = Length;
   return true;
}

FLASHMEM static bool LaunchGdos(StructMenuItem *Item)
{
   char ReuFile[MaxPathLength];

   if (!SDFullInit())
   {
      SendMsgPrintfln(PSTR("GDOS64 starts from the SD card.\r\nInsert the card."));
      return false;
   }
   if (!SD.exists(PSTR(GDOS_FOLDER "/" GDOS_START_FILE)))
   {
      SendMsgPrintfln(PSTR("Copy gdos64.prg and gdos64.reu\r\nto /GDOS64 on the SD card, then\r\nselect this again. The guide, GDOS64\r\nUsage, says how to make them."));
      return false;
   }
   EEPreadStr(eepAdREUFilename, ReuFile);
   if (!GdosSettingsReady(ReuFile)) return false;
   if (!GdosReuFileComplete(ReuFile + sizeof "SD:" - 1))
   {
      SendMsgPrintfln(PSTR("The REU file is missing or is not 16MB:\r\n%s"), ReuFile);
      return false;
   }
   FreeCrtChips();
   if (GdosLoadStartFile(Item)) return true;
   SendMsgPrintfln(PSTR("gdos64.prg could not be loaded"));
   return false;
}

static_assert(GDOS_LARGEST_RAM_REU == 1024ul << rmio2RAMSizeMaxRAM, "GDOS_LARGEST_RAM_REU is the largest REU the TR keeps in RAM");

// GEOS and Wheels take the whole REU for themselves
FLASHMEM static bool GdosReuFileInTheWay(const struct GeosLauncher *Launcher)
{
   char ReuFile[MaxPathLength];

   EEPreadStr(eepAdREUFilename, ReuFile);
   if (!GdosWouldBeOverwritten(GeosIOHandler() == IOH_REU_TRPage, REUSizeSetting(), ReuFile)) return false;
   SendMsgPrintfln(PSTR("%s would write over GDOS64.\r\nChoose another REU file (Shift-R), or\r\nset TR+ REU Size to Auto (RAM)"), Launcher->Title);
   return true;
}
#endif

FLASHMEM bool LaunchGeos(const struct GeosLauncher *Launcher, StructMenuItem *Item)
{
   char Names[GEOS_MAX_IMAGES][MaxItemNameLength], BootName[MaxItemNameLength + sizeof GEOS_COPY_TAG] = "";
   uint8_t Count, Used = 0;
   bool BootDiskFound = false;

#ifdef Fab04_REU
   if (Launcher->Machine == GeosInReu) return LaunchGdos(Item);
#endif
   if (Launcher->Machine == GeosC128 && !HostIsC128())
   {
      SendMsgPrintfln(PSTR("%s needs a C128"), Launcher->Title);
      return false;
   }
   if (!SDFullInit())
   {
      SendMsgPrintfln(PSTR("%s starts from your boot disk\r\nimage on the SD card. Insert the card."), Launcher->Title);
      return false;
   }
#ifdef Fab04_REU
   if (GdosReuFileInTheWay(Launcher)) return false;
#endif
   Count = GeosListImages(Launcher, Names);
   for (uint8_t i = 0; i < Count && !*BootName; i++)
   {
      BootDiskFound |= GeosSetUpImage(Launcher, Names[i], BootName);
      Used = i;
   }
   if (!BootDiskFound)
   {
      SendMsgPrintfln(PSTR("Copy your %s boot disk image\r\n(.D81) to %s\r\non the SD card, then select this again."),
                      Launcher->Title, Launcher->Folder);
      return false;
   }
   return *BootName && GeosStart(Launcher, BootName, Names[Used], Item);
}
