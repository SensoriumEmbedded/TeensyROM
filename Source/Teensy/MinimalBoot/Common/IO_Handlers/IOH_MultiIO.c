// SPDX-License-Identifier: MIT
// "Multi IO" Special IO: runs the services in a set together. With None, it is all the Special IO list holds, so the settings page
// shows it as Special IO On / Off (key a). The set is two bytes in EEPROM (eepAdMultiIOMask1, eepAdMultiIOMask2: MIDI, SwiftLink,
// REU, GeoRAM, USB Mouse, Debug, Kernal Replace, USB Keyboard Out, see RegMultiIOBits; TDrive's bit is reserved), its settings two
// more (eepAdMultiIOCfg1, eepAdMultiIOCfg2: the MIDI type, SwiftLink's browser, the REU / GeoRAM size, untested sets allowed). The
// settings page steps each service (keys b-i and q, RegMultiIORows). MultiIOMask holds the running set (IOS_Run).
//
// At start the handler builds a table of which service answers each IO1 and IO2 register from the IO map in IOServices.h (the
// same map that decides on the settings page which sets fit), then the IO handlers below pass each access on to that service's
// own handler: one table read and one call more than the service alone. A page with one service in it (and no Debug) goes
// straight to that service's handler instead (IOS_Direct). The per-cycle callback is SwiftLink's when it is in the
// set. Init and polling run every service in the set. With Debug in the set, the IO handlers log each access as well.
//
// Init order: SwiftLink before the REU, whose banks take what RAM2 is left; the REU before Kernal Replace, which re-stages its bus
// snoop (InitHndlr_REU clears it). Kernal Replace shares the bus snoop with the REU through REUSnoopShare.c.
//
// The command mailbox at IO2 $3E-$3F (IOMailbox.h), after the descriptor: a C64 program sends $64xx commands to ProcessCommand()
// as one more CmdChannel (MIO_MboxChannel), and reads the replies. Multi IO answers it with any set, as it does the descriptor,
// and serves it last in its polling.
//
// Also here: MultiIO_Remap, which turns a menu program's Multi IO set (IOH_MIOSet up, enumMenuMIOSets) into the set it runs,
// with the default set's Kernal Replace and Debug.
// Included from IOHandlers.h after every service's handler (unity build, compiled as C++).

void InitHndlr_MultiIO();
void IO1Hndlr_MultiIO(uint8_t Address, bool R_Wn);
void IO2Hndlr_MultiIO(uint8_t Address, bool R_Wn);
void PollingHndlr_MultiIO();

stcIOHandlers IOHndlr_MultiIO =
{
  "Multi IO",               //Name of handler (IOHNameLength max)
  &InitHndlr_MultiIO,       //Called once at handler startup
  &IO1Hndlr_MultiIO,        //IO1 R/W handler: to the service that answers the register (the logging one with Debug)
  &IO2Hndlr_MultiIO,        //IO2 R/W handler: the same
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_MultiIO,    //Polled in main routine
  NULL,                     //called at the end of EVERY c64 cycle: set by InitHndlr_MultiIO (SwiftLink's, when in the set)
};

typedef void (*MIOAccessFn)(uint8_t Address, bool R_Wn);

static uint8_t     MIO_Own1[256], MIO_Own2[256];        // service (bit number) per IO1 / IO2 register, IOS_Free: none. Plain static (DTCM)
static MIOAccessFn MIO_IO1Fn[IOS_NumServices], MIO_IO2Fn[IOS_NumServices];
static IOSMask     MIO_Running = 0;                     // the set the handler runs
static MIOAccessFn MIO_IO2Sole = NULL;                  // IO2 with one service in it: that service's handler (IO2Hndlr_MultiIODesc)

FASTRUN void IO1Hndlr_MultiIO(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own1[Address];
   if (s != IOS_Free) MIO_IO1Fn[s](Address, R_Wn);
}

FASTRUN void IO2Hndlr_MultiIO(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own2[Address];
   if (s != IOS_Free) MIO_IO2Fn[s](Address, R_Wn);
}

