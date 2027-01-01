

#ifdef Fab04_FullDMACapable

enum DMA_Trans_RnW
{
   DMA_READ =  true,
   DMA_WRITE = false
};
enum DMA_Addr_Mode
{
   DMA_ADDR_FIXED     = true,  //same address every byte (e.g. a hardware register)
   DMA_ADDR_INCREMENT = false  //address advances per byte (normal block transfer)
};

bool DMA_RnW, DMA_FixC64Addr;
uint32_t DMA_Length, DMA_Count, DMA_StartAddr;
uint8_t *DMA_Buffer;

//These assume Fab04_DataBufAlwaysEnabled
__attribute__((always_inline)) inline uint8_t DataPortWaitReadDMA()
{  // for "normal" (non-VIC) C64 write cycles
   //takes a little longer than the nS_DataSetup non-DMA case, too soon = bad reads
   WaitUntil_nS(nS_DMADataSetup);
   uint32_t DataIn = ReadGPIO7;
   return ((DataIn & 0x0F) | ((DataIn >> 12) & 0xF0));
}

__attribute__((always_inline)) inline void DataPortWriteWaitDMA(uint8_t Data)
{  // for "normal" (non-VIC) C64 read cycles only
   SetDataBufOut; //buffer out first
   SetDataPortDirOut; //then set data ports to outputs

   uint32_t RegBits = (Data & 0x0F) | ((Data & 0xF0) << 12);
   CORE_PIN10_PORTSET = RegBits;
   CORE_PIN10_PORTCLEAR = ~RegBits & GP7_DataMask;

   WaitUntil_nS(nS_DMARWDelay);   //the VIC's own read has to be over first
   SetRWOutWrite;

   WaitUntil_nS(nS_DMADataHold);  // nS_DataHold = 390 (err), 470 OK, 430 OK(?)
   //not checking Phi2 state due to tight timing and early in cycle call can cause early exit

   SetDataPortDirIn; //set data ports back to inputs/default
   SetDataBufIn;     //then set buffer dir to input
}

// One window, used by every activity check below: how long LastCycCnt may sit still before
// the bus counts as not clocking.  isrPHI2 stamps it from ARM_DWT_CYCCNT at its top, before
// any branch, so a change in it is direct evidence that the handshake can complete.  5 mS is
// ~5000 edges at the ~1 MHz PHI2 this board is built for, which is why a live C64 cannot read
// as dead.  It is named rather than spelled three times because the three checks have to
// agree: WaitForDMAState gives up on quiet, then AbortDMAUnless re-tests the same quiet, and a
// shorter window in the second would abandon a bus the first had just accepted.
#define DMA_QUIET_mS  5

// The handshake waits do not scale with anything: the safe-freeze sequence needs one
// read cycle, and the ISR's own 5000-cycle read-loop timeout is ~5 mS at the ~1 MHz PHI2
// this board is built for.  50 mS is ten times that, so it cannot fire on a bus that is
// merely busy, and it still bounds the write case the ISR leaves open.  AbortDMAUnless uses it
// too: the release it waits for is the same StartDisable -> DisableReady transition that
// CloseDMA bounds with it, and two numbers for one transition is how they drift apart.
#define DMA_HANDSHAKE_CEILING_mS  50

// Asked by the callers that have something better to do than attempt a transfer -- the
// blank-then-reboot paths skip a blank nobody could see rather than pay for the wait.
// It is not the main thing that keeps a dead bus from hanging the board; WaitForDMAState
// below is, and it covers every caller including the ones that never ask.  What neither
// covers is a bus that stops while DMATransferISR is inside an edge wait -- the third case
// named over WaitForDMAState -- and there declining to start a transfer is all there is.
//
// What neither of them guards is a C64 that is switched off.  The cartridge port is this
// board's only supply -- PCB/PCB_Assembly.md has the Teensy's USB 5 V trace cut during
// assembly so the two cannot back-feed -- so a C64 that is off takes the Teensy with it.
// Measured with the C64 switched off: /dev/cu.usbmodem* disappears and no command can be
// sent, let alone answered.  The state these guards are for is a C64 still supplying 5 V
// that has stopped clocking: a fault, or the moment either side of the power switch.
//
// A dead bus costs DMA_QUIET_mS here and the caller skips a blank nobody could see anyway.
FLASHMEM bool C64IsClockingPHI2()
{
   const uint32_t Seen = LastCycCnt;
   const uint32_t Began = millis();
   while (millis() - Began < DMA_QUIET_mS) if (LastCycCnt != Seen) return true;
   return false;
}

