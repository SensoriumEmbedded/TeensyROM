// SPDX-License-Identifier: MIT
// reu_sd_harness: the REU with /reu.cfg on an in-memory SD card, driven from stdin one command a line
// (numbers hex):
//   parse TEXT          prints "ok SIZE" or "error WHY" for /reu.cfg holding TEXT (\n for a new line)
//   cfg TEXT            puts TEXT in /reu.cfg (none: no cfg line, or "cfg" with nothing after it removes it)
//   image PATH          the TR setting's pre-load/save image is PATH (SD:/reu.reu until set)
//   ram N               the heap has N 8K banks for the REU
//   init                the stock REU handler starts
//   state               prints "sd SIZE SLOTS PATH", "ram SIZE" or "off"
//   poke ADDR VALUE     sets a byte of C64 memory; peek ADDR prints one
//   fill ADDR LEN SEED  sets LEN bytes of C64 memory from ADDR to SEED, SEED+1, ...
//   sum ADDR LEN        prints a checksum of LEN bytes of C64 memory
//   xfer CMD C64 REU LEN [ADDRCTL]  the C64 starts a transfer: CMD is the command register's type
//                       bits (0 stash, 1 fetch, 2 swap, 3 verify), executed at once; prints the status
//                       register and "held" while the C64 is held for a cache miss
//   poll                the main loop calls the handler's polling handler; prints the status register
//   wait MS             MS (decimal) go by, with the main loop polling every 10
//   file OFF            prints the byte at OFF in the REU's file on the card
//   size                prints the size of the REU's file
//   card WHAT           "fail-reads", "fail-writes", "ok", "gone" (removed), "back", "free N" (N bytes of room left)
//   exists PATH         prints "yes" or "no" for a file on the card
//   host OFF VALUE      a host WriteREU puts VALUE at OFF; prints "refused" if it could not
//   save                the special button saves the REU
//   free                the handler is torn down
//   counts              prints the card's reads and writes so far
//   writes              prints the card's writes since the last "writes", in decimal
//   refusals            prints the writes the card has refused since the last "refusals", in decimal
//   syncs               prints the file's syncs since the last "syncs", in decimal
//   begins              prints how many times the card has been begun (SDFullInit)
//   dma S               DMA_State is S (a host job holds /DMA); prints nothing
//   release             a host DMA job takes the C64's hold over and lets it go, as CloseDMA does
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>

#define FLASHMEM
#define RAM_Bank_Size 0x2000
#define MaxPathLength 256
#define SetIRQAssert
#define SetIRQDeassert
#define SetDMAAssert (DMAAsserted = true)
#define SetDMADeassert (DMAAsserted = false)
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
static bool Phi2, DMAAsserted;
static bool Phi2Edge() { return Phi2 = !Phi2; }
static uint32_t micros() { return 0; }
#include "reu_sd_mocks.h"
static const int eepAdREUFilename = 0;
static std::string Image = "SD:/reu.reu";
static void EEPreadStr(int, char *Out) { strcpy(Out, Image.c_str()); }
static bool (*fBusSnoop)(uint16_t Address, bool R_Wn), (*PendingfBusSnoop)(uint16_t Address, bool R_Wn);
void (*fSpecialBtnChange)(bool Up_nDn);
StructMenuItem *DriveDirMenu;

static uint8_t C64[0x10000];
bool DMA_RnW, DMA_FixC64Addr;
uint32_t DMA_Length, DMA_Count, DMA_StartAddr;
bool DMAByte(uint8_t *Data)
{
   if (!DMAAsserted) { fprintf(stderr, "DMA byte without /DMA\n"); exit(2); }
   uint8_t &At = C64[(DMA_StartAddr + (DMA_FixC64Addr ? 0 : DMA_Count)) & 0xffff];
   if (DMA_RnW) *Data = At;
   else At = *Data;
   return true;
}

