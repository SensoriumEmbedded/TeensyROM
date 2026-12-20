// MIT License
// 
// Copyright (c) 2023 Travis Smith
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software 
// and associated documentation files (the "Software"), to deal in the Software without 
// restriction, including without limitation the rights to use, copy, modify, merge, publish, 
// distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom 
// the Software is furnished to do so, subject to the following conditions:
// 
// The above copyright notice and this permission notice shall be included in all copies or 
// substantial portions of the Software.
// 
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING 
// BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND 
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, 
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, 
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

//  TeensyROM: A C64 ROM emulator and loader/interface cartidge based on the Teensy 4.1
//  Copyright (c) 2023 Travis Smith <travis@sensoriumembedded.com> 


#include <SD.h>
#include "MinimalBoot/Common/USBHost_t36/USBHost_t36.h"  // vendored/pinned, not the Teensyduino copy -- see its README.md
#include <SPI.h>
#include "MinimalBoot/Common/NativeEthernet/src/NativeEthernet.h"  // vendored, not the Teensyduino copy -- see its README.md
#include "MinimalBoot/Common/NativeEthernet/src/NativeEthernetUdp.h"
#include <EEPROM.h>
#include <TimeLib.h>
#include <Bounce.h>
#include "TeensyROM.h"
#include "MinimalBoot/Common/Common_Defs.h"
#include "MinimalBoot/Common/Menu_Regs.h"
#include "MinimalBoot/Common/C64Spans.h"
#include "MinimalBoot/Common/DMAControl.c"
#include "MinimalBoot/Common/DriveDirLoad.h"
#include "LoadedListing.h"
#include "GEOS/GeosTargets.h"
#include "Unzip/Unzip.h"
#include "GEOS/GeosMenuFolder.h"
#include "MainMenuItems.h"
#ifdef VM_EXTENSIONS_ENABLED
   // Before IOHandlers.h: PollingHndlr_TeensyROM is where the record is shown.
   #include "MinimalBoot/Common/VMFail.h"
   // Here rather than in FlashUpdate.ino, where DoHostInstall lives: the sketch
   // preprocessor hoists its prototypes above every include below this point.
   #include "MinimalBoot/Common/VMHostInstall.h"
   // What DoHostUninstall reads to name the host it is about to remove, and to
   // tell a blank slot, which it leaves alone, from one it has to erase.
   #include "MinimalBoot/Common/VMBootImage.h"
#endif
#include "Settings/Settings.h"
#include "MinimalBoot/Common/IOHandlers.h"
#include "Settings/Settings.c"
#include "MinimalBoot/Common/MachineDetect.h"

uint8_t RAM_Image[RAM_ImageSize]; //Main RAM1 file storage buffer
volatile uint8_t BtnPressed = false; 
volatile uint8_t EmulateVicCycles = false;
uint8_t CurrentIOHandler = IOH_None;
#ifdef Fab04_KernalReplace
volatile bool FnetLoopPoll = false; //Ethernet stack polled from loop(), PIT timer masked (see FnetLoopPollService)
volatile bool FnetPollHold = false; //set by Kernal Replace PreStart once a KERNAL is served; cleared with the main menu
void FnetLoopPollService();
FLASHMEM void FnetLoopPollStart()
{  //start polling from loop() right away: loop() only sees the new handler ~0.4 s after the launch, and late phi2 interrupts in that time crashed programs
   //The hold is set even without a network stack: a program can bring it up later (SwiftLink ATC/DHCP), and loop() moves the poll off the PIT then.
   FnetPollHold = true;
   if (fnet_netif_get_default() != 0 && !FnetLoopPoll) { NVIC_DISABLE_IRQ(IRQ_PIT); FnetLoopPoll = true; }
}
#endif
StructMenuItem *DriveDirMenu = NULL;
uint16_t NumDrvDirMenuItems = 0;
char DriveDirPath[MaxPathLength];
uint16_t LOROM_Mask, HIROM_Mask;
bool RemoteLaunched = false; //last app was launched remotely
bool RemoteChangedLoadedDir = false; //a remote file command wrote in the directory the menu is showing
#ifdef VM_EXTENSIONS_ENABLED
   bool RemoteChangedSDCard = false; //a remote file command wrote to the card the extension table is built from
#endif
uint8_t nfcState = nfcStateBitDisabled; //default disabled unless set in eeprom and passes init
Stream *CmdChannel  = &Serial; 
bool isFrozen = false;
void (*fSpecialBtnChange)(bool Up_nDn);    //Pointer to function called when Special Button Changes

#ifdef Fab04_SpecialButton
   Bounce SpecialBtnBounce = Bounce(Special_Btn_In_PIN, 35); //35mS debounce time