// Give up on a transfer and put the bus back the way a completed CloseDMA would have left
// it, rather than return with DMA still asserted over a machine that may come back.
//
// The release is the ISR's to make, not ours.  isrPHI2 drops DMA from inside the falling
// edge it has already re-aligned to (ISRs.c:158), because the C64 and C128 publish the same
// rule -- DMA moves only while PHI2 is low (docs/Architecture/DMA-Timing-Known-Issues.md:166)
// -- and on a C128 it also drives the MMU's bus-direction hand-off, where a marginal
// reversal can let a write land at the wrong address.  Dropping it from here would land
// uniformly at random inside the cycle, about half of it mid-access.  So while the bus is
// clocking this asks for the controlled release and waits for it; the unsynchronised drop
// is the fallback for a bus that is not clocking, where there is no phase to get wrong and
// no ISR left to do it.
//
// Both bounds, not just the quiet one.  Waiting on activity alone would make this the one
// wait a live bus can hold open forever: every PHI2 edge refreshes the quiet window, so the
// only escape would be the bus going silent.  That is not a hypothetical shape, because of
// where this is called from -- WaitForDMAState reaches it *after* a clocking bus has already
// failed to make a transition inside DMA_HANDSHAKE_CEILING_mS, and CloseDMA's failing
// transition is this exact one.  Whatever kept isrPHI2 from the dispatch at ISRs.c:158 for
// 50 mS -- a snoop handler returning true on every cycle (KernalCheck does, for a CPU read
// of $E000..$FFFF with BA high), or an IO2 write staging DMA_S_StartImmediate over the state
// this just set -- is still true a moment later, so the caller's ceiling would buy nothing:
// it would hand off to an unbounded loop and the board would hang with DMA still asserted.
//
// So the expiry drops the line from thread mode, at whatever phase it lands on -- the
// unsynchronised release this function exists to avoid.  It is the lesser harm and only
// that: the alternative is not a clean release, it is holding /DMA asserted forever, which
// freezes the C64 outright and takes the board with it.  Reaching this at all means the
// controlled release has been refused for 50 mS, which is already a broken bus.
//
// Target is the state the caller was waiting for, and the decision to abort is taken against
// it with interrupts masked.  isrPHI2 preempts thread mode, so a caller that tests DMA_State
// and then writes StartDisable leaves a window in which the ISR can reach Target -- a transfer
// that has landed -- only for the write to overwrite it, and a write the C64 took would be
// reported as one it did not, which a host that retries then writes twice.
static MASKEDRUN bool ReachedOrStartDisable(uint8_t Target)
{
   __disable_irq();
   const bool Reached = (DMA_State == Target);
   if (!Reached) DMA_State = DMA_S_StartDisable;
   __enable_irq();
   return Reached;
}

// True when Target was already reached and nothing was aborted; false when the bus has been put back.
static FLASHMEM bool AbortDMAUnless(uint8_t Target)
{
   if (ReachedOrStartDisable(Target)) return true;

   uint32_t Seen = LastCycCnt;
   uint32_t Quiet = millis();
   const uint32_t Began = Quiet;

   while (DMA_State != DMA_S_DisableReady)
   {
      if (millis() - Began >= DMA_HANDSHAKE_CEILING_mS ||
          (LastCycCnt == Seen && millis() - Quiet >= DMA_QUIET_mS))
      {
         SetDMADeassert;             //no phase to get wrong on a quiet bus, and no choice on a live one
         DMA_State = DMA_S_DisableReady;
         break;
      }

      if (LastCycCnt != Seen) { Seen = LastCycCnt; Quiet = millis(); } //still clocking, let it land
   }

   // No pause guards the ports.  Every caller of this is FLASHMEM and runs in thread mode
   // (Constraints.md:45), and thread mode cannot preempt a handler on a single core, so a
   // DMATransferISR "already inside a byte" is not a state that exists.  DMAByte restores the
   // ports on both its exits, so the four below are belt-and-braces for an abort that lands
   // between transfers rather than inside one.
   SetAddrPortDirIn;
   SetAddrBufsIn;
   SetDataPortDirIn;
   SetDataBufIn;
   return false;
}

// Two bounds here, and a third in AbortDMAUnless, for three of the four things that can stop a
// wait from ever ending. Do not read the two below as covering the give-up path: this
// function does not return until AbortDMAUnless does, so it carries its own ceiling for the
// same reason these exist, and the worst case a caller sees is CeilingmS plus that one.
//
// The fourth is not this function's to catch and is not caught: the bare edge waits have no
// exit but the pin changing, so a clock that stops while the ISR is inside one spins it
// forever at priority 16 -- thread mode never runs again, LastCycCnt stops advancing with it
// and no bound anywhere can fire. They are in DMATransferISR ("Find phi2 falling"), which is
// most of a long transfer, and in isrPHI2 itself (ISRs.c:148, "Re-align to phi2 falling"),
// which every cycle passes through once a DMA start state is pending -- so it also sits in
// front of the release AbortDMAUnless asks for. Bounding them means putting a deadline in the
// hottest path in the firmware, which wants a bus to test it on rather than a reviewer; it
// is recorded, not fixed.
//
// A dead bus: LastCycCnt advances on every PHI2 edge whether or not the handshake
// progresses, so a stamp that stops moving is direct evidence nothing is clocking.  That
// looks the same at every transfer length, which is why it is checked on activity rather
// than against a deadline.
//
// A live bus that never reaches the state: here a deadline is the only instrument, and
// CeilingmS is the caller's, because the two waits are different shapes.  The ISR breaks
// one case of this itself -- DMA_TIMEOUT_CYCLES gives up on a continuous *read* loop and
// asserts anyway.  It does not break the continuous-write case; ISRs.c leaves that branch
// unbounded on the reasoning that continuous writes are not a real situation, which holds
// for a 6510 and not for a bus held by something else, and asserting DMA out of a write
// cycle is exactly what the safe-freeze sequence exists to avoid.  So the ISR cannot end
// that one safely and the caller has to.
static FLASHMEM bool WaitForDMAState(uint8_t Target, uint32_t CeilingmS)
{
   uint32_t Seen = LastCycCnt;
   uint32_t Quiet = millis();
   const uint32_t Began = Quiet;

   while (DMA_State != Target)
   {
      // Not a plain abort: isrPHI2 can reach Target after the loop's test, and AbortDMAUnless
      // re-tests it under the same masked section that writes StartDisable, so a transfer
      // that landed is reported as landed.
      if (millis() - Began >= CeilingmS || (LastCycCnt == Seen && millis() - Quiet >= DMA_QUIET_mS))
         return AbortDMAUnless(Target);

      if (LastCycCnt != Seen) { Seen = LastCycCnt; Quiet = millis(); } //bus is alive, keep waiting
   }
   return true;
}

