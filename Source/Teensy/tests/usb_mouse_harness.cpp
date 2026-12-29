// SPDX-License-Identifier: MIT
// usb_mouse_harness: the USB mouse registers, driven from stdin one command a line,
// as the USB host, the main loop and the IO ISR would drive them:
//   report X Y B [W] the USB host delivers a report into the mouse controller, W the wheel
//   unplug, plug   the mouse leaves or returns
//   poll           the main loop's PollUSBMouse
//   init           InitUSBMouse, as the handler starts
//   divider N      the USB mouse divider setting, which init reads
//   menuinit       InitUSBMouseMenu, as the TR menu's handler starts
//   menupoll       the TR menu's main loop's PollUSBMouseMenu, printing the wheel and click
//                  counts it keeps in the menu's registers
//   r OFFSET       an IO read, printing the byte driven or "open"
//   io1 r|w OFFSET a read or write through IOH_USBMouse's IO1 handler, printing as r does
//   io2 r|w OFFSET the same through its IO2 handler
//   race AXIS      at the next poll's atomic write of AXIS's ready word, an IO read of
//                  that axis (0 X, 1 Y, 2 the wheel) lands first and prints "race BYTE"
//   spurious AXIS  the next compare-exchange on AXIS's ready word fails without a reason,
//                  as a weak one may
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../MinimalBoot/Common/Menu_Regs.h"
enum SettingId { stgMouseDivider };
static int32_t DividerSetting = rpud3MouseDividerDefault;
static int32_t SettingGet(SettingId) { return DividerSetting; }

#define FLASHMEM
#define NVIC_DISABLE_IRQ(Irq)
#define NVIC_ENABLE_IRQ(Irq)
#define IRQ_USBHS 0
// Cortex-M barriers do not assemble for the host: asm volatile(...) becomes asm("")
#define volatile(...) ("")

struct USBHIDInput
{
   bool Plugged = true;
   explicit operator bool() { return Plugged; }
};

static struct MouseController : USBHIDInput
{
   int X = 0, Y = 0, Wheel = 0;
   uint8_t Buttons = 0;
   bool Available = false;
   bool available() { return Available; }
   int getMouseX() { return X; }
   int getMouseY() { return Y; }
   int getWheel() { return Wheel; }
   uint8_t getButtons() { return Buttons; }
   void mouseDataClear() { X = Y = Wheel = 0; Buttons = 0; Available = false; }
} usbHostMouse;

static int Driven;
static void DataPortWriteWaitLog(uint8_t Data) { Driven = Data; }

static int RaceAxis = -1, SpuriousAxis = -1;
static void LandRace(volatile uint32_t *Word);
static bool FailSpuriously(volatile uint32_t *Word, uint32_t *Expected);

template <typename... Rest>
static bool RacedCompareExchange(volatile uint32_t *Word, uint32_t *Expected, Rest... rest)
{
   LandRace(Word);
   if (FailSpuriously(Word, Expected)) return false;
   return __atomic_compare_exchange_n(Word, Expected, rest...);
}

template <typename... Rest>
static void RacedStore(volatile uint32_t *Word, Rest... rest)
{
   LandRace(Word);
   __atomic_store_n(Word, rest...);
}

#define __atomic_compare_exchange_n RacedCompareExchange
#define __atomic_store_n RacedStore
#include "../MinimalBoot/Common/IO_Handlers/USBMouse.c"
#undef __atomic_compare_exchange_n
#undef __atomic_store_n
#undef volatile

// IOHandlers.h's, which IOH_USBMouse.c fills
struct stcIOHandlers
{
   char Name[20];
   void (*InitHndlr)();
   void (*IO1Hndlr)(uint8_t Address, bool R_Wn);
   void (*IO2Hndlr)(uint8_t Address, bool R_Wn);
   void (*ROMLHndlr)(uint32_t Address, bool R_Wn);
   void (*ROMHHndlr)(uint32_t Address, bool R_Wn);
   void (*PollingHndlr)();
   void (*CycleHndlr)(bool R_Wn);
};
#include "../MinimalBoot/Common/IO_Handlers/IOH_USBMouse.c"

static int Read(unsigned Offset)
{
   Driven = -1;
   USBMouseIORead(Offset);
   return Driven;
}

static void PrintDriven(int Byte)
{
   if (Byte < 0) printf("open\n");
   else printf("%02x\n", Byte);
}

static void LandRace(volatile uint32_t *Word)
{
   if (RaceAxis < 0 || Word != &USBMouse_Ready[RaceAxis]) return;
   unsigned Axis = RaceAxis;
   RaceAxis = -1;
   printf("race %02x\n", Read(Axis == USBMouse_Wheel ? USBMouse_RegWheel : Axis));
}

static bool FailSpuriously(volatile uint32_t *Word, uint32_t *Expected)
{
   if (SpuriousAxis < 0 || Word != &USBMouse_Ready[SpuriousAxis]) return false;
   SpuriousAxis = -1;
   *Expected = *Word;
   return true;
}

// IOH_TeensyROM's IO1 registers rRegMenuWheel and rRegMenuClicks
static volatile uint8_t MenuWheel, MenuClicks;

int main()
{
   char Line[64];
   while (fgets(Line, sizeof Line, stdin))
   {
      int X, Y, Wheel = 0;
      unsigned Value;
      char Dir;
      if (sscanf(Line, "report %d %d %x %d", &X, &Y, &Value, &Wheel) >= 3)
      {
         usbHostMouse.X = X;
         usbHostMouse.Y = Y;
         usbHostMouse.Wheel = Wheel;
         usbHostMouse.Buttons = Value;
         usbHostMouse.Available = true;
      }
      else if (!strncmp(Line, "menuinit", 8)) InitUSBMouseMenu();
      else if (!strncmp(Line, "menupoll", 8))
      {
         PollUSBMouseMenu(&MenuWheel, &MenuClicks);
         printf("%02x %02x\n", MenuWheel, MenuClicks);
      }
      else if (!strncmp(Line, "unplug", 6)) usbHostMouse.Plugged = false;
      else if (!strncmp(Line, "plug", 4)) usbHostMouse.Plugged = true;
      else if (!strncmp(Line, "poll", 4)) PollUSBMouse();
      else if (!strncmp(Line, "init", 4)) InitUSBMouse();
      else if (sscanf(Line, "divider %u", &Value) == 1) DividerSetting = Value;
      else if (sscanf(Line, "race %u", &Value) == 1) RaceAxis = Value;
      else if (sscanf(Line, "spurious %u", &Value) == 1) SpuriousAxis = Value;
      else if (sscanf(Line, "r %x", &Value) == 1) PrintDriven(Read(Value));
      else if (sscanf(Line, "io1 %c %x", &Dir, &Value) == 2 && (Dir == 'r' || Dir == 'w'))
      {
         Driven = -1;
         IOHndlr_USBMouse.IO1Hndlr(Value, Dir == 'r');
         PrintDriven(Driven);
      }
      else if (sscanf(Line, "io2 %c %x", &Dir, &Value) == 2 && (Dir == 'r' || Dir == 'w'))
      {
         Driven = -1;
         IOHndlr_USBMouse.IO2Hndlr(Value, Dir == 'r');
         PrintDriven(Driven);
      }
      else
      {
         fprintf(stderr, "unknown command: %s", Line);
         return 2;
      }
   }
   if (RaceAxis >= 0 || SpuriousAxis >= 0)
   {
      fprintf(stderr, "an armed race or spurious failure never happened\n");
      return 1;
   }
   return 0;
}