#endif

#ifdef FeatTCPListen
   EthernetServer tcpServer(2112); // We will assume control on port 2112
   EthernetClient tcpClient;
#endif

#include "MinimalBoot/Common/ISRs.c"
extern "C" uint32_t set_arm_clock(uint32_t frequency);
extern float tempmonGetTemp(void);

#include "IsrWait.h"

void setup()
{
   set_arm_clock(816000000);  //slight overclocking, no cooling required
   
   SetLEDOff;  //On from minimal build, off for this setup completion
   Serial.begin(115200); // baud rate doesn't matter here, uses USB layer only (no HW serial bus)
#ifdef VM_EXTENSIONS_ENABLED
   // Ahead of every allocation below: the heap runs to the top of RAM2, and
   // this record lives there. It is shown on the C64 later, from the polling
   // handler, because that is the only time the menu reads messages.
   VmFail::capture();
#endif

   for(uint8_t PinNum=0; PinNum<sizeof(OutputPins); PinNum++) pinMode(OutputPins[PinNum], OUTPUT); 
#ifdef Fab04_FullDMACapable
   SetAddrPortDirIn;
   SetAddrBufsIn;   //default to reading address (normal use)
#endif
#ifdef Fab04_DataBufAlwaysEnabled
   SetDataPortDirIn; //default to input (for C64 Write)
   SetDataBufIn;
   //DataBufEnable; //buffer always enabled via HW
#else
   DataBufDisable; //buffer disabled
   //SetDataBufOut  done in ISR based on R/W signal state
   SetDataPortDirOut; //default to output (for C64 Read)
#endif
   
   SetDMADeassert;
   SetIRQDeassert;
   SetNMIDeassert;
   
#ifdef Fab04_BiDirReset
   pinMode(BiDir_Reset_PIN, INPUT_PULLUP);  //also makes it Schmitt triggered (PAD_HYS)
   attachInterrupt( digitalPinToInterrupt(BiDir_Reset_PIN), isrExtResetDetect, FALLING );
#else
   SetResetDeassert; //added for C128 startup issue on TR
#endif   
   //For intermittent C128 startup issue: 
   //  *Game needs to be high (and assumingly ExROM low) before reset asserts. 
   //  Reset assertion forces both ExRom/Game low (from C64/128)
   SetExROMAssert; //emulate 8k cart ROM
   SetGameDeassert;
   //At power-up an Ultimate 64 looks for its SIDs at this release, and misses any it hasn't got to
   //  when reset asserts again. That takes it up to ~260mS by its source; 150mS missed an ARMSID.
   //  RTCBackupCheck() clears the power-on bit, so a return from MinimalBoot gets the short release.
   //An Ultimate 64 Elite II starts looking about 1 S after power-on. The Serial.begin() waits in both
   //  images keep this release later than that, so don't remove them without moving it.
   delay((SRC_SRSR & SRC_SRSR_IPP_RESET_B) ? 400 : 100);
   
   SetResetAssert; //assert reset until main loop()

#ifdef Fab04_SpecialButton
   pinMode(Special_Btn_In_PIN, INPUT_PULLUP);
   //attachInterrupt( digitalPinToInterrupt(Special_Btn_In_PIN), isrSpecial, CHANGE );
#else
#ifdef DbgSignalSenseReset
   pinMode(DotClk_Debug_PIN, INPUT_PULLUP);  //use Dot_Clk input as reset sense input
   attachInterrupt( digitalPinToInterrupt(DotClk_Debug_PIN), isrButton, FALLING );
#else
#ifdef DbgFab0_3plus
   pinMode(DotClk_Debug_PIN, OUTPUT);  //p28 is Debug output on fab 0.3+
   SetDebugDeassert;
#else
   pinMode(DotClk_Debug_PIN, INPUT_PULLUP);  //p28 is Dot_Clk input (unused) on fab 0.2x
#endif
#endif
#endif

   for(uint8_t PinNum=0; PinNum<sizeof(InputPins); PinNum++) pinMode(InputPins[PinNum], INPUT); 
   pinMode(Menu_Btn_In_PIN, INPUT_PULLUP);  //also makes it Schmitt triggered (PAD_HYS)
   pinMode(PHI2_PIN, INPUT_PULLUP);   //also makes it Schmitt triggered (PAD_HYS)
   attachInterrupt( digitalPinToInterrupt(Menu_Btn_In_PIN), isrButton, FALLING );
   attachInterrupt( digitalPinToInterrupt(PHI2_PIN), isrPHI2, RISING );
   NVIC_SET_PRIORITY(IRQ_GPIO6789,16); //set HW ints as high priority, otherwise ethernet int timer causes misses
   
   //end of IO init: mostly identical to MinimalBoot.ino setup()
   
   
   myusbHost.begin(); // Start USBHost_t36, HUB(s) and USB devices.

   uint32_t MagNumRead;
   EEPROM.get(eepAdMagicNum, MagNumRead);
   if (MagNumRead != eepMagicNum) SetEEPDefaults();

   IO1 = (uint8_t*)calloc(IO1Size, sizeof(uint8_t)); //allocate IO1 space and init to 0
   IO1[rwRegStatus]        = rsReady;
   IO1[rWRegCurrMenuWAIT] = rmtTeensy;
   IO1[rRegPresence1]     = 0x55;   
   IO1[rRegPresence2]     = 0xAA;   
   for (uint8_t reg=rRegSIDStrStart; reg<rRegSIDStringTerm; reg++) IO1[reg]=' '; 
   IO1[rRegSIDStringTerm] = 0;   
   SettingsLoadMirrors();
   SetUpMainMenuROM();
   //C64 held in reset since SetResetAssert above, and ahead of any autolaunch: a cart started without
   //  the menu gets the right timing from its first cycle.  C64/C128 waits for the menu's report.
   if (TimeVideoStdAtBoot() != 0xff)
   {
      IO1[wRegVid_TOD_Clks] = MeasuredVidStd;
      VidTODClksKnown = rvtcNTSC; //the menu's report adds C64/C128 and 50/60Hz, and doesn't override this
      SetVideoStdDMATiming(MeasuredVidStd);
   }
   MenuChange(); //set up drive path, menu source/size

   for(uint8_t cnt=0; cnt<IOH_Num_Handlers; cnt++) PadSpace(IOHandler[cnt]->Name, IOHNameLength-1); //done so selection shown on c64 overwrites previous

   for(uint8_t cnt=0; cnt<NumPageLinkBuffs; cnt++) PageLinkBuff[cnt] = NULL; //initialize page link buffer for swiftlink browser mode
   for(uint8_t cnt=0; cnt<NumPrevURLQueues; cnt++) PrevURLQueue[cnt] = NULL; //initialize previous link buffer for swiftlink browser mode
   for(uint8_t cnt=0; cnt<RxQueueNumBlocks; cnt++) RxQueue[cnt] = NULL;      //initialize RxQueue for swiftlink

   StrSIDInfo = (char*)calloc(StrSIDInfoSize, sizeof(char)); //SID header info storage
   LatestSIDLoaded = (char*)malloc(MaxPathLength); //Last loaded Source/SID path/filename
   BigBuf = (uint32_t*)malloc(BigBufSize*sizeof(uint32_t));

   RTCBackupCheck();
   RTCSetMinimumDate();
   char BuildInfo[sizeof SerialStringBuf];
   MakeBuildInfo(BuildInfo, sizeof BuildInfo);
   Serial.printf("\n%s\n%s is on-line\n", BuildInfo, strVersionNumber);
   //USB is up by here. Not gated on a host listening: printing is what clears
   //the report, and minimal's promoteFault() promotes a stale one to $03 on
   //the next extension launch.
   if (CrashReport) Serial.print(CrashReport);
#ifdef VM_EXTENSIONS_ENABLED
   VmFail::printBoot(); //what the last extension launch left in preserved RAM2
#endif
#ifdef Fab04_Features
   Serial.printf("  for Fab 0.4 PCB\n");
#else
   Serial.printf("  for Fab 0.2/0.3 PCB\n");
#endif
   Serial.printf("  PHI2 timed: %s\n", MeasuredVidStd == 0xff ? "not clocking, PAL default" : MeasuredVidStd ? "NTSC" : "PAL");
   Printf_dbg("Debug messages enabled!\n");
   Printf_dbg_sw("Swiftlink debug messages enabled!\n");

   if (SettingGet(stgHostSerial) == hsNFC) nfcInit(); //connect to nfc scanner

   if (SettingGet(stgHostSerial) == hsTRControl) //connect to TR Control device
   {  //takes 200mS typical, 5 seconds if usb serial device not present!
      USBHostSerial.begin(115200, USBHOST_SERIAL_8N1); // 115200 460800 2000000
      Serial.println("USB Host Control Enabled");
      //USBHostSerial.printf("USB Host Serial Control Ready\n");
   }
   
   
   switch (EEPROM.read(eepAdMinBootInd))
   {
      case MinBootInd_SkipMin: //normal first power up
         if (ReadButton!=0) //skip autolaunch checks if button pressed
         {
            uint32_t AutoStartmS = millis();
            if(!CheckLaunchSDAuto()) //if nothing autolaunched from SD autolaunch file
            {
               if (SettingGet(stgAutolaunch) && (ReadButton!=0)) 
               { //If autolaunch enabled & button not pressed
                  EEPRemoteLaunch(eepAdAutolaunchName);
               }
            }
            Printf_dbg("Autolaunch checks: %lumS\n", millis()-AutoStartmS);
         }
         break;
         
      case MinBootInd_LaunchFull: // Launch command received in minimal, launch it from full
         EEPROM.write(eepAdMinBootInd, MinBootInd_SkipMin);
         EEPRemoteLaunch(eepAdCrtBootName);
         break;
         
      default:  //ignore anything else (most likely MinBootInd_FromMin), set back to default for next time 
         EEPROM.write(eepAdMinBootInd, MinBootInd_SkipMin);
         break;
   }
   
   BtnPressed = !ReadButton; //set to current state, could have false triggered from Reset signal on Fab04_
   SetLEDOn;  //done last as indicator of init completion
} 
     
