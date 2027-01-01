// MIT License
// 
// Copyright (c) 2026 Travis Smith
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software 
// and associated documentation files (the "Software"), to deal in the Software without 
// restriction, including without limitation the rights to use, copy, modify, merge, publish, 
// distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom 
// the Software is furnished to do so, subject to the following conditions:
// 
// The above copyright notice and this permission notice shall be included in all copies or 
// substantial portions of the Software.
// 
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING 
// BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND 
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, 
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, 
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.


//#define DbgMsgs_REU        //enable REU debug msgs 
#define Direct_REU         //use DirectREU Method instead of buffer

//choose one for REU memory;  direct: PSRAM/RAM12 only, Indirect: PSRAM only
#define USE_RAM12          //use RAM1/2 space, and the SD card for an REU larger than that (REUSD.c)
//#define USE_PSRAM          //use external PSRAM chip(s)


#ifdef USE_RAM12
   // PageTbl is DirectREU's copy of REU_PageTbl
   #define REU_RAM_READ(a,d)   d=PageTbl[a>>13][a&0x1fff]  
   #define REU_RAM_WRITE(a,d)  PageTbl[a>>13][a&0x1fff]=d  
   #define MIN_REU_BANKS 16   // 128K, smallest real REU (1700)
#elif defined(USE_PSRAM)
   #define REU_Size           0x01000000   // 16M   Range: 128k (0x00020000) to 16M (0x01000000) on 2^X boundaries
   uint8_t *pPSRAM = (uint8_t *)(0x70000000);
   extern "C" uint8_t external_psram_size;
   #define REU_RAM_READ(a,d)   d=pPSRAM[a]
   #define REU_RAM_WRITE(a,d)  pPSRAM[a]=d
#endif

#define REU_Size_Mask      (REU_Size-1)  // 17 to 24 bit addr bus size
#ifdef DbgMsgs_REU
   #define Printf_dbg_reu Serial.printf
#else
   __attribute__((always_inline)) inline void Printf_dbg_reu(...) {};
#endif

void IO2Hndlr_REU(uint8_t Address, bool R_Wn);  
static bool REUUnusedReadFF = false;   // Multi IO with the USB mouse in the set: unused registers read $FF, as "REU+USB Mouse/Disk" (IOH_MultiIO.c)
void PollingHndlr_REU();                           
void InitHndlr_REU();                           

stcIOHandlers IOHndlr_REU =
{
  "512KB REU",         //Name of handler
  &InitHndlr_REU,      //Called once at handler startup
  NULL,                //IO1 R/W handler
  &IO2Hndlr_REU,       //IO2 R/W handler
  NULL,                //ROML Read handler, in addition to any ROM data sent
  NULL,                //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_REU,   //Polled in main routine
  NULL,                //called at the end of EVERY c64 cycle
};

// Both return false when the transfer did not happen: the bus stopped clocking, or a bus
// that was still clocking did not complete the handshake or the transfer inside its ceiling
// and the DMA was released.  In the second case the C64 is running and will read the REU's
// status, so the buffered path (PollingHndlr_REU) checks each transfer: a failed one flags
// Fault instead of Complete and does not write the unread buffer into REU memory.
extern bool PerformDMA(DMA_Trans_RnW RnW, uint16_t StartAddr, uint8_t *Buffer, uint32_t Length, DMA_Addr_Mode FixC64Addr);
extern bool CloseDMA();
extern void (*fSpecialBtnChange)(bool Up_nDn);  //Pointer to function called when Special Button Changes
extern uint8_t CurrentIOHandler;

//ref: https://codebase64.net/doku.php?id=base:reu_registers
//tests:
//   REU Checker 1.0:      General check/integrity
//   CMD 1750/XL REU Test: All protocol checks
//   Sonic:                Speed test
//   NUVIES:               Faster speed test

enum enumREUregs
{
   // REU registers:
   REUReg_Status = 0,
   REUReg_Command,
   REUReg_C64StartAddrLo,
   REUReg_C64StartAddrHi,
   REUReg_REUStartAddrLo,
   REUReg_REUStartAddrMed,
   REUReg_REUStartAddrHi,
   REUReg_TransLengthLo,
   REUReg_TransLengthHi,
   REUReg_InterruptMask,
   REUReg_AddressControl,

   REUReg_NumRegs,
};

#define REUReg_Status_IntPend    0b10000000
#define REUReg_Status_Complete   0b01000000
#define REUReg_Status_Fault      0b00100000
#define REUReg_Status_256kChips  0b00010000   // 0 = 1700 (128K, 64Kbit chips), 1 = 1764/1750 (256K+ chips)

#define REUReg_Command_Execute   0b10000000
#define REUReg_Command_AutoLoad  0b00100000
#define REUReg_Command_FF00      0b00010000
#define REUReg_Command_TypeMask  0b00000011
#define REUReg_Command_TypeC2R   0b00000000
#define REUReg_Command_TypeR2C   0b00000001
#define REUReg_Command_TypeSwp   0b00000010
#define REUReg_Command_TypeVer   0b00000011

#define REUReg_IntMask_Enable    0b10000000
#define REUReg_IntMask_EndOfBlk  0b01000000
#define REUReg_IntMask_VerifErr  0b00100000

#define REUReg_AddrCont_Mask     0b11000000
#define REUReg_AddrCont_IncBoth  0b00000000
#define REUReg_AddrCont_FixREU   0b01000000
#define REUReg_AddrCont_FixC64   0b10000000
#define REUReg_AddrCont_FixBoth  0b11000000


