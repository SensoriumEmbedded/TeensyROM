// SPDX-License-Identifier: MIT
// The "Multi IO" Special IO: the services the TeensyROM emulates beside the menu (MIDI, SwiftLink, the REU, GeoRAM, Kernal
// Replace, Debug, the USB mouse), run together as one set. With None it is all the Special IO list holds, so the settings
// page shows it as Special IO On / Off (key a), and keys b-i and q set each service. The set is two bytes in EEPROM (eepAdMultiIOMask1
// and eepAdMultiIOMask2, RegMultiIOBits in Menu_Regs.h), its settings two more (eepAdMultiIOCfg1 and eepAdMultiIOCfg2,
// RegMultiIOCfgMasks: the MIDI type, whether SwiftLink has the browser, the REU / GeoRAM size, whether untested sets are allowed).
//
// TDrive is not in this firmware yet: its bit in the set (mioTDrive), its cfg bits (miocTDriveMask) and its IO registers stay
// reserved for it, so it can be added as a service without moving anything. No board runs it, so no set with it is offered and
// the settings page has no row for it (key h).
//
// Two kinds of set: what the user picks (IOSMask in the EEPROM layout, with one TDrive bit) and what runs (IOS_Run: the TDrive bit
// becomes TDrive KERNAL or the agent). The compatibility list (IOSPossibleSets) and the settings page go by the first; the IO map,
// the handler and the tested list by the second.
//
// This file is the IO map that decides which sets can run: which IO1 / IO2 registers each service answers, and what else only
// one service can hold (the bus snoop, the cycle hook, the interrupt lines, the RAM banks). IOS_Map() also builds the table the
// handler dispatches from (IOH_MultiIO.c), so the settings page and the handler can't disagree about what fits.
//
// No Teensy dependencies: tests/io_services_harness.cpp builds it on the host after the same Menu_Regs.h.
// Needs Menu_Regs.h (enumIOHandlers, enumMenuMIOSets, RegMultiIOBits, RegMultiIOCfgMasks, RegMultiIORows) and the board flags
// (Common_Defs.h) first. Full build only.

#ifndef IOSERVICES_H
#define IOSERVICES_H

#include <stdint.h>
#include "IOMailbox.h"   // the command mailbox at IO2 $3E-$3F, which the descriptor's claim in the map covers

#ifndef PROGMEM   // the host tests
   #define PROGMEM
#endif
#ifndef FLASHMEM   // the host tests
   #define FLASHMEM
#endif

typedef uint16_t IOSMask;      // RegMultiIOBits: a picked set (eepAdMultiIOMask1/2), or a running one (IOS_Run)
typedef uint16_t IOSCfg;       // RegMultiIOCfgMasks (eepAdMultiIOCfg1/2)

#define IOS_NumServices 11     // bit numbers of a running set, 0-10
#define IOS_Free        0xFF   // IOS_Map(): no service answers this register

// A running set has the picked set's bits, but TDrive as one of two: its KERNAL (the picked set's mioTDrive bit) or the agent, in
// bit 6, which the EEPROM layout keeps reserved (IOS_Run).
#define iosTDriveKernal  mioTDrive
#define iosTDriveAgent   0x0040
#define IOS_TDriveRunBits (iosTDriveKernal | iosTDriveAgent)

// The services this board can run, picked (IOS_BoardBits) and running (IOS_RunBoardBits): the REU and Kernal Replace need the TR+.
// GeoRAM needs no DMA, so it runs on both; the TR+ still gives GEOS the REU (GeosIOHandler). TDrive is reserved, so it runs on
// neither. USB Keyboard Out needs the firmware's keyboard USB type (USB_MIDI_SERIAL_KEYBOARD, every tools/build-firmware.mjs image;
// not an Arduino IDE build).
static const IOSMask IOS_RunBoardBits = mioMIDI | mioSwiftLink | mioGeoRAM | mioUSBMouse | mioDebug
#ifdef USB_MIDI_SERIAL_KEYBOARD
   | mioUSBKbdOut
#endif
#ifdef Fab04_REU
   | mioREU
#endif
#ifdef Fab04_KernalReplace
   | mioKernalReplace
#endif
   ;
static const IOSMask IOS_BoardBits = (IOS_RunBoardBits & ~IOS_TDriveRunBits) | ((IOS_RunBoardBits & IOS_TDriveRunBits) ? mioTDrive : 0);

#define IOS_SavedCfgBits (miocMIDITypeMask | miocSwiftNoWeb | miocTDriveAgent | miocTDriveDMA | miocRAMSizeMask | miocAllowUntested)