void loop()
{
   const uint8_t NewVidStd = RecheckVideoStd(VidStdRecheckNow);
   VidStdRecheckNow = false;
   if (NewVidStd != 0xff)
   {  //only thread mode writes the register (the menu's report is merged by ApplyMenuVidReport), so nothing to mask
      IO1[wRegVid_TOD_Clks] = (uint8_t)((IO1[wRegVid_TOD_Clks] & ~rvtcNTSC) | NewVidStd);
      VidTODClksKnown |= rvtcNTSC;
      SetVideoStdDMATiming(IO1[wRegVid_TOD_Clks]);
      if (VidTODClksKnown & rvtcC128) SetMachineInfoStr(); //the menu has reported, so the string exists: keep it current
   }

   if (BtnPressed)
   {
      CmdChannel->print("Button detected\n"); 
      SetLEDOn;
      BtnPressed=false;
      IO1[rwRegIRQ_CMD] = ricmdNone; //just to be sure, should already be 0/none
      if (RemoteLaunched)
      {
         IO1[rWRegCurrMenuWAIT] = rmtTeensy;
         MenuChange();
         RemoteLaunched = false;
         Printf_dbg("Remote recovery\n"); 
      }   
      if (SettingGet(stgHostSerial) == hsNFC) nfcInit(); //connect to nfc scanner
      ResetAssertOnSafeCycle(); //ahead of the cartridge swap: under the menu's memory a program can fall into a BRK loop, where a reset that has to fall on any cycle is lost most often
      DbgSnoopTap_Mark(SnoopMkBtnAssert);
      SetUpMainMenuROM(); //back to main menu, also sets doReset
   }
   
   if (doReset)
   {
#ifdef DbgSignalSenseReset
      detachInterrupt( digitalPinToInterrupt(DotClk_Debug_PIN) );
#endif
      ResetAssertOnSafeCycle();
      DbgSnoopTap_Mark(SnoopMkResetAssert);
#ifdef DbgIOTraceLog
      TraceLogMarker(IOTLMrkResetAssert);
#endif
      CmdChannel->println("Resetting C64");
#ifdef DbgIOTraceLog
      PrintResetSnapshot();
#endif
      FlushCmdChannel(CmdChannel);
      delay(50); 
      uint32_t NextInterval = 10000, beginWait = millis();
      bool LEDState = true, DefEEPReboot = false;
      while(ReadButton==0)
      {  //avoid self reset detection, check for long press
         if(millis()-beginWait > NextInterval)
         {
            DefEEPReboot = true;
            NextInterval += 150;
            LEDState = !LEDState;
            if (LEDState) SetLEDOn;
            else SetLEDOff;
         }
      }
      if (DefEEPReboot)
      {
         SetEEPDefaults();
         RebootTR();
      }
#ifdef Fab04_BiDirReset
      DbgSnoopTap_Mark(SnoopMkResetRelease);
      SetResetInput;
   #ifdef DbgIOTraceLog
      TraceLogMarker(IOTLMrkResetRelease);  //before the debounce, C64 is already running
   #endif
      delay(50);  //debounce
#else
      SetResetDeassert;
   #ifdef DbgIOTraceLog
      TraceLogMarker(IOTLMrkResetRelease);
   #endif
#endif
      doReset=false;
      BtnPressed = false;
      Phi2ResetReleased(); //re-time PHI2 in a burst: a C64U applies a saved NTSC setting only now
      DbgSnoopTap_Mark(SnoopMkResetDone);

#ifdef DbgSignalSenseReset
      delay(50); 
      attachInterrupt( digitalPinToInterrupt(DotClk_Debug_PIN), isrButton, FALLING );
#endif
   }
  
#ifdef DbgLEDSignalPolling
   static bool LEDLoopState = false;
   if ((LEDLoopState = !LEDLoopState)) SetLEDOn;
   else SetLEDOff;
#endif

#ifdef Fab04_SpecialButton
   if (SpecialBtnBounce.update())
   {  //Special button Change (rise or fall)
      if (fSpecialBtnChange != NULL) fSpecialBtnChange(SpecialBtnBounce.read());
   }
#endif

   if (isFrozen)
   {
      static uint32_t FrozenFlashmS = millis();
      static bool FrozenLEDState = true;
   
      if(millis()-FrozenFlashmS > 100)
      {
         FrozenFlashmS = millis();
         if ((FrozenLEDState = !FrozenLEDState)) SetLEDOn;
         else SetLEDOff;
      }
      
   }
   
   if (Serial.available()) ServiceSerial(&Serial);
   myusbHost.Task();
   
   if (nfcState == nfcStateEnabled) nfcCheck();
   
   if (IO1[rwRegPwrUpDefaults2] & rpud2TRContEnabled)
      if (USBHostSerial.available()) ServiceSerial(&USBHostSerial);

#ifdef Fab04_KernalReplace
   if (FnetPollHold || FnetLoopPoll) FnetLoopPollService();
#endif

#ifdef FeatTCPListen
   if (NetListenEnable)
   {
      if(!tcpClient)
      {
        tcpClient = tcpServer.available();

        if(tcpClient)
        {
          IPAddress ip = tcpClient.remoteIP();
          Printf_dbg("New TCP Client, IP: %d.%d.%d.%d\n", ip[0], ip[1], ip[2], ip[3]);
        }
      }
      if (tcpClient) ServiceTCP(tcpClient);
   }

#endif
 
   //handler specific polling items:
   if (IOHandler[CurrentIOHandler]->PollingHndlr != NULL) IOHandler[CurrentIOHandler]->PollingHndlr();
}