// Debug in the set: every IO1 / IO2 access into the trace buffer (BigBuf), as the Debug Special IO logs IO1, while the services
// answer as they would without it. A write's data is read before its service runs, which then reads it again at once (the setup
// wait is from the start of the cycle); its service runs a little later than without Debug. With DbgIOTraceLog the ISR logs every
// access itself, so these add nothing.
FASTRUN static inline void MIO_Trace(uint8_t Address, bool R_Wn, uint32_t Page, MIOAccessFn Fn)
{
#ifndef DbgIOTraceLog
   if (BigBuf == NULL) { if (Fn != NULL) Fn(Address, R_Wn); return; }
   uint32_t Entry = Address | Page;
   if (!R_Wn) Entry |= (DataPortWaitRead() << 8) | IOTLDataValid;
   if (Fn != NULL) Fn(Address, R_Wn);
   if (R_Wn) Entry |= IOTLRead;
   BigBuf[BigBufCount] = Entry;
   if (BigBufCount < BigBufSize-1) BigBufCount++;
#else
   (void)Page;
   if (Fn != NULL) Fn(Address, R_Wn);
#endif
}

FASTRUN void IO1Hndlr_MultiIOTrace(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own1[Address];
   MIO_Trace(Address, R_Wn, 0, s != IOS_Free ? MIO_IO1Fn[s] : NULL);
}

FASTRUN void IO2Hndlr_MultiIOTrace(uint8_t Address, bool R_Wn)
{
   const uint8_t s = MIO_Own2[Address];
   MIO_Trace(Address, R_Wn, IOTLIO2, s != IOS_Free ? MIO_IO2Fn[s] : NULL);
}

// ---- The descriptor and the command mailbox ------------------------------------------------------------------------------------
// The descriptor at IO2 $38-$3D (IOSDesc, IOServices.h), then the mailbox at $3E-$3F (IOMailbox.h): through the table, or before
// the one service of a page that has one, with the one compare the descriptor alone took.
static stcMailbox MIO_Mbox;   // plain static (DTCM): the ISR reads and writes it

// True when Address (an IO2 offset) is the descriptor's or the mailbox's, and answers it
FASTRUN static inline bool MIO_DescMboxIO2(uint8_t Address, bool R_Wn)
{
   const uint8_t r = (uint8_t)(Address - IOS_DescBase);
   if (r >= IOS_DescClaim) return false;
   if (r < IOS_DescRegs)
   {
      if (R_Wn) DataPortWriteWaitLog(IOSDesc[r]);   // writes to the descriptor do nothing
   }
   else if (R_Wn)
   {
      if (Address == MBX_StatusReg) DataPortWriteWaitLog(Mbx_Status(&MIO_Mbox));
      else { DataPortWriteWaitLog(Mbx_ReplyPeek(&MIO_Mbox)); Mbx_ReplyTaken(&MIO_Mbox); }
   }
   else
   {
      const uint8_t Data = DataPortWaitRead();
      if (Address == MBX_DataReg) Mbx_CmdPut(&MIO_Mbox, Data);
      else Mbx_Clear(&MIO_Mbox);
   }
   return true;
}

FASTRUN static void MIO_DescIO(uint8_t Address, bool R_Wn) { MIO_DescMboxIO2(Address, R_Wn); }

FASTRUN void IO2Hndlr_MultiIODesc(uint8_t Address, bool R_Wn)
{
   if (!MIO_DescMboxIO2(Address, R_Wn)) MIO_IO2Sole(Address, R_Wn);
}

// The mailbox as a CmdChannel, so ProcessCommand() and what it calls read and reply through it as they do over USB or TCP
extern Stream *CmdChannel;
void ProcessCommand();
bool SerialAvailabeTimeout();
void SendU16(uint16_t SendVal);
static_assert(MBX_Allowed(ResetC64Token & 0xFF) && MBX_Allowed(VersionInfoToken & 0xFF) && MBX_Allowed(LaunchFileToken & 0xFF),
              "the commands the mailbox passes on");
static_assert(!MBX_Allowed(C64PauseOnToken & 0xFF) && !MBX_Allowed(C64PauseOffToken & 0xFF), "no pause from the C64");

class MIOMboxStream : public Stream
{
public:
   int available() override { return Mbx_CmdCount(&MIO_Mbox); }
   int read() override { return Mbx_CmdGet(&MIO_Mbox); }
   int peek() override { return Mbx_CmdPeek(&MIO_Mbox); }
   void flush() override {}
   size_t write(uint8_t b) override
   {  // a full ring waits a little for the C64 to read, then drops the rest until the C64 clears the mailbox
      if (Mbx_ReplyPut(&MIO_Mbox, b)) return 1;
      if (MIO_Mbox.LoopFlags & MBX_Lost) return 1;
      const uint32_t Start = millis();
      while (millis() - Start < 50) if (Mbx_ReplyPut(&MIO_Mbox, b)) return 1;
      Mbx_ReplyLost(&MIO_Mbox);
      return 1;
   }
   using Print::write;
};
static MIOMboxStream MIO_MboxChannel;