// The set that runs for a picked one: TDrive is its KERNAL on a TR+ unless the cfg asks for the agent or Kernal Replace is in the
// set (both serve the KERNAL ROM through the bus snoop, so beside it TDrive runs as the agent); the TR has only the agent.
static inline IOSMask IOS_Run(IOSMask Mask, IOSCfg Cfg)
{
   if (!(Mask & mioTDrive)) return Mask;
   const bool Agent = !(IOS_RunBoardBits & iosTDriveKernal) || (Cfg & miocTDriveAgent) || (Mask & mioKernalReplace);
   return (Mask & ~mioTDrive) | (Agent ? iosTDriveAgent : iosTDriveKernal);
}

// The REU or GeoRAM's largest size in 8 KB banks for the cfg (miocRAMSizeMask): Max for autosize, else 2^(10+value) bytes, never
// more than Max.
static inline uint8_t IOS_RAMBanks(IOSCfg Cfg, uint8_t Max)
{
   const uint8_t v = (Cfg & miocRAMSizeMask) >> miocRAMSizeShift;
   if (v < 7 || v > 14) return Max;
   const uint32_t Banks = 1ul << (v - 3);   // 2^(10+v) / 8 KB
   return Banks < Max ? (uint8_t)Banks : Max;
}

// RAM2 that SwiftLink's first dial needs for Ethernet (EthernetInit from its AT commands): the 98,528 bytes NativeEthernet's
// begin() allocates, plus room for the heap's block headers. The menu shuts Ethernet down unless the TCP listener runs
// (EthernetShutdownUnlessListening), so with SwiftLink in the set the REU's banks are taken while Ethernet is down, and an
// autosized REU would leave too little for it. InitHndlr_MultiIO holds this much back while the REU allocates.
#define IOS_EthernetRAM2 (98528 + 1024)
static inline uint32_t IOS_EthernetRoom(IOSMask Run, bool EthernetUp)
{
   return ((Run & mioSwiftLink) && (Run & mioREU) && !EthernetUp) ? IOS_EthernetRAM2 : 0;
}

// The running set (IOS_Run): what "Multi IO" runs, or will run when the menu starts a program (MultiIO_Remap, IOH_MultiIO.c),
// and its cfg. In the menu it is the saved set's (InitHndlr_TeensyROM, MultiIOChange). MultiIOLaunchDrop: services the next launch leaves out of the
// saved set (Kernal Replace for a C128 launch, C128Prg.ino); MultiIOLoadSaved clears it.
volatile IOSMask MultiIOMask = 0;
volatile IOSCfg  MultiIOCfg  = 0;
volatile IOSMask MultiIOLaunchDrop = 0;

// ---- What only one service can hold ----------------------------------------------------------------------------------------
// The bus snoop (fBusSnoop) is one pointer: Kernal Replace owns it on every cycle (KernalCheck), as TDrive KERNAL would; the REU
// only borrows it while a command waits for a store to $FF00, and REUSnoopShare.c chains the
// two (IO2Hndlr_SnoopREU), so an owner and a borrower can share it but two of either can't. The cycle callback is one slot. The
// IRQ line is shared on a real C64, but MIDI and the REU each clear it without asking the other, so they are kept apart. The REU
// and GeoRAM each take the RAM banks (AllocRAMBanks) and the special button (save to SD). The two TDrives would run the same drive.
// Debug holds nothing: it logs the IO accesses as they go by (IOH_MultiIO.c) and answers none of them.
enum enumIOSResource
{
   IOSR_SnoopOwner   = 0x01,
   IOSR_SnoopBorrow  = 0x02,
   IOSR_CycleHook    = 0x04,
   IOSR_NMI          = 0x08,
   IOSR_IRQ          = 0x10,
   IOSR_RAMBanks     = 0x20,
   IOSR_Drive        = 0x40,   // TDrive's (reserved)
};

// A page (IO1 or IO2) with one service in it can go straight to that service's own handler, without the table read and second
// call (IOS_Direct, InitHndlr_MultiIO), if that handler answers only its own registers in that page, or answers the rest as the
// service's own Special IO always has. MIDI drives 0 on reads of the IO1 registers that aren't its type's, as the MIDI Special
// IOs do. GeoRAM's IO2 handler also serves the TR page below $80 (mouse and block device), so that page goes through the table.
enum enumIOSDirect
{
   IOSD_IO1 = 0x01,
   IOSD_IO2 = 0x02,
};

struct stcIOSService
{
   char        Label[15];  // for the serial log; in the entry, so the table and its text are all in flash
   uint8_t     Resources;  // enumIOSResource
   uint8_t     Direct;     // enumIOSDirect
};

static const stcIOSService IOSServices[IOS_NumServices] PROGMEM =   // in bit order of a running set
{
   { "MIDI",           IOSR_IRQ,                                      IOSD_IO1 },
   { "SwiftLink",      IOSR_CycleHook | IOSR_NMI,                     IOSD_IO1 },
   { "REU",            IOSR_SnoopBorrow | IOSR_IRQ | IOSR_RAMBanks,   IOSD_IO2 },
   { "GeoRAM",         IOSR_RAMBanks,                                 IOSD_IO1 },
   { "USB Mouse",      0,                                             IOSD_IO2 },
   { "TDrive KERNAL",  IOSR_SnoopOwner | IOSR_Drive,                  IOSD_IO1 | IOSD_IO2 },
   { "TDrive Agent",   IOSR_Drive,                                    IOSD_IO1 | IOSD_IO2 },
   { "Descriptor",     0,                                             0 },   // bit 7: reserved in a set; in the IO map, Multi IO's descriptor and command mailbox
   { "Debug",          0,                                             0 },
   { "Kernal Replace", IOSR_SnoopOwner,                               0 },
   { "USB Kbd Out",    0,                                             IOSD_IO2 },
};