#ifdef Fab04_KernalReplace
FLASHMEM void FnetLoopPollService()
{  //While Kernal Replace serves the KERNAL, run the Ethernet stack poll from here instead of NativeEthernet's 1ms PIT timer ISR:
   //with the poll in the PIT interrupt, ~39 phi2 interrupts/s were late (>1.1us) even with the GPIO interrupt at a higher priority,
   //and a late one on the HIRAM sense after a $01 write corrupts the read; called from loop() they are down to about one every 2s.
   //(The PIT is only used by that timer, except for ASID, which masks it itself.)
   static uint32_t lastPollUs = 0;
   bool want = FnetPollHold && (fnet_netif_get_default() != 0); //KERNAL served (hold) and stack initialized
   if (want != FnetLoopPoll)
   {
      FnetLoopPoll = want;
      if (want) NVIC_DISABLE_IRQ(IRQ_PIT); else NVIC_ENABLE_IRQ(IRQ_PIT);
   }
   if (FnetLoopPoll && micros() - lastPollUs >= 1000)
   {
      lastPollUs = micros();
      fnet_poll();
   }
}
#endif

FLASHMEM void EthernetShutdown()
{  //Stops the Ethernet stack and frees its RAM2. The next EthernetInit() starts it again.
   //Every object that holds a socket is reset here: one left out keeps its socket index, which is someone else's socket after the restart.
   client.stop();
   client = EthernetClient(); //stop() keeps the index of a socket that was already closed
   udp.stop();
#ifdef FeatTCPListen
   tcpClient.stop();
   tcpClient = EthernetClient();
   NetListenEnable = false; //loop() asks tcpServer for a client while this is set
#endif
   Ethernet.end();
#ifdef Fab04_KernalReplace
   if (FnetLoopPoll) { FnetLoopPoll = false; NVIC_ENABLE_IRQ(IRQ_PIT); } //else a start before the next loop() pass is polled from the PIT and from loop()
#endif
}

