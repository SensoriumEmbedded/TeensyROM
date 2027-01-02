// SPDX-License-Identifier: MIT
// gdos_launch_harness CARD PRG_BYTES REU_BYTES READ_BYTES: LaunchGdos() as GeosLauncher.ino has it (GDOS_CODE), with
// the right settings, on a card whose files have those sizes. 0 bytes is no file; a read returns READ_BYTES at most.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define FLASHMEM
#define PROGMEM
#define PSTR(s) s
#define FILE_READ 0
#define SendMsgPrintfln(...) (printf(__VA_ARGS__), puts(""))

#define Fab04_REU
#include "../GEOS/GdosSettings.h"
#include "../MinimalBoot/Common/Menu_Regs.h"

enum { MaxPathLength = 256, RAM_ImageSize = 0x8000, eepAdREUFilename = 0 };
static uint8_t RAM_Image[RAM_ImageSize];
static const char ReuPath[] = "/GDOS64/gdos64.reu", PrgPath[] = "/GDOS64/gdos64.prg";
static uint32_t PrgBytes, ReuBytes, ReadBytes;
static bool CardIn, ChipsFreed;

struct File
{
   uint32_t Bytes;
   explicit operator bool() const { return Bytes; }
   uint32_t size() const { return Bytes; }
   size_t read(void *, size_t Length) { return std::min<size_t>(Length, ReadBytes); }
   void close() {}
};

static struct
{
   File open(const char *Path, int) { return { !strcmp(Path, PrgPath) ? PrgBytes : !strcmp(Path, ReuPath) ? ReuBytes : 0 }; }
   bool exists(const char *Path) { return bool(open(Path, FILE_READ)); }
} SD;

static bool SDFullInit() { return CardIn; }
static void FreeCrtChips() { ChipsFreed = true; }
static uint8_t GeosIOHandler() { return IOH_REU_TRPage; }
static uint32_t REUSizeSetting() { return GDOS_REU_SIZE; }
static void EEPreadStr(uint16_t, char *Dest) { snprintf(Dest, MaxPathLength, "SD:%s", ReuPath); }

#include GDOS_CODE

int main(int argc, char **argv)
{
   if (argc != 5) return 2;
   CardIn = atoi(argv[1]);
   PrgBytes = strtoul(argv[2], NULL, 10);
   ReuBytes = strtoul(argv[3], NULL, 10);
   ReadBytes = strtoul(argv[4], NULL, 10);
   StructMenuItem Item = {};
   Item.ItemType = rtGEOS;
   if (!LaunchGdos(&Item)) puts("not started");
   else printf("started %u bytes%s\n", (unsigned)Item.Size,
               Item.ItemType == rtFilePrg && Item.Code_Image == RAM_Image && ChipsFreed ? "" : ", item not set up");
   return 0;
}
