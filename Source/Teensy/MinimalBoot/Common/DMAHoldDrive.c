// SPDX-License-Identifier: MIT

// DbgDMAHoldDrive builds only: a test of holding an address on the C64's bus through a remote pause.
//
// While /DMA holds the 6510 nothing drives A0-A15 in phase 2, yet the VIC still strobes the DRAMs'
//   /RAS every half cycle, and on some machines a row is written over another's.  After tj1, a
//   remote pause drives HoldAddress, with R/W left high, from nS_HoldLead before each Phi2 rise to
//   nS_HoldRelease after it, in the cycles the 6510 would have had the bus: each becomes a read of RAM.
// A timer of its own does it, QTimer 4 (nothing else uses it), so isrPHI2 gains nothing per cycle:
//   its one hook is where it asserts /DMA.  The timer's interrupt outranks isrPHI2 and comes twice
//   a cycle, nS_HoldWake ahead of each point, and waits out the rest on the cycle counter.  So
//   isrPHI2 starts each cycle late, once the drive has seen the Phi2 rise and set the timer for
//   the release.  That is harmless in a hold, where the 6510 makes no accesses, and is why
//   nothing else may use this.
// It stops itself: the interrupt checks DMA_State every time, and anything other than the held state
//   releases the bus and turns the interrupt off.  The resume's request is one of those, not just its
//   end: driven until isrPHI2 had let /DMA go, a cycle could be driven after it, and the 6510's first
//   read came from HoldAddress.  A transfer made during the pause is another, so it ends the drive for
//   the rest of that pause.

#if !defined(Fab04_FullDMACapable) || !defined(Dbg_SerTimChg) || defined(MinimumBuild)
   #error "DbgDMAHoldDrive needs a TeensyROM+ main image built with Dbg_SerTimChg"
#endif

#define Def_nS_HoldLead     100  // before the Phi2 rise, to the first of the drive's pin writes.  Those and the Phi2 read
                                 //   after them take about 60nS (38-96 measured).  At 60 that read finds Phi2 already
                                 //   high in half the cycles: the rise is stamped late, each cycle is expected later
                                 //   still, and the drive drifts until a cycle is lost.  tc counts those reads
#define Def_nS_HoldRelease  400  // after the Phi2 rise.  Phi2 falls about 490nS after it
#define Def_HoldBACycles      3  // the VIC takes phase 2 from the fourth cycle after it pulls BA low
#define Def_nS_HoldWake     150  // how far ahead of its point each interrupt is asked for: tc prints how early they came
#define nS_HoldSoon         100  // a point nearer than this cannot be reached through the timer: a cycle is skipped,
                                 //   or the interrupt is set pending instead.  Has to cover a write to the timer
#define nS_HoldRiseSlack    100  // how long past the expected Phi2 rise a driven cycle waits for it
#define HoldAddress      0x0400
#define HoldBAUnknown      0xFF

uint32_t HoldDriveOn    = 0;  // tj#: 1 drives the bus through the next remote pause, 2 with isrPHI2 masked as well
uint32_t nS_HoldLead    = Def_nS_HoldLead;
uint32_t nS_HoldRelease = Def_nS_HoldRelease;
uint32_t HoldBACycles   = Def_HoldBACycles;  // BA-low cycles still driven, counted from BA falling; 0 drives none
uint32_t nS_HoldWake    = Def_nS_HoldWake;

enum HoldCounts
{
   hcDriven,      // cycles driven
   hcBASkip,      // cycles left to the VIC
   hcLate,        // interrupt came after the drive point: cycle not driven
   hcLateRelease, // interrupt came after the release point: released late
   hcLost,        // Phi2 already high ahead of the drive point: cycle not driven
   hcNoRise,      // no Phi2 rise within nS_HoldRiseSlack of the expected one
   hcStalled,     // no Phi2 edge in two bus cycles: stopped
   hcNumCounts
};
volatile uint32_t HoldCount[hcNumCounts];
volatile int32_t HoldEarlyMin = INT32_MAX, HoldEarlyMax = INT32_MIN;  // ARM cycles the drive interrupts came ahead of their point
// Time inside isrHoldDrive, from its first line to its last: the interrupt's entry and exit are not in it.
//   The total counts 256 ARM cycles a step, so a write from thread mode is whole and an hour's hold fits.
volatile uint32_t HoldBusy256, HoldBusyMax;
uint32_t HoldBusyRem;