FLASHMEM void EthernetShutdownUnlessListening()
{  //The setting counts as well as the running listener: at menu start the time sync comes before the listener's start
   if (NetListenEnable || SettingGet(stgTCPListen)) return;
   EthernetShutdown();
}

// On a C128 a /RESET that falls while the 8502 pushes PCL or P for a BRK, IRQ or NMI, or reads the low
// vector byte after them, is lost: the 8502 is parked in that cycle while the Z80 starts the machine, and
// it comes back with one vector byte as PCH and no reset sequence.  None of those cycles follows two CPU
// reads, so /RESET falls on the third read in a row.  A read with BA low is the VIC's, and the 8502 can
// be parked in any cycle behind it.  The watch stands in for the bus snoop it holds, as CloseDMASnoop does.
// Only a C128 holds its CPU through a reset, so any other machine gets the plain assert.
static bool (*ResetWatchHeld)(uint16_t Address, bool R_Wn);
static volatile uint8_t ResetWatchReads;

FASTRUN static bool ResetWatch(uint16_t Address, bool R_Wn)
{
   if (ResetWatchReads < 3)
   {
      if (!R_Wn || !GP9_BA(ReadGPIO9)) ResetWatchReads = 0;
      else if (++ResetWatchReads == 3) { SetResetAssert; } // braces: on a TR+ the macro is two statements
   }
   return ResetWatchHeld != NULL && ResetWatchHeld(Address, R_Wn);
}

