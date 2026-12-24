// SPDX-License-Identifier: MIT

// Whether each PHI2 interrupt starts and ends in time, and what it interrupted. Read with tools/bench/isrwait.py.
//  Stock, the core's GPIO dispatcher, which calls isrPHI2, ends with a dsb: it waits for every memory write already
//  under way, the interrupted code's included, and a slow one holds the interrupt open past the next Phi2 rise.
//  build-firmware.mjs takes that dsb out (tools/lib/gpio-irq-exit.mjs); an Arduino IDE build keeps it. W1 times the
//  interrupts as this image ends them, W2 with the dsb whether the image has it or not. The dsb is timed as well.
//  Everything the ISR touches here is in RAM1: a write to RAM2 or a read from flash is what is being looked for.

#ifdef Dbg_SerIsrWait

extern "C"
{
   typedef void (*IsrWaitFunc)(void);
   extern IsrWaitFunc isr_table_gpio1[], isr_table_gpio2[], isr_table_gpio3[], isr_table_gpio4[];
   void irq_gpio6789(void);
}

void CmdInputPoll();

#define IsrWaitLongCyc  64   // 78 nS at 816 MHz
#define IsrWaitBinCyc   128  // 157 nS
#define IsrWaitBins     16
#define IsrWaitEvents   32

enum IsrWaitKind : uint8_t { IsrWaitLate, IsrWaitOverran, IsrWaitDoubled, IsrWaitAtDsb, IsrWaitKinds };

struct IsrWaitRec { uint32_t Cyc, PC; IsrWaitKind Kind; };   // how long, the code interrupted

static bool IsrWaitStock, IsrWaitSkipGap;
static uint32_t IsrWaitMaxCyc, IsrWaitCount, IsrWaitLastEntry, IsrWaitLastGap, IsrWaitBin[IsrWaitBins];
static uint32_t IsrWaitMissed, IsrWaitTransfers, IsrWaitEmpty, IsrWaitEmptyEnd;
static uint32_t IsrWaitEventNum, IsrWaitKindNum[IsrWaitKinds];
static IsrWaitRec IsrWaitWorst[IsrWaitKinds], IsrWaitEvent[IsrWaitEvents];

// This and the calls below have to match irq_gpio6789 in cores/teensy4/interrupt.c
static __attribute__((always_inline)) inline bool IsrWaitPort(volatile uint32_t *Gpio, IsrWaitFunc *Table)
{
   uint32_t Status = Gpio[6] & Gpio[5];   // ISR, IMR
   if (!Status) return false;
   Gpio[6] = Status;
   while (Status)
   {
      uint32_t Index = __builtin_ctz(Status);
      Table[Index]();
      Status = Status & ~(1 << Index);
   }
   return true;
}

static __attribute__((always_inline)) inline void IsrWaitNote(IsrWaitKind Kind, uint32_t Cyc)
{
   IsrWaitRec This;
   This.Cyc = Cyc;
   This.PC = ((const uint32_t *)__builtin_dwarf_cfa())[6];   // the exception frame starts at the SP this was entered with
   This.Kind = Kind;
   if (IsrWaitKindNum[Kind]++ == 0 || Cyc > IsrWaitWorst[Kind].Cyc) IsrWaitWorst[Kind] = This;
   if (IsrWaitEventNum < IsrWaitEvents) IsrWaitEvent[IsrWaitEventNum++] = This;
}

FASTRUN void IsrWaitVector()
{
   const uint32_t Entry = ARM_DWT_CYCCNT;
   const bool HostDMA = DMA_State == DMA_S_TransferExecuting;
   const bool Phi2 = IsrWaitPort(&GPIO6_DR, isr_table_gpio1);   // PHI2 is the only interrupt on this port
   bool Other = IsrWaitPort(&GPIO7_DR, isr_table_gpio2);
   Other |= IsrWaitPort(&GPIO8_DR, isr_table_gpio3);
   Other |= IsrWaitPort(&GPIO9_DR, isr_table_gpio4);

   uint32_t Wait = 0;
   if (IsrWaitStock)
   {
      const uint32_t Before = ARM_DWT_CYCCNT;
      asm volatile ("dsb":::"memory");
      Wait = ARM_DWT_CYCCNT - Before;
   }
   const uint32_t Length = ARM_DWT_CYCCNT - Entry;
   if (!Phi2)
   {
      if (Other) return;   // a button or reset interrupt
      IsrWaitEmpty++;
      const uint32_t End = Entry + Length - LastCycCnt;
      if (End > IsrWaitEmptyEnd) IsrWaitEmptyEnd = End;
      return;
   }

   const uint32_t Max = IsrWaitMaxCyc, Half = Max / 2, Gap = Entry - IsrWaitLastEntry, LastGap = IsrWaitLastGap;
   const bool SkipGap = IsrWaitSkipGap;
   IsrWaitLastEntry = Entry;
   IsrWaitCount++;
   // A transfer takes many cycles in one interrupt
   if (LastCycCnt - Entry > Half)   // DirectREU stamps it again, at the last Phi2 rise before the C64 goes on
   {
      IsrWaitTransfers++;
      IsrWaitLastEntry = LastCycCnt;
      IsrWaitLastGap = 2 * Max;
      IsrWaitSkipGap = false;
      return;
   }
   if (HostDMA && Length > Max)   // DMATransferISR leaves the Phi2 rises it ran through pending
   {
      IsrWaitTransfers++;
      IsrWaitSkipGap = true;
      return;
   }
   const uint32_t Bin = Length / IsrWaitBinCyc;
   IsrWaitBin[Bin < IsrWaitBins ? Bin : IsrWaitBins - 1]++;
   if (Wait > IsrWaitLongCyc) IsrWaitNote(IsrWaitAtDsb, Wait);
   IsrWaitSkipGap = Length > Max;   // the next entry is late because of this one
   if (Length > Max) IsrWaitNote(IsrWaitOverran, Length);
   IsrWaitLastGap = SkipGap ? 2 * Max : Gap;
   if (SkipGap) return;
   if (Gap > Max + IsrWaitLongCyc)
   {
      IsrWaitNote(IsrWaitLate, Gap - Max);
      if (Gap - Max > Half) IsrWaitMissed++;
   }
   // The gap after a late entry is short too, but the two add up to whole cycles
   else if (Gap < Half && Gap + LastGap < 3 * Half) IsrWaitNote(IsrWaitDoubled, Gap);
}