//______________________________________________________________________________________________

#define MAX_REU_BANKS 64
uint8_t NumREU_Banks=0;
uint8_t *REU_Bank[MAX_REU_BANKS]; // Max 64 banks of 8k each, for 512k total. 
uint8_t REUMaxBanks = MAX_REU_BANKS; // the next InitHndlr_REU's largest size, then back to the max
bool REUSDWhenShort = false;   // the next InitHndlr_REU: a saved RAM size that doesn't fit in RAM goes on the SD card, or no REU
//                                runs (Multi IO, while it holds Ethernet's RAM2 back beside SwiftLink); then back to false
uint8_t REURegs[REUReg_NumRegs];

#ifdef USE_RAM12
   #include "REUSD.c"
#endif

// A host write is refused rather than wrapped by REU_Size_Mask: wrapped, it would land on top of
// whatever the sender keeps at the bottom of the REU.
FLASHMEM bool REUHostWriteFits(uint32_t Offset, uint32_t Len)
{
   return Len <= REU_Size && Offset <= REU_Size - Len;
}

// Where a host write's next bytes go, and *Run, how many of them fit before that bank ends.
//  NULL when the REU is SD-backed and that page cannot be read in from the card.
FLASHMEM uint8_t *REUBankRun(uint32_t Offset, uint32_t Len, uint32_t *Run)
{
#ifndef USE_RAM12
   #error REUBankRun writes RAM1/2 banks only
#endif
   const uint32_t At = Offset & (RAM_Bank_Size - 1);
   *Run = Len < RAM_Bank_Size - At ? Len : RAM_Bank_Size - At;
   uint8_t *Page = REUSD_Dirty ? REUSDHostPage(Offset / RAM_Bank_Size) : REU_Bank[Offset / RAM_Bank_Size];
   return Page ? Page + At : NULL;
}

#ifdef Direct_REU

extern bool DMA_RnW, DMA_FixC64Addr;
extern uint32_t DMA_Length, DMA_Count, DMA_StartAddr;
extern bool DMAByte(uint8_t *Data);

extern StructMenuItem *DriveDirMenu;

FLASHMEM void FreeREU()
{
   // the IO2 registers stop answering before the SD-backed REU writes its banks back and they are freed
   uint8_t Count = NumREU_Banks;
   NumREU_Banks = 0;
   asm volatile("" ::: "memory");
#ifdef USE_RAM12
   REUSDStop();
#endif
   FreeRAMBanks(REU_Bank, &Count);
}

void DMAByte_BASkip(uint8_t *Data1)
{
   while (!DMAByte(Data1))
   {  //skip cycle if bus not available
      //re-align to clock
      //while (!GP9_BA(ReadGPIO9)); // bus not available, wait until it is
      while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase)
      while(GP6_Phi2(ReadGPIO6));   //Find phi2 falling (start VIC phase)
      StartCycCnt = ARM_DWT_CYCCNT;
   }
}

void REUReleaseDMA()
{
   while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase)
   LastCycCnt = ARM_DWT_CYCCNT; //   Ready for next active cycle
   while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling (start VIC phase)
   //StartCycCnt = ARM_DWT_CYCCNT; //back to IRQ control
   SetDMADeassert;
   //Phi2 edges during the transfer left the interrupt pending: clear it so the next isrPHI2
   //is the CPU's first cycle, not a stale entry in this VIC phase that makes it late.
   //Matters when the CPU resumes in cart ROM (e.g. Super Snapshot's REU probe at $F783)
   GPIO6_ISR = CORE_PIN1_BITMASK;  //PHI2_PIN, write-1-to-clear
   NVIC_CLEAR_PENDING(IRQ_GPIO6789);
}