FLASHMEM void ResetAssertOnSafeCycle()
{
   if (HostIsC128())
   {
      ResetWatchHeld = fBusSnoop;
      ResetWatchReads = 0;
      __asm__ volatile("" ::: "memory"); // ResetWatch reads both as soon as fBusSnoop points at it
      fBusSnoop = &ResetWatch;
      const uint32_t Start = micros();
      while (ResetWatchReads < 3 && micros() - Start < 1000); // a bad line holds the count for 43 cycles; without PHI2 nothing counts
      if (fBusSnoop == &ResetWatch) fBusSnoop = ResetWatchHeld;
   }
   SetResetAssert;
}

FLASHMEM void SetUpMainMenuROM()
{
   PendingfBusSnoop = fBusSnoop = NULL;
#ifdef Fab04_GlobalKernalReplace
   fKernRepl = NULL;
#endif
#ifdef Fab04_KernalReplace
   FnetPollHold = FnetLoopPoll = false; //the PIT is re-enabled below
#endif
   SetDMADeassert;
   SetIRQDeassert;
   SetNMIDeassert;
   SetGameDeassert;
   SetExROMAssert; //emulate 8k cart ROM
   DbgSnoopTap_Mark(SnoopMkLines);
   LOROM_Image = TeensyROMC64_bin;
   HIROM_Image = NULL;
   LOROM_Mask = HIROM_Mask = 0x1fff;
   NVIC_ENABLE_IRQ(IRQ_ENET); //make sure ethernet interrupt is back on
   NVIC_ENABLE_IRQ(IRQ_PIT);
   EmulateVicCycles = false;
   nfcState &= ~nfcStateBitPaused; //clear paused bit in case paused by time critical function
   
   FreeCrtChips();
#ifdef Fab04_REU
   FreeREU();
#endif
   FreeGeoRAM();
   TRBlockUnmount();
   FreeSwiftlinkBuffs();
   EthernetShutdownUnlessListening();
#ifdef USB_MIDI_SERIAL_KEYBOARD
   UsbKbd_End();
#endif
   RedirectEmptyDriveDirMenu();
   free((void*)MIDIRxBuf); MIDIRxBuf=NULL;
   IOHandlerInit(IOH_TeensyROM);  
   DbgSnoopTap_Mark(SnoopMkHandler);
   //isrPHI2 reads and writes these through the outgoing handler until IOHandlerInit swaps it out
   free(TgetQueue); TgetQueue=NULL;
   free(LSFileName); LSFileName=NULL;
   free((void*)TputQueue); TputQueue=NULL;
   SetLEDOn;   //can be turned off by pause or some CRTs (ie EZF)
   
   switch (SettingGet(stgAltButton))
   {
      case abAutoLaunch:
         fSpecialBtnChange = &SpecialBtn_AutoLaunch;
         break;
      case abPause:
         fSpecialBtnChange = &SpecialBtn_Pause;
         break;
      case abTRMenu:
         fSpecialBtnChange = &SpecialBtn_TRMenu;
         break;
      case abRebootTR:
         fSpecialBtnChange = &SpecialBtn_RebootTR;
         break;
      //case abNone:
      default:
         fSpecialBtnChange = NULL;
         break;
   }
   
   isFrozen = false;
   doReset = true;
   //Every return to the menu calls this. Clear after setting doReset: the old menu keeps running until the loop
   //  asserts /RESET, and rCtlBootComplete is ignored while doReset is set, so the old menu can't set it again.
   BootComplete = false;
}

FLASHMEM void PadSpace(char* StrToPad, uint8_t PadToLength)
{
   while(strlen(StrToPad)<PadToLength) strcat(StrToPad, " ");
}

FLASHMEM void EEPwriteNBuf(uint16_t addr, const uint8_t* buf, uint16_t len)
{
   while (len--) EEPROM.write(addr+len, buf[len]);    
}

FLASHMEM void EEPwriteStr(uint16_t addr, const char* buf)
{
   EEPwriteNBuf(addr, (uint8_t*)buf, strlen(buf)+1); //include terminator    
}

