// SPDX-License-Identifier: MIT

// A USB mouse on the TR's USB host port, read through registers at $DF30 under every handler that carries
//  it, and where drivers written before that look: at $DF00 beside GeoRAM, in the part of IO2 that GeoRAM
//  leaves free, and at $DE00 beside the REU (IOH_REU_TRPage) or alone (IOH_USBMouse).
//  It cannot be a 1351: the SID's POT lines are not on the cartridge port, so only software
//  with a TR driver sees it (tools/geos).
//
//    +0     X movement since the last read of +0, signed, right is positive
//    +1     Y movement since the last read of +1, signed, down is positive
//    +2     buttons, 1 = pressed: bit 0 left, bit 1 right, bit 2 middle; bit 7 always 1, which
//            tells a driver that +6 and +7 answer (older firmware leaves them open, and bit 7 is button 8)
//    +3..5  "TRM", for a driver to tell that the registers are there
//    +6     wheel notches since the last read of +6, signed, away from the user is positive
//    +7     feature bits, all 0: each is kept for a later addition that a driver needs to detect
//  X and Y count steps of the Settings menu's USB mouse divider; the wheel counts notches.

#define USBMouse_RegButtons  2
#define USBMouse_RegID       3
#define USBMouse_RegWheel    6
#define USBMouse_RegFeatures 7
#define USBMouse_NumRegs     8
// clear of other registers in every handler: beside the REU it repeats its unused $DF10-$DF17,
//  and beside GeoRAM it is in the block device's gap
#define USBMouse_IO2Base     0x30
#define USBMouse_Wheel       2     // the wheel's index in the per-axis arrays
#define USBMouse_Axes        3
#define USBMouse_NewRegsFlag 0x80  // in the buttons byte
#define USBMouse_MaxStep     127
#define USBMouse_ReadyByte   0xff
#define USBMouse_ReadyNext   0x100

static const char USBMouse_ID[] = "TRM";
static uint8_t USBMouse_Divider = rpud3MouseDividerDefault;  // set by InitUSBMouse
static int32_t USBMouse_Counts[USBMouse_Axes];   // USB counts, main loop only
static volatile int32_t USBMouse_Steps[USBMouse_Axes];  // Counts over the divider, written only by the main loop
static volatile int32_t USBMouse_StepsRead[USBMouse_Axes];  // written only by the IO ISR, after InitUSBMouse
static volatile uint8_t USBMouse_Buttons = USBMouse_NewRegsFlag;
// The next read's byte, kept ready so a read drives the bus before any arithmetic. The bits
//  above it count reads, so the main loop can tell that a read slipped in while it computed.
static volatile uint32_t USBMouse_Ready[USBMouse_Axes];

// The IO read only subtracts: the divide is done here, in the main loop
FLASHMEM static void USBMouse_UpdateSteps()
{
   for (uint8_t Axis = 0; Axis < USBMouse_Axes; Axis++)
   {
      int32_t Divider = Axis == USBMouse_Wheel ? 1 : USBMouse_Divider;
      int32_t Steps = USBMouse_Counts[Axis] / Divider;
      // floored: C's / rounds toward zero, which would widen the dead zone at 0
      if (USBMouse_Counts[Axis] % Divider < 0) Steps--;
      USBMouse_Steps[Axis] = Steps;
   }
}

static uint8_t USBMouse_NextStep(uint8_t Axis)
{
   int32_t Step = USBMouse_Steps[Axis] - USBMouse_StepsRead[Axis];
   if (Step > USBMouse_MaxStep) Step = USBMouse_MaxStep;
   else if (Step < -USBMouse_MaxStep) Step = -USBMouse_MaxStep;
   return (uint8_t)Step;
}

static void USBMouse_UpdateReady()
{
   for (uint8_t Axis = 0; Axis < USBMouse_Axes; Axis++)
   {
      uint32_t Ready = __atomic_load_n(&USBMouse_Ready[Axis], __ATOMIC_RELAXED);
      uint32_t Next;
      do Next = (Ready & ~USBMouse_ReadyByte) | USBMouse_NextStep(Axis);
      while (!__atomic_compare_exchange_n(&USBMouse_Ready[Axis], &Ready, Next, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED));
   }
}

