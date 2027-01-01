// MIT License
// 
// Copyright (c) 2023 Travis Smith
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


#ifdef Fab04_FullDMACapable
   extern void DMATransferISR();
#endif

// The USB controller's registers sit behind the same CPU bus port as the GPIO isrPHI2
// reads, and under USB load one access can take a few hundred nS. One still in flight
// when Phi2 rises holds isrPHI2's first GPIO read back far enough that a read's data is
// driven, or a write's data sampled, after Phi2 falls. The patched Teensy core
// (tools/lib/usb-register-window.mjs) calls this before every USB1 register access.
#define nS_USBAccessDeadline  600  // latest start after Phi2 rise that still finishes before the next one
#define nS_USBPrimeDeadline   400  // ENDPTPRIME, measured taking ~700 nS while the controller primes: ends after the next rise, before its first GPIO read
#define nS_USBPrimeMaxWait   5000  // cartridge ROM cycles can keep isrPHI2 busy past the prime deadline
#define nS_USBNoPhi2         1500  // no rise stamp for this long: Phi2 is not running, nothing to wait for

#if !defined(USB_DISABLED)
static FASTRUN bool usb1_wait_for_window(uint32_t Deadline, uint32_t MaxWait)
{
   const uint32_t NoPhi2 = nSToCyc(nS_USBNoPhi2), Began = ARM_DWT_CYCCNT;
   // EmulateVicCycles keeps isrPHI2 busy past every deadline in every cycle.
   while (!EmulateVicCycles)
   {
      uint32_t Since = ARM_DWT_CYCCNT - LastCycCnt;
      if (Since < Deadline || Since > NoPhi2) return true;
      if (ARM_DWT_CYCCNT - Began > MaxWait) return false;
   }
   return true;
}

extern "C" FASTRUN IMXRT_REGISTER32_t *usb1_regs_in_phi2_window()
{
   __asm__ volatile("dsb" ::: "memory"); //posted writes still draining would outlast the check
   usb1_wait_for_window(nSToCyc(nS_USBAccessDeadline), UINT32_MAX);
   return &IMXRT_USB1;
}

extern "C" FASTRUN IMXRT_REGISTER32_t *usb1_prime_in_phi2_window()
{
   __asm__ volatile("dsb" ::: "memory");
   if (!usb1_wait_for_window(nSToCyc(nS_USBPrimeDeadline), nSToCyc(nS_USBPrimeMaxWait)))
      usb1_wait_for_window(nSToCyc(nS_USBAccessDeadline), UINT32_MAX);
   return &IMXRT_USB1;
}
#endif

FASTRUN void isrButton()
{
   BtnPressed = true;
}

#ifndef MinimumBuild 
FASTRUN void isrExtResetDetect()
{
   //IO1[rwRegPwrUpDefaults3] doesn't exist in minimal build, would use EEPROM.read(eepAdPwrUpDefaults3) instead from there/both
   if ((IO1[rwRegPwrUpDefaults3] & rpud3ResetDetectDisable) == 0) BtnPressed = true; //return to main menu
   //else
   //{
      //This triggers a condition where the main menu is defeated due to self-trigger
      //would need to re-validate these after if (doReset) in Teensy.ino
   // //release/vanish, allow native reset
   //   SetDMADeassert;
   //   SetIRQDeassert;
   //   SetNMIDeassert;
   //   SetGameDeassert;
   //   SetExROMDeassert; 
   //   LOROM_Image = HIROM_Image = NULL;
   //   CurrentIOHandler = IOH_None;
   //}
}
#endif