// ---- The IO map ------------------------------------------------------------------------------------------------------------
// The Multi IO layout, offsets into IO1 ($DE00) and IO2 ($DF00):
//   MIDI       IO1 $04-$07 Datel, $00-$03 Sequential and Namesoft, $08-$09 Passport (IOH_MIDI.c)
//   SwiftLink  IO1 $00-$03 ACIA, $07 Turbo232 enhanced speed (IOH_Swiftlink.c)
//   REU        IO2 $00-$0A registers; $0B-$FF only repeat them (a 1764/1750 decodes 5 address lines), so others may take them
//   GeoRAM     IO1 $00-$FF the 256-byte window, IO2 $80-$FF the page registers (IOH_GeoRAM.c)
//   USB Mouse  the mouse alone, without the block device (MIO_MouseIO): IO2 $30-$37 (USBMouse.c), its ID "TRM" at $33-$35, which
//              drivers read at $DF33 first (docs/TR_USB_Mouse.md)
//   Descriptor IO2 $38-$3D, whatever the set (IOS_DescFill): 'T' 'R' say Multi IO runs, then the running set in the layout of
//              EEPROM 4241-4244 for programs to read. Then $3E-$3F the command mailbox (IOMailbox.h), status and data, which
//              Multi IO answers itself; the map holds all eight for the descriptor
//   TDrive K.  reserved: IO1 $0A-$11 mailbox, IO2 $80-$FF window. No ID bytes of its own: its KERNAL looks for 'T' 'R' in the
//              descriptor
//   Agent      reserved: IO1 $0A-$FF the agent, IO2 $40-$47 mailbox, $80-$FF window. The agent is 246 bytes, all of IO1 from $0A,
//              so its mailbox can't share the KERNAL build's
//   USB Kbd    IO2 $0B-$0E (IOH_UsbKbd.c), just past the REU's registers, in its repeats. No ID bytes: PETSKEY reads
//              the descriptor
//   Kernal R.  none: it answers the KERNAL ROM's reads through the bus snoop (IOH_KernalReplace.c)
//   Debug      none
#define IOS_MouseBase 0x30   // IO2
#define IOS_MouseRegs 8      // USBMouse_NumRegs: X, Y, buttons, "TRM", wheel, features
#define IOS_KbdBase   0x0B   // IO2: USB Keyboard Out (UsbKbd_IO2Base)
#define IOS_KbdRegs   4
#define IOS_DescBase  0x38   // IO2: Multi IO's descriptor
#define IOS_DescRegs  6
#define IOS_DescClaim (IOS_DescRegs + MBX_Regs)   // what the map holds for it: the descriptor and the mailbox after it
#define IOS_DescSvc   7      // what owns it in the IO map: the bit a set keeps reserved, so no service has it
#define IOS_DescRun   'T', 'R'
static_assert(MBX_Base == IOS_DescBase + IOS_DescRegs, "the mailbox follows the descriptor");

// The descriptor's six bytes for a running set: 'T' 'R', then the set and its cfg in the layout of EEPROM 4241-4244 (Mask1,
// Mask2, Cfg1, Cfg2), with TDrive as it runs: Mask1 $20 for either TDrive, Cfg1 $20 (miocTDriveAgent) set when the agent runs and
// clear when its KERNAL does. So it differs from the EEPROM bytes when Auto picks the agent (Kernal Replace in the set, or the TR),
// when a menu program runs its own set, or when a C128 launch leaves Kernal Replace out.
static inline void IOS_DescFill(uint8_t *Desc, IOSMask Run, IOSCfg Cfg)
{
   IOSMask m = Run & ~IOS_TDriveRunBits;
   IOSCfg  c = Cfg;
   if (Run & iosTDriveAgent) { m |= mioTDrive; c |= miocTDriveAgent; }
   else if (Run & iosTDriveKernal) { m |= mioTDrive; c &= ~miocTDriveAgent; }
   Desc[0] = 'T'; Desc[1] = 'R';
   Desc[2] = (uint8_t)m; Desc[3] = (uint8_t)(m >> 8);
   Desc[4] = (uint8_t)c; Desc[5] = (uint8_t)(c >> 8);
}