FLASHMEM static void IsrWaitPrint(const char *Which, const IsrWaitRec &Rec)
{
   static const char Names[IsrWaitKinds][8] PROGMEM = {"late", "overran", "doubled", "waited"};
   CmdChannel->printf(PSTR("%s %s %lu nS, interrupted pc=0x%08lx\n"), Which, Names[Rec.Kind], CycTonS(Rec.Cyc), Rec.PC);
}

// Whether the core's own dispatcher, which this image runs when it isn't timing, ends with a dsb
FLASHMEM static bool IsrWaitImageHasDsb()
{
   const uint16_t *Code = (const uint16_t *)((uint32_t)&irq_gpio6789 & ~1UL);
   for (; (*Code & 0xFF00) != 0xBD00; Code++)   // up to its closing pop {.., pc}
      if (Code[0] == 0xF3BF && Code[1] == 0x8F4F) return true;
   return false;
}

// W1 clears the counts and starts timing, W2 the same with the stock core's dsb, W0 stops and prints
FLASHMEM void IsrWaitCommand()
{
   uint32_t StartTOMillis = millis();   // the digit can arrive after the 'W'
   while (!CmdChannel->available() && (millis() - StartTOMillis) < 100) CmdInputPoll();
   const int Digit = CmdChannel->read();
   const bool WasTiming = _VectorsRam[IRQ_GPIO6789 + 16] == &IsrWaitVector;
   if (Digit < '0' || Digit > '2')
   {
      CmdChannel->println(PSTR("PHI2 interrupts: W1 starts timing, W2 with the stock core's dsb, W0 stops and prints"));
      return;
   }
   if (WasTiming) attachInterruptVector(IRQ_GPIO6789, &irq_gpio6789);   // nothing below shares the counts with the ISR
   if (Digit != '0')
   {
      IsrWaitStock = Digit == '2' || IsrWaitImageHasDsb();
      IsrWaitMaxCyc = nSToCyc(nS_MaxAdj);   // the longest a cycle can be before isrPHI2 counts itself late
      IsrWaitCount = IsrWaitMissed = IsrWaitTransfers = IsrWaitEmpty = IsrWaitEmptyEnd = IsrWaitEventNum = 0;
      memset(IsrWaitBin, 0, sizeof IsrWaitBin);
      memset(IsrWaitKindNum, 0, sizeof IsrWaitKindNum);
      IsrWaitLastEntry = ARM_DWT_CYCCNT;
      IsrWaitSkipGap = true;
      asm volatile("" ::: "memory");
      attachInterruptVector(IRQ_GPIO6789, &IsrWaitVector);
      CmdChannel->println(PSTR("PHI2 interrupts: timing"));
      return;
   }
   if (!WasTiming)
   {
      CmdChannel->println(PSTR("PHI2 interrupts: not timing"));
      return;
   }
   CmdChannel->printf(PSTR("PHI2 interrupts, %lu timed, stock dsb %s:\n"), IsrWaitCount, IsrWaitStock ? PSTR("on") : PSTR("off"));
   CmdChannel->printf(PSTR("%lu late, %lu of them a whole read or write, %lu overran, %lu doubled, %lu waited at the dsb\n"),
      IsrWaitKindNum[IsrWaitLate], IsrWaitMissed, IsrWaitKindNum[IsrWaitOverran], IsrWaitKindNum[IsrWaitDoubled], IsrWaitKindNum[IsrWaitAtDsb]);
   CmdChannel->printf(PSTR("%lu empty passes, ending up to %lu nS into the cycle, %lu transfers\n"),
      IsrWaitEmpty, CycTonS(IsrWaitEmptyEnd), IsrWaitTransfers);
   for (uint8_t Bin = 0; Bin < IsrWaitBins; Bin++)
      if (IsrWaitBin[Bin]) CmdChannel->printf(PSTR("%5lu nS long and up: %lu\n"), CycTonS((uint32_t)Bin * IsrWaitBinCyc), IsrWaitBin[Bin]);
   for (uint8_t Kind = 0; Kind < IsrWaitKinds; Kind++)
      if (IsrWaitKindNum[Kind]) IsrWaitPrint(PSTR("worst"), IsrWaitWorst[Kind]);
   for (uint32_t Num = 0; Num < IsrWaitEventNum; Num++) IsrWaitPrint(PSTR("event"), IsrWaitEvent[Num]);
   CmdChannel->println(PSTR("PHI2 interrupts: end"));
}

#endif
