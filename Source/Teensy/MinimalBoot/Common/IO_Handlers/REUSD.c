// SPDX-License-Identifier: MIT

// An REU larger than the 512K the RAM banks can hold (docs/REU_SD.md): chosen by the TR menu's REU size
//  setting, its contents live in a file on the SD card, and the RAM banks cache the 8K pages in use. A transfer whose pages
//  are all cached runs in the PHI2 ISR exactly as a RAM-only REU's does. One that is not leaves the
//  C64 held on /DMA (DirectREU), and PollingHndlr_REU reads the pages in and runs it from thread mode.
//
//  The ISR only reads the page table and sets dirty bits; everything that changes the table, and every
//  SD access, is the main loop's. A page leaves the table before its slot is reused, so a transfer the
//  ISR starts meanwhile finds it missing, rather than finding the next page's bytes.

#define REUSD_DefaultPath    PSTR("/reu.reu")
#define REU_PageShift        13           // RAM_Bank_Size
#define REUSD_NoPage         0xffff
// An idle write-back waits for a page to go this long without a change, so a burst of small stores is one
//  8K write to the card and not many...
#define REUSD_QuietmS        1000
// ...but no longer than this from the page's first unsaved change: with 61 pages in the cache, software that
//  never stops changing them all costs the card about 100K a second.
#define REUSD_MaxHoldmS      5000
// One page at most in this time, so a miss that arrives meanwhile waits for one page's write.
#define REUSD_IdlePagemS     20
// Before trying a card that has refused a write again, and from the last write to the sync. SdFat rewrites the
//  file's directory entry at each sync after a write, so a run of writes gets one, at its end.
#define REUSD_CardWaitmS     1000
// A 64K transfer that starts part way into a page spans 9, and every page of a transfer must be
//  cached at once: the slot beyond that is so the 10th page in never evicts one it still needs.
#define REUSD_MinSlots       10
static_assert(MIN_REU_BANKS >= REUSD_MinSlots + 1, "the fewest banks the REU starts with must hold the page table and REUSD_MinSlots");

// Page -> its RAM, NULL while not cached: REU_Bank itself when the whole REU is in RAM, else a table in REU_Bank[0].
uint8_t **REU_PageTbl = REU_Bank;
uint32_t REU_Size;
// NULL unless the REU is SD-backed. One bit a page, set when a transfer may have written the page.
uint32_t *REUSD_Dirty;
volatile bool REUSD_MissPending;

// What thread mode changes while a C64 program runs is static, so in RAM1: a write to the heap just before a read
//  from flash can hold the PHI2 ISR open for microseconds (Constraints.md, "A write to RAM2 just before a flash read").
static uint32_t REUSD_DirtyBits[(1024ul << rmio2RAMSizeMax) >> REU_PageShift >> 5];
static uint16_t REUSD_SlotPage[MAX_REU_BANKS];    // the page each REU_Bank slot holds: slot 0 is the page table, so 1 to REUSD_Slots
static uint8_t REUSD_Slots, REUSD_NextSlot;
// Slots whose page has changes the idle write-back has seen and not yet written: its dirty bit is clear,
//  unless it has changed again since. The two times are millis(), cut to 16 bits.
static uint64_t REUSD_Held;
static struct stcREUSDHold { uint16_t FirstmS, LastmS; } REUSD_Hold[MAX_REU_BANKS];
static bool REUSD_WriteFailed;
static uint32_t REUSD_FailedmS, REUSD_WrittenmS;
static FsFile REUSD_File;
static_assert(MAX_REU_BANKS <= 64, "REUSD_Held has a bit for each");
static char *REUSD_Path;           // on the heap
static struct { uint32_t FirstSector, CardSerial; } REUSD_Opened;
static bool REUSD_Unsynced, REUSD_FailureLogged;

extern bool SDFullInit();
extern bool SDSlotFilled();

// The REU size setting in bytes; 0 for Auto, and for a value no TR menu stores.
FLASHMEM static uint32_t REUSizeSetting()
{
   const uint8_t Size = IO1[rwRegMultiIOCfg2] & rmio2RAMSizeMask;
   return Size >= rmio2RAMSizeMin && Size <= rmio2RAMSizeMax ? 1024ul << Size : 0;
}