#ifndef IOS_HOST   // the firmware: what the descriptor answers now, filled by the handler that runs (InitHndlr_MultiIO)
uint8_t IOSDesc[IOS_DescRegs];
// True when Address (an IO2 offset) is one of the descriptor's; a read answers it. Writes do nothing.
FASTRUN static inline bool IOS_DescIO2(uint8_t Address, bool R_Wn)
{
   const uint8_t r = (uint8_t)(Address - IOS_DescBase);
   if (r >= IOS_DescRegs) return false;
   if (R_Wn) DataPortWriteWaitLog(IOSDesc[r]);
   return true;
}
uint8_t MultiIO_Remap(uint8_t ioh);   // IOH_MultiIO.c; used by KERNALPreStart() and IOHandlerSelectInit(), included before it
#endif

static inline bool IOS_Take(uint8_t *Own, uint8_t Lo, uint8_t Hi, uint8_t s)
{
   bool Ok = true;
   for (uint16_t a = Lo; a <= Hi; a++)
   {
      if (Own[a] != IOS_Free && Own[a] != s) Ok = false;
      else Own[a] = s;
   }
   return Ok;
}

// Fills Own1 / Own2 (256 bytes each) with the bit number of the service that answers each IO1 / IO2 register, IOS_Free where
// none does. Mask is a running set (IOS_Run). False when two services in it want the same register (the tables then keep the
// first claim).
static inline bool IOS_Map(IOSMask Mask, IOSCfg Cfg, uint8_t *Own1, uint8_t *Own2)
{
   for (uint16_t a = 0; a < 256; a++) Own1[a] = Own2[a] = IOS_Free;
   bool Ok = IOS_Take(Own2, IOS_DescBase, IOS_DescBase + IOS_DescClaim - 1, IOS_DescSvc);   // first, so nothing takes it
   if (Mask & mioMIDI)
   {
      switch (Cfg & miocMIDITypeMask)
      {
         case miocMIDIDatel:    Ok &= IOS_Take(Own1, 0x04, 0x07, 0); break;
         case miocMIDIPassport: Ok &= IOS_Take(Own1, 0x08, 0x09, 0); break;
         default:               Ok &= IOS_Take(Own1, 0x00, 0x03, 0); break;   // Sequential, Namesoft IRQ
      }
   }
   if (Mask & mioSwiftLink)
   {
      Ok &= IOS_Take(Own1, 0x00, 0x03, 1);
      Ok &= IOS_Take(Own1, 0x07, 0x07, 1);
   }
   if (Mask & mioREU) Ok &= IOS_Take(Own2, 0x00, 0x0A, 2);
   if (Mask & mioGeoRAM)
   {
      Ok &= IOS_Take(Own1, 0x00, 0xFF, 3);
      Ok &= IOS_Take(Own2, 0x80, 0xFF, 3);
   }
   if (Mask & mioUSBMouse) Ok &= IOS_Take(Own2, IOS_MouseBase, IOS_MouseBase + IOS_MouseRegs - 1, 4);
   if (Mask & iosTDriveKernal)
   {
      Ok &= IOS_Take(Own1, 0x0A, 0x11, 5);
      Ok &= IOS_Take(Own2, 0x80, 0xFF, 5);
   }
   if (Mask & iosTDriveAgent)
   {
      Ok &= IOS_Take(Own1, 0x0A, 0xFF, 6);
      Ok &= IOS_Take(Own2, 0x40, 0x47, 6);
      Ok &= IOS_Take(Own2, 0x80, 0xFF, 6);
   }
   if (Mask & mioUSBKbdOut) Ok &= IOS_Take(Own2, IOS_KbdBase, IOS_KbdBase + IOS_KbdRegs - 1, 10);
   if (Mask & mioREU)   // the REU's repeats, where nothing else answers
      for (uint16_t a = 0x0B; a < 256; a++) if (Own2[a] == IOS_Free) Own2[a] = 2;
   return Ok;
}

// What answers one page of a mapped set (Own from IOS_Map, Page IOSD_IO1 or IOSD_IO2): IOS_Free when nothing does, the service when
// one alone does and its own handler may take the whole page (IOSServices Direct), IOS_Table when the access must go through Own.
// The descriptor doesn't count: the handler answers it before the sole service's handler (IO2Hndlr_MultiIODesc, IOH_MultiIO.c).
#define IOS_Table 0xFE
static inline uint8_t IOS_Direct(const uint8_t *Own, uint8_t Page)
{
   uint8_t Sole = IOS_Free;
   for (uint16_t a = 0; a < 256; a++)
   {
      if (Own[a] == IOS_Free || Own[a] == IOS_DescSvc || Own[a] == Sole) continue;
      if (Sole != IOS_Free) return IOS_Table;   // two services
      Sole = Own[a];
   }
   return (Sole == IOS_Free || (IOSServices[Sole].Direct & Page)) ? Sole : IOS_Table;
}