// Where a driven cycle saw its Phi2 rise against where it was expected, and what a lost cycle followed.
//   A cycle that read Phi2 already high right after its pin writes is counted on its own: its rise was
//   stamped from the end of the writes, not seen, and that is how the expected rise drifts late.
#define HoldRiseBinCyc    6  // 7nS a bin at the TeensyROM+'s 816MHz, the first from 51nS ahead of the expected rise
#define HoldRiseBins     18
#define HoldFallBinCyc   30  // 37nS a bin: from a lost cycle's interrupt to Phi2 falling
#define HoldFallBins     12
enum HoldPrevCycles { hvDriven, hvSkipped, hvFound, hvNumPrev };
volatile uint32_t HoldRiseBin[HoldRiseBins], HoldHighAtPins, HoldLostAfter[hvNumPrev], HoldFallBin[HoldFallBins];
uint8_t HoldPrev = hvFound;

// How far past its point each late release found itself, before its pin writes.  Phi2 falls about 90nS after
//   the release point at the default nS_HoldRelease: later than that and the address is driven into the VIC's half.
#define HoldLateBinCyc   15  // 18nS a bin
#define HoldLateBins     16
volatile uint32_t HoldLateRelBin[HoldLateBins], HoldLateRelMax;

enum HoldPhases
{
   hpFind,    // watch for a Phi2 rise
   hpDrive,   // HoldRiseAt is the coming rise
   hpRelease, // HoldRiseAt is the rise just seen, the bus is driven until HoldRelAt
};

volatile bool HoldDriveArmed = false, HoldDriveRunning = false;
volatile uint8_t HoldPhase = hpFind;
uint8_t HoldBALow;  // cycles in a row that BA has been low, or HoldBAUnknown
uint32_t HoldLeadCyc, HoldRelCyc, HoldWakeCyc, HoldSoonCyc, HoldSlackCyc, HoldPeriodQ8, HoldPeriodFrac;
uint32_t HoldRiseAt, HoldRelAt;  // ARM cycle counts
// The timer runs freely on the bus clock, HoldCycPerTick ARM cycles a count.  It read HoldBaseTick at
//   HoldBaseCyc, give or take the HoldAccessCyc the read took, so a compare value can be worked out
//   for any cycle count.
uint32_t HoldCycPerTick, HoldBaseCyc, HoldAccessCyc;
uint16_t HoldBaseTick;

// tj2: isrPHI2 is kept out of the cycles of a driven pause, where it costs thread mode 370nS a cycle and has
//   nothing to do: the drive masks the Phi2 pin's interrupt while DMA_State is DMA_S_TransferReady, and unmasks
//   it as soon as it is anything else, since the resume and a transfer are isrPHI2's work.  The rises missed
//   are forgotten first, or it would run at once, part way through a cycle.
// The drive stamps LastCycCnt in its place, which the activity checks watch and usb1_wait_for_window()
//   counts from, at each release rather than each rise: a USB register access then waits out the thread time
//   ahead of the release.  One in flight there would hold the release back, and the address would still be
//   driven when the VIC takes the bus.
// Not for a pause over a cartridge that answers the VIC (EmulateVicCycles): that is isrPHI2's work too.
bool HoldMaskPhi2;
volatile bool HoldPhi2Masked;

__attribute__((always_inline)) inline void HoldPhi2Mask(bool Mask)
{
   if (Mask == HoldPhi2Masked) return;
   if (Mask) GPIO6_IMR &= ~CORE_PIN1_BITMASK;
   else
   {
      GPIO6_ISR = CORE_PIN1_BITMASK;
      GPIO6_IMR |= CORE_PIN1_BITMASK;
   }
   HoldPhi2Masked = Mask;
}