// The transfer does scale: one PHI2 cycle per byte at best, ~1 uS each, and DMAByte skips
// every cycle the VIC has taken the bus for.  Four times the ideal plus the flat floor is
// 312 for a full 64 KiB read, against a modelled worst case of ~268 with every display line
// a badline and eight sprites on it (NTSC; PAL is ~182).  So the margin at the maximum
// length is the flat term, not the multiplier -- about 14% -- and it does not get thinner,
// because 65535 is all a 16-bit address space can ask for.
//
// Those are mS of millis(), which is not wall clock here: SysTick sits at priority 32 and
// isrPHI2 at 16, and a blocked tick is lost rather than accumulated, so a long transfer
// under-counts. The error is in the safe direction -- the deadline arrives later than it
// reads -- but it means this number is a floor on the elapsed time, not a bound on it, and
// a host timeout sized from it should be larger.
static FLASHMEM uint32_t DMATransferCeilingmS(uint32_t Length)
{
   return DMA_HANDSHAKE_CEILING_mS + (Length * 4) / 1000;
}

// PerformDMA in two halves, for a start made in between by someone else: the extension
// image's IO2 handler sets DMA_S_StartAsynch on the cycle its C64 client asks for it.
FLASHMEM void SetUpDMA(DMA_Trans_RnW RnW, uint16_t StartAddr, uint8_t *Buffer, uint32_t Length, DMA_Addr_Mode FixC64Addr)
{
   //Uses DMA to Read or Write C64 memory to/from *DMABuffer
   DMA_RnW = RnW; //true=read, false=write
   DMA_Count = 0;
   DMA_StartAddr = StartAddr;
   DMA_Buffer = Buffer;
   DMA_Length = Length;
   DMA_FixC64Addr = FixC64Addr;
}

FLASHMEM bool FinishDMA()
{
   if (!WaitForDMAState(DMA_S_TransferReady, DMA_HANDSHAKE_CEILING_mS)) return false;
   DMA_State = DMA_S_TransferExecuting;
   if (!WaitForDMAState(DMA_S_TransferComplete, DMATransferCeilingmS(DMA_Length))) return false;

   delayMicroseconds(2); //wait a couple cycles in case of restart, moved to transfer start

   Printf_dbg("DMA %s addr $%04x:$%04x (len: $%04x) StCyc: %lu\n", (DMA_RnW ? "Read":"Write"), DMA_StartAddr, DMA_StartAddr+DMA_Length-1, DMA_Length, DMACycleCount);
   return true;
}

// false means the transfer did not happen and *Buffer is not what the C64 holds.  Callers
// that only drive the bus may ignore it; a caller that reports a value to someone else has
// to check, or it reports the stale contents of its own buffer as C64 memory.
FLASHMEM bool PerformDMA(DMA_Trans_RnW RnW, uint16_t StartAddr, uint8_t *Buffer, uint32_t Length, DMA_Addr_Mode FixC64Addr)
{
   SetUpDMA(RnW, StartAddr, Buffer, Length, FixC64Addr);
   DMA_State = DMA_S_StartAsynch;
   return FinishDMA();
}

// The release has to get past the bus snoop.  isrPHI2 acts on DMA_S_StartDisable only in a
// cycle fBusSnoop declines (ISRs.c returns as soon as the snoop takes one), and while /DMA
// holds the CPU nothing drives the address bus: what it decodes as is whatever the lines float
// to.  With Kernal Replace hooked that is taken as a CPU read of $E000-$FFFF on every cycle
// except those with BA low, where KernalCheck declines -- badlines and sprite fetches.  So on a
// blanked screen ($D011 DEN off) with no sprites the release never came: CloseDMA ran out its
// ceiling, then AbortDMAUnless its own, and dropped /DMA unsynchronised after ~100 mS with a
// transfer that had in fact landed reported as failed.  Seen on hardware with a DMA LOAD into
// C64 RAM under a Kernal Replace image (C128 in C64 mode, a program that blanks the screen
// for disk work): every DMA ~100 mS and failed, ~2.3 mS for 2 KB once the release got through.
//
// So while the release is pending the snoop is held off: CloseDMASnoop declines the cycle and
// the state machine releases on the next PHI2 low.  From the cycle after the release on it hands
// every cycle to the snoop it stands in for, so the CPU's first fetch is served exactly as
// before; the pointer goes back once the release is seen.  Only when /DMA is known to be held
// (a transfer, a HoldC64 or an immediate start completed): a CloseDMA after a start that never
// asserted would otherwise take the snoop away from a running CPU's cycle.  A snoop that changes
// fBusSnoop itself in the cycles between (REU_FF00_W_Check) keeps its change.
static bool (*CloseDMAHeldSnoop)(uint16_t Address, bool R_Wn) = NULL;

