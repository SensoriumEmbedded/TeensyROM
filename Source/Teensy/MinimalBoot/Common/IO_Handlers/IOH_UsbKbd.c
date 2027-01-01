// SPDX-License-Identifier: MIT

// USB Keyboard Out: the C64 types on whatever the Teensy's micro-USB port is plugged into, a
//  PC, a Mac or a MiSTer, as a boot-protocol keyboard. Only in the USB_MIDI_SERIAL_KEYBOARD
//  USB type, which tools/build-firmware.mjs adds to its copy of the core (lib/usb-keyboard.mjs).
//  A C64 program writes HID keyboard-page usages; it knows nothing of the USB side
//  (docs/USB_Keyboard.md). PETSKEY Remote (github.com/wesbiggs/petskey-remote) is one.
//
//    $DF0B  W: press usage n      R: status, bit 0 a USB host has set up the keyboard,
//                                    bit 1 the event queue is full
//    $DF0C  W: release usage n    R: the host's LEDs (bit 0 Num, 1 Caps, 2 Scroll Lock)
//    $DF0D  W: release every key  R: interface version
//    $DF0E  W: heartbeat          R: 0
//
//  In IO2, where the Multi IO layout keeps them (IOServices.h), so the keyboard can run beside
//  SwiftLink's $DE00. No ID bytes of their own: a program reads Multi IO's descriptor at $DF38
//  ("TR", then Mask2 $04 at $DF3B), which this handler answers too when it runs alone. Until
//  interface version 2 they were at $DE00-$DE03 with "TRK" at $DE04-$DE06.
//
//  Presses are counted per usage: a key goes up when its releases match its presses.
//  Usages are $04-$7F and the modifiers $E0-$E7, the range of Teensyduino's boot report.
//  Keys held with no register written for UsbKbd_SilencemS are released, so a C64 that
//  is reset or crashes with a key down cannot leave it repeating on the computer.

void InitHndlr_UsbKbdAlone();
void IO2Hndlr_UsbKbd(uint8_t Address, bool R_Wn);
void PollingHndlr_UsbKbd();

stcIOHandlers IOHndlr_UsbKbd =
{
  "USB Keyboard Out",    //Name of handler
  &InitHndlr_UsbKbdAlone, //Called once at handler startup
  NULL,                  //IO1 R/W handler
  &IO2Hndlr_UsbKbd,      //IO2 R/W handler: its registers and the descriptor
  NULL,                  //ROML Read handler, in addition to any ROM data sent
  NULL,                  //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_UsbKbd,  //Polled in main routine
  NULL,                  //called at the end of EVERY c64 cycle
};

#define UsbKbd_RegPress     0
#define UsbKbd_RegRelease   1
#define UsbKbd_RegAllUp     2
#define UsbKbd_RegHeart     3
#define UsbKbd_NumRegs      4
#define UsbKbd_IO2Base      0x0B   // $DF0B, just past the REU's registers (IOS_KbdBase, IOServices.h)
#define UsbKbd_Version      2      // 2: the registers in IO2, no ID bytes
#define UsbKbd_StatHost     0x01
#define UsbKbd_StatFull     0x02
#define UsbKbd_QueueSize    64     // a power of 2; the main loop empties it every pass, and
                                   //  PETSKEY writes at most a few events per keyboard scan
#define UsbKbd_SilencemS    3000   // PETSKEY writes a heartbeat twice a second
#define UsbKbd_FirstUsage   0x04   // 1-3 are the report's error codes
#define UsbKbd_LastKey      0x7f   // Usage Maximum of the keys array in Teensyduino's descriptor
#define UsbKbd_FirstMod     0xe0
#define UsbKbd_NumMods      8
#define UsbKbd_Slots        6

// Read by the IO ISR as they are: the main loop keeps them up to date
static volatile uint8_t UsbKbd_Regs[UsbKbd_NumRegs] = {0, 0, UsbKbd_Version, 0};