// Thread mode and isrHoldDrive both call this, and isrHoldDrive can preempt it at any line: the flag goes first.
//   The address pins are let go only while the drive has them.  A transfer started during the pause
//   (DMAByte) may have them by the time the interrupt finds DMA_State changed.
FASTRUN void HoldDriveStop()
{
   HoldDriveRunning = false;
   TMR4_CSCTRL0 = 0;
   HoldPhi2Mask(false);
   if (HoldPhase == hpRelease)
   {
      SetAddrPortDirIn;
      SetAddrBufsIn;
   }
   HoldPhase = hpFind;
}

// One interrupt, nS_HoldWake before AtCyc, or at once when that is too near for the timer.  A write to the
//   timer takes tens of nS, so this is one write of a compare value the running counter has yet to reach.
__attribute__((always_inline)) inline void HoldDriveWake(uint32_t AtCyc)
{
   uint32_t WakeCyc = AtCyc - HoldWakeCyc;
   if ((int32_t)(WakeCyc - ARM_DWT_CYCCNT) < (int32_t)HoldSoonCyc) NVIC_SET_PENDING(IRQ_QTIMER4);
   else
   {
      uint32_t Ticks = (WakeCyc - HoldBaseCyc) / HoldCycPerTick;
      HoldBaseTick += Ticks;
      HoldBaseCyc += Ticks * HoldCycPerTick;
      TMR4_COMP10 = HoldBaseTick;
   }
}

// From HoldRiseAt, a rise seen or expected, to the next one whose drive point can still be reached.
__attribute__((always_inline)) inline void HoldDriveNext()
{
   do
   {
      HoldPeriodFrac += HoldPeriodQ8;
      HoldRiseAt += HoldPeriodFrac >> 8;
      HoldPeriodFrac &= 0xFF;
   } while ((int32_t)(HoldRiseAt - HoldLeadCyc - HoldSoonCyc - ARM_DWT_CYCCNT) < 0);
   HoldPhase = hpDrive;
   HoldDriveWake(HoldRiseAt - HoldLeadCyc);
}

__attribute__((always_inline)) inline bool HoldWaitPhi2(bool High, uint32_t FromCyc, uint32_t ForCyc)
{
   while ((GP6_Phi2(ReadGPIO6) != 0) != High) if (ARM_DWT_CYCCNT - FromCyc > ForCyc) return false;
   return true;
}

// Watches for a Phi2 rise, for up to two bus cycles inside the interrupt: at the start of a hold, and after
//   a cycle that went wrong, whose expected rise cannot be trusted.
__attribute__((always_inline)) inline void HoldDriveFind()
{
   uint32_t Began = ARM_DWT_CYCCNT;
   if (HoldWaitPhi2(false, Began, HoldPeriodQ8 >> 7) && HoldWaitPhi2(true, Began, HoldPeriodQ8 >> 7))
   {
      HoldRiseAt = ARM_DWT_CYCCNT;
      HoldBALow = HoldBAUnknown;  // the VIC may be part way through its cycles: none driven until BA is seen high
      HoldPrev = hvFound;
      // The search can outlast the compare value left from the last hold: its flag, set while it ran, would
      //   bring the interrupt straight back with Phi2 high, that cycle lost and its search passing the next one.
      TMR4_CSCTRL0 = TMR_CSCTRL_TCF1EN;
      NVIC_CLEAR_PENDING(IRQ_QTIMER4);
      HoldDriveNext();
   }
   else
   {
      HoldCount[hcStalled]++;
      HoldDriveStop();
   }
}

