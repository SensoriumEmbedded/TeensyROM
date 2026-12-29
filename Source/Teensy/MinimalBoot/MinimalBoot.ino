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


#include <SD.h>
#include <EEPROM.h>
#include "Min_TeensyROM.h"
#include "Common/Common_Defs.h"
#include "Common/Menu_Regs.h"
#include "Common/DriveDirLoad.h"
#include "Common/IOHandlers.h"
#include "Common/MachineDetect.h"
#ifdef VM_EXTENSIONS_ENABLED
#include "Common/VMFail.h"
#endif

//Same USB type as the main image, so both present one USB device (Min_UsbNames.c).
//   Here, not in Common/: the extension image builds from this folder without this file, USB off.
//   USB_MIDI_SERIAL_KEYBOARD: the same plus a keyboard (tools/lib/usb-keyboard.mjs)
#if !defined(USB_MIDI_SERIAL) && !defined(USB_MIDI_SERIAL_KEYBOARD)
   #error MinimalBoot requires Tools > USB Type: "Serial + MIDI", or USB_MIDI_SERIAL_KEYBOARD (tools/build-firmware.mjs), the same as the main TeensyROM image
#endif

uint8_t RAM_Image[RAM_ImageSize]; //Main RAM1 file storage buffer
volatile uint8_t BtnPressed = false; 
volatile uint8_t EmulateVicCycles = false;
uint8_t CurrentIOHandler = IOH_None;
StructMenuItem DriveDirMenu;
char DriveDirPath[MaxPathLength];
uint16_t LOROM_Mask, HIROM_Mask;
Stream *CmdChannel  = &Serial;

#ifdef FeatTCPListen
   #include "Common/NativeEthernet/src/NativeEthernet.h"  // vendored, not the Teensyduino copy
   EthernetServer tcpServer(2112); // We will assume control on port 2112
   EthernetClient tcpClient; 
   bool TCPListen = false;
#endif

#include "Common/ISRs.c"
extern "C" uint32_t set_arm_clock(uint32_t frequency);
extern float tempmonGetTemp(void);