// From PollingHndlr_MultiIO, last: a launch or a reset from here frees what the services hold (RemoteLaunch), so nothing of theirs
// may run after it in this poll. Only two-byte $64xx tokens (a stray single letter, such as 'e', which resets the EEPROM over
// USB, is dropped), and of those only what MBX_Allowed passes; the rest get FailToken and the bytes after them are dropped.
// CmdChannel goes back to what it was, so the menu's own messages after a reset don't wait on the C64.
FLASHMEM static void MIO_MboxService()
{
   if (!Mbx_Poll(&MIO_Mbox)) return;
   Stream *Was = CmdChannel;
   CmdChannel = &MIO_MboxChannel;
   while (Mbx_Poll(&MIO_Mbox))
   {
      if (Mbx_CmdGet(&MIO_Mbox) != (ResetC64Token >> 8)) continue;   // $64, the first byte of every token
      Mbx_SetBusy(&MIO_Mbox, true);
      if (!SerialAvailabeTimeout()) { Mbx_SetBusy(&MIO_Mbox, false); break; }   // it replied FailToken, "Timeout!"
      const uint8_t Lo = (uint8_t)Mbx_CmdPeek(&MIO_Mbox);
      if (MBX_Allowed(Lo))
      {
         Serial.printf(PSTR("C64 mailbox: command $64%02X\n"), Lo);
         ProcessCommand();
      }
      else
      {
         Mbx_CmdDrop(&MIO_Mbox);   // the token and anything sent after it, which would otherwise run as commands of their own
         SendU16(FailToken);
         CmdChannel->printf(PSTR("Not from the C64: $64%02X\n"), Lo);
      }
      Mbx_SetBusy(&MIO_Mbox, false);
   }
   CmdChannel = Was;
}

#ifdef Fab04_REU
// With the REU in the set, its eleven registers go straight to its handler, called by name, before anything else is looked at;
// only the rest of IO2 (its repeats, the mouse, the keyboard, the descriptor) goes through the table. So the REU's own reads cost
// the same with other services in IO2 as alone, as REU+USB Mouse/Disk answers the mouse from the REU's unused registers (a
// table step measured about 28 ns for SwiftLink). Fn: IO2Hndlr_REU, or
// IO2Hndlr_SnoopREU beside a KERNAL that owns the bus snoop (REUSnoopShare.c).
template <MIOAccessFn Fn>
FASTRUN void IO2Hndlr_MultiIOREUFirst(uint8_t Address, bool R_Wn)
{
   if (Address < REUReg_NumRegs) { Fn(Address, R_Wn); return; }
   const uint8_t s = MIO_Own2[Address];
   if (s != IOS_Free) MIO_IO2Fn[s](Address, R_Wn);
}
#endif

// The mouse alone, without the block device: its eight registers at IO2 $30-$37 (USBMouse_IO2Read, USBMouse.c), ID "TRM" at $DF33,
// where drivers look for it first (docs/TR_USB_Mouse.md). Writes do nothing.
static_assert(IOS_MouseBase == USBMouse_IO2Base && IOS_MouseRegs == USBMouse_NumRegs, "the IO map gives the mouse its registers");
FASTRUN static void MIO_MouseIO(uint8_t Address, bool R_Wn)
{
   if (R_Wn) USBMouse_IO2Read(Address);
}

FLASHMEM static void MultiIOPrintSet(const char *Lead, IOSMask Mask, IOSCfg Cfg)
{
   Serial.printf(PSTR("%s $%03x:"), Lead, Mask);
   for (uint8_t s = 0; s < IOS_NumServices; s++) if (Mask & (1u << s)) Serial.printf(PSTR(" %s"), IOSServices[s].Label);
   if (Mask & mioMIDI) Serial.printf(PSTR(" (MIDI %s)"), IOSSettings[IOS_RowSetting(Mask, Cfg, mrowMIDI)].Label);
   if (Cfg & miocRAMSizeMask) Serial.printf(PSTR(" (RAM size %u)"), (Cfg & miocRAMSizeMask) >> miocRAMSizeShift);
   Serial.println();
}