FLASHMEM void EEPreadNBuf(uint16_t addr, uint8_t* buf, uint16_t len)
{
   while (len--) buf[len] = EEPROM.read(addr+len);   
}

FLASHMEM void EEPreadStr(uint16_t addr, char* buf)
{
   uint16_t CharNum = 0;
   
   do
   {
      buf[CharNum] = EEPROM.read(addr+CharNum); 
   } while (buf[CharNum++] !=0); //end on termination, but include it in buffer
}

FLASHMEM void SetEEPDefaults()
{
   CmdChannel->println("--> Setting EEPROM to defaults");
   SettingsWriteDefaults(sgGeneral, sgTime);
   SetEthEEPDefaults();
   EEPROM.write(eepAdDefaultSID, DefSIDSource);  
   EEPwriteStr(eepAdDefaultSID+1, DefSIDPath);
   EEPwriteStr(eepAdDefaultSID+strlen(DefSIDPath)+2, DefSIDName);  
   EEPROM.write(eepAdMinBootInd, MinBootInd_SkipMin);
   
   //fields whose default is 0, and future use:
   for(uint32_t EEPAddr = eepAdMPESettings; EEPAddr < eepAdUnused+eepAdUnusedSize; EEPAddr++)
      EEPROM.write(EEPAddr, 0);
   
   EEPROM.put(eepAdMagicNum, (uint32_t)eepMagicNum); //set this last in case of power down, etc.
}

void SetMenu(StructMenuItem* Source, uint16_t NumItems)
{
   MenuSource = Source;
   NumItemsFull = NumItems;
   SelItemFullIdx = 0; //UpdateItemTypeReg reads MenuSource[SelItemFullIdx] before the C64 selects in the new menu
   IO1[rRegNumItemsOnPage] = (NumItems > MaxItemsPerPage ? MaxItemsPerPage : NumItems);
   IO1[rwRegPageNumber] = 1;
   IO1[rRegNumPages] =
      NumItems/MaxItemsPerPage +
      (NumItems%MaxItemsPerPage!=0 ? 1 : 0) +
      (NumItems==0 ? 1 : 0);
}

// Known only once the menu has reported the machine, which it does before the user can select anything
FLASHMEM bool HostIsC128()
{
   return VidTODClksKnown & IO1[wRegVid_TOD_Clks] & rvtcC128;
}

// Whether a card is in the slot, from card detect on DAT3. Takes the pin back from the
// SD controller first, so it reads true whoever had it last, a failed SD.begin included.
// The pin is left a pulldown input, as the SD library itself leaves it when a card is
// gone; SD.begin muxes it back to the controller, and every caller that reads true goes
// on to begin.
FLASHMEM bool SDSlotFilled()
{
   // A card with a read left open (see SDBegin) can be holding DAT3 low with its data
   SdCard *Card = SD.sdfs.card(); //NULL until the first SD.begin
   if (Card) Card->syncDevice();
   // _SD_DAT3 = pin 46
   pinMode(46, INPUT_PULLDOWN);
   delayMicroseconds(5); //let the pulldown settle before reading; see PaulStoffregen/SD@c535ae9
   return digitalReadFast(46);
}

bool SDBegin()
{
   //SD.begin(BUILTIN_SDCARD), ending any read left open first.  In FIFO mode SdFat leaves a
   //  multi-block read (CMD18) running after every read, the mount's included, until a file
   //  close ends it with CMD12; a failed open (e.g. no autolaunch.txt) closes nothing.
   //  SD.begin then resets the card (CMD0) mid-read, which leaves some cards unresponsive
   //  until they lose power.
   SdCard *Card = SD.sdfs.card(); //NULL until the first SD.begin
   if (Card) Card->syncDevice();  //CMD12 only if a read or write is open
   return SD.begin(BUILTIN_SDCARD);
}

bool SDBeginRetrying()
{

   // begin() takes 3 seconds for fail, 20-200mS for pass, 2 seconds for unpopulated
   
   uint8_t Count = 2; //Max number of begin attempts
   uint32_t Startms = millis();
   
   Printf_dbg("[=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=]\n");  
   Printf_dbg("Start mediaPresent %d\n", SD.mediaPresent()); //This indicates zero regardless of actual prior to begin()
    
   while (!SDBegin()) 
   {
      Count--;
      Printf_dbg("SD Init fail, %d tries left. Time: %lu mS\n", Count, millis()-Startms);
      if (SD.mediaPresent() == 0)
      {
         Printf_dbg("SD Not Present, Fail!  took %lu mS\n", millis()-Startms);
         return false;
      }
      if (Count == 0)
      {
         Printf_dbg("Out of tries, Fail!  took %lu mS\n", millis()-Startms);
         return false;
      }
   }
   
   Printf_dbg("SD Init OK, took %lu mS, mediaPresent %d\n", millis()-Startms, SD.mediaPresent());
   return true;
}