void DirectREU()
{  //sent here directly from *within the ISR* to incorporate DMA and (PS)RAM REU transfers
   // Either from REU_FF00_W_Check or REUReg_Command_Execute; or, with interrupts masked, from
   // REUSDRunHeld once the pages of a transfer that missed the cache are in

   uint32_t StartTime = micros();

   // The C64 runs, and can start this transfer, while a host DMA job is set up and waiting to
   // start its next slice; that job reads the same DMA_* state once this returns.
   const bool JobRnW = DMA_RnW, JobFixC64Addr = DMA_FixC64Addr;
   const uint32_t JobLength = DMA_Length, JobCount = DMA_Count, JobStartAddr = DMA_StartAddr;

   uint8_t Data1, Data2;
   uint32_t REU_StartAddr = REU_Size_Mask & (REURegs[REUReg_REUStartAddrLo] + 256*REURegs[REUReg_REUStartAddrMed] + 256*256*REURegs[REUReg_REUStartAddrHi]);
   DMA_Length = REURegs[REUReg_TransLengthLo] + 256*REURegs[REUReg_TransLengthHi];
   if (DMA_Length == 0) DMA_Length = 0x10000;  //full 64k if set to zero
   DMA_Count = 0;
   DMA_StartAddr = REURegs[REUReg_C64StartAddrLo] + 256*REURegs[REUReg_C64StartAddrHi];
   
   DMA_FixC64Addr = REURegs[REUReg_AddressControl] & REUReg_AddrCont_FixC64;
   bool FixREUAddr = REURegs[REUReg_AddressControl] & REUReg_AddrCont_FixREU;
   bool ErrOut = false;
   //uint32_t MisCount = 0;
   
   //Assert DMA in following VIC phase (IO write just occurred)
   while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling (start VIC phase)
   StartCycCnt = ARM_DWT_CYCCNT;
   WaitUntil_nS(nS_DMAAssert); 
   SetDMAAssert;
   
   Printf_dbg_reu("Execute REU x-fer\n");
   Printf_dbg_reu(" Reg start: Stat:$%02x Cmd:$%02x C64:$%02x%02x REU:$%02x%02x%02x Len:$%02x%02x IntM:$%02x AddC:$%02x\n",
      REURegs[REUReg_Status], REURegs[REUReg_Command], REURegs[REUReg_C64StartAddrHi], REURegs[REUReg_C64StartAddrLo], 
      REURegs[REUReg_REUStartAddrHi], REURegs[REUReg_REUStartAddrMed], REURegs[REUReg_REUStartAddrLo], 
      REURegs[REUReg_TransLengthHi], REURegs[REUReg_TransLengthLo], REURegs[REUReg_InterruptMask], REURegs[REUReg_AddressControl]);

#ifdef USE_RAM12
   uint8_t ** const PageTbl = REU_PageTbl;
   const uint8_t Type = REURegs[REUReg_Command] & REUReg_Command_TypeMask;
   if (!REUSDPagesCached(REU_StartAddr, DMA_Length, FixREUAddr, Type == REUReg_Command_TypeC2R || Type == REUReg_Command_TypeSwp))
   {  //SD-backed and a page is not in RAM: the C64 stays held while PollingHndlr_REU reads it in
      DMA_RnW = JobRnW;
      DMA_FixC64Addr = JobFixC64Addr;
      DMA_Length = JobLength;
      DMA_Count = JobCount;
      DMA_StartAddr = JobStartAddr;
      if (DMA_State == DMA_S_DisableReady)
      {
         REUSD_MissPending = true;
         DMA_State = DMA_S_ActiveReady;
         return;
      }
      //a host job is mid-handshake on /DMA, which the hold would take from it; or this is REUSDRunHeld,
      //   and the page could not be read
      REURegs[REUReg_Command] &= ~REUReg_Command_Execute;
      REURegs[REUReg_Status] |= REUReg_Status_Fault;
      REUReleaseDMA();
      return;
   }
#endif

   //wait for 6510 to give up the bus
   while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase)
   while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling (start VIC phase)

   //while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase)  <move this inside loop?????

   // mask applied to ModREUAddr to prevent writing outside REU into freed memory
   const uint32_t Mask = REU_Size_Mask; // Saves some cycles
   while(DMA_Count < DMA_Length && !ErrOut)
   {
      uint32_t ModREUAddr = (FixREUAddr ? REU_StartAddr : REU_StartAddr+DMA_Count) & Mask;

      //align to falling edge:
      while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase)  <move this out of loop?????
      while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling (start VIC phase)
      StartCycCnt = ARM_DWT_CYCCNT;
   
      switch (REURegs[REUReg_Command] & REUReg_Command_TypeMask)
      {
         case REUReg_Command_TypeC2R:
            //read C64 in x-fer phase, then write to REU in VIC
            DMA_RnW = true; //true=read, false=write
            DMAByte_BASkip(&Data1);
            REU_RAM_WRITE(ModREUAddr, Data1);
            break;
            
         case REUReg_Command_TypeR2C:
            //read from REU in VIC, then write C64 in x-fer phase 
            REU_RAM_READ(ModREUAddr, Data1); //read REU into Data1
#ifdef USE_PSRAM       
            //Look for slow PSRAM read and give an extra clock if needed
            //too slow fails size detect in both REU tests
            //nSToCyc() now parenthesizes N (Common_Defs.h) - the old "-90" here relied on
            //   nSToCyc's precedence bug (was computing nS_DMASetup - nSToCyc(90), not
            //   nSToCyc(nS_DMASetup - 90)). "+9" reproduces that same arm point (within
            //   ~1-2 cycles, PAL or NTSC) under the corrected macro - by calculation only,
            //   not re-verified on hardware; USE_PSRAM isn't in active use (2026-09-11).
            //   Original empirical sweep, now against the buggy value this replicates:
            //   75: not enough, 80: intermittent, 85: OK (PAL). NUVIES: 90,95,105,125: silent
            //   works but glitchy; 85: nope
            if(ARM_DWT_CYCCNT - StartCycCnt > nSToCyc(nS_DMASetup+9))
            {  //missed completing read within VIC cycle, wait for next one.
               //MisCount++;
               while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase, in case it's not there yet)
               while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling (start VIC phase)
               StartCycCnt = ARM_DWT_CYCCNT;
            }
#endif
            DMA_RnW = false; //true=read, false=write
            DMAByte_BASkip(&Data1);
            break;
            
         case REUReg_Command_TypeSwp:
            //read both and swap
            REU_RAM_READ(ModREUAddr, Data1); //read REU into Data1
#ifdef USE_PSRAM       
            //Look for slow PSRAM read and give an extra clock if needed
            //fixes block missing pixels during Bit Fill in CMD 1750 Test:
            //Same nSToCyc precedence fix as the TypeR2C case above - old "-85" relied on the
            //   bug, "+14" reproduces the same arm point under the corrected macro (by
            //   calculation only, not re-verified - USE_PSRAM isn't in active use, 2026-09-11)
            if(ARM_DWT_CYCCNT - StartCycCnt > nSToCyc(nS_DMASetup+14)) // nS_DMASetup
            {  //missed completing read within VIC cycle, wait for next one.
               //MisCount++;
               while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase, in case it's not there yet)
               while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling (start VIC phase)
               StartCycCnt = ARM_DWT_CYCCNT;
            }
#endif
            DMA_RnW = true; //true=read, false=write
            DMAByte_BASkip(&Data2); //read C64 into Data2

            //clock/part 2:
            //while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising (start transfer phase)  <Needed?????
            while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling (start VIC phase)
            StartCycCnt = ARM_DWT_CYCCNT;

            DMA_RnW = false; //true=read, false=write
            DMAByte_BASkip(&Data1);  //write Data1 to C64
            REU_RAM_WRITE(ModREUAddr, Data2); //write Data2 to REU
            break;
            
         case REUReg_Command_TypeVer:
            //read both and verify
            DMA_RnW = true; //true=read, false=write
            DMAByte_BASkip(&Data2); //read C64 into Data2
            REU_RAM_READ(ModREUAddr, Data1); //read REU into Data1

            if(Data1 != Data2) 
            {
               Printf_dbg_reu(" --Miscompare!-- C64 $%04x=$%02x  REU $%06x=$%02x\n", DMA_StartAddr+DMA_Count, Data2, REU_StartAddr+DMA_Count, Data1);
               REURegs[REUReg_Status] |= REUReg_Status_Fault;
               if ((REURegs[REUReg_InterruptMask] & REUReg_IntMask_Enable) &&
                   (REURegs[REUReg_InterruptMask] & REUReg_IntMask_VerifErr))
               {
                  REURegs[REUReg_Status] |= REUReg_Status_IntPend;
                  SetIRQAssert;
               }
               //todo: update address regs with current/miscompare address(DMA_Count)
               //  small conflict with Process Address Control Register below...
               ErrOut = true; //break out of while loop...
            }
            break;
      }
      DMA_Count++;
   }
   
  