FASTRUN void isrHoldDrive()
{
   uint32_t Entered = ARM_DWT_CYCCNT;
   TMR4_CSCTRL0 = TMR_CSCTRL_TCF1EN;  // written whole: clears TCF1
   if (HoldDriveRunning) HoldPhi2Mask(HoldMaskPhi2 && DMA_State == DMA_S_TransferReady);

   if (!HoldDriveRunning || DMA_State != DMA_S_TransferReady) HoldDriveStop();
   else if (HoldPhase == hpRelease)
   {
      int32_t Past = (int32_t)(ARM_DWT_CYCCNT - HoldRelAt);
      if (Past < 0) while ((int32_t)(ARM_DWT_CYCCNT - HoldRelAt) < 0);
      SetAddrPortDirIn;
      SetAddrBufsIn;
      if (Past >= 0)
      {  // counted after the pins are let go: they are late enough already
         HoldCount[hcLateRelease]++;
         if ((uint32_t)Past > HoldLateRelMax) HoldLateRelMax = Past;
         uint32_t LateBin = (uint32_t)Past / HoldLateBinCyc;
         HoldLateRelBin[LateBin < HoldLateBins ? LateBin : HoldLateBins - 1]++;
      }
      if (HoldPhi2Masked) LastCycCnt = HoldRelAt;
      HoldDriveNext();
   }
   else if (HoldPhase == hpDrive)
   {
      uint32_t DriveAt = HoldRiseAt - HoldLeadCyc;
      uint32_t Phi2 = GP6_Phi2(ReadGPIO6), BA = GP9_BA(ReadGPIO9);
      int32_t Early = (int32_t)(DriveAt - ARM_DWT_CYCCNT);
      if (Early < HoldEarlyMin) HoldEarlyMin = Early;
      if (Early > HoldEarlyMax) HoldEarlyMax = Early;
      if (Early <= 0)
      {
         HoldCount[hcLate]++;
         HoldDriveFind();
      }
      else if (Phi2)
      {
         HoldCount[hcLost]++;
         HoldLostAfter[HoldPrev]++;
         uint32_t LostAt = ARM_DWT_CYCCNT;
         HoldWaitPhi2(false, LostAt, HoldPeriodQ8 >> 8);
         uint32_t FallBin = (ARM_DWT_CYCCNT - LostAt) / HoldFallBinCyc;
         HoldFallBin[FallBin < HoldFallBins ? FallBin : HoldFallBins - 1]++;
         HoldDriveFind();
      }
      else
      {
         if (BA) HoldBALow = 0;
         else if (HoldBALow != HoldBAUnknown) HoldBALow++;
         if (HoldBALow > HoldBACycles)
         {
            HoldCount[hcBASkip]++;
            HoldPrev = hvSkipped;
            HoldDriveNext();
         }
         else
         {
            while ((int32_t)(ARM_DWT_CYCCNT - DriveAt) < 0);
            SetAddrBufsOut;
            SetAddrPortDirOut;
            bool HighAtPins = GP6_Phi2(ReadGPIO6) != 0;
            if (HighAtPins || HoldWaitPhi2(true, DriveAt, HoldLeadCyc + HoldSlackCyc))
            {
               uint32_t Expected = HoldRiseAt;
               HoldRiseAt = ARM_DWT_CYCCNT;
               HoldRelAt = HoldRiseAt + HoldRelCyc;
               HoldCount[hcDriven]++;
               HoldPhase = hpRelease;
               HoldDriveWake(HoldRelAt);
               int32_t RiseBin = ((int32_t)(HoldRiseAt - Expected) + 7 * HoldRiseBinCyc) / HoldRiseBinCyc;
               HoldRiseBin[RiseBin < 0 ? 0 : RiseBin < HoldRiseBins ? RiseBin : HoldRiseBins - 1]++;
               if (HighAtPins) HoldHighAtPins++;
               HoldPrev = hvDriven;
            }
            else
            {
               SetAddrPortDirIn;
               SetAddrBufsIn;
               HoldCount[hcNoRise]++;
               HoldDriveFind();
            }
         }
      }
   }
   else HoldDriveFind();

   uint32_t Busy = ARM_DWT_CYCCNT - Entered;
   if (Busy > HoldBusyMax) HoldBusyMax = Busy;
   Busy += HoldBusyRem;
   HoldBusy256 += Busy >> 8;
   HoldBusyRem = Busy & 0xFF;
   asm volatile("dsb");  // the flag's clear has to reach the timer before the return, or the interrupt is taken twice
}