#ifdef SnoopTapBuild
   // The late taps find the interrupted context above isrPHI2's SP, so these inline into it.
   __attribute__((always_inline)) inline const uint32_t *DbgSnoopTap_SP()
   {
      uint32_t *SP;
      asm volatile("mov %0, sp" : "=r"(SP));
      return SP;
   }
   __attribute__((always_inline)) inline void DbgSnoopTap_Entry(uint32_t CycSinceLast)
   {
      SnoopEntryAt = LastCycCnt;
      SnoopEntryGap = CycSinceLast;
      // StartDisable holds /DMA, and an auto-run transfer leaves it there for an entry late by the whole transfer.
      if (SnoopMarkBus && CycSinceLast > nSToCyc(nS_SnoopLateEntry) &&
          (DMA_State == DMA_S_DisableReady || DMA_State > DMA_S_StartDisable))
         SnoopLateEntryTap(DbgSnoopTap_SP());
   }
   __attribute__((always_inline)) inline void DbgSnoopTap_Access(uint16_t Address, bool R_Wn)
   {
      SnoopPrevAccess = SnoopThisAccess;
      SnoopThisAccess = Address | (R_Wn ? 0x10000 : 0);
   }
   __attribute__((always_inline)) inline void DbgSnoopTap_LateDecode(uint16_t Address, bool R_Wn)
   {
      // The address, not GPIO9's IO selects: a decode late enough reads GPIO9 after Phi2 fell,
      // when the PLA has already released them.
      if ((Address & 0xFE00) == 0xDE00 && SnoopMarkBus && !GP6_Phi2(ReadGPIO6))
         SnoopLateDecodeTap(Address, R_Wn, DbgSnoopTap_SP());
   }
   // After the handlers: recording first holds back their answer, so a read of a page they
   // serve came back too late for the C64.
   __attribute__((always_inline)) inline void DbgSnoopTap_AfterHandlers(bool R_Wn, uint32_t GPIO_9)
   {
      const uint16_t Address = SnoopThisAccess;
      if (SnoopHot[Address >> 8]) SnoopTap(Address, R_Wn, GPIO_9);
   }
   __attribute__((always_inline)) inline void DbgSnoopTap_AsynchAssert()
   {
      // A timeout leaves DMACycleCount at DMA_TIMEOUT_CYCLES + 2; a bad line read can find it at + 1.
      if (SnoopMarkBus) SnoopAssertTap(DMA_State == DMA_S_StartAsynch_Wait_LWr ? SnoopAssertAfterWrite :
                                       DMACycleCount > DMA_TIMEOUT_CYCLES + 1 ? SnoopAssertTimeout : SnoopAssertBadLine);
   }
   __attribute__((always_inline)) inline void DbgSnoopTap_ImmediateAssert()
   {
      if (SnoopMarkBus) SnoopAssertTap(SnoopAssertImmediate);
   }
#else
   __attribute__((always_inline)) inline void DbgSnoopTap_Entry(uint32_t) {}
   __attribute__((always_inline)) inline void DbgSnoopTap_Access(uint16_t, bool) {}
   __attribute__((always_inline)) inline void DbgSnoopTap_LateDecode(uint16_t, bool) {}
   __attribute__((always_inline)) inline void DbgSnoopTap_AfterHandlers(bool, uint32_t) {}
   __attribute__((always_inline)) inline void DbgSnoopTap_AsynchAssert() {}
   __attribute__((always_inline)) inline void DbgSnoopTap_ImmediateAssert() {}
#endif