FASTRUN static bool CloseDMASnoop(uint16_t Address, bool R_Wn)
{
   if (DMA_State == DMA_S_StartDisable) return false;
   return CloseDMAHeldSnoop(Address, R_Wn);
}

FLASHMEM bool CloseDMA()
{
   bool (*Held)(uint16_t, bool) = fBusSnoop;
   const uint8_t State = DMA_State;
   const bool Asserted = (State == DMA_S_TransferComplete || State == DMA_S_TransferReady || State == DMA_S_ActiveReady);
   const bool Swap = Asserted && Held != NULL && Held != &CloseDMASnoop;
   if (Swap)
   {
      CloseDMAHeldSnoop = Held;
      __asm__ volatile("" ::: "memory"); // CloseDMASnoop calls through CloseDMAHeldSnoop as soon as fBusSnoop points at it
      fBusSnoop = &CloseDMASnoop;
   }
   DMA_State = DMA_S_StartDisable;
   const bool Released = WaitForDMAState(DMA_S_DisableReady, DMA_HANDSHAKE_CEILING_mS);
   if (Swap && fBusSnoop == &CloseDMASnoop) fBusSnoop = Held;
   return Released;
}

// Stops the computer on a safe cycle, with nothing to transfer, until CloseDMA.
FLASHMEM bool HoldC64()
{
   DMA_State = DMA_S_StartAsynch;
   return WaitForDMAState(DMA_S_TransferReady, DMA_HANDSHAKE_CEILING_mS);
}

// A slice on a live C64 starts within DMA_TIMEOUT_CYCLES (~5 mS), so this holds a job to about
// what its slice cap allows even on a bus that makes every handshake run to its own ceiling.
#define DMA_SPANS_CEILING_mS  (C64SlicesMax * 5 + 1000)

// The extension image includes this file but never reaches the store watch or locked slices,
// and FASTRUN would put SampleStoreWatch in its ITCM regardless, so they are main-image only.
#ifndef MinimumBuild
// The sample store watch: every CPU write to SampleStoreAddr is counted against the time since
// the one before it, so a host that knows the store's period can count the stores that did not
// happen -- NMIs lost to a halt -- at the source rather than from captured audio.  A slice armed
// with SampleLockArmed starts on the cycle after the next one.
uint32_t SampleStoreAddr;
volatile bool SampleLockArmed, SampleHaveLast;
volatile uint32_t SampleLastStoreCyc;
volatile SampleWatchStats SampleStats;

FASTRUN void SampleStoreWatch(uint16_t Address, bool R_Wn)
{
   if (R_Wn || Address != SampleStoreAddr) return;
   const uint32_t Now = StartCycCnt;
   if (SampleHaveLast)
   {
      const uint32_t Gap = Now - SampleLastStoreCyc;
      SampleStats.Intervals++;
      SampleStats.IntervalCyc += Gap;
      if (Gap > SampleStats.LongestCyc) SampleStats.LongestCyc = Gap;
   }
   SampleLastStoreCyc = Now;
   SampleHaveLast = true;
   if (SampleLockArmed)
   {
      SampleLockArmed = false;
      DMA_State = DMA_S_StartAsynch;
   }
}

// The watch takes fBusSnoopLate, which isrPHI2 calls after the handlers, so it runs beside whatever holds
// fBusSnoop, except on a cycle that holder takes: isrPHI2 leaves before the slot.  Masked so isrPHI2 never
// sees the new address with the old watch state.
MASKEDRUN void SampleWatchStart(uint16_t Address)
{
   __disable_irq();
   if (fBusSnoopLate != &SampleStoreWatch || SampleStoreAddr != Address) SampleHaveLast = false;
   SampleStoreAddr = Address;
   fBusSnoopLate = &SampleStoreWatch;
   __enable_irq();
}

MASKEDRUN void SampleWatchStop()
{
   __disable_irq();
   if (fBusSnoopLate == &SampleStoreWatch) fBusSnoopLate = NULL;
   SampleLockArmed = SampleHaveLast = false;
   __enable_irq();
}

// The counters since the last call.  The last store's stamp is kept, so the next interval
// counted is the one that crosses this call and none goes missing between two reads.
MASKEDRUN SampleWatchStats SampleWatchTake()
{
   __disable_irq();
   const SampleWatchStats Taken = { SampleStats.Intervals, SampleStats.IntervalCyc, SampleStats.LongestCyc,
                                    SampleStats.Locked, SampleStats.Unlocked };
   SampleStats.Intervals = SampleStats.LongestCyc = SampleStats.Locked = SampleStats.Unlocked = 0;
   SampleStats.IntervalCyc = 0;
   __enable_irq();
   return Taken;
}

#ifdef SnoopTapBuild
// Debug only: records C64 cycles on chosen pages into a ring the host takes over USB serial
// (SnoopTapToken), so the cycles leading up to a crash can be read back after it.
struct SnoopEntry { uint32_t Cyc; uint16_t Addr; uint8_t Data; uint8_t Info; };
enum : uint8_t { SnoopWrites = 1, SnoopReads = 2, SnoopTrigger = 4, SnoopSlices = 8, SnoopBusTiming = 16,
                 SnoopCycleTiming = 32, SnoopBusDetail = 64 };