static unsigned HeapBanks, Allocated;
// the page table fills bank 0 with 2048 pointers at 16M: 8K on the Teensy, twice that with a host's 8-byte pointers
static uint8_t BankRAM[64][RAM_Bank_Size * sizeof(void *) / 4];
static uint8_t AllocRAMBanks(uint8_t **Bank, uint8_t Max, uint8_t Min, bool PowerOf2)
{
   unsigned Num = HeapBanks < Max ? HeapBanks : Max;
   if (PowerOf2) while (Num & (Num - 1)) Num &= Num - 1;
   if (Num < Min) return 0;
   for (unsigned At = 0; At < Num; At++) Bank[At] = BankRAM[At];
   Allocated = Num;
   return Num;
}
static void TrimRAMBanksToPowerOf2(uint8_t **, uint8_t *Num) { while (*Num & (*Num - 1)) *Num &= *Num - 1; Allocated = *Num; }
static void FreeRAMBanks(uint8_t **, uint8_t *Count) { *Count = 0; Allocated = 0; }
static std::string Loaded, Saved;
static void LoadRAMBanks(uint8_t **, uint8_t, const char *Path) { Loaded = Path; }
static void SaveRAMBanks(uint8_t **, uint8_t, const char *Path) { Saved = Path; }
static void InitUSBMouse() {}
static void InitTRBlock() {}
static void PollUSBMouse() {}
static void PollTRBlock() {}
static void TRPageIO(uint8_t, bool, bool) {}
static bool USBMouse_IO2Read(uint8_t) { return false; }
#define Fab04_REU
#include "../MinimalBoot/Common/Menu_Regs.h"
uint8_t CurrentIOHandler = IOH_REU;

static void DataPortWriteWaitLog(uint8_t) {}
static uint8_t WriteData;
static uint8_t DataPortWaitRead() { return WriteData; }

#include "../MinimalBoot/Common/IO_Handlers/IOH_REU.c"

static std::string Unescape(const std::string &In)
{
   std::string Out;
   for (size_t At = 0; At < In.size(); At++)
   {
      if (In[At] == '\\' && At + 1 < In.size() && In[At + 1] == 'n') { Out += '\n'; At++; }
      else if (In[At] == '\\' && At + 1 < In.size() && In[At + 1] == 'r') { Out += '\r'; At++; }
      else Out += In[At];
   }
   return Out;
}

static void WriteReg(uint8_t Reg, uint8_t Value)
{
   WriteData = Value;
   IOHndlr_REU.IO2Hndlr(Reg, false);
}

static void PrintStatus()
{
   printf("%02x%s\n", REURegs[REUReg_Status], REUSD_MissPending ? " held" : "");
}