FLASHMEM void InitHndlr_MultiIO()
{
   const IOSMask Mask = MultiIOMask;   // a running set
   const IOSCfg  Cfg = MultiIOCfg;
   MIO_Running = 0;
   Mbx_Init(&MIO_Mbox);
   IOHndlr_MultiIO.CycleHndlr = NULL;
   IOHndlr_MultiIO.IO1Hndlr = &IO1Hndlr_MultiIO;
   IOHndlr_MultiIO.IO2Hndlr = &IO2Hndlr_MultiIO;
   for (uint8_t s = 0; s < IOS_NumServices; s++) MIO_IO1Fn[s] = MIO_IO2Fn[s] = NULL;
   MIO_IO2Fn[IOS_DescSvc] = &MIO_DescIO;
   if (!IOS_Fits(Mask, Cfg) || !IOS_Map(Mask, Cfg, MIO_Own1, MIO_Own2))
   {  // only a set the settings page refused gets here (edited EEPROM, another build's bits): run none of it
      for (uint16_t a = 0; a < 256; a++) MIO_Own1[a] = MIO_Own2[a] = IOS_Free;
      MultiIOPrintSet(PSTR("Multi IO: this set doesn't fit, nothing runs"), Mask, Cfg);
      return;
   }
   MultiIOPrintSet(PSTR("Multi IO"), Mask, Cfg);

   if (Mask & mioMIDI)
   {
      MIO_IO1Fn[0] = &IO1Hndlr_MIDI;
      switch (Cfg & miocMIDITypeMask)
      {
         case miocMIDIDatel:      InitHndlr_MIDI_Datel();       break;
         case miocMIDISequential: InitHndlr_MIDI_Sequential();  break;
         case miocMIDIPassport:   InitHndlr_MIDI_Passport();    break;
         default:                 InitHndlr_MIDI_NamesoftIRQ(); break;
      }
   }
   if (Mask & mioSwiftLink)
   {
      MIO_IO1Fn[1] = &IO1Hndlr_SwiftLink;
      IOHndlr_MultiIO.CycleHndlr = &CycleHndlr_SwiftLink;   // read by the ISR only once CurrentIOHandler is Multi IO
      InitSwiftLink((Cfg & miocSwiftNoWeb) != 0);   // without the browser: Swift-Turbo No Web's small queue and none of its buffers
   }
   if (Mask & mioUSBMouse)
   {
      MIO_IO2Fn[4] = &MIO_MouseIO;
      if (!(Mask & mioGeoRAM)) InitUSBMouse();   // GeoRAM's init does it
   }
#ifdef Fab04_REU
   if (Mask & mioREU)
   {
      // with a KERNAL that owns the bus snoop: the hand-back (REUSnoopShare.c)
      MIO_IO2Fn[2] = (Mask & mioKernalReplace) ? &IO2Hndlr_SnoopREU : &IO2Hndlr_REU;
      REUMaxBanks = IOS_RAMBanks(Cfg, MAX_REU_BANKS);   // the saved size, or as much as the RAM after SwiftLink's queues allows, up to
      //                                                   512 KB (AllocRAMBanks)
      const uint32_t EthRoom = IOS_EthernetRoom(Mask, Ethernet.socket_ptr != NULL);
      void *EthHold = EthRoom ? malloc(EthRoom) : NULL;   // freed once the REU has its banks, for SwiftLink's first dial
      REUSDWhenShort = EthHold != NULL;   // a saved size still wins: what RAM can't hold goes on the SD card
      InitHndlr_REU();
      free(EthHold);
      REUUnusedReadFF = (Mask & mioUSBMouse) != 0;   // beside the mouse, the REU's unused registers read $FF, not a repeat that
      //                                                 could pass for "TRB" at $DF10 to a driver that looks there
      reuShareBase = NULL;
   }
#endif
   if (Mask & mioGeoRAM)
   {
      MIO_IO1Fn[3] = &IO1Hndlr_GeoRAM;
      MIO_IO2Fn[3] = &IO2Hndlr_GeoRAM;   // the map gives it $DF80-$DFFF only, its page registers
      GeoRAMMaxBanks = IOS_RAMBanks(Cfg, MAX_GEORAM_BANKS);   // the saved size, or up to 512 KB
      InitHndlr_GeoRAM();
   }
#ifdef Fab04_KernalReplace
   if (Mask & mioKernalReplace) InitHndlr_KernalReplace();   // after the REU: re-stages KernalCheck when PreStart loaded an image
#endif
   IOS_DescFill(IOSDesc, Mask, Cfg);
#ifdef USB_MIDI_SERIAL_KEYBOARD
   if (Mask & mioUSBKbdOut)
   {
      MIO_IO2Fn[10] = &UsbKbd_IO2;
      InitHndlr_UsbKbd();
   }
#endif
   if (Mask & mioDebug)
   {
      IOHndlr_MultiIO.IO1Hndlr = &IO1Hndlr_MultiIOTrace;
      IOHndlr_MultiIO.IO2Hndlr = &IO2Hndlr_MultiIOTrace;
      if (!(Mask & mioMIDI)) InitHndlr_Debug();   // its USB MIDI monitor takes the callbacks MIDI needs, so only without MIDI
   }
   else
   {  // a page with one service in it goes straight to that service's handler, as its own Special IO would (IOS_Direct)
      const uint8_t d1 = IOS_Direct(MIO_Own1, IOSD_IO1);
      const uint8_t d2 = IOS_Direct(MIO_Own2, IOSD_IO2);
      if (d1 != IOS_Table) IOHndlr_MultiIO.IO1Hndlr = (d1 == IOS_Free) ? NULL : MIO_IO1Fn[d1];
      const char *IO2How = PSTR("by table");
#ifdef Fab04_REU
      if (Mask & mioREU)
      {  // alone in IO2 or not: its registers first (IO2Hndlr_MultiIOREUFirst)
         IOHndlr_MultiIO.IO2Hndlr = (Mask & mioKernalReplace) ? &IO2Hndlr_MultiIOREUFirst<&IO2Hndlr_SnoopREU>
                                                              : &IO2Hndlr_MultiIOREUFirst<&IO2Hndlr_REU>;
         IO2How = PSTR("the REU's registers first, the rest by table");
      }
      else
#endif
      if (d2 == IOS_Free) { IOHndlr_MultiIO.IO2Hndlr = &MIO_DescIO; IO2How = PSTR("the descriptor alone"); }
      else if (d2 != IOS_Table)
      {  // its handler, past one compare for the descriptor's six addresses
         MIO_IO2Sole = MIO_IO2Fn[d2];
         IOHndlr_MultiIO.IO2Hndlr = &IO2Hndlr_MultiIODesc;
         IO2How = PSTR("direct, past the descriptor");
      }
      Serial.printf(PSTR("Multi IO: IO1 %s, IO2 %s\n"), d1 == IOS_Table ? PSTR("by table") : PSTR("direct"), IO2How);
   }
   MIO_Running = Mask;
}