enum : uint32_t { SnoopAfterTrigger = 64 };
enum : uint8_t { SnoopInfoState = 0x1F, SnoopInfoLockArmed = 0x20, SnoopInfoRead = 0x40, SnoopInfoSliceMark = 0x80 };
// No access or slice mark sets both top bits, so these mark the timing records; each kind's
// fields are in docs/ControlComms.md, Snoop Tap.
enum : uint8_t { SnoopLateEntry = 0xC0, SnoopLateEntryPC, SnoopAssert, SnoopAssertDetail, SnoopLateDecode,
                 SnoopLateDecodePC, SnoopCycle, SnoopCycleDetail, SnoopMark };
enum : uint8_t { SnoopAssertBadLine, SnoopAssertAfterWrite, SnoopAssertTimeout, SnoopAssertImmediate };
#ifdef DbgSnoopTapBigRing
enum : uint32_t { SnoopRingSize = 32768 };  // 256 KB of RAM2; the reply's entry count is 16 bits
#else
enum : uint32_t { SnoopRingSize = 1024 };
#endif
// SnoopBusDetail on a page: a read's entry carries the data bus too, and Info carries the
// levels of the selects, BA and /RESET (with SnoopInfoRead) in place of the DMA state.
enum : uint8_t { SnoopDetROML = 1, SnoopDetROMH = 2, SnoopDetIO1 = 4, SnoopDetIO2 = 8, SnoopDetBA = 16, SnoopDetReset = 32 };
// From Phi2 rising: a read's data is up by here, and the entry is stored before Phi2 falls (489 nS, NTSC),
// where a cartridge with its VIC cycles served re-latches its timing.
enum : uint32_t { nS_SnoopReadSample = 430 };
// With a SnoopBusDetail page armed the ring keeps the cycles up to the first /RESET mark and this many
// after it, none while /RESET is held, then this many from the release mark, and freezes.
enum : uint32_t { SnoopAfterResetAssert = SnoopRingSize / 32, SnoopAfterResetRelease = SnoopRingSize / 2 };
enum : uint8_t { SnoopGateOff, SnoopGateArmed, SnoopGateAsserted, SnoopGateHeld, SnoopGateReleased };
volatile uint8_t SnoopGate, SnoopDrove;
volatile uint32_t SnoopGateAt;
uint8_t SnoopHot[256];
// The first write to a SnoopTrigger page freezes the ring SnoopAfterTrigger entries later, so what
// led up to it survives whatever the host does before it takes the ring.
volatile bool SnoopMarkSlices, SnoopMarkBus, SnoopPaused, SnoopTriggered;
volatile uint32_t SnoopTotal, SnoopSkipped, SnoopFreezeAt, SnoopTaps;
DMAMEM SnoopEntry SnoopRing[SnoopRingSize];
enum : uint32_t { nS_SnoopCycleSpan = 4000, SnoopNotThisCycle = 0x7FFF };  // a stamp further back than the span is from an earlier cycle
enum : uint32_t { nS_SnoopLateEntry = 1100 };  // longer than a PAL cycle, 1015 nS, and its entry jitter
// Not LastCycCnt, which DirectREU restamps at the end of a transfer it runs from the REU's handler.
volatile uint32_t SnoopEntryAt;
volatile uint32_t SnoopDriveAt, SnoopReleaseAt, SnoopSampleAt, SnoopSampled, SnoopG6At, SnoopG9At, SnoopEntryGap;
volatile uint32_t SnoopThisAccess, SnoopPrevAccess;  // address | 0x10000 for a read
volatile bool SnoopReleasedOnFall;

static inline void SnoopPut(uint32_t Cyc, uint16_t Address, uint8_t Data, uint8_t Info)
{
   SnoopEntry &E = SnoopRing[SnoopTotal % SnoopRingSize];
   E.Cyc = Cyc;
   E.Addr = Address;
   E.Data = Data;
   E.Info = Info;
   SnoopTotal++;
}

static inline void SnoopRecord(uint16_t Address, uint8_t Data, uint8_t Info)
{
   SnoopPut(LastCycCnt, Address, Data, Info);
}

static inline bool SnoopRoom(uint32_t Entries)
{
   return !SnoopPaused && !(SnoopTriggered && SnoopTotal + Entries > SnoopFreezeAt);
}

static inline uint16_t SnoopU16(uint32_t N) { return N > 0xFFFF ? 0xFFFF : N; }
static inline uint8_t SnoopU8(uint32_t N) { return N > 0xFF ? 0xFF : N; }

// CycTonS overflows 32 bits past 281,489 cycles, 345 uS: an REU transfer the handler runs, or
// the entry gap after a DMA transfer, passes that.
static inline uint32_t SnoopnS(uint32_t Cyc)
{
   return Cyc < 0x40000 ? CycTonS(Cyc) : Cyc / (F_CPU_ACTUAL / 1000000) * 1000;
}