//______________________________________________________________________________________________
// The dirty bits, which the ISR sets from inside a transfer: thread mode changes them masked.

static MASKEDRUN bool REUSDTakeDirty(uint32_t Page)
{
   __disable_irq();
   const bool Was = REUSD_Dirty[Page >> 5] & (1u << (Page & 31));
   REUSD_Dirty[Page >> 5] &= ~(1u << (Page & 31));
   __enable_irq();
   return Was;
}

static MASKEDRUN void REUSDMarkDirty(uint32_t Page)
{
   __disable_irq();
   REUSD_Dirty[Page >> 5] |= 1u << (Page & 31);
   __enable_irq();
}

// From DirectREU, after /DMA is asserted: true if every page the transfer touches is cached. A transfer
//  that may write the REU marks them dirty here, before it runs, so a write-back already under way in
//  thread mode is followed by another.
static inline bool REUSDPagesCached(uint32_t Start, uint32_t Len, bool FixREUAddr, bool Writes)
{
   uint32_t * const Dirty = REUSD_Dirty;
   if (!Dirty) return true;
   const uint32_t Mask = (REU_Size >> REU_PageShift) - 1;
   const uint32_t First = Start >> REU_PageShift;
   const uint32_t Pages = FixREUAddr ? 1 : ((Start & (RAM_Bank_Size - 1)) + Len + RAM_Bank_Size - 1) >> REU_PageShift;
   for (uint32_t Num = 0; Num < Pages; Num++)
      if (!REU_PageTbl[(First + Num) & Mask]) return false;
   if (Writes)
      for (uint32_t Num = 0; Num < Pages; Num++)
      {
         const uint32_t Page = (First + Num) & Mask;
         Dirty[Page >> 5] |= 1u << (Page & 31);
      }
   return true;
}

//______________________________________________________________________________________________
// Thread mode only from here on.

FLASHMEM static bool REUSDFileIO(bool Write, uint32_t Page, uint8_t *Buf)
{
   if (!REUSD_File.isOpen() || !REUSD_File.seekSet(Page << REU_PageShift)) return false;
   if (Write)
   {
      REUSD_Unsynced = true;
      REUSD_WrittenmS = millis();
      return REUSD_File.write(Buf, RAM_Bank_Size) == RAM_Bank_Size;
   }
   return REUSD_File.read(Buf, RAM_Bank_Size) == RAM_Bank_Size;
}

FLASHMEM static void REUSDLogFailure(const char *What, uint32_t Page)
{
   if (REUSD_FailureLogged) return;
   REUSD_FailureLogged = true;
   Serial.printf(PSTR("REU: %s $%06lx on the SD card failed\n"), What, Page << REU_PageShift);
}

// The page table is too big for RAM1. A host write pages in while the C64 runs, so each change to the table is
//  finished before the flash code that follows it.
static inline void REUSDSetPage(uint32_t Page, uint8_t *RAM)
{
   asm volatile("" ::: "memory");
   REU_PageTbl[Page] = RAM;
#ifdef __arm__  // not in the host tests
   asm volatile("dsb" ::: "memory");
#else
   asm volatile("" ::: "memory");
#endif
}

#define REUSD_SlotBit(Slot)  (1ull << (Slot))

FLASHMEM static void REUSDHold(uint8_t Slot)
{
   const uint16_t NowmS = millis();
   if (!(REUSD_Held & REUSD_SlotBit(Slot))) REUSD_Hold[Slot].FirstmS = NowmS;
   REUSD_Hold[Slot].LastmS = NowmS;
   REUSD_Held |= REUSD_SlotBit(Slot);
}