// True when the services of a running set can run together: all on this board, no register answered twice, nothing above held
// twice.
static inline bool IOS_Fits(IOSMask Run, IOSCfg Cfg)
{
   if (Run & ~IOS_RunBoardBits) return false;
   uint8_t Held = 0;
   for (uint8_t s = 0; s < IOS_NumServices; s++)
   {
      if (!(Run & (1u << s))) continue;
      const uint8_t Res = IOSServices[s].Resources;
      if (Held & Res) return false;   // a borrower and an owner differ, so the REU shares the snoop with either KERNAL
      Held |= Res;
   }
   uint8_t Own1[256], Own2[256];
   return IOS_Map(Run, Cfg, Own1, Own2);
}

// ---- Possible sets -----------------------------------------------------------------------------------------------------------
// The IO register compatibility list, as eepAdMultiIOMask1 values: one table, so the check stays generic.
//   Any MIDI + P({Mouse, TDrive}): the REU shares the IRQ line, so it is out
//   SwiftLink + P({REU, Mouse, TDrive})
//   P({REU, Mouse, TDrive})
//   GeoRAM + P({Mouse})
// Passport MIDI ($DE08-$DE09) could sit beside SwiftLink too, but that would need the MIDI type in the check, so it is left out.
// TDrive's sets stay listed for when it is added; no board offers its bit (IOS_BoardBits). The second byte's services fit any
// of these: Debug answers no register, USB Keyboard Out's sit in the REU's repeats, and Kernal Replace answers none but turns
// TDrive into the agent (IOS_Run). A set must
// also fit the IO map (IOS_Fits on its running set), which with the Multi IO layout every listed set does; the check stays so the
// table and the map can't drift apart.
static const uint8_t IOSPossibleSets[] PROGMEM =
{
   0x00, 0x01, 0x11, 0x21, 0x31,                     // MIDI
   0x02, 0x06, 0x12, 0x16, 0x22, 0x26, 0x32, 0x36,   // SwiftLink
   0x04, 0x10, 0x14, 0x20, 0x24, 0x30, 0x34,         // REU, Mouse, TDrive
   0x08, 0x18,                                       // GeoRAM
};

// True when a picked set is on the compatibility list, on this board, and fits the IO map
static inline bool IOS_Possible(IOSMask Mask, IOSCfg Cfg)
{
   if (Mask & ~IOS_BoardBits) return false;
   bool Listed = false;
   for (uint8_t i = 0; i < sizeof IOSPossibleSets; i++) if (IOSPossibleSets[i] == (uint8_t)Mask) Listed = true;
   return Listed && IOS_Fits(IOS_Run(Mask, Cfg), Cfg);
}

// ---- Tested sets -------------------------------------------------------------------------------------------------------------
// IOS_Possible says a set can run. Only sets someone has run on real hardware are offered unless the user allows untested ones
// (key r, miocAllowUntested): none or one service, and the running sets listed here for each board. Debug only logs beside a
// set, so it doesn't count. No set of two or more has been run yet. Add a set once it has been run on that board.
enum enumIOSSetStatus
{
   IOSS_Possible = 0x01,   // on the list and fits (IOS_Possible)
   IOSS_Tested   = 0x02,   // run on this board's hardware
};

static const IOSMask IOSTestedSets[] PROGMEM =   // running sets
{
   0   // end
};

static inline uint8_t IOS_SetStatus(IOSMask Mask, IOSCfg Cfg)
{
   if (!IOS_Possible(Mask, Cfg)) return 0;
   const IOSMask m = IOS_Run(Mask, Cfg) & ~mioDebug;
   if ((m & (m - 1)) == 0) return IOSS_Possible | IOSS_Tested;   // none or one service
   for (uint8_t i = 0; IOSTestedSets[i]; i++) if (IOSTestedSets[i] == m) return IOSS_Possible | IOSS_Tested;
   return IOSS_Possible;
}

// True when a set may be offered and run: tested, or possible while Cfg allows untested sets
static inline bool IOS_Allowed(IOSMask Mask, IOSCfg Cfg)
{
   const uint8_t St = IOS_SetStatus(Mask, Cfg);
   return (St & IOSS_Tested) || ((St & IOSS_Possible) && (Cfg & miocAllowUntested));
}

// ---- The settings page's rows ------------------------------------------------------------------------------------------------
// One row each (RegMultiIORows; keys b-i, q and r); untested sets (r) is a row of a cfg bit only (untested sets: Hide or Allow). A row steps through its settings: Off, then each way of running its service. A
// setting is the row's bits in the set and its bits in the cfg byte (the MIDI type). A key steps to the next setting
// that fits with the rest of the set (Off always does); the page shows "--" for a row that is Off with no other setting that fits.
struct stcIOSSetting
{
   IOSMask     Bits;
   IOSCfg      Cfg;
   char        Label[14];   // in the entry, so the table and its text are all in flash
};

struct stcIOSRow
{
   IOSMask  Bits;      // all its settings' bits
   IOSCfg   CfgMask;   // all its settings' cfg bits
   uint8_t  First;     // its settings in IOSSettings, the first being Off
   uint8_t  Num;
   uint8_t  Width;     // of its field on the page: its longest label
};