FASTRUN void SnoopTap(uint16_t Address, bool R_Wn, uint32_t GPIO_9)
{
   if (!(SnoopHot[Address >> 8] & (R_Wn ? SnoopReads : SnoopWrites))) return;
   SnoopTaps++;
   if (SnoopPaused || (SnoopTriggered && SnoopTotal >= SnoopFreezeAt)) { SnoopSkipped++; return; }
   // A handler can hold isrPHI2 past the cycle, so the bus may no longer carry a write's data;
   // the handler's sample does.
   const uint32_t Cycle = SnoopG6At;
   const uint32_t HandlerSampleAt = SnoopSampleAt;
   const bool HandlerSampled = HandlerSampleAt - Cycle < nSToCyc(nS_SnoopCycleSpan);
   if (SnoopHot[Address >> 8] & SnoopBusDetail)
   {
      if (SnoopGate == SnoopGateAsserted && SnoopTotal >= SnoopGateAt) SnoopGate = SnoopGateHeld;
      if (SnoopGate == SnoopGateHeld) { SnoopSkipped++; return; }
      // Everything but the sample is done ahead of the wait, so little is left to do after it.
      SnoopEntry &E = SnoopRing[SnoopTotal % SnoopRingSize];
      E.Cyc = SnoopEntryAt;
      E.Addr = Address;
      const uint8_t Info = (R_Wn ? SnoopInfoRead : 0) | (GP9_ROML(GPIO_9) ? SnoopDetROML : 0) |
                           (GP9_ROMH(GPIO_9) ? SnoopDetROMH : 0) | (GP9_IO1n(GPIO_9) ? SnoopDetIO1 : 0) |
                           (GP9_IO2n(GPIO_9) ? SnoopDetIO2 : 0) | (GP9_BA(GPIO_9) ? SnoopDetBA : 0);
      uint32_t GPIO7;
      uint8_t Data;
      if (!R_Wn)
      {
         if (!HandlerSampled) DataPortWaitRead();
         GPIO7 = SnoopSampled;
         Data = GP7_DataByte(GPIO7);
      }
      else if (SnoopDriveAt - Cycle < nSToCyc(nS_SnoopCycleSpan))
      {  // the port is released by now: the byte is the one the handler drove
         Data = SnoopDrove;
         GPIO7 = ReadGPIO7;
      }
      else
      {
         const uint32_t SampleCyc = nSToCyc(nS_SnoopReadSample);
         while ((ARM_DWT_CYCCNT - StartCycCnt) < SampleCyc);
         GPIO7 = ReadGPIO7;
         Data = GP7_DataByte(GPIO7);
      }
      E.Data = Data;
      E.Info = Info | ((GPIO7 & CORE_PIN6_BITMASK) ? SnoopDetReset : 0);
      SnoopTotal++;
      return;
   }
   SnoopPut(SnoopEntryAt, Address, R_Wn ? 0 : HandlerSampled ? GP7_DataByte(SnoopSampled) : DataPortWaitRead(),
            (DMA_State & SnoopInfoState) | (SampleLockArmed ? SnoopInfoLockArmed : 0) | (R_Wn ? SnoopInfoRead : 0));
   if ((SnoopHot[Address >> 8] & SnoopCycleTiming) && SnoopRoom(2))
   {
      // Stamps from before this cycle's GPIO6 read mean the handler neither drove nor sampled the port.
      const uint32_t Data = (R_Wn ? SnoopDriveAt : HandlerSampleAt) - Cycle;
      const bool Touched = Data < nSToCyc(nS_SnoopCycleSpan);
      const bool Driven = R_Wn && Touched;
      SnoopPut((SnoopU16(CycTonS(Cycle - SnoopEntryAt)) << 16) | SnoopU16(CycTonS(SnoopG9At - Cycle)),
               (Touched ? CycTonS(Data) : SnoopNotThisCycle) | (Driven && SnoopReleasedOnFall ? 0x8000 : 0),
               Driven ? SnoopU8(CycTonS(SnoopReleaseAt - Cycle) / 4) : 0xFF, SnoopCycle);
      SnoopPut(SnoopnS(ARM_DWT_CYCCNT - Cycle), SnoopU16(SnoopnS(SnoopEntryGap)), 0, SnoopCycleDetail);
   }
   if (!R_Wn && !SnoopTriggered && (SnoopHot[Address >> 8] & SnoopTrigger))
   {
      SnoopTriggered = true;
      SnoopFreezeAt = SnoopTotal + SnoopAfterTrigger;
   }
}

// The interrupted context's PC and xPSR, from the exception frame just above the EXC_RETURN
// that irq_gpio6789, the core's dispatcher that calls isrPHI2, pushed with LR. SP is isrPHI2's.
static inline void SnoopInterrupted(const uint32_t *SP, uint32_t &PC, uint32_t &XPSR)
{
   PC = XPSR = 0;
   for (uint32_t i = 0; i < 48; i++)
      if ((SP[i] & 0xFFFFFFE1) == 0xFFFFFFE1) { PC = SP[i + 7]; XPSR = SP[i + 8]; return; }
}

FASTRUN void SnoopLateEntryTap(const uint32_t *SP)
{
   if (!SnoopRoom(2)) return;
   uint32_t PC, XPSR, BasePri;
   SnoopInterrupted(SP, PC, XPSR);
   asm volatile("mrs %0, basepri" : "=r"(BasePri));
   SnoopPut(SnoopEntryAt, SnoopU16(SnoopnS(SnoopEntryGap)), DMA_State, SnoopLateEntry);
   SnoopPut(PC, XPSR & 0x1FF, BasePri, SnoopLateEntryPC);
}