void setup() 
{
   set_arm_clock(816000000);  //slight overclocking, no cooling required
   
   SetLEDOn;  //On for minimal build, off for main init, then on at end of main init
#ifdef VM_EXTENSIONS_ENABLED
   // Validity only. Printing is what clears the report, and USB has not
   // enumerated this early, so the main image prints it once it can be read.
   VmFail::promoteFault((bool)CrashReport);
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
   //leaving this as isrButton (go to main menu) because isrExtResetDetect leaves it in an odd state from here
   attachInterrupt( digitalPinToInterrupt(BiDir_Reset_PIN), isrButton, FALLING );
#endif   
   SetResetAssert; //assert reset until main loop()
   //Only now, because this waits .75 S, or 2 S with a PC connected. A TR+ doesn't hold reset until the line
   //  above, and an Ultimate 64 that has started looking for its SIDs by then gets cut short.
   Serial.begin(115200);

#ifdef Fab04_SpecialButton
   pinMode(Special_Btn_In_PIN, INPUT_PULLUP);
   //attachInterrupt( digitalPinToInterrupt(Special_Btn_In_PIN), isrSpecial, CHANGE );
#else
#ifdef DbgSignalSenseReset
   pinMode(DotClk_Debug_PIN, INPUT_PULLUP);  //use Dot_Clk input as reset sense input
   //?  attachInterrupt( digitalPinToInterrupt(DotClk_Debug_PIN), isrButton, FALLING );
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
  
   //end of IO init: mostly identical to Teensy.ino setup()
   
  
#ifdef Dbg_TestMin
   //write a game path to execute
   //EEPwriteStr(eepAdCrtBootName, "/OneLoad v5/Main- MagicDesk CRTs/Auriga.crt");
   //EEPwriteStr(eepAdCrtBootName, "/validation/FileSize/802k Briley Witch Chronicles 2 v1.0.3.crt");
   //EEPwriteStr(eepAdCrtBootName, "/validation/FileSize/770k Where in USA is Carmen Sandiego [EasyFlash].crt");  //PAL only

   //very large, for testing swaps:
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/tools/Digi Player Demo (2012-06-17)(Onslaught)[EasyFlash 2012-06-17].crt");
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/tools/Multi Easy (2013-04-11)(Lord Crass)[EasyFlash].crt");                                                                                                                                       //  Swaps?   performance
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/commercial_20XX_releases/A_Pig_Quest_1.02_ef.crt");                            //  some     no fails observed
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/commercial_20XX_releases/A Pig Quest +2 {EasyFlash}[EX].crt");             //not on SD!
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/commercial_20XX_releases/a_pig_quest_v102_+9_[trex].crt");               //not on SD!
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/oneload64v4/Extras/OtherCRTs/Turrican & Turrican II [EasyFlash].crt"); 
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/oneload64v4/AlternativeFormats/EasyFlash/OneLoad64-Vol#5.crt"); 
   //EEPwriteStr(eepAdCrtBootName, "/validation/FileSize/882k Maniac Mansion & Zak McKracken [EasyFlash].crt");
   //EEPwriteStr(eepAdCrtBootName, "/validation/FileSize/882k Last Ninja 1 + 2, The [EasyFlash].crt");

   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/ezf 48Khz_hifi_Elvis_Costello_[EASYFLASH].crt");   //good test of all banks, *does not* click during swaps at the end
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/Other-Large/hf_audio_playback_01.crt"); //good test of all banks, clicks during swaps at the end
   //EEPwriteStr(eepAdCrtBootName, "/validation/FileSize/954k Eye of the Beholder - v1.00 [EasyFlash].crt");        //swaps quickly during play                            //   Lots!
   //EEPwriteStr(eepAdCrtBootName, "/validation/crts/32_EasyFlash/Other-Large/svc64_update2.crt");  //SNK vs CAPCOM,  swaps quickly during play                                //   Lots!
   //EEPwriteStr(eepAdCrtBootName, "/svc64_md2.crt");  
   //EEPwriteStr(eepAdCrtBootName, "/validation/FileSize/Very Large CRTs/svc64_md2.crt");  //SNK vs CAPCOM Strong Edition: Magic Desk 2
   EEPwriteStr(eepAdCrtBootName, "/validation/FileSize/Very Large CRTs/SNKvsCap/svc64_stronger.crt");  //SNK vs CAPCOM Strong Edition: Magic Desk 2
 
   EEPROM.write(eepAdMinBootInd, MinBootInd_ExecuteMin);
#endif  
   
   if (EEPROM.read(eepAdMinBootInd) != MinBootInd_ExecuteMin || ReadButton==0) runMainTRApp(); //jump to main app if not booting a CRT
   
   uint32_t MagNumRead;
   EEPROM.get(eepAdMagicNum, MagNumRead);
   if (MagNumRead != eepMagicNum) runMainTRApp(); //jump to main app if EEP not initialized/matching main

#ifdef VM_EXTENSIONS_ENABLED
   char vmMarker[5]{};
   EEPreadNBuf(eepAdCrtBootName, (uint8_t*)vmMarker, 4);
   if (!strcmp(vmMarker, VM_HOST_MARKER)) {
      // Consume the request before entering the other image. Reset, load
      // failure and the menu button all return to the menu without autolaunch.
      EEPROM.write(eepAdMinBootInd, MinBootInd_FromMin);
      delay(10);
      // Claim the failure record before handing over. If the extension image
      // faults before it reaches its own first checkpoint, this is what the
      // main image finds, and "image did not start" is the right answer.
      VmFail::set(VmFail::Entered);
      runVMApp();
      runMainTRApp_FromMin(); // Missing/invalid extension image: recover to stock menu.
      return;
   }
#endif
   
   //we have a crt to load in minimal mode, proceed....
   
   EEPROM.write(eepAdMinBootInd, MinBootInd_SkipMin); //clear the boot flag for next boot default, in case power is lost

   //C64 held in reset since SetResetAssert above.  Only nS_MaxAdj matters here: this image does no
   //  DMA transfers, so it never needs C64/C128.  Timed here rather than handed over by the main image.
   if (TimeVideoStdAtBoot() != 0xff) SetVideoStdDMATiming(MeasuredVidStd);

#ifdef FeatTCPListen
   if (EEPROM.read(eepAdPwrUpDefaults2) & rpud2TRTCPListen) 
   { //Init Ethernet to to listen for TCP packets  Dynamically allocates ~100k of RAM2
      TCPListen = EthernetInit(); //turn off if failed init
   }
#endif

   char *CrtBootNamePath = (char*)malloc(MaxPathLength);
   EEPreadNBuf(eepAdCrtBootName, (uint8_t*)CrtBootNamePath, MaxPathLength); //load the source/path/name from EEPROM
   CrtBootNamePath[MaxPathLength-1] = 0; //older main images could write this slot unterminated
   Serial.printf("Sel CRT: %s\n", CrtBootNamePath);

   //SetUpMainMenuROM();
   //SetGameDeassert;
   //SetExROMAssert; //emulate 8k cart ROM
   LOROM_Image = NULL; //TeensyROMC64_bin;
   HIROM_Image = NULL;
   LOROM_Mask = HIROM_Mask = 0x1fff;
   EmulateVicCycles = false;
   FreeCrtChips();
   
   strcpy(DriveDirPath, "/");
   SD.begin(BUILTIN_SDCARD); // refresh, takes 3 seconds for fail/unpopulated, 20-200mS populated

   BigBuf = (uint32_t*)malloc(BigBufSize*sizeof(uint32_t));
   Serial.printf("\n%s *minimal* is on-line\n", strVersionNumber);
   Serial.printf(" %luMHz  %.1fC\n FW: %s, %s\n", (F_CPU_ACTUAL/1000000), tempmonGetTemp(), __DATE__, __TIME__);
   Serial.printf(" PHI2 timed: %s\n", MeasuredVidStd == 0xff ? "not clocking, PAL default" : MeasuredVidStd ? "NTSC" : "PAL");
   
#ifdef Dbg_TestMin
   //calc/show free RAM space for CRT:
   uint32_t CrtMax = (RAM_ImageSize & 0xffffe000)/1024; //round down to k bytes rounded to nearest 8k
   Serial.printf(" RAM1    Buffer: %luK (%lu blks)\n", CrtMax, CrtMax/8);   
   Serial.printf(" RAM1 Swap Blks: %luK (%lu blks)\n", Num8kSwapBuffers*8, Num8kSwapBuffers);
   uint8_t NumChips = RAM2blocks();
   //Serial.printf("RAM2 Blks: %luK (%lu blks)\n", NumChips*8, NumChips);
   NumChips = RAM2blocks()-1; //do it again, sometimes get one more, minus one to match reality, not clear why
   Serial.printf(" RAM2      Blks: %luK (%lu blks)\n", NumChips*8, NumChips);
   CrtMax += NumChips*8+Num8kSwapBuffers*8;
   Serial.printf(" %luk max RAM for CRT w/o swaps\n", (uint32_t)(CrtMax*1.004));  //larger File size due to header info.
#endif

   // assuming it's a .crt file, and present on SD drive (verified in main image)
   LoadCRT(CrtBootNamePath);
   if (!doReset) 
   {
      Serial.print("CRT not loaded, Abort!\n");
      runMainTRApp_FromMin(); //didn't load right if not calling for reset
   }
   BtnPressed = !ReadButton; //set to current state, could have false triggered from Reset signal on Fab04_
} 
     