// REU Execution complete
   Printf_dbg_reu(" Type %d  Len: $%04x ", REURegs[REUReg_Command] & REUReg_Command_TypeMask, DMA_Length);
   Printf_dbg_reu(" C64: $%04x  REU: $%06x  data1: $%02x\n", DMA_StartAddr, REU_StartAddr, Data1);
      
// Process Interrupt Mask Register
   if ((REURegs[REUReg_InterruptMask] & REUReg_IntMask_Enable) &&
       (REURegs[REUReg_InterruptMask] & REUReg_IntMask_EndOfBlk))
   {
      REURegs[REUReg_Status] |= REUReg_Status_IntPend;
      SetIRQAssert;
   }

// Process Address Control Register
   if ((REURegs[REUReg_Command] & REUReg_Command_AutoLoad) == 0)
   {  //autoload disabled
      if (!FixREUAddr)
      {  //not fixed address, show final count
         REU_StartAddr += DMA_Length;
         REURegs[REUReg_REUStartAddrLo]  =      REU_StartAddr  & 0xff;
         REURegs[REUReg_REUStartAddrMed] =  (REU_StartAddr>>8) & 0xff;
         REURegs[REUReg_REUStartAddrHi]  = (REU_StartAddr>>16) & 0xff;
      }
      
      if (!DMA_FixC64Addr)
      {  //not fixed address, show final count
         DMA_StartAddr += DMA_Length;
         REURegs[REUReg_C64StartAddrLo]  =      DMA_StartAddr & 0xff;
         REURegs[REUReg_C64StartAddrHi]  = (DMA_StartAddr>>8) & 0xff;
      }
         
      REURegs[REUReg_TransLengthHi] = 0;
      REURegs[REUReg_TransLengthLo] = 1;
   }
   
   REURegs[REUReg_Command] &= ~REUReg_Command_Execute;  //clear execution bit
   REURegs[REUReg_Status] |= REUReg_Status_Complete;   //flag complete
   
   StartTime = micros() - StartTime;  
   Printf_dbg_reu(" Reg end:   Stat:$%02x Cmd:$%02x C64:$%02x%02x REU:$%02x%02x%02x Len:$%02x%02x IntM:$%02x AddC:$%02x\n",
      REURegs[REUReg_Status], REURegs[REUReg_Command], REURegs[REUReg_C64StartAddrHi], REURegs[REUReg_C64StartAddrLo], 
      REURegs[REUReg_REUStartAddrHi], REURegs[REUReg_REUStartAddrMed], REURegs[REUReg_REUStartAddrLo], 
      REURegs[REUReg_TransLengthHi], REURegs[REUReg_TransLengthLo], REURegs[REUReg_InterruptMask], REURegs[REUReg_AddressControl]);
   Printf_dbg_reu(" Type %d REU xfer took %luuS\n", REURegs[REUReg_Command] & REUReg_Command_TypeMask, StartTime);
   //Printf_dbg_reu(" Type %d REU xfer took %luuS, Miss Count=%lu\n", REURegs[REUReg_Command] & REUReg_Command_TypeMask, StartTime, MisCount);
#ifdef DbgMsgs_REU
   Serial.flush();  //debug only: this runs inside isrPHI2, and can collide with a print already in progress in the main loop
#endif

   REUReleaseDMA();

   DMA_RnW = JobRnW;
   DMA_FixC64Addr = JobFixC64Addr;
   DMA_Length = JobLength;
   DMA_Count = JobCount;
   DMA_StartAddr = JobStartAddr;
}
#endif

   
bool REU_FF00_W_Check(uint16_t Address, bool R_Wn)
{
   if (Address == 0xff00 && !R_Wn) 
   { //Trigger REU start NOW
      fBusSnoop = NULL;
#ifdef Direct_REU
      DirectREU();
      return true; //skip the rest of the cycle, DMA occurred
#else
      DMA_State = DMA_S_StartImmediate;   //activate immediately
#endif
   }
   return false;  //continue cycle
}