static const stcIOSSetting IOSSettings[] PROGMEM =
{
   { 0, 0, "Off" }, { mioMIDI, miocMIDIDatel, "Datel/Siel" }, { mioMIDI, miocMIDISequential, "Sequential" },
      { mioMIDI, miocMIDIPassport, "Passport/Sent" }, { mioMIDI, miocMIDINamesoftIRQ, "Namesoft IRQ" },   //  0 b MIDI
   { 0, 0, "Off" }, { mioSwiftLink, miocSwiftNoWeb, "On" }, { mioSwiftLink, 0, "Web" },                   //  5 c SwiftLink: On is
   //    a terminal without the browser (an 8 KB queue), Web adds ATBROWSE and its 320 KB queue
   { 0, 0, "Off" }, { mioREU, 0, "On" },                                                                  //  8 d REU (no size on
   //    the row: it takes TR+ REU Size, s/S, which is autosize unless set)
   { 0, 0, "Off" }, { mioGeoRAM, 0, "On" },                                                               // 10 e GeoRAM
   { 0, 0, "Off" }, { mioKernalReplace, 0, "On" },                                                        // 12 g Kernal Replace
   { 0, 0, "Off" },                                                                                       // 14 h TDrive: reserved
   { 0, 0, "Off" }, { mioDebug, 0, "On" },                                                                // 15 i Debug
   { 0, 0, "Off" }, { mioUSBMouse, 0, "On" },                                                             // 17 f USB Mouse In
   { 0, 0, "Hide" }, { 0, miocAllowUntested, "Allow" },                                                   // 19 r untested sets
   { 0, 0, "Off" }, { mioUSBKbdOut, 0, "On" },                                                            // 21 q USB Keyboard Out
};

static const stcIOSRow IOSRows[mrowNum] PROGMEM =   // in RegMultiIORows order
{
   { mioMIDI,          miocMIDITypeMask,  0, 5, 13 },
   { mioSwiftLink,     miocSwiftMask,     5, 3,  3 },
   { mioREU,           0,                 8, 2,  3 },
   { mioGeoRAM,        0,                10, 2,  3 },
   { mioKernalReplace, 0,                12, 2,  3 },
   { mioTDrive,        0,                14, 1,  0 },   // TDrive: reserved, Off only, and no field on the page (width 0)
   { mioDebug,         0,                15, 2,  3 },
   { mioUSBMouse,      0,                17, 2,  3 },
   { 0,                miocAllowUntested, 19, 2,  5 },
   { mioUSBKbdOut,     0,                21, 2,  3 },
};

// The setting a row is at, as an index into IOSSettings
static inline uint8_t IOS_RowSetting(IOSMask Mask, IOSCfg Cfg, uint8_t Row)
{
   const stcIOSRow &R = IOSRows[Row];
   for (uint8_t n = 1; n < R.Num; n++)
   {
      const stcIOSSetting &S = IOSSettings[R.First + n];
      if ((Mask & R.Bits) == S.Bits && (Cfg & R.CfgMask) == S.Cfg) return R.First + n;
   }
   return R.First;   // Off
}

// The set and cfg with Row at setting n of its list (0: Off, which leaves a service's cfg as it was)
static inline void IOS_SetRow(IOSMask *Mask, IOSCfg *Cfg, uint8_t Row, uint8_t n)
{
   const stcIOSRow &R = IOSRows[Row];
   const stcIOSSetting &S = IOSSettings[R.First + n];
   *Mask = (*Mask & ~R.Bits) | S.Bits;
   if (n || R.Bits == 0) *Cfg = (*Cfg & ~R.CfgMask) | S.Cfg;   // a row of cfg bits only (r) clears them at its first setting
}

// Row at setting n, if that leaves a set that is allowed (IOS_Allowed); false, with nothing changed, if not. Hiding untested sets
// while the set is one clears it.
FLASHMEM static inline bool IOS_PickSetting(IOSMask *Mask, IOSCfg *Cfg, uint8_t Row, uint8_t n)
{
   IOSMask m = *Mask;
   IOSCfg  c = *Cfg;
   IOS_SetRow(&m, &c, Row, n);
   if (!IOS_Allowed(m, c))
   {
      if (Row != mrowUntested || n != 0) return false;
      m = 0;
   }
   *Mask = m;
   *Cfg = c;
   return true;
}

// wRegMultiIOToggle: Row steps to its next setting that leaves a set that fits and is allowed (IOS_Allowed). Turning a service Off
// can leave an untested set: then it is skipped too, so a set comes apart in tested steps.
static inline void IOS_StepRow(IOSMask *Mask, IOSCfg *Cfg, uint8_t Row)
{
   if (Row >= mrowNum || IOSRows[Row].Width == 0) return;   // a reserved row (TDrive) steps nowhere
   const stcIOSRow &R = IOSRows[Row];
   const uint8_t Cur = IOS_RowSetting(*Mask, *Cfg, Row) - R.First;
   for (uint8_t k = 1; k <= R.Num; k++)
      if (IOS_PickSetting(Mask, Cfg, Row, (Cur + k) % R.Num)) return;
}