void loop()
{
   FollowVideoStd(); //a C64U switches standard after the reset is released, and can switch live
   while (usb_midi_read_message()); //discard host->TR MIDI so the endpoint doesn't stall while a cart runs in Min

   if (BtnPressed)
   {
      //Serial.print("Button detected (minimal)\n");
#ifdef Dbg_TestMin
      RebootTR();  //button does a restart in test min mode
#else
      runMainTRApp_FromMin(); 
#endif       
   }
   
   if (doReset)
   {
      SetResetAssert; 
      Serial.println("Resetting C64"); 
      Serial.flush();
      delay(50); 
      
#ifdef Fab04_BiDirReset
      SetResetInput;
      delay(50);  //debounce
#else      
      SetResetDeassert;
#endif      
      doReset=false;
      BtnPressed = false;
      Phi2ResetReleased(); //re-time PHI2 in a burst: a C64U applies a saved NTSC setting only now

#ifdef DbgSignalSenseReset
      attachInterrupt( digitalPinToInterrupt(DotClk_Debug_PIN), isrButton, FALLING );
#endif
   }
  
   if (Serial.available()) ServiceSerial(&Serial);
   
#ifdef FeatTCPListen
   if (TCPListen)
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


void EEPwriteNBuf(uint16_t addr, const uint8_t* buf, uint8_t len)
{
   while (len--) EEPROM.write(addr+len, buf[len]);    
}

void EEPwriteStr(uint16_t addr, const char* buf)
{
   EEPwriteNBuf(addr, (uint8_t*)buf, strlen(buf)+1); //include terminator    
}

void EEPreadNBuf(uint16_t addr, uint8_t* buf, uint16_t len)
{
   while (len--) buf[len] = EEPROM.read(addr+len);   
}

void EEPreadStr(uint16_t addr, char* buf)
{
   uint16_t CharNum = 0;
   
   do
   {
      buf[CharNum] = EEPROM.read(addr+CharNum); 
   } while (buf[CharNum++] !=0); //end on termination, but include it in buffer
}


void LoadCRT( const char *FileNamePath)
{
   //Launch (emulate) .crt file

   ///IO1[rWRegCurrMenuWAIT] = rmtSD;
   SD.begin(BUILTIN_SDCARD); // refresh, takes 3 seconds for fail/unpopulated, 20-200mS populated
   
   //set path & filename
   strcpy(DriveDirPath, FileNamePath);
   char* ptrFilename = strrchr(DriveDirPath, '/'); //pointer file name, find last slash
   if (ptrFilename == NULL) 
   {  //no path:
      strcpy(DriveDirPath, "/");
      ptrFilename = (char*)FileNamePath; 
   }
   else
   {  //separate path/filename
      *ptrFilename = 0; //terminate DriveDirPath
      ptrFilename++; //inc to point to filename
   }
   
   DriveDirMenu.Name = ptrFilename;
   DriveDirMenu.ItemType = rtFileCrt; //Assoc_Ext_ItemType(DriveDirMenu[0].Name);
     
   HandleExecution();
}

//from IOH_TeensyROM.c :
FLASHMEM uint8_t RAM2blocks()
{  //see how many 8k banks will fit in RAM2
   char *ptrChip[70]; //64 8k blocks would be 512k (size of RAM2)
   uint8_t ChipNum = 0;
   while(1)
   {
      ptrChip[ChipNum] = (char *)malloc(8192);
      if (ptrChip[ChipNum] == NULL) break;
      ChipNum++;
   } 
   for(uint8_t Cnt=0; Cnt < ChipNum; Cnt++) free(ptrChip[Cnt]);
   //Serial.printf("Created/freed %d  8k blocks (%dk total) in RAM2\n", ChipNum, ChipNum*8);
   return ChipNum;
}
