// SPDX-License-Identifier: MIT
// What IOH_REU.c and REUSD.c take from the firmware around them, for the REU harnesses: an SD card
// held in memory, whose files a harness reads and can make fail, the DMA state, and the IRQ mask.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#ifndef PSTR
#define PSTR(s) s
#endif
#define MASKEDRUN
#define O_RDONLY 0x00
#define O_RDWR   0x02
#define O_CREAT  0x40

static inline void __disable_irq() {}
static inline void __enable_irq() {}
static uint32_t MockMillis;
static inline uint32_t millis() { return MockMillis; }

enum DMA_States { DMA_S_DisableReady, DMA_S_ActiveReady, DMA_S_TransferReady, DMA_S_StartDisable = 6, DMA_S_StartAsynch,
                  DMA_S_StartAsynch_Wait_LRd, DMA_S_StartAsynch_Wait_LWr, DMA_S_StartImmediate };
static volatile uint8_t DMA_State = DMA_S_DisableReady;
static bool isFrozen;
static int MockCloseDMACalls;
bool CloseDMA() { MockCloseDMACalls++; DMA_State = DMA_S_DisableReady; return true; }

struct MockCard
{
   std::map<std::string, std::vector<uint8_t>> Files;
   bool Present = true, FailReads = false, FailWrites = false;
   uint64_t Free = UINT64_MAX;   // bytes the card has room for
   uint32_t Serial = 1;
   int Reads = 0, Writes = 0, Refusals = 0, Syncs = 0;
};
static MockCard Card;

class FsFile;
struct MockVolume
{
   bool exists(const char *Path) { return Card.Present && Card.Files.count(Path); }
};
static struct { MockVolume sdfs; } SD;

class FsFile
{
   std::string Path;
   bool Open = false;
   uint64_t Pos = 0;
   std::vector<uint8_t> &Data() { return Card.Files[Path]; }
public:
   bool open(MockVolume *, const char *P, int Flags)
   {
      if (!Card.Present) return false;
      if (!Card.Files.count(P) && !(Flags & O_CREAT)) return false;
      Path = P;
      Data();
      Open = true;
      Pos = 0;
      return true;
   }
   bool isOpen() const { return Open; }
   bool close() { Open = false; return true; }
   bool remove() { if (!Open) return false; Card.Files.erase(Path); Open = false; return true; }
   bool truncate(uint64_t Len)
   {
      if (!Open || Len > Data().size()) return false;
      Card.Free += Data().size() - Len;
      Data().resize(Len);
      Pos = Len;
      return true;
   }
   uint64_t fileSize() { return Data().size(); }
   uint32_t firstSector() { return (uint32_t)std::hash<std::string>()(Path); }
   bool seekSet(uint64_t To) { if (!Open || To > Data().size()) return false; Pos = To; return true; }
   int read(void *Buf, size_t Len)
   {
      if (!Open || Card.FailReads) return -1;
      Card.Reads++;
      size_t Got = 0;
      for (; Got < Len && Pos < Data().size(); Got++) ((uint8_t *)Buf)[Got] = Data()[Pos++];
      return (int)Got;
   }
   size_t write(const void *Buf, size_t Len)
   {
      if (!Open) return 0;
      if (Card.FailWrites) { Card.Refusals++; return 0; }
      Card.Writes++;
      if (Data().size() < Pos + Len)
      {
         const uint64_t Grow = Pos + Len - Data().size();
         if (Grow > Card.Free) return 0;
         Card.Free -= Grow;
         Data().resize(Pos + Len);
      }
      memcpy(Data().data() + Pos, Buf, Len);
      Pos += Len;
      return Len;
   }
   bool sync() { Card.Syncs++; return Open && !Card.FailWrites; }
};

static int MockSDBegins;
static bool SDFullInit() { MockSDBegins++; return Card.Present; }
static bool SDSlotFilled() { return Card.Present; }
static uint32_t TRBlockCardSerial() { return Card.Serial; }