FLASHMEM void PollingHndlr_MultiIO()
{
   const IOSMask Mask = MIO_Running;
   if (Mask & mioMIDI) PollingHndlr_MIDI();
   else if (Mask & mioDebug) PollingHndlr_Debug();   // the MIDI monitor
   if (Mask & mioSwiftLink) PollingHndlr_SwiftLink();
   if (Mask & mioGeoRAM) { PollUSBMouse(); PollTRBlock(); }   // all PollingHndlr_GeoRAM does
   else if (Mask & mioUSBMouse) PollUSBMouse();
#ifdef Fab04_REU
   if (Mask & mioREU) PollingHndlr_REU();
#endif
#ifdef USB_MIDI_SERIAL_KEYBOARD
   if (Mask & mioUSBKbdOut) PollingHndlr_UsbKbd();
#endif
   MIO_MboxService();   // last (MIO_MboxService)
}

// ---- The saved set and the settings page -------------------------------------------------------------------------------------

extern uint8_t CurrentIOHandler;

// The page shows the picked set, not the running one
FLASHMEM static void MultiIOShowSet(IOSMask Picked, IOSCfg Cfg)
{
   IOS_Describe(MultiIODescr, IO1[rwRegNextIOHndlr] == IOH_MultiIO, Picked, Cfg);   // rsstMultiIO
}

FLASHMEM static IOSCfg MultiIOSavedCfg() { return IOS_SavedCfg(EEPROM.read(eepAdMultiIOCfg1), EEPROM.read(eepAdMultiIOCfg2)); }
FLASHMEM static IOSMask MultiIOSavedMask(IOSCfg Cfg)
{
   return IOS_SavedMask(EEPROM.read(eepAdMultiIOMask1), EEPROM.read(eepAdMultiIOMask2), Cfg);
}