#ifndef Direct_REU
#ifdef USE_PSRAM
FLASHMEM void ReadWriteREU(bool RnW, uint32_t REUAddr, uint8_t *REUBuf, uint16_t REULength, bool FixREUAddr)
{
   uint32_t StartuS = micros();
      
   //arm_dcache_flush((void *)pPSRAM, REU_Size);
   if (RnW)
   {  //read PSRAM
      if (FixREUAddr) 
      {
         REUBuf[0] = pPSRAM[REUAddr]; // read first location...
         for (uint16_t count = 1; count < REULength; count++) REUBuf[count]=REUBuf[0]; // and copy to the rest
      }
      else for(uint32_t cnt = 0; cnt<REULength; cnt++) REUBuf[cnt]=pPSRAM[REUAddr+cnt];
   }
   else
   {  //write PSRAM
      if (FixREUAddr) pPSRAM[REUAddr]=REUBuf[REULength-1];  //memcpy(pPSRAM, REUBuf+REULength-1, 1); //just write last byte to first buffer location
      else for(uint32_t cnt = 0; cnt<REULength; cnt++) pPSRAM[REUAddr+cnt]=REUBuf[cnt];
   }
   
   Printf_dbg_reu(" %luuS PSRAM R/W\n", micros()-StartuS);
}
#endif
#endif  // !Direct_REU


FLASHMEM void Save_REU()
{
#ifndef USE_RAM12
   #error Save_REU saves RAM1/2 banks only
#endif
   if (REUSD_Dirty)
   {  // the SD card already holds the REU: the cached pages are what to save
      Serial.printf(REUSDFlush() ? PSTR("REU saved to %s\n") : PSTR("REU: not all of it reached %s\n"), REUSD_Path);
      return;
   }
   char Filename[MaxPathLength];
   EEPreadStr(eepAdREUFilename, Filename);
   SaveRAMBanks(REU_Bank, NumREU_Banks, Filename);
}

// This only applies to REU-Only mode. 
// With Freeze cart see SpecialBtn_FreezeCRT_REU in IOH_RetroReplay.c
FLASHMEM void SpecialBtn_REU(bool Up_nDn)
{
   // on button release save REU contents
   if(Up_nDn) Save_REU();
}

//______________________________________________________________________________________________

