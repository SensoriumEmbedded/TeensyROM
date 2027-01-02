// SPDX-License-Identifier: MIT
// Runs one bus cycle through isrPHI2() as ISRs.c has it (ISR_CODE), with FeatBusSnoopLate decided as
// Common_Defs.h does: prints what the IO handlers saw, then what the hook in WriteSnoop.h's header queued.
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "../MinimalBoot/Common/WriteSnoop.h"

#define Fab04_FullDMACapable
#define Fab04_DataBufAlwaysEnabled
#define FASTRUN
#define nSToCyc(N) (N)

static uint32_t Clock, StartCycCnt, LastCycCnt;
#define ARM_DWT_CYCCNT (++Clock)
#define WaitUntil_nS(N) (void)(N)
static const uint32_t nS_MaxAdj = 1030, nS_RWnReady = 0, nS_PLAprop = 0, nS_DMAAssert = 0, nS_VICStart = 0;

enum { DMA_S_DisableReady, DMA_S_ActiveReady, DMA_S_TransferExecuting, DMA_S_BeginStartStates, DMA_S_StartDisable,
       DMA_S_StartAsynch, DMA_S_StartAsynch_Wait_LRd, DMA_S_StartAsynch_Wait_LWr, DMA_S_StartImmediate };
#define DMA_TIMEOUT_CYCLES 5000
#define SetDMAAssert
#define SetDMADeassert
static uint8_t DMA_State = DMA_S_DisableReady;
static uint32_t DMACycleCount;
[[maybe_unused]] static void DMATransferISR() {}
static void DMAWaitAssertReady() {}

static uint16_t BusAddress;
static bool BusRead;
#define ReadGPIO6 0
#define ReadGPIO9 0
#define GP6_Address(R) ((void)(R), BusAddress)
#define GP6_R_Wn(R) ((void)(R), BusRead)
#define GP6_Phi2(R) ((void)(R), false)
#define GP9_ROML(R) ((void)(R), true)
#define GP9_ROMH(R) ((void)(R), true)
#define GP9_IO1n(R) ((void)(R), (BusAddress >> 8) != 0xDE)
#define GP9_IO2n(R) ((void)(R), (BusAddress >> 8) != 0xDF)
#define GP9_BA(R) ((void)(R), true)

static bool EmulateVicCycles;
static uint8_t *LOROM_Image, *HIROM_Image;
static const uint32_t LOROM_Mask = 0x1FFF, HIROM_Mask = 0x1FFF;
static void DataPortWriteWait(uint8_t) {}
static void DataPortWriteWaitVIC(uint8_t) {}
static uint8_t DataPortWaitRead() { return 0x5A; }

#define DbgSnoopTap_Entry(C) (void)(C)
#define DbgSnoopTap_Stamp(At)
#define DbgSnoopTap_Access(A, R)
#define DbgSnoopTap_LateDecode(A, R)
#define DbgSnoopTap_AfterHandlers(R, G)
#define DbgSnoopTap_ImmediateAssert()
#define DbgDblSample_Addr(A, R, G)
#define DbgDblSample_Sel(G)
#define DbgDblSample_Vic(A, G)

struct stcIOHandlers
{
   void (*IO1Hndlr)(uint8_t Address, bool R_Wn);
   void (*IO2Hndlr)(uint8_t Address, bool R_Wn);
   void (*ROMLHndlr)(uint32_t Address, bool R_Wn);
   void (*ROMHHndlr)(uint32_t Address, bool R_Wn);
   void (*CycleHndlr)(bool R_Wn);
};
static void IO1(uint8_t Address, bool) { printf("io1 %02x ", Address); }
static void IO2(uint8_t Address, bool) { printf("io2 %02x ", Address); }
static const stcIOHandlers Handler = { IO1, IO2, nullptr, nullptr, nullptr };
static const stcIOHandlers *IOHandler[] = { &Handler };
static uint8_t CurrentIOHandler;

static bool (*fBusSnoop)(uint16_t Address, bool R_Wn);
[[maybe_unused]] static void (*fBusSnoopLate)(uint16_t Address, bool R_Wn);

#include ISR_CODE

static WriteSnoop<> Writes;
static void Snoop(uint16_t Address, bool R_Wn)
{
   if (!R_Wn && Writes.watches(Address)) Writes.push({StartCycCnt, Address, DataPortWaitRead()});
}

int main(int, char **argv)
{
   BusAddress = strtoul(argv[1], nullptr, 16);
   BusRead = argv[2][0] == 'r';
   if (!Writes.watch(0xD400, 0xD7FF) || !Writes.watch(0xDE00, 0xDFFF)) return 1;
   fBusSnoopLate = &Snoop;
   isrPHI2();
   const SnoopedWrite *Write = Writes.front();
   if (Write) printf("late %04x=%02x", Write->Address, Write->Data);
   return 0;
}