#ifdef DbgDoubleSample
   #if !defined(Dbg_SerTimChg) || defined(MinimumBuild)
      #error DbgDoubleSample is read with serial tq, which only the main image has, among its Dbg_SerTimChg commands
   #endif
   // A first read taken before the bus settled differs from a second one taken after it: a count above
   // zero says the knob that timed the first read is below its edge.  Every line this adds runs after
   // the read it checks, and each compares against values isrPHI2 already holds at that point: keeping
   // the raw first read alive to the end of the cycle moved the prologue, and every read with it.
   #define nS_DblSampleHi   300  // from Phi2 rising: past nS_DataSetup, where a write already relies on the selects
   #define nS_DblSampleMax  470  // from Phi2 rising: a second read later than this belongs to another cycle
   #define nS_DblSampleLo    50  // past nS_VICStart in a VIC cycle that drove nothing: time for a late /ROMH to show
   #define GP9_DblSelMask   (CORE_PIN2_BITMASK | CORE_PIN3_BITMASK | CORE_PIN4_BITMASK | CORE_PIN5_BITMASK)  // IO1, IO2, ROML, ROMH
   volatile uint32_t DblCycles[2];     // cycles compared: Phi2 high with no select low (the selects' compare), the VIC's half
   volatile uint32_t DblAddrCount[2];  // Phi2 high, address or R/W changed: BA low (the VIC's fetch, or the CPU about to halt), BA high
   volatile uint32_t DblSelCount;      // Phi2 high, a select low that was high at its read
   volatile uint32_t DblVicCount;      // the VIC's half: /ROMH changed, or an address line the fetch uses
   volatile uint32_t DblBits[4];       // every line that changed, OR'd, as GPIO6 and GPIO9 bits: Phi2 high, then the VIC's half

   // Right after the selects' read, so the second read comes at nS_PLAprop: leave that knob at its
   // default while nS_RWnReady is swept.
   __attribute__((always_inline)) inline void DbgDblSample_Addr(uint16_t Address, bool R_Wn, uint32_t GPIO_9)
   {
      uint32_t Again = ReadGPIO6;
      uint32_t Bus = ((uint32_t)(GP6_Address(Again) ^ Address) << CORE_PIN19_BIT) | ((bool)GP6_R_Wn(Again) != R_Wn ? CORE_PIN0_BITMASK : 0);
      // an entry late enough to find Phi2 low, or /DMA down, had no cycle of the C64's to read
      if (Bus && GP6_Phi2(Again) && DMA_State == DMA_S_DisableReady)
      {
         DblAddrCount[GP9_BA(GPIO_9) ? 1 : 0]++;
         DblBits[0] |= Bus;
      }
   }
   __attribute__((always_inline)) inline void DbgDblSample_Sel(uint32_t GPIO_9)
   {
      // A cycle with a select low at its first read was served, and its handler has held the bus until just
      // before Phi2 falls.  Reading again there, on top of the other two compares, made isrPHI2 late enough
      // to break a cartridge that runs from ROMH with its VIC cycles served (Jupiter Lander, on a PAL C64C).
      // A select that comes late is high at the first read, so it is still counted.
      if (DMA_State != DMA_S_DisableReady || (~GPIO_9 & GP9_DblSelMask)) return;
      WaitUntil_nS(nS_DblSampleHi);
      uint32_t Sel = (ReadGPIO9 ^ GPIO_9) & GP9_DblSelMask;
      // Phi2 is read after the selects, so still high here covers their read too.  A handler that ran a DMA of
      // its own returns with Phi2 low; one that ran into the next cycle is past nS_DblSampleMax.
      if (!GP6_Phi2(ReadGPIO6) || (ARM_DWT_CYCCNT - StartCycCnt) > nSToCyc(nS_DblSampleMax)) return;
      DblCycles[0]++;
      if (Sel) { DblSelCount++; DblBits[1] |= Sel; }
   }
   __attribute__((always_inline)) inline void DbgDblSample_Vic(uint16_t Address, uint32_t GPIO_9)
   {
      if (GP9_ROMH(GPIO_9)) WaitUntil_nS(nS_VICStart + nS_DblSampleLo);
      uint32_t Sel = (ReadGPIO9 ^ GPIO_9) & CORE_PIN5_BITMASK;
      uint32_t Again = ReadGPIO6;
      if (GP6_Phi2(Again) || DMA_State != DMA_S_DisableReady) return;  // Phi2 has risen: the VIC's address is gone
      uint32_t Bus = (uint32_t)(GP6_Address(Again) ^ Address) << CORE_PIN19_BIT;
      DblCycles[1]++;
      if (Sel | (Bus & (0x1FFF << CORE_PIN19_BIT))) DblVicCount++;  // the fetch indexes ROMH with A0-A12
      DblBits[2] |= Bus;
      DblBits[3] |= Sel;
   }
#else
   __attribute__((always_inline)) inline void DbgDblSample_Addr(uint16_t, bool, uint32_t) {}
   __attribute__((always_inline)) inline void DbgDblSample_Sel(uint32_t) {}
   __attribute__((always_inline)) inline void DbgDblSample_Vic(uint16_t, uint32_t) {}
#endif

void DMAWaitAssertReady()
{
   WaitUntil_nS(nS_DMAAssert); 
   SetDMAAssert;
   DbgSnoopTap_AsynchAssert();
   DMA_State = DMA_AutoRun ? DMA_S_TransferExecuting : DMA_S_TransferReady;
}

#if defined(Fab04_KernalReplace) && !defined(MinimumBuild)
//The asynchronous start's step for a CPU read (BA high) that a bus snoop answers itself: isrPHI2 leaves
//  before its own steps then.  Without it, the reads after a write went unseen and the first one the snoop
//  did not take passed for the read after the write.  That can be the read of an INC or STA (zp),Y whose
//  write comes next: DMA was asserted onto that write, and it was lost.
FASTRUN void DMAStartStepServedRead()
{
   switch (DMA_State)
   {
      case DMA_S_StartAsynch:
         DMACycleCount = 0;
         DMA_State = DMA_S_StartAsynch_Wait_LRd;
         return;
      case DMA_S_StartAsynch_Wait_LRd:
         if (DMACycleCount++ <= DMA_TIMEOUT_CYCLES) return;
         break; // Timeout, assume read loop and assert
      case DMA_S_StartAsynch_Wait_LWr:
         break; //Last was a write, this is a read, assert!
      default:
         return;
   }
   while(GP6_Phi2(ReadGPIO6)); //assert during the low phase of Phi2, as isrPHI2 does
   StartCycCnt = ARM_DWT_CYCCNT;
   DMAWaitAssertReady();
}
#endif