FLASHMEM void InitHndlr_REU()
{
   FreeREU(); // free reu memory
   REUUnusedReadFF = false;   // Multi IO sets it after this when the USB mouse is in its set
   PendingfBusSnoop = NULL; //not fBusSnoop directly -- may race a pending PRG-load handshake, see HandshakeSnoop
   //set reg defaults:
   uint8_t REURegsInit[REUReg_NumRegs]={0x10, 0x10, 0x00, 0x00, 0x00, 0x00, 0xf8, 0xff, 0xff, 0x1f, 0x3f};
   memcpy(REURegs, REURegsInit, REUReg_NumRegs);
   
#ifdef Direct_REU
   Printf_dbg_reu("Direct REU mode\n");
#else
   Printf_dbg_reu("Indirect REU mode\n");
#endif   

#ifdef USE_RAM12
   // the TR menu's REU size setting: up to 512K is RAM, as much of it as there is; more is on the SD card (REUSD.c)
   const uint32_t MaxRAM = MAX_REU_BANKS * RAM_Bank_Size;
   static_assert(1024ul << rmio2RAMSizeMaxRAM == MAX_REU_BANKS * RAM_Bank_Size, "the TR menu says (RAM) up to rmio2RAMSizeMaxRAM");
   const uint32_t SetSize = REUSizeSetting();
   const bool OnSD = SetSize > MaxRAM;
   char Filename[MaxPathLength];  //the pre-load/save image chosen in the TR menu
   EEPreadStr(eepAdREUFilename, Filename);
   char *SDPath = OnSD ? REUSDAllocPath(Filename) : NULL;
   uint8_t MaxBanks = REUMaxBanks;   //what Multi IO leaves the REU (IOS_RAMBanks), else all of it; back to the max for the next start
   REUMaxBanks = MAX_REU_BANKS;
   const bool SDWhenShort = REUSDWhenShort && SetSize && !OnSD;
   REUSDWhenShort = false;
   if (SetSize && !OnSD && SetSize / RAM_Bank_Size < MaxBanks) MaxBanks = SetSize / RAM_Bank_Size;
   uint8_t Count = AllocRAMBanks(REU_Bank, MaxBanks, MIN_REU_BANKS, !SDPath && !SDWhenShort);
   if (Count == 0)
   {
      free(SDPath);
      Serial.printf("REU is disabled\n");
      return;
   }

   bool SDStarted;
   if (SDWhenShort && Count < SetSize / RAM_Bank_Size)
   {  // the saved size wins over RAM: all of it on the card, as much as RAM holds cached, or no REU at all
      SDPath = REUSDAllocPath(Filename);
      if (!SDPath || !REUSDStart(SetSize, Count, SDPath))
      {
         FreeRAMBanks(REU_Bank, &Count);
         Serial.printf(PSTR("REU: %luK doesn't fit in RAM, and the SD card can't hold it: REU is disabled\n"), SetSize / 1024);
         return;
      }
      SDStarted = true;
   }
   else SDStarted = SDPath && REUSDStart(SetSize, Count, SDPath);

   if (SDStarted)
   {
      Serial.printf(PSTR("REU Size: %luK bytes, kept in %s on the SD card, %luK of it in RAM\n"),
         REU_Size / 1024, REUSD_Path, (uint32_t)REUSD_Slots * RAM_Bank_Size / 1024);
   }
   else
   {
      if (OnSD) Serial.printf(PSTR("REU: no %luK REU on the SD card, using RAM\n"), SetSize / 1024);
      TrimRAMBanksToPowerOf2(REU_Bank, &Count);
      REU_PageTbl = REU_Bank;
      REU_Size = (uint32_t)Count * RAM_Bank_Size;
   }
   NumREU_Banks = Count;  //IO2 answers from here on

   //Status bit 4 reflects final size: 1700 (128K or less) used 64Kbit chips, 1764/1750 used 256Kbit
   if (REU_Size > 0x20000) REURegs[REUReg_Status] |=  REUReg_Status_256kChips;
   else                    REURegs[REUReg_Status] &= ~REUReg_Status_256kChips;

   fSpecialBtnChange = &SpecialBtn_REU;  //REU RAM is ready; enable button now so a failed/missing preload below doesn't skip it
   if (REUSD_Dirty) return;
   Serial.printf("REU Size: %luK bytes\n", (uint32_t)REU_Size / 1024);

   LoadRAMBanks(REU_Bank, NumREU_Banks, Filename);
   
#elif defined(USE_PSRAM)
   //higher clock speed and shorter CS setup/hold do help, but still not enough for NUVIEs w/ sound

   // //ref: https://forum.pjrc.com/index.php?threads/faster-way-to-read-a-single-byte-from-flash-or-ext-psram.73428/
   // //set sclk to 132 Mhz: (default CCM_CBCMR=95AE8304 (105.6 MHz))
   // CCM_CCGR7 |= CCM_CCGR7_FLEXSPI2(CCM_CCGR_OFF);
   // CCM_CBCMR = (CCM_CBCMR & ~(CCM_CBCMR_FLEXSPI2_PODF_MASK | CCM_CBCMR_FLEXSPI2_CLK_SEL_MASK))
   //    | CCM_CBCMR_FLEXSPI2_PODF(4) | CCM_CBCMR_FLEXSPI2_CLK_SEL(2); // 528/5 = 132 MHz
   // CCM_CCGR7 |= CCM_CCGR7_FLEXSPI2(CCM_CCGR_ON);
   // 
   // //FlexSPI setup:
   // FLEXSPI2_INTEN = 0;
   // FLEXSPI2_FLSHA1CR0 = 0x2000; // 8 MByte    
   // //default: TCSH=3, TCSS=3 (CS Setup/Hold)
   // FLEXSPI2_FLSHA1CR1 = FLEXSPI_FLSHCR1_CSINTERVAL(2)
   //    | FLEXSPI_FLSHCR1_TCSH(0) | FLEXSPI_FLSHCR1_TCSS(0);
   // FLEXSPI2_FLSHA1CR2 = FLEXSPI_FLSHCR2_AWRSEQID(6) | FLEXSPI_FLSHCR2_AWRSEQNUM(0)
   //         | FLEXSPI_FLSHCR2_ARDSEQID(5) | FLEXSPI_FLSHCR2_ARDSEQNUM(0);

   uint8_t size = external_psram_size;
   Serial.printf("PSRAM Memory: %dMB\n", size);
   if (size == 0) return;
   const float clocks[4] = {396.0f, 720.0f, 664.62f, 528.0f};
   const float frequency = clocks[(CCM_CBCMR >> 8) & 3] / (float)(((CCM_CBCMR >> 29) & 7) + 1);
   Serial.printf(" CCM_CBCMR=%08X (%.1f MHz)\n", CCM_CBCMR, frequency);
   Serial.printf(" PSRAM loc: $%08x\n", pPSRAM);
   fSpecialBtnChange = &SpecialBtn_REU;

#endif

}  //InitHndlr_REU


// Out of line: inlined, it costs every REU register access a push and pop on entry
__attribute__((noinline)) static void IO2Read_NoREU(uint8_t Address)
{
   if (CurrentIOHandler == IOH_REU_TRPage) USBMouse_IO2Read(Address);
}