// (register << 8) | data, written by the IO ISR at Head, read by the main loop at Tail
static volatile uint16_t UsbKbd_Queue[UsbKbd_QueueSize];
static volatile uint8_t UsbKbd_Head, UsbKbd_Tail;
static volatile bool UsbKbd_AllUpPending;        // a release-all that found the queue full,
static volatile uint8_t UsbKbd_AllUpHead;         //  and Head then: what it follows
static volatile uint32_t UsbKbd_LastWritemS;

// The main loop's, allocated only while the handler runs (InitHndlr_UsbKbd to UsbKbd_End)
struct stcUsbKbdState
{
   uint8_t KeyCount[UsbKbd_LastKey + 1];
   uint8_t Order[UsbKbd_LastKey + 1];  // held keys, in press order
   uint8_t ModCount[UsbKbd_NumMods];
};
static stcUsbKbdState *UsbKbd_State;
static uint8_t UsbKbd_NumHeld;
static bool UsbKbd_Unsent;                        // the report changed and no host has it yet

// Its registers alone (Multi IO's table sends it only those); any other IO2 address is left open
void UsbKbd_IO2(uint8_t Address, bool R_Wn)
{
   Address -= UsbKbd_IO2Base;   // wraps for those below
   if (Address >= UsbKbd_NumRegs) return;
   if (R_Wn)
   {
      DataPortWriteWaitLog(UsbKbd_Regs[Address]);
      return;
   }
   uint8_t Data = DataPortWaitRead();
   TraceLogAddValidData(Data);
   UsbKbd_LastWritemS = millis();
   uint8_t Head = UsbKbd_Head;
   uint8_t Next = (Head + 1) & (UsbKbd_QueueSize - 1);
   if (Next == UsbKbd_Tail)
   {
      if (Address == UsbKbd_RegAllUp)
      {
         UsbKbd_AllUpHead = Head;
         UsbKbd_AllUpPending = true;
      }
      return;
   }
   UsbKbd_Queue[Head] = (Address << 8) | Data;
   UsbKbd_Head = Next;
   if (((Next + 1) & (UsbKbd_QueueSize - 1)) == UsbKbd_Tail) UsbKbd_Regs[0] |= UsbKbd_StatFull;
}

FLASHMEM static void UsbKbd_Send()
{
   keyboard_modifier_keys = 0;
   for (uint8_t Mod = 0; Mod < UsbKbd_NumMods; Mod++)
      if (UsbKbd_State->ModCount[Mod]) keyboard_modifier_keys |= 1 << Mod;
   for (uint8_t Slot = 0; Slot < UsbKbd_Slots; Slot++)
      keyboard_keys[Slot] = Slot < UsbKbd_NumHeld ? UsbKbd_State->Order[Slot] : 0;
   // With no host, usb_keyboard_send() fails at once and the report goes out when one comes.
   //  A host that stops polling (a sleeping computer) costs one 50 ms wait in the core, then
   //  each send fails at once until a transfer completes.
   UsbKbd_Unsent = (usb_keyboard_send() != 0);
}

FLASHMEM static void UsbKbd_ReleaseAll()
{
   memset(UsbKbd_State, 0, sizeof(*UsbKbd_State));
   UsbKbd_NumHeld = 0;
   UsbKbd_Send();
}

// True when the report changed
FLASHMEM static bool UsbKbd_Press(uint8_t Usage)
{
   if (Usage >= UsbKbd_FirstMod && Usage < UsbKbd_FirstMod + UsbKbd_NumMods)
   {
      uint8_t *Count = &UsbKbd_State->ModCount[Usage - UsbKbd_FirstMod];
      if (*Count == 0xff) return false;
      return (*Count)++ == 0;
   }
   if (Usage < UsbKbd_FirstUsage || Usage > UsbKbd_LastKey) return false;
   if (UsbKbd_State->KeyCount[Usage] == 0xff) return false;
   if (UsbKbd_State->KeyCount[Usage]++) return false;
   UsbKbd_State->Order[UsbKbd_NumHeld++] = Usage;
   return UsbKbd_NumHeld <= UsbKbd_Slots;   // a seventh key waits for a slot
}

