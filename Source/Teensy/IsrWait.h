// SPDX-License-Identifier: MIT

// How long the end of each PHI2 interrupt waits, and what it interrupted. Read with tools/bench/isrwait.py.
//  The core's GPIO dispatcher, which calls isrPHI2, ends with a dsb: it waits for every memory write already under
//  way, the interrupted code's included. Normally that takes under 10 nS. A write that is slow to finish holds the
//  interrupt open past the next Phi2 rise, and the C64 cycles in between go unanswered.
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
#define IsrWaitBins     16
#define IsrWaitEvents   32

struct IsrWaitRec { uint32_t Wait, PC; };   // cycles in the dsb, the code interrupted

static uint32_t IsrWaitCount, IsrWaitLongNum, IsrWaitLastEntry, IsrWaitBin[IsrWaitBins];
static IsrWaitRec IsrWaitWorst, IsrWaitLong[IsrWaitEvents];

// Has to match irq_gpio6789 in cores/teensy4/interrupt.c, except for timing its dsb
static __attribute__((always_inline)) inline void IsrWaitPort(volatile uint32_t *Gpio, IsrWaitFunc *Table)
{
   uint32_t Status = Gpio[6] & Gpio[5];   // ISR, IMR
   if (Status)
   {
      Gpio[6] = Status;
      while (Status)
      {
         uint32_t Index = __builtin_ctz(Status);
         Table[Index]();
         Status = Status & ~(1 << Index);
      }
   }
}

FASTRUN void IsrWaitVector()
{
   IsrWaitPort(&GPIO6_DR, isr_table_gpio1);
   IsrWaitPort(&GPIO7_DR, isr_table_gpio2);
   IsrWaitPort(&GPIO8_DR, isr_table_gpio3);
   IsrWaitPort(&GPIO9_DR, isr_table_gpio4);

   const uint32_t Entry = LastCycCnt, Before = ARM_DWT_CYCCNT;
   asm volatile ("dsb":::"memory");
   const uint32_t Wait = ARM_DWT_CYCCNT - Before;
   if (Entry == IsrWaitLastEntry) return;   // a button or reset interrupt, not PHI2's
   IsrWaitLastEntry = Entry;

   IsrWaitCount++;
   const uint32_t Bin = 31 - __builtin_clz(Wait | 1);
   IsrWaitBin[Bin < IsrWaitBins ? Bin : IsrWaitBins - 1]++;
   if (Wait <= IsrWaitLongCyc && Wait <= IsrWaitWorst.Wait) return;

   IsrWaitRec This;
   This.Wait = Wait;
   This.PC = ((const uint32_t *)__builtin_dwarf_cfa())[6];   // the exception frame starts at the SP this was entered with
   if (Wait > IsrWaitWorst.Wait) IsrWaitWorst = This;
   if (Wait > IsrWaitLongCyc && IsrWaitLongNum++ < IsrWaitEvents) IsrWaitLong[IsrWaitLongNum - 1] = This;
}

FLASHMEM static void IsrWaitPrint(const char *Name, const IsrWaitRec &Rec)
{
   CmdChannel->printf(PSTR("%s wait %lu nS, interrupted pc=0x%08lx\n"), Name, CycTonS(Rec.Wait), Rec.PC);
}

// W1 clears the counts and starts timing, W0 stops and prints them
FLASHMEM void IsrWaitCommand()
{
   uint32_t StartTOMillis = millis();   // the digit can arrive after the 'W'
   while (!CmdChannel->available() && (millis() - StartTOMillis) < 100) CmdInputPoll();
   const int Digit = CmdChannel->read();
   const bool WasTiming = _VectorsRam[IRQ_GPIO6789 + 16] == &IsrWaitVector;
   if (Digit != '0' && Digit != '1')
   {
      CmdChannel->println(PSTR("PHI2 interrupt exits: W1 starts timing, W0 stops and prints"));
      return;
   }
   if (WasTiming) attachInterruptVector(IRQ_GPIO6789, &irq_gpio6789);   // nothing below shares the counts with the ISR
   if (Digit == '1')
   {
      IsrWaitCount = IsrWaitLongNum = 0;
      memset(IsrWaitBin, 0, sizeof IsrWaitBin);
      memset(&IsrWaitWorst, 0, sizeof IsrWaitWorst);
      IsrWaitLastEntry = LastCycCnt;
      asm volatile("" ::: "memory");
      attachInterruptVector(IRQ_GPIO6789, &IsrWaitVector);
      CmdChannel->println(PSTR("PHI2 interrupt exits: timing"));
      return;
   }
   if (!WasTiming)
   {
      CmdChannel->println(PSTR("PHI2 interrupt exits: not timing"));
      return;
   }
   CmdChannel->printf(PSTR("PHI2 interrupt exits, %lu timed, %lu waited more than %lu nS:\n"), IsrWaitCount, IsrWaitLongNum, CycTonS(IsrWaitLongCyc));
   for (uint8_t Bin = 0; Bin < IsrWaitBins; Bin++)
      if (IsrWaitBin[Bin]) CmdChannel->printf(PSTR("%7lu nS up: %lu\n"), CycTonS(1UL << Bin), IsrWaitBin[Bin]);
   IsrWaitPrint(PSTR("worst"), IsrWaitWorst);
   for (uint32_t Num = 0; Num < IsrWaitLongNum && Num < IsrWaitEvents; Num++) IsrWaitPrint(PSTR("long"), IsrWaitLong[Num]);
   CmdChannel->println(PSTR("PHI2 interrupt exits: end"));
}

#endif