void IO2Hndlr_REU(uint8_t Address, bool R_Wn)
{
   #ifdef DbgIOTraceLog
      BigBuf[BigBufCount] = Address | IOTLIO2; //initialize w/ address
   #endif

   if (NumREU_Banks == 0)
   {  // no REU: its registers don't respond, looks like open bus
      if (R_Wn) IO2Read_NoREU(Address);
      return;
   }

   uint8_t PageAddress = Address;
   Address &= 0x1f; //only 5 register address lines, regs are ghosted over $DFxx 8x
   if (R_Wn) //High (IO2 Read)
   {
      if (Address < REUReg_NumRegs) DataPortWriteWaitLog(REURegs[Address]);
      else if (CurrentIOHandler == IOH_REU_TRPage)
      {
         // the mouse's $DF30 is a repeat of the unused registers
         if (!USBMouse_IO2Read(PageAddress)) DataPortWriteWaitLog(0xff); // a 1764's unused registers; the TR's GEOS drivers look for the block device at $DF10 first
      }
      else if (REUUnusedReadFF) DataPortWriteWaitLog(0xff);   // beside the mouse in Multi IO: not a repeat that could pass for "TRB"
      
      if (Address == REUReg_Status) 
      {
         REURegs[REUReg_Status] &= 0x1f; //clear bits 7:5
         SetIRQDeassert;
      }
   }
   else  // IO2 write
   {
      if (Address < REUReg_NumRegs && Address != REUReg_Status) 
      {
         REURegs[Address] = DataPortWaitRead();  
   #ifdef DbgIOTraceLog
         BigBuf[BigBufCount] |= (REURegs[Address]<<8) | IOTLDataValid;
   #endif
      }
      
      if (Address == REUReg_Command)
      {
         if (REURegs[Address] & REUReg_Command_Execute)
         {
            if (REURegs[Address] & REUReg_Command_FF00) //1=disable FF00 decode
            { //Trigger REU start NOW
               if (fBusSnoop == &REU_FF00_W_Check) fBusSnoop = NULL; //in case it was activated then turned off before trigger
#ifdef Direct_REU
               DirectREU();
#else
               DMA_State = DMA_S_StartImmediate;   //activate immediately
#endif
            }
            else
            { //delay trigger for FF00 Write
               fBusSnoop = &REU_FF00_W_Check; 
            }
         }
      }

      //BigBuf[BigBufCount] |= (DataPortWaitRead()<<8) | IOTLDataValid;
      //Printf_dbg_reu("reuwr $de%02x:$%02x\n", Address, REURegs[Address]);
   }
   #ifdef DbgIOTraceLog
      if (R_Wn) BigBuf[BigBufCount] |= IOTLRead;
      if (BigBufCount < BigBufSize-1) BigBufCount++; //last entry is scratch, rewritten once full
   #endif
}