FLASHMEM static bool UsbKbd_Release(uint8_t Usage)
{
   if (Usage >= UsbKbd_FirstMod && Usage < UsbKbd_FirstMod + UsbKbd_NumMods)
   {
      uint8_t *Count = &UsbKbd_State->ModCount[Usage - UsbKbd_FirstMod];
      if (*Count == 0) return false;
      return --(*Count) == 0;
   }
   if (Usage < UsbKbd_FirstUsage || Usage > UsbKbd_LastKey) return false;
   if (UsbKbd_State->KeyCount[Usage] == 0 || --UsbKbd_State->KeyCount[Usage]) return false;
   uint8_t Pos;
   for (Pos = 0; UsbKbd_State->Order[Pos] != Usage; Pos++);
   memmove(&UsbKbd_State->Order[Pos], &UsbKbd_State->Order[Pos + 1], UsbKbd_NumHeld - Pos - 1);
   UsbKbd_NumHeld--;
   return Pos < UsbKbd_Slots;
}

// The TR menu and remote launches call this whatever handler was running
FLASHMEM void UsbKbd_End()
{  // nothing stays held on the computer
   if (UsbKbd_State == NULL) return;
   if (UsbKbd_NumHeld || keyboard_modifier_keys || UsbKbd_Unsent) UsbKbd_ReleaseAll();
   free(UsbKbd_State);
   UsbKbd_State = NULL;
}

// Alone (the PETSKEY menu entry): the descriptor too, as Multi IO would answer it with only the keyboard in its set
void IO2Hndlr_UsbKbd(uint8_t Address, bool R_Wn)
{
   if (!IOS_DescIO2(Address, R_Wn)) UsbKbd_IO2(Address, R_Wn);
}

FLASHMEM void InitHndlr_UsbKbd()
{
   UsbKbd_Head = UsbKbd_Tail = 0;
   UsbKbd_AllUpPending = false;
   UsbKbd_LastWritemS = millis();
   UsbKbd_Regs[0] = usb_configuration ? UsbKbd_StatHost : 0;
   UsbKbd_Regs[1] = keyboard_leds;
   free(UsbKbd_State);
   UsbKbd_State = (stcUsbKbdState *)malloc(sizeof(stcUsbKbdState));
   if (UsbKbd_State == NULL)
   {
      Serial.println(PSTR("OOM UsbKbd"));
      return;
   }
   UsbKbd_ReleaseAll();
}

FLASHMEM void InitHndlr_UsbKbdAlone()
{
   IOS_DescFill(IOSDesc, mioUSBKbdOut, 0);
   InitHndlr_UsbKbd();
}

FLASHMEM void PollingHndlr_UsbKbd()
{
   if (UsbKbd_State == NULL) return;
   for (;;)
   {
      if (UsbKbd_AllUpPending)
      {  // everything from Tail up to AllUpHead was written before it
         UsbKbd_AllUpPending = false;
         UsbKbd_Tail = UsbKbd_AllUpHead;
         UsbKbd_ReleaseAll();
      }
      uint8_t Tail = UsbKbd_Tail;
      if (Tail == UsbKbd_Head) break;
      uint16_t Entry = UsbKbd_Queue[Tail];
      UsbKbd_Tail = (Tail + 1) & (UsbKbd_QueueSize - 1);
      uint8_t Data = Entry & 0xff;
      switch (Entry >> 8)
      {
         case UsbKbd_RegPress:   if (UsbKbd_Press(Data)) UsbKbd_Send(); break;
         case UsbKbd_RegRelease: if (UsbKbd_Release(Data)) UsbKbd_Send(); break;
         case UsbKbd_RegAllUp:   UsbKbd_ReleaseAll(); break;
      }
   }
   if ((UsbKbd_NumHeld || keyboard_modifier_keys) && millis() - UsbKbd_LastWritemS >= UsbKbd_SilencemS)
      UsbKbd_ReleaseAll();
   if (UsbKbd_Unsent && usb_configuration) UsbKbd_Send();
   UsbKbd_Regs[0] = usb_configuration ? UsbKbd_StatHost : 0;
   UsbKbd_Regs[1] = keyboard_leds;
}