//Phi2 rising edge:
FASTRUN void isrPHI2() 
{
   StartCycCnt = ARM_DWT_CYCCNT;
   uint32_t CycSinceLast = StartCycCnt-LastCycCnt;
   LastCycCnt = StartCycCnt;
   
   if (CycSinceLast > nSToCyc(nS_MaxAdj)) // If we're late, adjust...
   {
      StartCycCnt += nSToCyc(nS_MaxAdj) - CycSinceLast; 
      #ifdef DbgCycAdjLog      
         if (BigBuf != NULL)
         {
            BigBuf[BigBufCount] = CycSinceLast | AdjustedCycleTiming;
            if (BigBufCount < BigBufSize-1) BigBufCount++; //last entry is scratch, rewritten once full
         }
      #endif
   }
   
   DbgSnoopTap_Entry(CycSinceLast);

#ifdef DbgSignalIsrPHI2
   SetDebugAssert;
#endif

#ifdef Fab04_FullDMACapable
   if (DMA_State == DMA_S_TransferExecuting) 
   {
#if !defined(MinimumBuild) || defined(FeatVMHost)  //temporary exclusion of minimal mode DMAs; the extension image has them
      DMATransferISR();
      return;
#endif
   }
#endif

   // Converted before the first wait, which absorbs it; after the GPIO6 read the conversion would
   // delay the GPIO9 read.
   const uint32_t PLApropCyc = nSToCyc(nS_PLAprop);
   WaitUntil_nS(nS_RWnReady); 
   uint32_t GPIO_6 = ReadGPIO6; //Address bus and  R/*W are (almost) valid on Phi2 rising, Read now
   DbgSnoopTap_Stamp(SnoopG6At);
   uint16_t Address = GP6_Address(GPIO_6); //parse out address
   bool R_Wn = GP6_R_Wn(GPIO_6);  //parse read/write bit
   DbgSnoopTap_Access(Address, R_Wn);
   
#ifndef Fab04_DataBufAlwaysEnabled
   if (R_Wn) SetDataBufOut; //set data buffer direction (on pcb v0.3+)
   else SetDataBufIn;
#endif

   // Tight path from the GPIO6 read to the GPIO9 read: at the default values nS_PLAprop has already
   // passed when its wait below is reached, so everything in between delays the GPIO9 read and the
   // data drive.
   if (fBusSnoop != NULL) if (fBusSnoop(Address, R_Wn)) return;
   
#ifdef Fab04_GlobalKernalReplace
   if (fKernRepl != NULL) if (fKernRepl(Address, R_Wn)) return;
#endif
   
   while ((ARM_DWT_CYCCNT - StartCycCnt) < PLApropCyc);
   uint32_t GPIO_9 = ReadGPIO9; //Now read the derived signals
   DbgSnoopTap_Stamp(SnoopG9At);
   DbgSnoopTap_LateDecode(Address, R_Wn);
   DbgDblSample_Addr(Address, R_Wn, GPIO_9);

   if (!GP9_ROML(GPIO_9)) //ROML: 8000-9FFF address space, *usually* read only
   {
      if (LOROM_Image!=NULL) DataPortWriteWait(LOROM_Image[Address & LOROM_Mask]); 
      if (IOHandler[CurrentIOHandler]->ROMLHndlr != NULL) IOHandler[CurrentIOHandler]->ROMLHndlr(Address, R_Wn);
      //Printf_dbg("roml addr: %04x\n", Address); //useful for HW debug of address lines
   }  //ROML
   else if (!GP9_ROMH(GPIO_9)) //ROMH: A000-BFFF or E000-FFFF address space, *usually* read only
   {
      if (HIROM_Image!=NULL) DataPortWriteWait(HIROM_Image[Address & HIROM_Mask]); 
      if (IOHandler[CurrentIOHandler]->ROMHHndlr != NULL) IOHandler[CurrentIOHandler]->ROMHHndlr(Address, R_Wn);
   }  //ROMH
   else if (!GP9_IO1n(GPIO_9)) //IO1: DExx address space
   {
      Address &= 0xFF;
      #ifdef DbgIOTraceLog
         BigBuf[BigBufCount] = Address; //initialize w/ address
      #endif

      if (IOHandler[CurrentIOHandler]->IO1Hndlr != NULL) IOHandler[CurrentIOHandler]->IO1Hndlr(Address, R_Wn);

      #ifdef DbgIOTraceLog
         if (R_Wn) BigBuf[BigBufCount] |= IOTLRead;
         if (BigBufCount < BigBufSize-1) BigBufCount++; //last entry is scratch, rewritten once full
      #endif
   }  //IO1
   
   else if (!GP9_IO2n(GPIO_9))  //IO2: DFxx address space
   {
      Address &= 0xFF;

      if (IOHandler[CurrentIOHandler]->IO2Hndlr != NULL) IOHandler[CurrentIOHandler]->IO2Hndlr(Address, R_Wn);
   }
   
   if (IOHandler[CurrentIOHandler]->CycleHndlr != NULL) IOHandler[CurrentIOHandler]->CycleHndlr(R_Wn);
#if defined(Fab04_FullDMACapable) && !defined(MinimumBuild)
   if (fBusSnoopLate != NULL) fBusSnoopLate(Address, R_Wn);
#endif
   DbgSnoopTap_AfterHandlers(R_Wn, GPIO_9);
   DbgDblSample_Sel(GPIO_9);

   
   if (EmulateVicCycles || DMA_State > DMA_S_BeginStartStates)
   {
      while(GP6_Phi2(ReadGPIO6)); //Re-align to phi2 falling, if needed
      //phi2 has gone low..........................................................................
      
      StartCycCnt = ARM_DWT_CYCCNT;
      
      // activate/disable DMA during low phase of Phi2
      if (DMA_State > DMA_S_BeginStartStates)
      {
         switch (DMA_State)
         {
            case DMA_S_StartDisable:
               //WaitUntil_nS(nS_DMAAssert);  //Have seen corruption with this in place
               SetDMADeassert;
               DMA_State = DMA_S_DisableReady;
               return;
               
            case DMA_S_StartAsynch:  //starting state for safe asynchronous DMA
               //based on "Safely freezing the C64 on an asynchronous event"  ©2008, by Gideon Zweijtzer
               //   https://codebase64.com/lib/exe/fetch.php?media=base:safely_freezing_the_c64.pdf
               
               DMACycleCount = 0; //initialize for timeout
               if (R_Wn) //Read
               {
                  if(!GP9_BA(GPIO_9)) DMAWaitAssertReady(); // BA was already low during this read, so the CPU is halted on it
                  else DMA_State = DMA_S_StartAsynch_Wait_LRd ;
               }
               else DMA_State = DMA_S_StartAsynch_Wait_LWr;
               return;
            case DMA_S_StartAsynch_Wait_LWr: //Last cycle was a write
               if (R_Wn) DMAWaitAssertReady(); //Last was a write, this is a read, assert!
                  //else another write, no state change
                  //Check for timeout? Continuous writes is not a real-worls situation
               return;             
            case DMA_S_StartAsynch_Wait_LRd: //Last cycle was a read
               if (R_Wn) //Read
               {
                  if(!GP9_BA(GPIO_9)) DMAWaitAssertReady(); // BA was already low during this read, so the CPU is halted on it
                  else 
                  {
                     //Another Read, no state change
                     if (DMACycleCount++ > DMA_TIMEOUT_CYCLES) DMAWaitAssertReady(); // Timeout, assume read loop and assert
                  }
               }
               else DMA_State = DMA_S_StartAsynch_Wait_LWr;
               return;    

            case DMA_S_StartImmediate:
               WaitUntil_nS(nS_DMAAssert); 
               SetDMAAssert;
               DbgSnoopTap_ImmediateAssert();
               DMA_State = DMA_S_ActiveReady;
               return;
         }
      }
      
      if (EmulateVicCycles)
      {
#ifndef Fab04_DataBufAlwaysEnabled
         SetDataBufOut;  //only read allowed in vic cycle, set data buf to output
#endif
         WaitUntil_nS(nS_VICStart);
         
         GPIO_6 = ReadGPIO6; //Address bus and R/*W 
         Address = GP6_Address(GPIO_6); //parse out address
         GPIO_9 = ReadGPIO9; //Now read the derived signals
         
         if (!GP9_ROMH(GPIO_9)) //ROMH: A000-BFFF or E000-FFFF address space, read only
         {
            if (HIROM_Image!=NULL) DataPortWriteWaitVIC(HIROM_Image[Address & 0x1FFF]); //uses nS_VICDHold hold time
         } 
         DbgDblSample_Vic(Address, GPIO_9);
      }
   }
   
   //leave time enough time to re-trigger on rising edge!
#ifdef DbgSignalIsrPHI2
   SetDebugDeassert;
#endif
}