FASTRUN void SnoopLateDecodeTap(uint16_t Address, bool R_Wn, const uint32_t *SP)
{
   const uint32_t Now = ARM_DWT_CYCCNT;
   if (!SnoopRoom(2)) return;
   uint32_t PC, XPSR;
   SnoopInterrupted(SP, PC, XPSR);
   SnoopPut(SnoopEntryAt, Address, DMA_State | (R_Wn ? SnoopInfoRead : 0), SnoopLateDecode);
   SnoopPut(PC, SnoopU16(SnoopnS(SnoopEntryGap)), SnoopU8(CycTonS(Now - SnoopEntryAt) / 16), SnoopLateDecodePC);
}

// Called just after SetDMAAssert, in Phi2's low half.
FASTRUN void SnoopAssertTap(uint8_t Reason)
{
   const uint32_t Now = ARM_DWT_CYCCNT;
   if (!SnoopRoom(2)) return;
   const uint32_t This = SnoopThisAccess, Prev = SnoopPrevAccess;
   SnoopPut(SnoopEntryAt, This & 0xFFFF,
            Reason | (This >> 16 ? SnoopInfoRead : 0) | (Prev >> 16 ? 0x20 : 0), SnoopAssert);
   SnoopPut((SnoopU16(CycTonS(StartCycCnt - SnoopEntryAt)) << 16) | SnoopU16(CycTonS(Now - StartCycCnt)),
            Prev & 0xFFFF, SnoopU8(SnoopnS(SnoopEntryGap) / 16), SnoopAssertDetail);
}

// Thread mode: a firmware step in the ring, stamped with its own ARM cycle.  The /RESET marks also
// gate the recording (SnoopAfterResetAssert).
MASKEDRUN void SnoopMarkPoint(uint8_t Code)
{
   if (SnoopGate == SnoopGateOff) return;
   __disable_irq();
   if (!SnoopPaused && !(SnoopTriggered && SnoopTotal >= SnoopFreezeAt))
   {
      SnoopPut(ARM_DWT_CYCCNT, 0, Code, SnoopMark);
      if (SnoopGate == SnoopGateArmed && (Code == SnoopMkBtnAssert || Code == SnoopMkResetAssert))
      {
         SnoopGate = SnoopGateAsserted;
         SnoopGateAt = SnoopTotal + SnoopAfterResetAssert;
      }
      else if ((SnoopGate == SnoopGateAsserted || SnoopGate == SnoopGateHeld) && Code == SnoopMkResetRelease)
      {
         SnoopGate = SnoopGateReleased;
         SnoopTriggered = true;
         SnoopFreezeAt = SnoopTotal + SnoopAfterResetRelease;
      }
   }
   __enable_irq();
}

// Cyc is the last ISR's, the nearest stamp thread mode has.
static MASKEDRUN void SnoopMarkSlice()
{
   if (!SnoopMarkSlices) return;
   __disable_irq();
   if (!SnoopPaused && !(SnoopTriggered && SnoopTotal >= SnoopFreezeAt))
      SnoopRecord(DMA_StartAddr, DMA_Length & 0xFF, SnoopInfoSliceMark);
   __enable_irq();
}
#endif

// True when no store started the slice, and it has been started here instead.
static MASKEDRUN bool StartSliceIfNoStore()
{
   __disable_irq();
   const bool Missed = SampleLockArmed;
   if (Missed)
   {
      SampleLockArmed = false;
      DMA_State = DMA_S_StartAsynch;
   }
   __enable_irq();
   return Missed;
}

// Arms the staged slice to start on the next watched store, or starts it anyway once WaituS has
// passed without one -- audio stopped, or a scene with no player -- so a write never waits on a
// store that is not coming.
static FLASHMEM void StartSliceOnStore(uint32_t WaituS)
{
   const uint32_t Began = micros();
#ifdef SnoopTapBuild
   SnoopMarkSlice();
#endif
   SampleLockArmed = true;
   while (SampleLockArmed && micros() - Began < WaituS);
   if (StartSliceIfNoStore()) SampleStats.Unlocked++;
   else SampleStats.Locked++;
}

struct DMAAutoRunJob
{
   DMAAutoRunJob() { DMA_AutoRun = true; }
   ~DMAAutoRunJob() { DMA_AutoRun = false; }
};
#endif