int main()
{
   std::string Line;
   while (std::getline(std::cin, Line))
   {
      std::istringstream In(Line);
      std::string Command;
      In >> Command;
      std::string Rest;
      std::getline(In >> std::ws, Rest);
      std::istringstream Args(Rest);
      Args >> std::hex;
      unsigned A = 0, B = 0, C = 0, D = 0, E = 0;

      if (Command == "parse")
      {
         uint32_t Size;
         const char *Why;
         if (ParseREUConfig(Unescape(Rest).c_str(), &Size, &Why)) printf("ok %x\n", (unsigned)Size);
         else printf("error %s\n", Why);
      }
      else if (Command == "image") Image = Rest;
      else if (Command == "cfg")
      {
         if (Rest.empty()) Card.Files.erase("/reu.cfg");
         else { std::string T = Unescape(Rest); Card.Files["/reu.cfg"] = std::vector<uint8_t>(T.begin(), T.end()); }
      }
      else if (Command == "ram") { Args >> A; HeapBanks = A; }
      else if (Command == "init") IOHndlr_REU.InitHndlr();
      else if (Command == "state")
      {
         if (!NumREU_Banks) printf("off\n");
         else if (REUSD_Dirty) printf("sd %x %x %s\n", (unsigned)REU_Size, (unsigned)REUSD_Slots, REUSD_Path);
         else printf("ram %x %s\n", (unsigned)REU_Size, Loaded.c_str());
      }
      else if (Command == "poke") { Args >> A >> B; C64[A & 0xffff] = B; }
      else if (Command == "peek") { Args >> A; printf("%02x\n", C64[A & 0xffff]); }
      else if (Command == "fill") { Args >> A >> B >> C; for (unsigned N = 0; N < B; N++) C64[(A + N) & 0xffff] = (uint8_t)(C + N * 7 + (N >> 8)); }
      else if (Command == "sum")
      {
         Args >> A >> B;
         uint32_t Sum = 0;
         for (unsigned N = 0; N < B; N++) Sum = Sum * 31 + C64[(A + N) & 0xffff];
         printf("%08x\n", (unsigned)Sum);
      }
      else if (Command == "xfer")
      {
         Args >> A >> B >> C >> D;
         if (!(Args >> E)) E = 0;
         WriteReg(REUReg_C64StartAddrLo, B & 0xff);
         WriteReg(REUReg_C64StartAddrHi, B >> 8);
         WriteReg(REUReg_REUStartAddrLo, C & 0xff);
         WriteReg(REUReg_REUStartAddrMed, (C >> 8) & 0xff);
         WriteReg(REUReg_REUStartAddrHi, C >> 16);
         WriteReg(REUReg_TransLengthLo, D & 0xff);
         WriteReg(REUReg_TransLengthHi, (D >> 8) & 0xff);
         WriteReg(REUReg_AddressControl, E);
         REURegs[REUReg_Status] &= 0x1f;
         WriteReg(REUReg_Command, REUReg_Command_Execute | REUReg_Command_FF00 | (A & 3));
         if (DMAAsserted != (DMA_State == DMA_S_ActiveReady)) { fprintf(stderr, "/DMA and DMA_State disagree\n"); return 2; }
         PrintStatus();
      }
      else if (Command == "poll")
      {
         IOHndlr_REU.PollingHndlr();
         if (DMAAsserted != (DMA_State == DMA_S_ActiveReady)) { fprintf(stderr, "/DMA and DMA_State disagree\n"); return 2; }
         PrintStatus();
      }
      else if (Command == "wait")
      {
         for (int Left = atoi(Rest.c_str()); Left > 0; Left -= 10) { MockMillis += 10; IOHndlr_REU.PollingHndlr(); }
      }
      else if (Command == "file")
      {
         Args >> A;
         const std::vector<uint8_t> &F = Card.Files[REUSD_Path ? REUSD_Path : "/reu.reu"];
         if (A < F.size()) printf("%02x\n", F[A]);
         else printf("past end\n");
      }
      else if (Command == "exists") printf("%s\n", Card.Files.count(Rest) ? "yes" : "no");
      else if (Command == "size") printf("%x\n", (unsigned)Card.Files[REUSD_Path ? REUSD_Path : "/reu.reu"].size());
      else if (Command == "card")
      {
         if (Rest == "fail-reads") Card.FailReads = true;
         else if (Rest == "fail-writes") Card.FailWrites = true;
         else if (Rest == "ok") Card.FailReads = Card.FailWrites = false;
         else if (Rest == "gone") Card.Present = false;
         else if (Rest == "back") Card.Present = true;
         else if (Rest.rfind("free ", 0) == 0) Card.Free = strtoull(Rest.c_str() + 5, NULL, 16);
         else return 1;
      }
      else if (Command == "host")
      {
         Args >> A >> B;
         uint32_t Run;
         uint8_t *To = REUBankRun(A, 1, &Run);
         if (!To) printf("refused\n");
         else *To = B;
      }
      else if (Command == "save") Save_REU();
      else if (Command == "saved") printf("%s\n", Saved.c_str());
      else if (Command == "free") FreeREU();
      else if (Command == "counts") printf("%x %x\n", Card.Reads, Card.Writes);
      else if (Command == "writes") { static int Seen; printf("%d\n", Card.Writes - Seen); Seen = Card.Writes; }
      else if (Command == "refusals") { static int Seen; printf("%d\n", Card.Refusals - Seen); Seen = Card.Refusals; }
      else if (Command == "syncs") { static int Seen; printf("%d\n", Card.Syncs - Seen); Seen = Card.Syncs; }
      else if (Command == "closes") printf("%x\n", MockCloseDMACalls);
      else if (Command == "begins") printf("%x\n", MockSDBegins);
      else if (Command == "dma") { Args >> A; DMA_State = A; }
      else if (Command == "release") { DMA_State = DMA_S_DisableReady; DMAAsserted = false; }
      else if (Command == "sdinit") { REUSDClose(); REUSDReopen(); }
      else if (Command == "serial") { Args >> A; Card.Serial = A; }
      else return 1;
      fflush(stdout);
   }
   return 0;
}