// True when Row could be switched on in this set: one of its settings past Off leaves an allowed set.
static inline bool IOS_RowCanRun(IOSMask Mask, IOSCfg Cfg, uint8_t Row)
{
   for (uint8_t n = 1; n < IOSRows[Row].Num; n++)
   {
      IOSMask m = Mask;
      IOSCfg  c = Cfg;
      IOS_SetRow(&m, &c, Row, n);
      if (IOS_Allowed(m, c)) return true;
   }
   return false;
}

// ---- Saved settings ----------------------------------------------------------------------------------------------------------
// The set and cfg as they can run. A set saved by another board or build may not fit here, or be untested here while untested
// sets are hidden: that runs nothing, rather than a set that collides. eepSettingsVer 0x17 cleared these bytes when Multi IO
// arrived; after that, a set bit this build doesn't know reads as nothing picked, so bytes a later layout left run nothing
// rather than something else. A reserved MIDI type reads as Datel, reserved SwiftLink and cfg bits are dropped, and an unused
// size reads as autosize.
static inline IOSCfg IOS_SavedCfg(uint8_t Lo, uint8_t Hi)
{
   IOSCfg Cfg = (IOSCfg)(Lo | ((IOSCfg)Hi << 8)) & IOS_SavedCfgBits;
   if ((Cfg & miocMIDITypeMask) > miocMIDINamesoftIRQ) Cfg &= ~miocMIDITypeMask;
   const uint8_t Size = (Cfg & miocRAMSizeMask) >> miocRAMSizeShift;
   if (Size && (Size < 7 || Size > 14)) Cfg &= ~miocRAMSizeMask;
   return Cfg;
}
static inline IOSMask IOS_SavedMask(uint8_t Lo, uint8_t Hi, IOSCfg Cfg)
{
   const IOSMask Raw = (IOSMask)(Lo | ((IOSMask)Hi << 8));
   return (Raw & ~IOS_BoardBits) || !IOS_Allowed(Raw, Cfg) ? 0 : Raw;
}

// ---- Menu programs as sets ----------------------------------------------------------------------------------------------
// A menu program names a set (StructMenuItem.IOHndlrAssoc from IOH_MIOSet: enumMenuMIOSets), one row of IOSMenuSets each: its own
// services and cfg, and what it also takes from the default set while Special IO is On (Keep). A set that "plays well with
// others" keeps the default's Kernal Replace and Debug (the KERNAL the user works with, and the log), and a terminal the default's
// REU too; a set with Keep 0 runs exactly as listed (the REU tests). A program paired with the REU alone
// doesn't take the default's SwiftLink: its NMI and queues would only cost it RAM. When the merge doesn't fit, the program's own set
// runs alone (IOS_LaunchSet).
#define IOS_LaunchKeep (mioKernalReplace | mioDebug)

struct stcIOSMenuSet
{
   IOSMask Mask;      // its own services
   IOSMask Keep;      // what it takes from the default set too, if that fits; 0: exactly its own set
   IOSCfg  CfgMask;   // the cfg bits it sets
   IOSCfg  Cfg;
};

static const stcIOSMenuSet IOSMenuSets[] PROGMEM =   // in enumMenuMIOSets order
{
   { mioSwiftLink, IOS_LaunchKeep | mioREU, miocSwiftMask,    0                  },   // MIO_SwiftLink: with the browser, as the
   //    SwiftLink Special IO
   { mioUSBMouse,  IOS_LaunchKeep,          0,                0                  },   // MIO_USBMouse
   { mioREU,       0,                       0,                0                  },   // MIO_REU: the REU tests
   { mioMIDI,      IOS_LaunchKeep,          miocMIDITypeMask, miocMIDIDatel      },   // MIO_MIDIDatel
   { mioMIDI,      IOS_LaunchKeep,          miocMIDITypeMask, miocMIDISequential },   // MIO_MIDISequential
   { mioMIDI,      IOS_LaunchKeep,          miocMIDITypeMask, miocMIDIPassport   },   // MIO_MIDIPassport
};
static_assert(sizeof(IOSMenuSets) / sizeof(IOSMenuSets[0]) == MIO_NumSets - IOH_MIOSet, "a row of IOSMenuSets for each MIO_ set");

// A menu program's own set, with its cfg bits set in *Cfg. 0 for anything else, or for a set this board can't run (the REU on the TR).
static inline IOSMask IOS_MenuSet(uint8_t Assoc, IOSCfg *Cfg)
{
   if (Assoc < IOH_MIOSet || Assoc >= MIO_NumSets) return 0;
   const stcIOSMenuSet &S = IOSMenuSets[Assoc - IOH_MIOSet];
   const IOSMask Mask = S.Mask;
   if (Mask == 0 || (Mask & ~IOS_BoardBits)) return 0;
   *Cfg = (*Cfg & ~S.CfgMask) | S.Cfg;
   return Mask;
}

