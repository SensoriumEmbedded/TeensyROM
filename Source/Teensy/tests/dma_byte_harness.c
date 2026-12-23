// DMAByte() and DataPortWriteWaitDMA() as DMAControl.c has them (DMA_CODE), over a clock that only
// WaitUntil_nS() moves: prints what the DMA drives, and when after Phi2 fell.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t Now, StartCycCnt, ba = 1;
static void say(const char *what) { printf("%s %u\n", what, Now); }

#define ARM_DWT_CYCCNT Now
#define WaitUntil_nS(N) do { if (Now < StartCycCnt + (N)) Now = StartCycCnt + (N); } while (0)
#define ReadGPIO9 0
#define GP9_BA(r) ba
#define GP6_AddrMask 0xffff0000u
#define GP7_DataMask 0x000f000fu
static uint32_t CORE_PIN19_PORTSET, CORE_PIN19_PORTCLEAR, CORE_PIN10_PORTSET, CORE_PIN10_PORTCLEAR;
#define SetAddrBufsOut say("address")
#define SetAddrPortDirOut
#define SetAddrPortDirIn say("release")
#define SetAddrBufsIn
#define SetDataBufOut say("data")
#define SetDataPortDirOut
#define SetDataPortDirIn
#define SetDataBufIn
#define SetRWOutWrite say("write")
#define SetRWInput say("read")

static uint32_t nS_DMABAWait = 200, nS_DMASetup, nS_DMARWDelay, nS_DMADataHold, nS_DMADataSetup;
static bool DMA_RnW, DMA_FixC64Addr;
static uint32_t DMA_Count, DMA_StartAddr = 0x3f00;
static uint8_t DataPortWaitReadDMA(void) { WaitUntil_nS(nS_DMADataSetup); say("sample"); return 0; }

#include DMA_CODE

int main(int argc, char **argv)
{
   DMA_RnW = argv[1][0] == 'r';
   ba = argv[2][0] == '1';
   nS_DMASetup = atoi(argv[3]);
   nS_DMARWDelay = atoi(argv[4]);
   nS_DMADataHold = nS_DMADataSetup = atoi(argv[5]);
   uint8_t Data = 0x5a;
   printf("%s\n", DMAByte(&Data) ? "done" : "skipped");
   return 0;
}