// Takes the controller's last report, false when there is none; *Buttons is left as it was
//  until a report comes, or the mouse is unplugged
FLASHMEM static bool USBMouse_TakeReport(int32_t *X, int32_t *Y, int32_t *Wheel, uint8_t *Buttons)
{
   // MouseController is also a BTHIDInput, so its own bool conversion is ambiguous
   if (!static_cast<USBHIDInput &>(usbHostMouse))
   {
      // unplugging leaves the library's last report in place, for a replug to deliver
      usbHostMouse.mouseDataClear();
      *Buttons = 0;
      return false;
   }
   if (!usbHostMouse.available()) return false;
   // the USB ISR writes each report straight into the controller, and mouseDataClear()
   //  would drop one that lands between these reads and the clear
   NVIC_DISABLE_IRQ(IRQ_USBHS);
   // the Cortex-M7 can still take the IRQ after the NVIC write until a DSB and ISB
   asm volatile("dsb\n\tisb" ::: "memory");
   *X = usbHostMouse.getMouseX();
   *Y = usbHostMouse.getMouseY();
   *Wheel = usbHostMouse.getWheel();
   *Buttons = usbHostMouse.getButtons();
   usbHostMouse.mouseDataClear();
   asm volatile("" ::: "memory");
   NVIC_ENABLE_IRQ(IRQ_USBHS);
   return true;
}

FLASHMEM void PollUSBMouse()
{
   int32_t X, Y, Wheel;
   uint8_t Buttons = USBMouse_Buttons;
   bool Report = USBMouse_TakeReport(&X, &Y, &Wheel, &Buttons);
   USBMouse_Buttons = Buttons | USBMouse_NewRegsFlag;
   if (!Report) return;
   USBMouse_Counts[0] += X;
   USBMouse_Counts[1] += Y;
   USBMouse_Counts[USBMouse_Wheel] += Wheel;
   USBMouse_UpdateSteps();
   USBMouse_UpdateReady();
}

// Movement and buttons from before the handler started (at the TR menu) are not the C64's to see
FLASHMEM void InitUSBMouse()
{
   usbHostMouse.mouseDataClear();
   USBMouse_Buttons = USBMouse_NewRegsFlag;
   USBMouse_Divider = SettingGet(stgMouseDivider);
   USBMouse_UpdateSteps();
   for (uint8_t Axis = 0; Axis < USBMouse_Axes; Axis++)
   {
      USBMouse_StepsRead[Axis] = USBMouse_Steps[Axis];
      USBMouse_Ready[Axis] = 0;
   }
}

__attribute__((always_inline)) static inline void USBMouse_ReadAxis(uint8_t Axis)
{
   uint32_t Ready = USBMouse_Ready[Axis];
   DataPortWriteWaitLog((uint8_t)Ready);
   USBMouse_StepsRead[Axis] += (int8_t)Ready;
   USBMouse_Ready[Axis] = (Ready & ~USBMouse_ReadyByte) + USBMouse_ReadyNext + USBMouse_NextStep(Axis);
}

void USBMouseIORead(uint8_t Address)
{
   if (Address < 2) USBMouse_ReadAxis(Address);
   else if (Address == USBMouse_RegButtons) DataPortWriteWaitLog(USBMouse_Buttons);
   else if (Address == USBMouse_RegWheel) USBMouse_ReadAxis(USBMouse_Wheel);   // ahead of the ID, which is read only to probe
   else if (Address < USBMouse_RegID + sizeof(USBMouse_ID) - 1)
      DataPortWriteWaitLog(USBMouse_ID[Address - USBMouse_RegID]);
   else if (Address == USBMouse_RegFeatures) DataPortWriteWaitLog(0);
}

// An IO2 read the handler has no use for: false unless it is the mouse's, at $DF30
__attribute__((always_inline)) static inline bool USBMouse_IO2Read(uint8_t Address)
{
   uint8_t Offset = Address - USBMouse_IO2Base;
   if (Offset >= USBMouse_NumRegs) return false;
   USBMouseIORead(Offset);
   return true;
}

// The TR menu (IOH_TeensyROM) reads two running counts, which MainMenu.asm compares with what
//  it saw last: wheel notches, away from the user positive, and presses of the left button.
static uint8_t USBMouse_MenuButtons;

FLASHMEM void InitUSBMouseMenu()
{
   usbHostMouse.mouseDataClear();
   USBMouse_MenuButtons = 0;
}

FLASHMEM void PollUSBMouseMenu(volatile uint8_t *Wheel, volatile uint8_t *Clicks)
{
   int32_t X, Y, Turn;
   uint8_t Buttons = USBMouse_MenuButtons;
   bool Report = USBMouse_TakeReport(&X, &Y, &Turn, &Buttons);
   if (Report)
   {
      *Wheel += (uint8_t)Turn;
      if (Buttons & ~USBMouse_MenuButtons & 1) (*Clicks)++;
   }
   USBMouse_MenuButtons = Buttons;
}