// Writes Spans from Payload, packed in span order, SliceBytes at a time (0 = a span at a time),
// giving the 6510 GapuS between slices.  Both are the caller's: only it knows how long a halt
// its C64 code can take, and how long its interrupt handler needs to run between them.  Stops
// at the first slice or release that fails, or at DMA_SPANS_CEILING_mS, with the bus released, and
// returns false.  *Landed
// counts every slice that finished, even one whose CloseDMA then failed; a slice aborted
// mid-transfer may have partly landed and is not counted.
//
// Locked, each slice starts on the cycle after a watched store (SampleWatchStart must have
// been called) and GapuS is instead how long to wait for one.  The ISR runs the slice and releases
// the bus itself, since a round trip through thread mode costs more halt than the period allows.
FLASHMEM bool WriteC64Spans(const C64Span *Spans, uint32_t Count, uint8_t *Payload, uint32_t SliceBytes, uint32_t GapuS,
                            uint32_t *Landed, bool Locked)
{
   const uint32_t Began = millis();
   *Landed = 0;
#ifndef MinimumBuild
   if (Locked)
   {
      DMAAutoRunJob Job;
      for (uint32_t Num = 0; Num < Count; Num++)
      {
         for (uint32_t Done = 0; Done < Spans[Num].Len; )
         {
            uint32_t Slice = Spans[Num].Len - Done;
            if (SliceBytes && Slice > SliceBytes) Slice = SliceBytes;
            if (millis() - Began >= DMA_SPANS_CEILING_mS) return false;
            SetUpDMA(DMA_WRITE, Spans[Num].Addr + Done, Payload + *Landed, Slice, DMA_ADDR_INCREMENT);
            StartSliceOnStore(GapuS);
            if (!WaitForDMAState(DMA_S_DisableReady, DMA_HANDSHAKE_CEILING_mS + DMATransferCeilingmS(Slice)))
               return false;
            Done += Slice;
            *Landed += Slice;
         }
      }
      return true;
   }
#endif
   for (uint32_t Num = 0; Num < Count; Num++)
   {
      for (uint32_t Done = 0; Done < Spans[Num].Len; )
      {
         uint32_t Slice = Spans[Num].Len - Done;
         if (SliceBytes && Slice > SliceBytes) Slice = SliceBytes;
         if (*Landed) delayMicroseconds(GapuS);
         if (millis() - Began >= DMA_SPANS_CEILING_mS) return false;
         if (!PerformDMA(DMA_WRITE, Spans[Num].Addr + Done, Payload + *Landed, Slice, DMA_ADDR_INCREMENT))
            return false;
         Done += Slice;
         *Landed += Slice;
         if (!CloseDMA()) return false;
      }
   }
   return true;
}

//__attribute__((always_inline)) inline bool DMAByte()
bool DMAByte(uint8_t *Data)
{  //verifies Bus Available and sends/receives a byte to/from DMA_Buffer[DMA_Count]
   //assumes we're in the VIC cycle somewhere and StartCycCnt has been updated
   uint32_t RegAddrBits;

   if (DMA_FixC64Addr) RegAddrBits = (DMA_StartAddr << 16);
   else RegAddrBits = ((DMA_StartAddr+DMA_Count) << 16);
   
   WaitUntil_nS(nS_DMABAWait);
   
   if (!GP9_BA(ReadGPIO9)) return false;  // bus not available, skip until it is
   
   CORE_PIN19_PORTSET = RegAddrBits; //set address port value to be ready for output drive
   CORE_PIN19_PORTCLEAR = ~RegAddrBits & GP6_AddrMask;
       
   //while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising
   WaitUntil_nS(nS_DMASetup);
   //phi2 is about to go high..........................................................................      
   StartCycCnt = ARM_DWT_CYCCNT;
         
   if (DMA_RnW)
   {  //Read Cycle: 
      //leave R/*W as input (Pulled Up, Read)
      SetAddrBufsOut;   //set address buffers to output
      SetAddrPortDirOut;//set address ports to output   
      *Data = DataPortWaitReadDMA(); //wait for data, read it.  Different timing from DataPortWaitRead()
   }
   else
   {  //Write Cycle:
      SetAddrBufsOut;   //set address buffers to output
      SetAddrPortDirOut;//set address ports to output 
      DataPortWriteWaitDMA(*Data);  //takes R/W low
      SetRWInput; //set R/*W back to input
   }
   
   SetAddrPortDirIn;//set address ports to input
   SetAddrBufsIn;   //set address buffers to input
   
   return true;
}

void DMATransferISR()
{
   // called from Phi2 isr when (DMA_State == DMA_S_TransferExecuting)
   
   if (!GP9_BA(ReadGPIO9)) return;  // bus not available, skip until it is

   //skip cycles, re-align to edge and in case first after BA
   while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling
   while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising
   while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling
   while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising
   while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling
   while(!GP6_Phi2(ReadGPIO6)); //Find phi2 rising
   
   while (DMA_Count != DMA_Length)
   {
      while(GP6_Phi2(ReadGPIO6)); //Find phi2 falling
      //phi2 has gone low..........................................................................     
      StartCycCnt = ARM_DWT_CYCCNT;
      
      if (!DMAByte(&DMA_Buffer[DMA_Count])) return;

      DMA_Count++;
   }
#ifndef MinimumBuild  //the extension image runs no locked slices, and has little ITCM left
   if (DMA_AutoRun)
   {  //Released here, on the fall that ends the last byte's cycle, for the reason in REUReleaseDMA: the Phi2 edges of
      //the transfer left the interrupt pending, and a release from that stale entry comes well into Phi2 low.
      while (GP6_Phi2(ReadGPIO6)); //Find phi2 falling
      SetDMADeassert;
      LastCycCnt = ARM_DWT_CYCCNT; //or the next isrPHI2, the CPU's first cycle, takes itself for late
      GPIO6_ISR = CORE_PIN1_BITMASK;  //PHI2_PIN, write-1-to-clear
      NVIC_CLEAR_PENDING(IRQ_GPIO6789);
      DMA_State = DMA_S_DisableReady;
      return;
   }
#endif
   DMA_State = DMA_S_TransferComplete;
}

#endif