// Back in the menu (InitHndlr_TeensyROM): the running set is the saved one again.
FLASHMEM void MultiIOLoadSaved()
{
   MultiIOLaunchDrop = 0;
   MultiIOCfg  = MultiIOSavedCfg();
   const IOSMask Picked = MultiIOSavedMask(MultiIOCfg);
   MultiIOMask = IOS_Run(Picked, MultiIOCfg);
   MultiIOShowSet(Picked, MultiIOCfg);
}

FLASHMEM static void MultiIOSave(IOSMask Mask, IOSCfg Cfg)
{
   EEPROM.write(eepAdMultiIOMask1, (uint8_t)Mask);
   EEPROM.write(eepAdMultiIOMask2, (uint8_t)(Mask >> 8));
   EEPROM.write(eepAdMultiIOCfg1, (uint8_t)Cfg);
   EEPROM.write(eepAdMultiIOCfg2, (uint8_t)(Cfg >> 8));
   IO1[rwRegMultiIOCfg2] = (uint8_t)(Cfg >> 8);   // the REU size row writes this register back whole: keep its copy current
}

// A row's setting for the settings catalog, counted from its first, Off
FLASHMEM uint8_t MultiIOGetRow(uint8_t Row)
{
   const IOSCfg Cfg = MultiIOSavedCfg();
   return IOS_RowSetting(MultiIOSavedMask(Cfg), Cfg, Row) - IOSRows[Row].First;
}

FLASHMEM bool MultiIOSetRow(uint8_t Row, uint8_t Setting)
{
   IOSCfg  Cfg  = MultiIOSavedCfg();
   IOSMask Mask = MultiIOSavedMask(Cfg);
   if (!IOS_PickSetting(&Mask, &Cfg, Row, Setting)) return false;
   MultiIOSave(Mask, Cfg);
   if (CurrentIOHandler == IOH_TeensyROM) MultiIOLoadSaved();   // outside the menu MultiIOMask is the running program's set
   return true;
}

// rsMultiIOChange (wRegMultiIOToggle): step one row of the set to its next setting that is offered (IOS_StepRow) and save it, so what
// the page shows is what runs. Nothing while Special IO is Off: the page greys the rows then, and the set waits as it was.
FLASHMEM void MultiIOChange()
{
   IOSCfg  Cfg  = MultiIOSavedCfg();
   IOSMask Mask = MultiIOSavedMask(Cfg);
   if (IO1[rwRegNextIOHndlr] == IOH_MultiIO)
   {
      IOS_StepRow(&Mask, &Cfg, MultiIORequest);
      MultiIOSave(Mask, Cfg);
      MultiIOPrintSet(PSTR("Multi IO set"), IOS_Run(Mask, Cfg), Cfg);
   }
   MultiIOMask = IOS_Run(Mask, Cfg);
   MultiIOCfg = Cfg;
   MultiIOShowSet(Mask, Cfg);
}

// ---- Menu programs and the set they run --------------------------------------------------------------------------------------
// A program the menu pairs with a Multi IO set (StructMenuItem.IOHndlrAssoc from IOH_MIOSet) runs as Multi IO, with the set its
// row of IOSMenuSets gives under the default (IOS_LaunchSet, IOServices.h). Multi IO itself runs the saved set, without
// MultiIOLaunchDrop. Any other handler runs as it asks (a cartridge, ASID, GEOS's).
// Sets MultiIOMask (the running set) / MultiIOCfg for the launch; the menu sets them back to the saved set (MultiIOLoadSaved). Called by
// IOHandlerSelectInit() and KERNALPreStart(), so it reads only EEPROM and gives the same
// answer every time.
FLASHMEM uint8_t MultiIO_Remap(uint8_t ioh)
{
   const IOSCfg  Cfg = MultiIOSavedCfg();
   const IOSMask Saved = MultiIOSavedMask(Cfg) & ~MultiIOLaunchDrop;   // less a service is a set that still fits
   if (ioh == IOH_MultiIO) { MultiIOMask = IOS_Run(Saved, Cfg); MultiIOCfg = Cfg; return ioh; }
   if (ioh < IOH_MIOSet) return ioh;

   const IOSMask Default = (EEPROM.read(eepAdNextIOHndlr) == IOH_MultiIO) ? Saved : 0;
   IOSMask Mask;
   IOSCfg  ProgCfg;
   if (!IOS_LaunchSet(ioh, Default, Cfg, &Mask, &ProgCfg)) return IOH_None;   // not a set this board runs
   MultiIOMask = IOS_Run(Mask, ProgCfg);
   MultiIOCfg = ProgCfg;
   return IOH_MultiIO;
}