// Writes the slot's page back if it is dirty or held. False leaves it held, for a later write-back to retry.
FLASHMEM static bool REUSDWriteBack(uint8_t Slot)
{
   const uint32_t Page = REUSD_SlotPage[Slot];
   if (!REUSDTakeDirty(Page) && !(REUSD_Held & REUSD_SlotBit(Slot))) return true;
   if (REUSDFileIO(true, Page, REU_Bank[Slot]))
   {
      REUSD_Held &= ~REUSD_SlotBit(Slot);
      REUSD_WriteFailed = false;
      return true;
   }
   REUSDHold(Slot);
   REUSD_WriteFailed = true;
   REUSD_FailedmS = millis();
   REUSDLogFailure(PSTR("writing"), Page);
   return false;
}

// Caches Page in a slot that holds none of the Count pages from First, which a transfer needs together.
FLASHMEM static bool REUSDPageIn(uint32_t Page, uint32_t First, uint32_t Count)
{
   const uint32_t Mask = (REU_Size >> REU_PageShift) - 1;
   uint8_t Slot;
   uint16_t Old;
   do
   {
      Slot = 1 + REUSD_NextSlot;
      if (++REUSD_NextSlot == REUSD_Slots) REUSD_NextSlot = 0;
      Old = REUSD_SlotPage[Slot];
   } while (Old != REUSD_NoPage && ((Old - First) & Mask) < Count);

   if (Old != REUSD_NoPage)
   {
      REUSDSetPage(Old, NULL);
      if (!REUSDWriteBack(Slot))
      {
         REUSDSetPage(Old, REU_Bank[Slot]);
         return false;
      }
      REUSD_SlotPage[Slot] = REUSD_NoPage;
   }
   if (!REUSDFileIO(false, Page, REU_Bank[Slot]))
   {
      REUSDLogFailure(PSTR("reading"), Page);
      return false;
   }
   REUSD_SlotPage[Slot] = Page;
   REUSDSetPage(Page, REU_Bank[Slot]);
   return true;
}

FLASHMEM static bool REUSDCachePages(uint32_t Start, uint32_t Len, bool FixREUAddr)
{
   const uint32_t Mask = (REU_Size >> REU_PageShift) - 1;
   const uint32_t First = (Start & (REU_Size - 1)) >> REU_PageShift;
   const uint32_t Pages = FixREUAddr ? 1 : ((Start & (RAM_Bank_Size - 1)) + Len + RAM_Bank_Size - 1) >> REU_PageShift;
   for (uint32_t Num = 0; Num < Pages; Num++)
   {
      const uint32_t Page = (First + Num) & Mask;
      if (!REU_PageTbl[Page] && !REUSDPageIn(Page, First, Pages)) return false;
   }
   return true;
}

// A host write's page, cached and marked dirty; NULL if it cannot be read in.
FLASHMEM static uint8_t *REUSDHostPage(uint32_t Page)
{
   if (!REU_PageTbl[Page] && !REUSDPageIn(Page, Page, 1)) return NULL;
   REUSDMarkDirty(Page);
   return REU_PageTbl[Page];
}

// Every dirty page written back and the file synced. False if any could not be.
FLASHMEM static bool REUSDFlush()
{
   bool Flushed = true;
   for (uint8_t Slot = 1; Slot <= REUSD_Slots; Slot++)
      if (REUSD_SlotPage[Slot] != REUSD_NoPage && !REUSDWriteBack(Slot)) Flushed = false;
   if (REUSD_File.isOpen() && REUSD_Unsynced)
   {
      if (REUSD_File.sync()) REUSD_Unsynced = false;
      else Flushed = false;
   }
   return Flushed;
}

// Close and reopen around an SD.begin, as SDFullInit does: it drops the volume's cached sectors under any open file.
FLASHMEM void REUSDClose()
{
   if (!REUSD_Dirty) return;
   if (!REUSDFlush()) Serial.printf(PSTR("REU: not all of it reached the SD card\n"));
   REUSD_File.close();
}

FLASHMEM void REUSDReopen()
{
   if (!REUSD_Dirty || REUSD_File.isOpen()) return;
   if (!REUSD_File.open(&SD.sdfs, REUSD_Path, O_RDWR)) return;
   if (REUSD_File.firstSector() == REUSD_Opened.FirstSector && TRBlockCardSerial() == REUSD_Opened.CardSerial) return;
   REUSD_File.close();
   Serial.printf(PSTR("REU: %s on the card is not the REU's file; left closed\n"), REUSD_Path);
}