// From isrPHI2, as it asserts /DMA for a pause that HoldDriveArm() set up.
FASTRUN void HoldDriveStart()
{
   HoldDriveArmed = false;
   HoldPhase = hpFind;
   HoldDriveRunning = true;
   TMR4_CSCTRL0 = TMR_CSCTRL_TCF1EN;
   NVIC_SET_PENDING(IRQ_QTIMER4);
}

// Before a remote pause is asked for: the next /DMA assert starts the drive.
FLASHMEM void HoldDriveArm()
{
   HoldDriveArmed = false;  // an arm still standing would let isrPHI2 start the drive while the timer is set up below
   if (HoldDriveRunning) HoldDriveStop();
   if (!HoldDriveOn) return;

   HoldMaskPhi2   = HoldDriveOn == 2;
   HoldCycPerTick = F_CPU_ACTUAL / F_BUS_ACTUAL;
   HoldLeadCyc    = nSToCyc(nS_HoldLead);
   HoldRelCyc     = nSToCyc(nS_HoldRelease);
   HoldWakeCyc    = nSToCyc(nS_HoldWake);
   HoldSoonCyc    = nSToCyc(nS_HoldSoon);
   HoldSlackCyc   = nSToCyc(nS_HoldRiseSlack);
   HoldPeriodQ8   = ((uint64_t)F_CPU_ACTUAL << 8) / ((TimingVidTODClks & rvtcNTSC) ? NTSCBusFreq : PALBusFreq);
   HoldPeriodFrac = 0;

   CORE_PIN19_PORTSET = (uint32_t)HoldAddress << 16;
   CORE_PIN19_PORTCLEAR = ~((uint32_t)HoldAddress << 16) & GP6_AddrMask;

   CCM_CCGR6 |= CCM_CCGR6_QTIMER4(CCM_CCGR_ON);
   TMR4_CTRL0 = 0;
   TMR4_CSCTRL0 = 0;
   TMR4_SCTRL0 = 0;
   TMR4_LOAD0 = 0;
   TMR4_CNTR0 = 0;
   TMR4_CTRL0 = TMR_CTRL_CM(1) | TMR_CTRL_PCS(8);  // counts the bus clock and wraps
   HoldAccessCyc = UINT32_MAX;
   for (uint8_t Try = 0; Try < 16; Try++)
   {  // the quickest read is the one no interrupt got into
      uint32_t Before = ARM_DWT_CYCCNT;
      uint16_t Tick = TMR4_CNTR0;
      uint32_t After = ARM_DWT_CYCCNT;
      if (After - Before < HoldAccessCyc)
      {
         HoldAccessCyc = After - Before;
         HoldBaseTick = Tick;
         HoldBaseCyc = After;
      }
   }
   attachInterruptVector(IRQ_QTIMER4, isrHoldDrive);
   NVIC_SET_PRIORITY(IRQ_QTIMER4, 0);  // above isrPHI2 (16): the drive and release points cannot wait for it
   NVIC_ENABLE_IRQ(IRQ_QTIMER4);
   HoldDriveArmed = true;
}

