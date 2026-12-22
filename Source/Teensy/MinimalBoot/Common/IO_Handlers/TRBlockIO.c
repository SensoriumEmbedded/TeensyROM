// SPDX-License-Identifier: MIT

// The TR block device (docs/TR_Block_Device.md) beside the USB mouse's registers, in IO2 beside GeoRAM
//  and in IO1 beside the REU. The ISR side only fills registers and the window; the SD card is touched
//  only from the main loop: PollTRBlock from those two handlers' polling handlers, and SDFullInit.

#include "../../../BlockDevice/TRBlockImage.h"

#define TRBlock_FlushIdlemS  250

static struct TRBlock TRBlockDev;
static struct TRBlockImage TRBlockImg;
static struct TRBlockBackend TRBlockBack;
// An FsFile, not an SD.h File: File::flush() discards whether the sync reached the card
static FsFile TRBlockFile;
static bool TRBlockDirty;
static uint32_t TRBlockLastWritemS;
static char *TRBlockPath;
static bool TRBlockFlushFailureLogged;
static struct { uint32_t FirstSector, CardSerial; } TRBlockMounted;
static const uint8_t *TRBlockBootImage;
static uint32_t TRBlockBootSize;

FLASHMEM static bool TRBlockFileRead(void *Context, uint32_t Offset, uint8_t *Block)
{
   return TRBlockFile.seekSet(Offset) && TRBlockFile.read(Block, D64_SECTOR) == D64_SECTOR;
}

FLASHMEM static bool TRBlockFileWrite(void *Context, uint32_t Offset, const uint8_t *Block)
{
   if (!TRBlockFile.seekSet(Offset) || TRBlockFile.write(Block, D64_SECTOR) != D64_SECTOR) return false;
   TRBlockDirty = true;
   TRBlockLastWritemS = millis();
   return true;
}

// GEOS never sends FLUSH, so a failed sync stays dirty for the idle flush to retry
FLASHMEM static bool TRBlockFileFlush(void *Context)
{
   if (TRBlockFile.sync())
   {
      TRBlockDirty = TRBlockFlushFailureLogged = false;
      return true;
   }
   TRBlockDirty = true;
   TRBlockLastWritemS = millis();
   if (!TRBlockFlushFailureLogged) Serial.printf("TR block image: writes are not reaching the card; retrying\n");
   TRBlockFlushFailureLogged = true;
   return false;
}

FLASHMEM static bool TRBlockOpen()
{
   uint64_t Size;

   if (!TRBlockFile.open(&SD.sdfs, TRBlockPath, O_RDWR)) return false;
   Size = TRBlockFile.size();
   memset(&TRBlockImg, 0, sizeof TRBlockImg);
   TRBlockImg.Writable = true;
   TRBlockImg.Read = TRBlockFileRead;
   TRBlockImg.Write = TRBlockFileWrite;
   TRBlockImg.Flush = TRBlockFileFlush;
   if (!TRBlockImageOpen(&TRBlockImg, Size))
   {
      TRBlockFile.close();
      return false;
   }
   TRBlockBack = TRBlockImageBackend(&TRBlockImg);
   TRBlockBack.Boot = TRBlockBootImage;
   TRBlockBack.BootSize = TRBlockBootSize;
   return true;
}

// Close and reopen around an SD.begin that can run while an image is mounted, as SDFullInit does.
//  SD.begin rebuilds the volume in place under any open file and drops its cached, unwritten sectors.
FLASHMEM void TRBlockClose()
{
   TRBlockBack.Context = NULL;
   if (TRBlockFile.isOpen() && !TRBlockFile.close()) Serial.printf("TR block image: last writes did not reach the card\n");
   TRBlockDirty = TRBlockFlushFailureLogged = false;
}

FLASHMEM static uint32_t TRBlockCardSerial()
{
   cid_t CID;

   return SD.sdfs.card()->readCID(&CID) ? CID.psn : 0;
}

FLASHMEM static bool TRBlockIsMountedFile()
{
   return TRBlockFile.firstSector() == TRBlockMounted.FirstSector && TRBlockCardSerial() == TRBlockMounted.CardSerial;
}

// Every D64 is the same size, so a swapped card's image at the same path would take GEOS's cached BAM and directory
FLASHMEM void TRBlockReopen()
{
   if (!TRBlockPath || !TRBlockOpen() || TRBlockIsMountedFile()) return;
   TRBlockClose();
   Serial.printf("TR block image: %s on the card is not the one mounted; left unmounted\n", TRBlockPath);
}

FLASHMEM void TRBlockUnmount()
{
   TRBlockClose();
   free(TRBlockPath);
   TRBlockPath = NULL;
   TRBlockBootImage = NULL;
   TRBlockBootSize = 0;
}

// The image stays mounted across handler restarts, so a launcher can mount it and then start the handler.
//  Boot, which BOOT reads, must stay in place for as long as the image is mounted; NULL for none.
FLASHMEM bool TRBlockMount(const char *Path, const uint8_t *Boot, uint32_t BootSize)
{
   TRBlockUnmount();
   TRBlockBootImage = Boot;
   TRBlockBootSize = BootSize;
   TRBlockPath = strdup(Path);
   if (TRBlockPath && TRBlockOpen())
   {
      TRBlockMounted = { TRBlockFile.firstSector(), TRBlockCardSerial() };
      return true;
   }
   TRBlockUnmount();
   return false;
}

FLASHMEM void InitTRBlock()
{
   TRBlockReset(&TRBlockDev);
}

FLASHMEM void PollTRBlock()
{
   TRBlockService(&TRBlockDev, &TRBlockBack);
   if (TRBlockDirty && millis() - TRBlockLastWritemS > TRBlock_FlushIdlemS) TRBlockFileFlush(NULL);
}

// One IO access to the page the mouse registers start: the mouse owns the offsets below the block device's.
// A read that reaches DataPortWriteWait late is latched wrong on some C64s, so the window is answered first.
// InIO2: the page is IO2, where the mouse also answers at $DF30, in the block device's gap. It is checked
//  ahead of the block registers, so its reads come nearly as early as those at $DF00.
__attribute__((always_inline)) inline void TRPageIO(uint8_t Address, bool R_Wn, bool InIO2)
{
   uint8_t WindowOffset = Address - TRBlockWindow;

   if (R_Wn)
   {
      int Data;

      if (WindowOffset < TRBLOCK_WINDOW_SIZE)
      {
         DataPortWriteWaitLog(TRBlockDev.Window[WindowOffset]);
         return;
      }
      if (Address < TRBlockCmd)
      {
         USBMouseIORead(Address);
         return;
      }
      if (InIO2 && USBMouse_IO2Read(Address)) return;
      Data = TRBlockReadAt(&TRBlockDev, Address);
      if (Data != TRBLOCK_UNSERVED) DataPortWriteWaitLog(Data);
   }
   else if (TRBlockTakes(Address))
   {
      uint8_t Data = DataPortWaitRead();
      TRBlockWriteAt(&TRBlockDev, Address, Data);
      TraceLogAddValidData(Data);
   }
}