bool SDFullInit()
{
   bool Began;

   TRBlockClose();
#ifdef Fab04_REU
   REUSDClose();
#endif
   Began = SDBeginRetrying();
   TRBlockReopen();
#ifdef Fab04_REU
   REUSDReopen();
#endif
   return Began;
}

bool USBFileSystemWait()
{
   //wait for USB file system to init in case it's needed by startup SID or auto-launched
   // ~7mS for direct connect, ~1000mS for connect via hub, 1500mS timeout (drive not found)
   uint32_t StartMillis = millis();

   Printf_dbg("[=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=][=]\n");  
   
   while (!firstPartition && millis()-StartMillis < 1500) myusbHost.Task();
   
   if(firstPartition) 
   {
      Printf_dbg("%dmS to init USB drive\n", millis()-StartMillis); 
      return true;
   }

   Printf_dbg("USB drive not found!\n");  
   return false;
}

void SetRandomSeed()
{
   //Set the Random Seed once the first time it is called (set to cycle count)
   static bool SetOnce = false;
   
   if (SetOnce) return;
   
   SetOnce = true;
   Printf_dbg("Setting Random Seed\n");
   randomSeed(ARM_DWT_CYCCNT);
}

bool CheckLaunchSDAuto()
{         
   //returns true only if file launched
   
   // SD not present: 0mS
   // autolaunch.txt Not Found: 9-10mS
   // Launch file name too short: 10mS
   // Launch file attempted, not found: 39mS
   // Autolaunch file found, launch set-up: 10mS
   
   if (SDSlotFilled())
   {  //SD Presence detected, do full init and check for auotlaunch file    
      Printf_dbg("SD Presence detected\n");
      if (SDFullInit())
      {
         File AutoLaunchFile = SD.open("autolaunch.txt", FILE_READ);
         if (!AutoLaunchFile) 
         {
            Printf_dbg("autolaunch.txt Not Found\n");
            return false;
         }
         
         char AutoFileName[MaxPathLength];
         uint16_t CharNum = 0;
         char NextChar = 1;
         
         while (NextChar)
         {
            if(AutoLaunchFile.available()) NextChar = AutoLaunchFile.read();
            else NextChar = 0;
            
            if (NextChar=='\r' || NextChar=='\n' || CharNum == MaxPathLength-1) NextChar = 0;           
            
            AutoFileName[CharNum++]=NextChar;
         }
         AutoLaunchFile.close();
         
         Printf_dbg("SD First line: %d chars \"%s\"\n", CharNum, AutoFileName); 
         
         if (CharNum<6) 
         {
            Printf_dbg("Filename too short\n");
            return false;
         }

         char * ptrAutoFileName = AutoFileName; //pointer to move past SD/USB/TR:
         RegMenuTypes SourceID = RegMenuTypeFromFileName(&ptrAutoFileName);
         
         Printf_dbg("SD Autolaunch %d \"%s\"\n", SourceID, ptrAutoFileName); 
         
         //check if file exists????????????
         
         RemoteLaunch(SourceID, ptrAutoFileName, true); //do CRT directly 
         return true;
      }  //SD init
      else Printf_dbg("SDFullInit fail\n");
   }  //SD presence
   else Printf_dbg("No SD detected\n");

   return false;
}


FLASHMEM void SpecialBtn_AutoLaunch(bool Up_nDn)
{
   if (!Up_nDn) //button pressed down
   {
      EEPRemoteLaunch(eepAdAutolaunchName);
      Printf_dbg("SpecialBtn_AutoLaunch\n");
   }
}

FLASHMEM void SpecialBtn_Pause(bool Up_nDn)
{
   if (!Up_nDn) //button pressed down
   {
      if ((isFrozen = !isFrozen))
      {
         DMA_State = DMA_S_StartAsynch; 
         //led will flash on/off
      }
      else 
      {
         DMA_State = DMA_S_StartDisable;
         SetLEDOn;
      }
      Printf_dbg("SpecialBtn_Pause\n");
   }
}

FLASHMEM void SpecialBtn_TRMenu(bool Up_nDn)
{
   if (!Up_nDn) //button pressed down
   {
      BtnPressed = true;
      Printf_dbg("SpecialBtn_TRMenu\n");
   }
}

FLASHMEM void SpecialBtn_RebootTR(bool Up_nDn)
{
   if (!Up_nDn) //button pressed down
   {
      RebootTR();
      Printf_dbg("SpecialBtn_RebootTR\n");
   }
}