// tc: the counts since the last tc, then cleared (a count landing between the two is dropped)
FLASHMEM void HoldDrivePrintCounts(Stream *Out)
{
   uint32_t Count[hcNumCounts];
   for (uint8_t Num = 0; Num < hcNumCounts; Num++)
   {
      Count[Num] = HoldCount[Num];
      HoldCount[Num] = 0;
   }
   int32_t EarlyMin = HoldEarlyMin, EarlyMax = HoldEarlyMax;
   HoldEarlyMin = INT32_MAX;
   HoldEarlyMax = INT32_MIN;
   if (EarlyMin > EarlyMax) EarlyMin = EarlyMax = 0;
   uint32_t Busy256 = HoldBusy256, BusyMax = HoldBusyMax;
   HoldBusy256 = 0;
   HoldBusyMax = 0;
   // No cycle counted means no hold was driven since the last tc, and HoldPeriodQ8 may never have been set
   uint32_t Cycles = Count[hcDriven] + Count[hcBASkip] + Count[hcLate] + Count[hcLost] + Count[hcNoRise];
   uint32_t BusyPerCycle = Cycles ? (uint32_t)(((uint64_t)Busy256 << 8) / Cycles) : 0;
   uint32_t BusyTenths = Cycles ? (uint32_t)((uint64_t)BusyPerCycle * 1000 / (HoldPeriodQ8 >> 8)) : 0;
   const int32_t CycPer_uS = F_CPU_ACTUAL / 1000000;
   Out->printf(PSTR("HoldDrive: driven %lu, BA skips %lu, late %lu, late releases %lu, lost %lu, no rise %lu, stalled %lu\n"),
      Count[hcDriven], Count[hcBASkip], Count[hcLate], Count[hcLateRelease], Count[hcLost], Count[hcNoRise], Count[hcStalled]);
   Out->printf(PSTR("HoldDrive wake: %ld to %ld nS early, timer read %lu nS\n"),
      (int32_t)((int64_t)EarlyMin * 1000 / CycPer_uS), (int32_t)((int64_t)EarlyMax * 1000 / CycPer_uS),
      HoldAccessCyc * 1000 / CycPer_uS);
   Out->printf(PSTR("HoldDrive time: %lu nS a bus cycle in the interrupt (%lu.%lu%%), longest %lu nS\n"),
      BusyPerCycle * 1000 / CycPer_uS, BusyTenths / 10, BusyTenths % 10, BusyMax * 1000 / CycPer_uS);

   Out->printf(PSTR("HoldDrive rise: %lu with Phi2 high at the pin writes; nS from the expected rise:"), HoldHighAtPins);
   HoldHighAtPins = 0;
   for (int32_t Bin = 0; Bin < HoldRiseBins; Bin++)
   {
      if (HoldRiseBin[Bin]) Out->printf(PSTR(" %ld x %lu,"), (Bin - 7) * HoldRiseBinCyc * 1000 / CycPer_uS, HoldRiseBin[Bin]);
      HoldRiseBin[Bin] = 0;
   }
   Out->printf(PSTR("\nHoldDrive lost: %lu after a driven cycle, %lu after a BA skip, %lu after a search; nS to the Phi2 fall:"),
      HoldLostAfter[hvDriven], HoldLostAfter[hvSkipped], HoldLostAfter[hvFound]);
   for (uint32_t Prev = 0; Prev < hvNumPrev; Prev++) HoldLostAfter[Prev] = 0;
   for (uint32_t Bin = 0; Bin < HoldFallBins; Bin++)
   {
      if (HoldFallBin[Bin]) Out->printf(PSTR(" %lu x %lu,"), Bin * HoldFallBinCyc * 1000 / CycPer_uS, HoldFallBin[Bin]);
      HoldFallBin[Bin] = 0;
   }
   Out->printf(PSTR("\nHoldDrive late: %lu nS the latest; nS past the release point:"), HoldLateRelMax * 1000 / CycPer_uS);
   HoldLateRelMax = 0;
   for (uint32_t Bin = 0; Bin < HoldLateBins; Bin++)
   {
      if (HoldLateRelBin[Bin]) Out->printf(PSTR(" %lu x %lu,"), Bin * HoldLateBinCyc * 1000 / CycPer_uS, HoldLateRelBin[Bin]);
      HoldLateRelBin[Bin] = 0;
   }
   Out->printf(PSTR("\n"));
}

// tf: what thread mode gets of the time.  A loop reads the cycle counter for about 100 mS and sorts each step
//   between two reads by its length.  The loop runs from RAM and does the same work every pass, so a step
//   outside the first bin had an interrupt in it, or several back to back, and the time thread mode had is the
//   steps in the first bin plus one pass for every other step.
#define HoldSpinBinShift  5  // 32 ARM cycles a bin: more than a pass of the loop, less than the shortest interrupt
#define HoldSpinBins     40
#define HoldSpinTrace    24  // the first interrupted steps are kept, each with the pass it came on