FLASHMEM void PollingHndlr_REU()
{
#ifdef USE_RAM12
   if (REUSD_Dirty) REUSDPoll();
#endif
#ifndef Direct_REU
   //buffer/indirect implementation:
   if (DMA_State != DMA_S_ActiveReady) return;

//DMA asserted, Do REU transfer
   uint32_t StartTime = micros();  
   uint32_t REULength = REURegs[REUReg_TransLengthLo] + 256*REURegs[REUReg_TransLengthHi];
   if (REULength == 0) REULength = 0x10000;  //full 64k if set to zero
   uint8_t *REUBuf = (uint8_t*)malloc(REULength); //allocate space
   uint32_t REUAddr = REU_Size_Mask & (REURegs[REUReg_REUStartAddrLo] + 256*REURegs[REUReg_REUStartAddrMed] + 256*256*REURegs[REUReg_REUStartAddrHi]);
   uint32_t C64Addr = REURegs[REUReg_C64StartAddrLo] + 256*REURegs[REUReg_C64StartAddrHi];
   
   DMA_Addr_Mode FixC64Addr = (REURegs[REUReg_AddressControl] & REUReg_AddrCont_FixC64) ? DMA_ADDR_FIXED : DMA_ADDR_INCREMENT;
   bool FixREUAddr = REURegs[REUReg_AddressControl] & REUReg_AddrCont_FixREU;
   
   Printf_dbg_reu("Execute REU x-fer\n");
   Printf_dbg_reu(" Reg start: Stat:$%02x Cmd:$%02x C64:$%02x%02x REU:$%02x%02x%02x Len:$%02x%02x IntM:$%02x AddC:$%02x\n",
      REURegs[REUReg_Status], REURegs[REUReg_Command], REURegs[REUReg_C64StartAddrHi], REURegs[REUReg_C64StartAddrLo], 
      REURegs[REUReg_REUStartAddrHi], REURegs[REUReg_REUStartAddrMed], REURegs[REUReg_REUStartAddrLo], 
      REURegs[REUReg_TransLengthHi], REURegs[REUReg_TransLengthLo], REURegs[REUReg_InterruptMask], REURegs[REUReg_AddressControl]);

   //false once any C64-side transfer fails: the buffer it was to fill holds whatever malloc
   //   left there, so nothing is written to REU memory from it and the status says Fault
   bool Moved = true;

   switch (REURegs[REUReg_Command] & REUReg_Command_TypeMask)
   {
      case REUReg_Command_TypeC2R:
         Moved = PerformDMA(DMA_READ, C64Addr, REUBuf, REULength, FixC64Addr); //read C64 into buffer
         if (Moved) ReadWriteREU(false, REUAddr, REUBuf, REULength, FixREUAddr);       //Write to REU
         break;
      case REUReg_Command_TypeR2C:
         ReadWriteREU(true, REUAddr, REUBuf, REULength, FixREUAddr);      //read REU into buffer
         Moved = PerformDMA(DMA_WRITE, C64Addr, REUBuf, REULength, FixC64Addr); //write to C64
         break;
      case REUReg_Command_TypeSwp:
      {  //read both and swap
         uint8_t *C64Buf = (uint8_t*)malloc(REULength); //allocate space
         Moved = PerformDMA(DMA_READ, C64Addr, C64Buf, REULength, FixC64Addr); //read C64 into C64Buf 
         if (Moved)
         {
            ReadWriteREU(true, REUAddr, REUBuf, REULength, FixREUAddr); //read REU into REUBuf 

            //C64 side first: if that write fails the REU is left untouched, rather than
            //   holding the C64's data while the C64 still holds its own
            Moved = PerformDMA(DMA_WRITE, C64Addr, REUBuf, REULength, FixC64Addr); //write REUBuf into C64
            if (Moved) ReadWriteREU(false, REUAddr, C64Buf, REULength, FixREUAddr); //write C64Buf into REU
         }

         free(C64Buf);
      }
         break;
         
      case REUReg_Command_TypeVer:
      {  //read both and verify
         uint8_t *C64Buf = (uint8_t*)malloc(REULength); //allocate space
         uint32_t ByteNum = 0;
         Moved = PerformDMA(DMA_READ, C64Addr, C64Buf, REULength, FixC64Addr); //read C64 into C64Buf
         ReadWriteREU(true, REUAddr, REUBuf, REULength, FixREUAddr); //read REU into REUBuf
         
         while (Moved && ByteNum < REULength)
         {  //Compare the two buffers
            if(REUBuf[ByteNum] != C64Buf[ByteNum]) 
            {
               Printf_dbg_reu(" --Miscompare!-- at $%04x\n", ByteNum);
               REURegs[REUReg_Status] |= REUReg_Status_Fault;
               if ((REURegs[REUReg_InterruptMask] & REUReg_IntMask_Enable) &&
                   (REURegs[REUReg_InterruptMask] & REUReg_IntMask_VerifErr))
               {
                  REURegs[REUReg_Status] |= REUReg_Status_IntPend;
                  SetIRQAssert;
               }
               //todo: update address regs with current/miscompare address(ByteNum)
               //  small conflict with Process Address Control Register below...
               break;
            }
            ByteNum++;
         }
         free(C64Buf);
      }
         break;
   }
   
// REU Execution complete
   Printf_dbg_reu(" Type %d  Len: $%04x ", REURegs[REUReg_Command] & REUReg_Command_TypeMask, REULength);
   Printf_dbg_reu(" C64: $%04x  REU: $%06x  data[0]: $%02x\n", C64Addr, REUAddr, REUBuf[0]);

   free(REUBuf);
      
// Process Interrupt Mask Register
   if (Moved &&
       (REURegs[REUReg_InterruptMask] & REUReg_IntMask_Enable) &&
       (REURegs[REUReg_InterruptMask] & REUReg_IntMask_EndOfBlk))
   {
      REURegs[REUReg_Status] |= REUReg_Status_IntPend;
      SetIRQAssert;
   }

// Process Address Control Register
   //   skipped when nothing moved: the registers still describe the transfer that was asked for
   if (Moved && (REURegs[REUReg_Command] & REUReg_Command_AutoLoad) == 0)
   {  //autoload disabled
      if (!FixREUAddr)
      {  //not fixed address, show final count
         REUAddr += REULength;
         REURegs[REUReg_REUStartAddrLo]  =      REUAddr  & 0xff;
         REURegs[REUReg_REUStartAddrMed] =  (REUAddr>>8) & 0xff;
         REURegs[REUReg_REUStartAddrHi]  = (REUAddr>>16) & 0xff;
      }
      
      if (!FixC64Addr)
      {  //not fixed address, show final count
         C64Addr += REULength;
         REURegs[REUReg_C64StartAddrLo]  =      C64Addr & 0xff;
         REURegs[REUReg_C64StartAddrHi]  = (C64Addr>>8) & 0xff;
      }
         
      REURegs[REUReg_TransLengthHi] = 0;
      REURegs[REUReg_TransLengthLo] = 1;
   }
   
   REURegs[REUReg_Command] &= ~REUReg_Command_Execute;  //clear execution bit
   if (Moved) REURegs[REUReg_Status] |= REUReg_Status_Complete;   //flag complete
   else       REURegs[REUReg_Status] |= REUReg_Status_Fault;      //a C64-side transfer did not happen
   
   StartTime = micros() - StartTime;  

   Printf_dbg_reu(" Reg end:   Stat:$%02x Cmd:$%02x C64:$%02x%02x REU:$%02x%02x%02x Len:$%02x%02x IntM:$%02x AddC:$%02x\n",
      REURegs[REUReg_Status], REURegs[REUReg_Command], REURegs[REUReg_C64StartAddrHi], REURegs[REUReg_C64StartAddrLo], 
      REURegs[REUReg_REUStartAddrHi], REURegs[REUReg_REUStartAddrMed], REURegs[REUReg_REUStartAddrLo], 
      REURegs[REUReg_TransLengthHi], REURegs[REUReg_TransLengthLo], REURegs[REUReg_InterruptMask], REURegs[REUReg_AddressControl]);
   Printf_dbg_reu(" REU xfer took %luuS\n", StartTime);

   Serial.flush();
   
   CloseDMA();  //release DMA last so no cycles have passed on the 6510
#endif
}

//______________________________________________________________________________________________
// The REU with the TR's USB mouse and block device beside it in IO1, where a GEOS that found the REU looks for them

void PollingHndlr_REU_TRPage();
void InitHndlr_REU_TRPage();
void IO1Hndlr_REU_TRPage(uint8_t Address, bool R_Wn);

stcIOHandlers IOHndlr_REU_TRPage =
{
  "REU+USB Mouse/Disk", //Name of handler
  &InitHndlr_REU_TRPage, //Called once at handler startup
  &IO1Hndlr_REU_TRPage, //IO1 R/W handler
  &IO2Hndlr_REU,       //IO2 R/W handler
  NULL,                //ROML Read handler, in addition to any ROM data sent
  NULL,                //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_REU_TRPage, //Polled in main routine
  NULL,                //called at the end of EVERY c64 cycle
};

FLASHMEM void InitHndlr_REU_TRPage()
{
   InitUSBMouse();
   InitTRBlock();
   InitHndlr_REU();
}

FLASHMEM void PollingHndlr_REU_TRPage()
{
   PollUSBMouse();
   PollTRBlock();
   PollingHndlr_REU();
}

void IO1Hndlr_REU_TRPage(uint8_t Address, bool R_Wn)
{
   TRPageIO(Address, R_Wn, false);
}