// The set a menu program runs: Default is the saved set while Special IO is On (0 while it is Off), SavedCfg the saved cfg. False
// when Assoc is no set this board runs. The merge runs only when it is allowed (IOS_Allowed); otherwise the program's own set.
static inline bool IOS_LaunchSet(uint8_t Assoc, IOSMask Default, IOSCfg SavedCfg, IOSMask *Mask, IOSCfg *Cfg)
{
   IOSCfg c = SavedCfg;
   const IOSMask Own = IOS_MenuSet(Assoc, &c);
   if (Own == 0) return false;
   const IOSMask Merged = Own | (Default & IOSMenuSets[Assoc - IOH_MIOSet].Keep);
   *Mask = IOS_Allowed(Merged, c) ? Merged : Own;
   *Cfg = c;
   return true;
}

// ---- The Special IO list ---------------------------------------------------------------------------------------------------
// None (Special IO Off) and Multi IO (On). The single-service handlers stay, for GEOS, the menu's own programs that aren't
// Multi IO sets, but every service is chosen in Multi IO now.
static inline bool IOS_InList(uint8_t ioh) { return ioh == IOH_None || ioh == IOH_MultiIO; }

// rwRegNextIOHndlr written with Written while it held Old, LastSelectable being the end of the list. The settings page steps
// with Old+1 / Old-1 (keys a/A); a step goes to the next entry in the list, so with two entries either key turns Special IO on or
// off. Any other value is taken as it is, with the wrap the list always had (the 'b' key's IOH_None).
static inline uint8_t IOS_Step(uint8_t Old, uint8_t Written, uint8_t LastSelectable)
{
   int8_t Dir;
   if      (Written == (uint8_t)(Old + 1)) Dir = 1;
   else if (Written == (uint8_t)(Old - 1)) Dir = -1;
   else if (Written & 0x80) return LastSelectable;
   else return (Written > LastSelectable) ? 0 : Written;

   uint8_t Pos = Old;
   if (Old > LastSelectable) Pos = (Dir > 0) ? LastSelectable : 0;   // from outside the list: to its first or last entry
   for (uint16_t n = 0; n <= LastSelectable; n++)
   {
      if (Dir > 0) Pos = (Pos >= LastSelectable) ? 0 : Pos + 1;
      else         Pos = (Pos == 0) ? LastSelectable : Pos - 1;
      if (IOS_InList(Pos)) break;
   }
   return Pos;
}

// ---- The page's fields -------------------------------------------------------------------------------------------------------
// rsstMultiIO: ten fields, each ending in a 0, that the settings page prints one at a time at its own place next to its key
// (PrintSerialStringLoaded stops at each 0 and carries on from there): Special IO On / Off (a), then each row's setting in row
// order (RegMultiIORows, but no field for a reserved row of width 0: TDrive's), "--" for a row that is Off and can't be switched on. Fields
// are padded to the row's width so they overwrite the last ones on the C64 screen. The key letters and labels live in the settings page, since the TR's PETSCII conversion drops
// reverse-video codes. a/A changes the first field without changing the set, so it is rewritten with each read (IOS_PutOnOff).
// Buf takes IOS_DescribeSize bytes.
#define IOS_OnOffWidth   3
#define IOS_DescribeSize ((IOS_OnOffWidth + 1) + (13 + 1) + (3 + 1) + (3 + 1) + (3 + 1) + (3 + 1) + (3 + 1) + (3 + 1) + (5 + 1) + (3 + 1))
static inline char *IOS_PutField(char *p, const char *Text, uint8_t Width)
{
   uint8_t n = 0;
   for (; *Text && n < Width; n++) *p++ = *Text++;
   for (; n < Width; n++) *p++ = ' ';
   *p++ = 0;
   return p;
}
static inline void IOS_PutOnOff(char *Buf, bool On) { IOS_PutField(Buf, On ? "On" : "Off", IOS_OnOffWidth); }
static inline char *IOS_Describe(char *Buf, bool On, IOSMask Mask, IOSCfg Cfg)
{
   char *p = IOS_PutField(Buf, On ? "On" : "Off", IOS_OnOffWidth);
   for (uint8_t Row = 0; Row < mrowNum; Row++)
   {
      if (IOSRows[Row].Width == 0) continue;   // reserved: no field
      const uint8_t s = IOS_RowSetting(Mask, Cfg, Row);
      const bool Dash = s == IOSRows[Row].First && !IOS_RowCanRun(Mask, Cfg, Row);
      p = IOS_PutField(p, Dash ? "--" : IOSSettings[s].Label, IOSRows[Row].Width);
   }
   return Buf;
}

#endif // IOSERVICES_H