struct HoldSpinResult
{
   uint32_t Total, Passes, Quiet, StepMin, Traced;
   uint32_t Bins[HoldSpinBins], TraceStep[HoldSpinTrace], TracePass[HoldSpinTrace];
};

FASTRUN __attribute__((noinline)) void HoldSpin(uint32_t ForCyc, struct HoldSpinResult *Res)
{
   uint32_t Passes = 0, Quiet = 0, StepMin = UINT32_MAX, Traced = 0;
   uint32_t Began = ARM_DWT_CYCCNT, Last = Began, Now;
   while ((Now = ARM_DWT_CYCCNT) - Began < ForCyc)
   {
      uint32_t Step = Now - Last, Bin = Step >> HoldSpinBinShift;
      Last = Now;
      if (Passes++ && Step < StepMin) StepMin = Step;  // the first step is not a whole pass
      if (!Bin) Quiet += Step;
      if (Bin >= HoldSpinBins) Bin = HoldSpinBins - 1;
      Res->Bins[Bin]++;
      if (Bin && Traced < HoldSpinTrace)
      {
         Res->TraceStep[Traced] = Step;
         Res->TracePass[Traced++] = Passes;
      }
   }
   Res->Total = Last - Began;
   Res->Passes = Passes;
   Res->Quiet = Quiet;
   Res->StepMin = StepMin;
   Res->Traced = Traced;
}

FLASHMEM void HoldSpinPrint(Stream *Out)
{
   struct HoldSpinResult Res;
   memset(&Res, 0, sizeof(Res));
   HoldSpin(F_CPU_ACTUAL / 10, &Res);

   const uint32_t CycPer_uS = F_CPU_ACTUAL / 1000000;
   uint32_t Period = F_CPU_ACTUAL / ((TimingVidTODClks & rvtcNTSC) ? NTSCBusFreq : PALBusFreq);
   uint32_t Away = Res.Passes - Res.Bins[0];
   uint64_t ThreadCyc = Res.Quiet + (uint64_t)Away * Res.StepMin;
   uint32_t Tenths = (uint32_t)(ThreadCyc * 1000 / Res.Total);
   uint32_t AwayTenths = (uint32_t)((uint64_t)Away * Period * 10 / Res.Total);
   Out->printf(PSTR("Thread: %lu nS of each %lu nS bus cycle (%lu.%lu%%), away %lu.%lu times a bus cycle, a pass of its loop %lu nS\n"),
      (uint32_t)(ThreadCyc * Period / Res.Total) * 1000 / CycPer_uS, Period * 1000 / CycPer_uS, Tenths / 10, Tenths % 10,
      AwayTenths / 10, AwayTenths % 10, Res.StepMin * 1000 / CycPer_uS);

   Out->printf(PSTR("Thread away nS:"));
   for (uint32_t Bin = 1; Bin < HoldSpinBins; Bin++)
   {
      if (!Res.Bins[Bin]) continue;
      uint32_t From = (Bin << HoldSpinBinShift) * 1000 / CycPer_uS, To = ((Bin + 1) << HoldSpinBinShift) * 1000 / CycPer_uS;
      if (Bin == HoldSpinBins - 1) Out->printf(PSTR(" %lu+ x %lu,"), From, Res.Bins[Bin]);
      else Out->printf(PSTR(" %lu-%lu x %lu,"), From, To, Res.Bins[Bin]);
   }
   Out->printf(PSTR("\nThread trace nS (thread, away):"));
   for (uint32_t Num = 1; Num < Res.Traced; Num++)
   {
      Out->printf(PSTR(" %lu %lu,"), (Res.TracePass[Num] - Res.TracePass[Num - 1] - 1) * Res.StepMin * 1000 / CycPer_uS,
         (Res.TraceStep[Num] - Res.StepMin) * 1000 / CycPer_uS);
   }
   Out->printf(PSTR("\n"));
}