// Extends the file to Size with zeros. Zero is one of the banks, not yet in use. On failure the file is put
//  back as it was, or removed if Existed is false, so a card too full for the REU is not left fuller.
FLASHMEM static bool REUSDSizeFile(uint32_t Size, uint8_t *Zero, bool Existed)
{
   const uint64_t Had = REUSD_File.fileSize();
   if (Had >= Size) return true;
   Serial.printf(PSTR("REU: extending %s to %luK\n"), REUSD_Path, Size / 1024);
   memset(Zero, 0, RAM_Bank_Size);
   bool Extended = REUSD_File.seekSet(Had);
   for (uint64_t Have = Had; Extended && Have < Size; Have += RAM_Bank_Size)
   {
      const uint32_t Run = Size - Have < RAM_Bank_Size ? Size - Have : RAM_Bank_Size;
      Extended = REUSD_File.write(Zero, Run) == Run;
   }
   if (Extended && REUSD_File.sync()) return true;
   if (Existed) REUSD_File.truncate(Had);
   else REUSD_File.remove();
   return false;
}

// The path of the REU's file, on the heap: taken before the banks, which take what the heap has left. NULL, and
//  no SD-backed REU, if there is no card or no room for this either.
//  Image is the TR setting's pre-load/save image ("SD:/reu.reu"); one that is not on the SD card cannot hold the REU.
FLASHMEM static char *REUSDAllocPath(const char *Image)
{
   // SD.begin takes about 2 seconds to find an empty slot
   if (!SDSlotFilled() || !SDFullInit()) return NULL;
   const char *Path = !strncasecmp(Image, PSTR("SD:"), 3) && Image[3] == '/' && Image[4] ? Image + 3 : REUSD_DefaultPath;
   char *Copy = (char *)malloc(strlen(Path) + 1);
   if (Copy) strcpy(Copy, Path);
   return Copy;
}

// Takes over REU_Bank's NumBanks banks for an SD-backed REU of Size; Path is from REUSDAllocPath.
//  False, with every bank still the caller's and Path freed, if it cannot.
FLASHMEM static bool REUSDStart(uint32_t Size, uint8_t NumBanks, char *Path)
{
   const uint32_t Pages = Size >> REU_PageShift;
   REUSD_Path = Path;
   const bool Existed = SD.sdfs.exists(REUSD_Path);
   if (!REUSD_File.open(&SD.sdfs, REUSD_Path, O_RDWR | O_CREAT) || !REUSDSizeFile(Size, REU_Bank[1], Existed))
   {
      Serial.printf(PSTR("REU: can't make %s %luK on the SD card\n"), REUSD_Path, Size / 1024);
      REUSD_File.close();
      REUSD_Path = NULL;
      free(Path);
      return false;
   }
   REUSD_Opened = { REUSD_File.firstSector(), TRBlockCardSerial() };

   REUSD_Slots = NumBanks - 1;
   REUSD_NextSlot = 0;
   REUSD_Held = 0;
   REUSD_Unsynced = REUSD_FailureLogged = REUSD_WriteFailed = false;
   REU_Size = Size;
   uint8_t **Tbl = (uint8_t **)REU_Bank[0];
   memset(Tbl, 0, Pages * sizeof *Tbl);
   memset(REUSD_SlotPage, 0xff, sizeof REUSD_SlotPage);
   memset(REUSD_DirtyBits, 0, sizeof REUSD_DirtyBits);
   REU_PageTbl = Tbl;
   REUSD_Dirty = REUSD_DirtyBits;

   // the bottom of the REU, where most software keeps what it uses most, cached from the start
   for (uint32_t Page = 0; Page < REUSD_Slots && REUSDPageIn(Page, Page, 1); Page++);
   return true;
}

// The REU has stopped answering: its banks are still allocated, and freed by the caller.
FLASHMEM static void REUSDStop()
{
   if (!REUSD_Dirty) return;
   if (REUSD_MissPending)
   {  // the C64 is held for a transfer that will not run now
      REUSD_MissPending = false;
      if (DMA_State == DMA_S_ActiveReady) CloseDMA();
   }
   REUSDClose();
   free(REUSD_Path);
   REUSD_Path = NULL;
   REUSD_Dirty = NULL;
   REU_PageTbl = REU_Bank;
}

