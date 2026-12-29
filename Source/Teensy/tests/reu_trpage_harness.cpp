// SPDX-License-Identifier: MIT
// reu_trpage_harness: the REU's IO2 page as IOH_REU_TRPage serves it, driven from stdin one command a line:
//   init 0         the handler starts, with no RAM to give the REU
//   banks N        the REU has N banks (0: none could be allocated)
//   stock 0        the stock 512KB REU is the handler instead
//   r OFFSET       an IO2 read, printing the byte driven or "open"
//   d VALUE        the byte the C64 drives on the next IO2 write
//   w OFFSET       an IO2 write of that byte
//   job ADDR       a host DMA job is set up at ADDR, as SetUpDMA leaves it
//   dma 0          prints the DMA job state: read, fixed address, start, length, count
//   watch 0        another owner, such as BusAnalysis, holds the bus snoop
//   snoop 0        prints "watch" while that owner still holds it, "none" or "other" if not
//   at OFFSET      the REU offset a host write starts at
//   fits LEN       prints "fits" or "refused" for a host write of LEN bytes there
//   run LEN        prints the bank and the offset in it the write's next bytes go to, and how many fit there
#include <cstdint>
#include <cstdio>
#include <cstring>

#define FLASHMEM
#define RAM_Bank_Size 0x2000
#define MaxPathLength 256
#define SetIRQAssert
#define SetIRQDeassert
#define SetDMAAssert
#define SetDMADeassert
#define ReadGPIO6 0
#define GP6_Phi2(Port) ((void)(Port), Phi2Edge())
#define ARM_DWT_CYCCNT 0u
#define WaitUntil_nS(nS)
#define GPIO6_ISR Discard
#define CORE_PIN1_BITMASK 0
#define NVIC_CLEAR_PENDING(Irq)
#define IRQ_GPIO6789 0

struct StructMenuItem;
enum DMA_Trans_RnW { DMA_READ, DMA_WRITE };
enum DMA_Addr_Mode { DMA_ADDR_INCREMENT, DMA_ADDR_FIXED };
struct stcIOHandlers
{
   char Name[20];
   void (*InitHndlr)();
   void (*IO1Hndlr)(uint8_t Address, bool R_Wn);
   void (*IO2Hndlr)(uint8_t Address, bool R_Wn);
   void (*ROMLHndlr)(uint32_t Address);
   void (*ROMHHndlr)(uint32_t Address);
   void (*PollingHndlr)();
   void (*CycleHndlr)();
};
static struct { template <typename... Args> void printf(const char *, Args...) {} } Serial;

static uint32_t Discard, StartCycCnt, LastCycCnt;
static bool Phi2;
static bool Phi2Edge() { return Phi2 = !Phi2; }
static uint32_t micros() { return 0; }
#include "reu_sd_mocks.h"
static const int eepAdREUFilename = 0;
static void EEPreadStr(int, char *Out) { *Out = 0; }
static bool (*fBusSnoop)(uint16_t Address, bool R_Wn), (*PendingfBusSnoop)(uint16_t Address, bool R_Wn);
void (*fSpecialBtnChange)(bool Up_nDn);
bool DMA_RnW, DMA_FixC64Addr;
uint32_t DMA_Length, DMA_Count, DMA_StartAddr;
StructMenuItem *DriveDirMenu;
bool DMAByte(uint8_t *) { return true; }
static uint8_t AllocRAMBanks(uint8_t **, uint8_t, uint8_t, bool) { return 0; }
static void TrimRAMBanksToPowerOf2(uint8_t **, uint8_t *) {}
static void FreeRAMBanks(uint8_t **, uint8_t *Count) { *Count = 0; }
static void LoadRAMBanks(uint8_t **, uint8_t, const char *) {}
static void SaveRAMBanks(uint8_t **, uint8_t, const char *) {}
static void InitUSBMouse() {}
static void InitTRBlock() {}
static void PollUSBMouse() {}
static void PollTRBlock() {}
static void TRPageIO(uint8_t, bool, bool) {}
#define Fab04_REU
#include "../MinimalBoot/Common/Menu_Regs.h"
static uint8_t IO1[IO1Size];
uint8_t CurrentIOHandler = IOH_REU_TRPage;

static int Driven;
static void DataPortWriteWaitLog(uint8_t Data) { Driven = Data; }
// USBMouse.c's: the mouse answers $30-$37. Driven as $A0 plus the mouse register, for the tests to tell apart.
static bool USBMouse_IO2Read(uint8_t Address)
{
   uint8_t Offset = Address - 0x30;
   if (Offset >= 8) return false;
   Driven = 0xa0 | Offset;
   return true;
}
static uint8_t WriteData;
static uint8_t DataPortWaitRead() { return WriteData; }

#include "../MinimalBoot/Common/IO_Handlers/IOH_REU.c"

static uint8_t BankRAM[MAX_REU_BANKS][RAM_Bank_Size];
static bool WatchSnoop(uint16_t, bool) { return false; }

int main()
{
   char Command[16];
   unsigned Value, At = 0;

   while (scanf("%15s %x", Command, &Value) == 2)
   {
      if (!strcmp(Command, "init")) IOHndlr_REU_TRPage.InitHndlr();
      else if (!strcmp(Command, "banks"))
      {
         NumREU_Banks = Value;
         REU_Size = Value * RAM_Bank_Size;
         // in reverse, so a write that runs off the end of one bank is not caught by the next
         for (unsigned Num = 0; Num < Value; Num++) REU_Bank[Num] = BankRAM[MAX_REU_BANKS - 1 - Num];
      }
      else if (!strcmp(Command, "d")) WriteData = Value;
      else if (!strcmp(Command, "w")) IOHndlr_REU_TRPage.IO2Hndlr(Value, false);
      else if (!strcmp(Command, "job"))
      {
         DMA_RnW = true;
         DMA_FixC64Addr = false;
         DMA_StartAddr = Value;
         DMA_Length = 0x40;
         DMA_Count = 0;
      }
      else if (!strcmp(Command, "dma"))
         printf("%d %d %04x %x %x\n", DMA_RnW, DMA_FixC64Addr, (unsigned)DMA_StartAddr, (unsigned)DMA_Length, (unsigned)DMA_Count);
      else if (!strcmp(Command, "watch")) fBusSnoop = &WatchSnoop;
      else if (!strcmp(Command, "snoop"))
         printf("%s\n", fBusSnoop == &WatchSnoop ? "watch" : fBusSnoop ? "other" : "none");
      else if (!strcmp(Command, "stock")) CurrentIOHandler = IOH_REU;
      else if (!strcmp(Command, "at")) At = Value;
      else if (!strcmp(Command, "fits")) printf("%s\n", REUHostWriteFits(At, Value) ? "fits" : "refused");
      else if (!strcmp(Command, "run"))
      {
         uint32_t Run;
         const uint8_t *To = REUBankRun(At, Value, &Run);
         unsigned Bank = 0;
         while (Bank < NumREU_Banks && !(To >= REU_Bank[Bank] && To < REU_Bank[Bank] + RAM_Bank_Size)) Bank++;
         if (Bank == NumREU_Banks) printf("outside\n");
         else printf("%x %x %x\n", Bank, (unsigned)(To - REU_Bank[Bank]), (unsigned)Run);
      }
      else if (!strcmp(Command, "r"))
      {
         Driven = -1;
         IOHndlr_REU_TRPage.IO2Hndlr(Value, true);
         if (Driven < 0) printf("open\n");
         else printf("%02x\n", Driven);
      }
      else return 1;
   }
   return 0;
}