void DirectREU();
void REUReleaseDMA();

// Runs a held transfer once REUSDCachePages has had its go, as the ISR would have: masked, since isrPHI2
//  still runs every cycle while /DMA holds the C64. If a page could not be read, DirectREU finds it still
//  missing with the hold not free to take again, and lets the C64 go with Fault rather than Complete.
static MASKEDRUN void REUSDRunHeld(bool Paused)
{
   __disable_irq();
   REUSD_MissPending = false;
   DirectREU();
   // DirectREU let the C64 go: a host pause that came during the hold takes it again
   DMA_State = Paused ? DMA_S_StartAsynch : DMA_S_DisableReady;
   __enable_irq();
}

// While no transfer waits: holds the pages that have changed, and writes back one whose hold is over. A
//  power-off loses what was held: the last second or two of changes, REUSD_MaxHoldmS and a sync at most.
FLASHMEM static void REUSDIdleWriteBack()
{
   static uint32_t LastmS;
   static uint8_t Next;
   const uint32_t NowmS = millis();
   if (NowmS - LastmS < REUSD_IdlePagemS) return;
   LastmS = NowmS;

   for (uint8_t Slot = 1; Slot <= REUSD_Slots; Slot++)
   {
      const uint32_t Page = REUSD_SlotPage[Slot];
      if (Page != REUSD_NoPage && (REUSD_Dirty[Page >> 5] & (1u << (Page & 31))) && REUSDTakeDirty(Page)) REUSDHold(Slot);
   }

   if (REUSD_WriteFailed && NowmS - REUSD_FailedmS < REUSD_CardWaitmS) return;
   for (uint8_t Num = 0; Num < REUSD_Slots; Num++)
   {
      if (++Next > REUSD_Slots) Next = 1;
      if (!(REUSD_Held & REUSD_SlotBit(Next))) continue;
      if ((uint16_t)(NowmS - REUSD_Hold[Next].LastmS) < REUSD_QuietmS
         && (uint16_t)(NowmS - REUSD_Hold[Next].FirstmS) < REUSD_MaxHoldmS) continue;
      REUSDWriteBack(Next);
      return;
   }
   if (REUSD_Unsynced && NowmS - REUSD_WrittenmS >= REUSD_CardWaitmS && REUSD_File.isOpen())
   {
      if (REUSD_File.sync()) REUSD_Unsynced = false;
      else REUSD_WrittenmS = NowmS;
   }
}

FLASHMEM static void REUSDPoll()
{
   if (!REUSD_MissPending)
   {
      REUSDIdleWriteBack();
      return;
   }
   const uint8_t State = DMA_State;
   // A pause that came during the hold: isrPHI2 goes through its asynchronous start with /DMA already asserted.
   //  isFrozen alone does not say so: a host peek or poke lets a paused C64 go and leaves it set.
   const bool Paused = isFrozen && (State == DMA_S_TransferReady || (State >= DMA_S_StartAsynch && State <= DMA_S_StartAsynch_Wait_LWr));
   if (State != DMA_S_ActiveReady && !Paused)
   {  // a host DMA job took the hold over and released it: the C64 has gone on without the transfer
      REUSD_MissPending = false;
      REURegs[REUReg_Command] &= ~REUReg_Command_Execute;
      REURegs[REUReg_Status] |= REUReg_Status_Fault;
      return;
   }
   uint32_t Len = REURegs[REUReg_TransLengthLo] + 256 * REURegs[REUReg_TransLengthHi];
   if (Len == 0) Len = 0x10000;
   const uint32_t Start = REURegs[REUReg_REUStartAddrLo] + 256 * REURegs[REUReg_REUStartAddrMed] + 65536 * REURegs[REUReg_REUStartAddrHi];
   REUSDCachePages(Start, Len, REURegs[REUReg_AddressControl] & REUReg_AddrCont_FixREU);
   REUSDRunHeld(Paused);
}
