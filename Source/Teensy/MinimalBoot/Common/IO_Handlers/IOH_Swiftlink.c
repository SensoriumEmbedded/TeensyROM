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


//Network, 6551 ACIA interface emulation
//with AT Command sub-system and Internet Browser


void IO1Hndlr_SwiftLink(uint8_t Address, bool R_Wn);  
void PollingHndlr_SwiftLink();                           
void InitHndlr_SwiftLink();                           
void InitHndlr_SwiftLinkLite();
void CycleHndlr_SwiftLink(bool R_Wn);                           

stcIOHandlers IOHndlr_SwiftLink =
{
  "Swift-Turbo/Modem",      //Name of handler (IOHNameLength max)
  &InitHndlr_SwiftLink,     //Called once at handler startup
  &IO1Hndlr_SwiftLink,      //IO1 R/W handler
  NULL,                     //IO2 R/W handler
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_SwiftLink,  //Polled in main routine
  &CycleHndlr_SwiftLink,    //called at the end of EVERY c64 cycle
};

//The same modem with no browser and a one-block Rx queue, for the RAM2 that leaves free
stcIOHandlers IOHndlr_SwiftLinkLite =
{
  "Swift-Turbo Lite",       //Name of handler (IOHNameLength max)
  &InitHndlr_SwiftLinkLite, //Called once at handler startup
  &IO1Hndlr_SwiftLink,      //IO1 R/W handler
  NULL,                     //IO2 R/W handler
  NULL,                     //ROML Read handler, in addition to any ROM data sent
  NULL,                     //ROMH Read handler, in addition to any ROM data sent
  &PollingHndlr_SwiftLink,  //Polled in main routine
  &CycleHndlr_SwiftLink,    //called at the end of EVERY c64 cycle
};


#define NumPageLinkBuffs    99
#define NumPrevURLQueues     8
#define MaxURLHostSize     100
#define MaxURLPathSize     300
#define MaxTagSize         300
#define TxMsgMaxSize       128    //DL path saved in EEPROM is tied to this
#define eepBMTitleSize      75    //max chars in bookmark title
#define eepBMURLSize       225    //Max Chars in bookmark URL path
#define eepNumBookmarks      5    //Num Bookmarks saved
#define eepAdBMTitle(BMNum) (eepAdBookmarks+(BMNum)*(eepBMTitleSize+eepBMURLSize)) //EEPROM addr of bookmark title, BMNum zero based
#define eepAdBMURL(BMNum)   (eepAdBMTitle(BMNum)+eepBMTitleSize)                    //EEPROM addr of bookmark URL
#define BytesPerDot        (25*1024) //dot every 25k when downloading
#define RxQueueNumBlocks    40      //Swift-Turbo/Modem: holds a web page while the user reads it
#define RxQueueLiteBlocks    1      //Swift-Turbo Lite
#define RxQueueBlockSize   (1024*8) // 40*8k=320k
#define NMITimeoutuS      7000    //DbgMsgs_SW only: if Rx data reg not read within this time from NMI assert, deassert NMI anyway.  7000uS is just under 1200 baud to read status reg
#define Drive_USB            1
#define Drive_SD             2

//FrogFind filter/search server (http only), used by the browser and the default bookmarks
#define FrogFindHost        "frogfind.de"
#define FrogFindOldHost     "frogfind.com"      //retired, still in older EEPROM bookmarks; MigrateFrogFindBookmarks rewrites them
#define FrogFindReadPath    "/read.php"
#define FrogFindLang        "lg=en-us"          //frogfind.de defaults to German without it
#define FrogFindReadQuery   "?" FrogFindLang "&a="  //+ target URL
#define FrogFindSearchQuery "?" FrogFindLang "&q="  //+ encoded search term
#define BrowserUserAgent    "TeensyROM/" TRVersion  //frogfind.de answers 403 to requests without a User-Agent

// 6551 ACIA interface emulation
//register locations (IO1, DExx)
#define IORegSwiftData     0x00   // Swift Emulation Data Reg
#define IORegSwiftStatus   0x01   // Swift Emulation Status Reg
#define IORegSwiftCommand  0x02   // Swift Emulation Command Reg
#define IORegSwiftControl  0x03   // Swift Emulation Control Reg
#define IORegEnhancedSpeed 0x07   // Turbo232 Enhanced-Speed Reg

//status reg flags (SwiftRegStatus)
#define SwiftStatusIRQ     0b10000000  // high if ACIA caused interrupt;
#define SwiftStatusDCD     0b01000000  // reflects state of DCD line
#define SwiftStatusDSR     0b00100000  // reflects state of DSR line
#define SwiftStatusTxEmpty 0b00010000  // high if xmit-data register is empty
#define SwiftStatusRxFull  0b00001000  // high if receive-data register full/loaded
#define SwiftStatusErrOver 0b00000100  // high if overrun error
#define SwiftStatusErrFram 0b00000010  // high if framing error
#define SwiftStatusErrPar  0b00000001  // high if parity error
#define SwiftStatusDefault (SwiftStatusTxEmpty|SwiftStatusDCD)   // default/power-up/reset value

//command reg flags (SwiftRegCommand)
#define SwiftCmndRxIRQDis  0b00000010 // low to enable Rx IRQ, high to disable
#define SwiftCmndRTSTxMask 0b00001100 // RTS and Transmitter Ctl Mask
#define SwiftCmndRTSTxRdy  0b00001000 // RTS and Transmitter Ctl Ready/enabled
#define SwiftCmndRTSTxIRQ  0b00000100 // Transmitter IRQ enabled
#define SwiftCmndDefault   0b11100000 // Default command reg state

//Control Reg baud rate settings (set via SwiftRegControl)
enum enBaudRates
{
   Baud_Enhanced = 0,
   Baud_100         ,
   Baud_150         ,
   Baud_219         ,
   Baud_269         ,
   Baud_300         , 
   Baud_600         ,
   Baud_1200        ,
   Baud_2400        ,
   Baud_3600        ,
   Baud_4800        ,
   Baud_7200        ,
   Baud_9600        ,
   Baud_14400       ,
   Baud_19200       ,
   Baud_38400       , //15
   Baud_57600       ,
   Baud_115200      ,
   Baud_230400      ,
};

//PETSCII Colors/Special Symbols
#define PETSCIIpurple      0x9c
#define PETSCIIwhite       0x05
#define PETSCIIlightBlue   0x9a
#define PETSCIIyellow      0x9e
#define PETSCIIbrown       0x95
#define PETSCIIpink        0x96
#define PETSCIIlightGreen  0x99
#define PETSCIIgreen       0x1e
#define PETSCIIlightGrey   0x9b
#define PETSCIIdarkGrey    0x97
#define PETSCIIgrey        0x98
#define PETSCIIorange      0x81

#define PETSCIIreturn      0x0d
#define PETSCIIrvsOn       0x12
#define PETSCIIrvsOff      0x92
#define PETSCIIclearScreen 0x93
#define PETSCIIcursorUp    0x91
#define PETSCIIhorizBar    0x60
#define PETSCIIspace       0x20
#define PETSCIIhiLoChrSet  0x0e
#define PETSCIIupGfxChrSet 0x8e

#define RxQueueUsed ((RxQueueHead>=RxQueueTail)?(RxQueueHead-RxQueueTail):(RxQueueHead+RxQueueSize-RxQueueTail))
#define RxQueueClientRoom (RxQueueUsed < RxQueueSize-16) //client data stops short of full: the browser's <eoftag> has to fit behind it

struct stcURLParse
{
   char host[MaxURLHostSize];
   uint16_t port;
   char path[MaxURLPathSize];
   char postpath[MaxURLPathSize];
};

extern volatile uint32_t CycleCountdown;
extern volatile uint8_t BtnPressed;
extern void EEPreadNBuf(uint16_t addr, uint8_t* buf, uint16_t len);
extern void EEPwriteNBuf(uint16_t addr, const uint8_t* buf, uint16_t len);
extern void EEPwriteStr(uint16_t addr, const char* buf);
extern void EEPreadStr(uint16_t addr, char* buf);
extern void FreeDriveDirMenu();
extern void SetRandomSeed();
#ifdef Fab04_GlobalKernalReplace
extern volatile bool FnetLoopPoll; //Teensy.ino
#endif
extern uint32_t RAM2BytesFree();

uint8_t* RxQueue[RxQueueNumBlocks];  //circular queue to pipe data to the c64, divided into blocks for better malloc
char* TxMsg = NULL;  //to hold messages (AT/browser commands) when off line
char* PageLinkBuff[NumPageLinkBuffs]; //hold links from tags for user selection in browser
stcURLParse* PrevURLQueue[NumPrevURLQueues]; //For browse previous
char CurrPageTitle[eepBMTitleSize]; //keep current page title, could move to RAM2

uint8_t  PrevURLQueueNum;   //current/latest in the link history queue
uint8_t  UsedPageLinkBuffs;   //how many PageLinkBuff elements have been Used
uint32_t  RxQueueHead, RxQueueTail, TxMsgOffset;
uint32_t  RxQueueSize;       //bytes of RxQueue allocated by this start
bool SwiftLite;              //started as Swift-Turbo Lite: no browser buffers are allocated
bool Verbose, EchoOn, ConnectedToHost, BrowserMode, PagePaused, PrintingHyperlink;
uint32_t PageCharsReceived;
uint32_t NMIassertMicros;
volatile uint8_t SwiftTxBuf, SwiftRxBuf;
volatile uint8_t SwiftRegStatus, SwiftRegCommand, SwiftRegControl, TurboRegEnhancedSpeed;
uint8_t PlusCount;
uint32_t C64CycBetweenRx, LastTxMillis = millis();

//Tx bytes from the C64 are collected here and sent with one client.write() per burst (one TCP segment per byte before), and only as
//  much at a time as the stack has room for: client.write() busy-waits for send buffer space, which stalls the main loop until the
//  stack frees some (and for good when the stack is polled from the main loop). While this buffer is full the C64 sees Tx not empty.
//  Sent right away when nothing is in flight (Nagle's rule), otherwise collected until one of the limits below.
#define SwiftTxOutSize       256
#define SwiftTxOutIdleMicros 2000   //send once the C64 has sent nothing for this long,
#define SwiftTxOutMaxMicros  20000  //  or this long after the oldest byte waiting
uint8_t* SwiftTxOut = NULL; //allocated in InitHndlr_SwiftLink()
uint16_t SwiftTxOutLen = 0;
uint32_t SwiftTxOutFirstMicros, SwiftTxOutLastMicros;


// Browser mode: Buffer saved in ASCII from host, converted before sending out
//               Uses Send...Immediate  commands for direct output
// AT/regular:   Buffer saved in (usually) PETSCII from host
//               Uses Add...ToRxQueue for direct output

void ParseHTMLTag();
void ParseEntityReference();
void SetEthEEPDefaults();
void SendBrowserCommandsImmediate();
void SendASCIIStrImmediateLN(const char* CharsToSend);
void UnPausePage();
#include "Swift_RxQueue.c"
#include "Swift_ATcommands.c"
#include "Swift_Browser.c"

void SetBaud(uint8_t BaudNum)
{  //called from Phi IRQ, be quick
   const uint32_t ActualBaud[] =
   { //order matches enBaudRates
        2400, // (not used) Baud_Enhanced = 0 
         100, // Baud_100
         150, // Baud_150
         219, // Baud_219
         269, // Baud_269
         300, // Baud_300 
         600, // Baud_600
        1200, // Baud_1200 
        2400, // Baud_2400 
        3600, // Baud_3600 
        4800, // Baud_4800 
        7200, // Baud_7200 
        9600, // Baud_9600 
       14400, // Baud_14400
       19200, // Baud_19200
       38400, // Baud_38400 (15)
       57600, // Baud_57600  Turbo232 Enhanced
      115200, // Baud_115200 Turbo232 Enhanced
      230400, // Baud_230400 Turbo232 Enhanced
   };

   // https://rr.pokefinder.org/wiki/Turbo232_Swiftlink_Registers.txt
   // https://csbruce.com/cbm/ftp/reference/swiftlink.txt
   //
   // IORegSwiftControl($DE03)  SwiftRegControl:
   // +----------+---------------------------------------------------+
   // | Bit  7   |   Stop Bits: 1 = 2, 0 = 1 or 1.5                  |
   // | Bit  6-5 |   Words: 00 = 8 Bit       10 = 6 Bit              |
   // |          |          01 = 7 Bit       11 = 5 Bit              |
   // | Bit  4   |   Baud Rate Generator: 1 = Internal, 0 = External |
   // |   * Bits 7-4 ignored                                         |
   // | Bits 3-0 |                                                   |
   // | Baud Rate|      0000 = Enhanced ($DE07)  1000 =  2400 baud   |
   // |          |      0001 =   100 bd          1001 =  3600 baud   |
   // |          |      0010 =   150 bd          1010 =  4800 baud   |
   // |          |      0011 =   219 bd          1011 =  7200 baud   |
   // |          |      0100 =   269 bd          1100 =  9600 baud   |
   // |          |      0101 =   300 bd          1101 = 14400 baud   |
   // |          |      0110 =   600 bd          1110 = 19200 baud   |
   // |          |      0111 =  1200 bd          1111 = 38400 baud   |
   // +----------+---------------------------------------------------+
   //
   // IORegEnhancedSpeed($DE07)  TurboRegEnhancedSpeed:
   // +----------+---------------------------------------------------+
   // | Bit  7-3 |   Unused                                          |
   // | Bit  2   |   Mode Bit (read only): 1 = Bits 0-3 of $DE03 are |
   // |          |   cleared and enhanced speed is enabled           |
   // | Bits 1-0 |   Enhanced Baud Rate (read only if Mode Bit = 0): |
   // |          |              00 = 230400 Bd       10 = 57600 Bd   |
   // |          |              01 = 115200 Bd                       |
   // |          |              11 = reserved for future expansions  |
   // +----------+---------------------------------------------------+
   
   //Printf_dbg_sw("BaudNum: $%02x, Cont: $%02x, Enh: $%02x\n", BaudNum, SwiftRegControl, TurboRegEnhancedSpeed);
   
   if (BaudNum == Baud_Enhanced) // 0: Enhanced Speed Enabled
   {
      uint8_t EnhBaudNum = (TurboRegEnhancedSpeed & 3);
      if (EnhBaudNum == 3)
      {
         Printf_dbg_sw("reserved baud, not set\n");
         return;
      }
      BaudNum = Baud_230400 - EnhBaudNum; //point to enhanced speed
   }

   //Sets the rate of NMI assertion on Rx  TR->C64
   //basing cycle count off of PAL, NTSC will be ~3.8% faster
   C64CycBetweenRx = 985250*8/ActualBaud[BaudNum];
   Printf_dbg_sw("baud set: %dbps, %d Cycles\n", ActualBaud[BaudNum], C64CycBetweenRx); 
}

void FreeSwiftlinkBuffs()
{
   for(uint8_t cnt=0; cnt<NumPageLinkBuffs; cnt++) {free(PageLinkBuff[cnt]); PageLinkBuff[cnt]=NULL;}
   for(uint8_t cnt=0; cnt<NumPrevURLQueues; cnt++) {free(PrevURLQueue[cnt]); PrevURLQueue[cnt]=NULL;}
   for(uint8_t cnt=0; cnt<RxQueueNumBlocks; cnt++) {free(RxQueue[cnt]); RxQueue[cnt]=NULL;}
   free(TxMsg); TxMsg = NULL;   
   free(SwiftTxOut); SwiftTxOut = NULL;
}

FLASHMEM bool ForceEthernetInit(void (*MsgOut)(const char *))
{
   uint32_t beginWait = millis();
   uint8_t  mac[6];
   bool retval = true;
   //MsgOut("Ethernet init");
   
   EEPreadNBuf(eepAdMyMAC, mac, 6);
   uint16_t DHCPTimeout;  // bounds the static-IP link wait too
   EEPROM.get(eepAdDHCPTimeout, DHCPTimeout);

   if (EEPROM.read(eepAdDHCPEnabled))
   {
      MsgOut("Ethernet init via DHCP");

      uint16_t DHCPRespTO;
      EEPROM.get(eepAdDHCPRespTO, DHCPRespTO);
      if (Ethernet.begin(mac, DHCPTimeout, DHCPRespTO) == 0)
      {
         MsgOut(" *Failed!*");
         // Check for Ethernet hardware present
         if (Ethernet.hardwareStatus() == EthernetNoHardware) MsgOut("Ethernet HW was not found.");
         else if (Ethernet.linkStatus() == LinkOFF) MsgOut("Ethernet cable is not connected.");   
         retval = false;
      }
      else
      {
         MsgOut(" Complete.");
      }
   }
   else
   {
      MsgOut("Ethernet init using Static IP");
      uint32_t ip, dns, gateway, subnetmask;
      EEPROM.get(eepAdMyIP, ip);
      EEPROM.get(eepAdDNSIP, dns);
      EEPROM.get(eepAdGtwyIP, gateway);
      EEPROM.get(eepAdMaskIP, subnetmask);
      if (Ethernet.begin(mac, ip, dns, gateway, subnetmask, DHCPTimeout) == 0)
      {
         MsgOut(" *Failed!*");
         if (Ethernet.linkStatus() == LinkOFF) MsgOut("Ethernet cable is not connected.");
         retval = false;
      }
   }
   
   char msg[40];
   sprintf(msg, " Took %lu mS", (millis() - beginWait));
   MsgOut(msg);
   IPAddress ip = Ethernet.localIP();
   sprintf(msg, " IP Addr: %d.%d.%d.%d\r\n", ip[0], ip[1], ip[2], ip[3]);

   MsgOut(msg);
   return retval;
}
 
FLASHMEM bool EthernetInit(void (*MsgOut)(const char *))
{
   if (Ethernet.linkStatus() == LinkON)
   {
      MsgOut("Ethernet connected");
      return true;
   }
   
   return ForceEthernetInit(MsgOut);
}
 
FLASHMEM void SetEthEEPDefaults()
{
   EEPROM.write(eepAdDHCPEnabled, 1); //DHCP enabled
   uint8_t buf[6]={0xBE, 0x0C, 0x64, 0xC0, 0xFF, 0xEE};
   EEPwriteNBuf(eepAdMyMAC, buf, 6);
   EEPROM.put(eepAdMyIP       , (uint32_t)IPAddress(192,168,1,10));
   EEPROM.put(eepAdDNSIP      , (uint32_t)IPAddress(192,168,1,1));
   EEPROM.put(eepAdGtwyIP     , (uint32_t)IPAddress(192,168,1,1));
   EEPROM.put(eepAdMaskIP     , (uint32_t)IPAddress(255,255,255,0));
   EEPROM.put(eepAdDHCPTimeout, (uint16_t)15000);
   EEPROM.put(eepAdDHCPRespTO , (uint16_t)4000);  
   EEPROM.write(eepAdDLPathSD_USB, Drive_SD); //default to root of SD card
   EEPwriteStr(eepAdDLPath, "/"); 

   const char * DefBookmarks[eepNumBookmarks][2] =
   {
      "TinyWeb64 @ Sensorium",              "http://sensoriumembedded.com/tinyweb64/",
      "Digitalman TeensyROM Demo",          "http://digitalman.azurewebsites.net/",
      "CBC Lite News (filtered)",           "http://" FrogFindHost FrogFindReadPath FrogFindReadQuery "http://www.cbc.ca/lite/news",
      "textfiles.com",                      "http://textfiles.com/directory.html",
      "legiblenews.com (filtered)",         "http://" FrogFindHost FrogFindReadPath FrogFindReadQuery "http://legiblenews.com/",
   };
   
   for (uint8_t BMNum=0; BMNum<eepNumBookmarks; BMNum++)
   {
      EEPwriteStr(eepAdBMTitle(BMNum),DefBookmarks[BMNum][0]);
      EEPwriteStr(eepAdBMURL(BMNum),DefBookmarks[BMNum][1]);
   }
}

void ResetSwiftLink()
{
   //Called from IO handler, be quick!
   //Reset Swiftlink only, not "modem"

   SwiftRegStatus = SwiftStatusDefault;
   SwiftRegCommand = SwiftCmndDefault;
   TurboRegEnhancedSpeed = 3; //default to reserved/not set
   SwiftRegControl = Baud_2400;
   SetBaud(Baud_2400);
   CycleCountdown=0;
   NMIassertMicros = 0;
}

//_____________________________________Handlers_____________________________________________________

FLASHMEM void InitSwiftLink(bool Lite)
{
   uint8_t QueueBlocks = Lite ? RxQueueLiteBlocks : RxQueueNumBlocks;

   SwiftLite = Lite;
   RxQueueSize = QueueBlocks * RxQueueBlockSize;
   ResetSwiftLink();
   
   if(client.connected()) ClearClientStop();  //clear receive buffer and drop any current client connection   
   PrevURLQueueNum = 0;
   PlusCount=0;
   ConnectedToHost = false;
   BrowserMode = false;
   EchoOn = true;
   Verbose = true;
   DumpQueueUnPausePage(); // UsedPageLinkBuffs = 0; PageCharsReceived = 0; PagePaused = false; RxQueueHead = RxQueueTail =0
   TxMsgOffset =0;
   PrintingHyperlink = false;   
   PlusCount=0;
   SwiftTxOutLen = 0;
   
   FreeDriveDirMenu(); //clear out drive menu to make space in RAM2
   // RAM2 usage as of 11/7/23:
   //    Queues/link buffs (below): 320k+128+29k+5.5k= ~355k total
   //    RAM2 free w/ ethernet loaded & drive menu cleared: 392k (though will show less if fragmented)
   //    RAM2 free w/ ethernet loaded & drive menu cleared:  396K  44k after buff malloc
   //    Swift-Turbo Lite: 8k queue, TxMsg and SwiftTxOut only

   Printf_dbg_sw("RAM2 Bytes Free: %lu (%luK)\n", RAM2BytesFree(), RAM2BytesFree()/1024);
 
   for(uint8_t cnt=0; cnt<QueueBlocks; cnt++)
   {
      RxQueue[cnt] = (uint8_t*)malloc(RxQueueBlockSize);
      if(RxQueue[cnt] == NULL) Serial.println("OOM RxQ");
   }
   TxMsg = (char*)malloc(TxMsgMaxSize);
   if(TxMsg == NULL) Serial.println("OOM TxQ");
   SwiftTxOut = (uint8_t*)malloc(SwiftTxOutSize);
   if(SwiftTxOut == NULL) Serial.println("OOM SwiftTxOut");
   
   if (!Lite)
   {
      for(uint8_t cnt=0; cnt<NumPageLinkBuffs; cnt++)
      {
         PageLinkBuff[cnt] = (char*)malloc(MaxTagSize);
         if(PageLinkBuff[cnt] == NULL) Serial.println("OOM PageLinkBuff");
      }
   }
   
   Printf_dbg_sw("RAM2 post-SW malloc: %lu (%luK)\n", RAM2BytesFree(), RAM2BytesFree()/1024);

   if (!Lite)
   {
      for(uint8_t cnt=0; cnt<NumPrevURLQueues; cnt++)
      {
         PrevURLQueue[cnt] = (stcURLParse*)malloc(sizeof(stcURLParse));
         if(PrevURLQueue[cnt] == NULL) Serial.println("OOM PrevURLQueue");
         PrevURLQueue[cnt]->path[0] = 0;
         PrevURLQueue[cnt]->postpath[0] = 0;
         PrevURLQueue[cnt]->host[0] = 0;
         PrevURLQueue[cnt]->port = 80;
      }
      strcpy(CurrPageTitle, "None");
      MigrateFrogFindBookmarks();
   }
   SetRandomSeed();
   nfcState |= nfcStateBitPaused; //Pause NFC for time critical routine
}

FLASHMEM void InitHndlr_SwiftLink()
{
   InitSwiftLink(false);
}

FLASHMEM void InitHndlr_SwiftLinkLite()
{
   InitSwiftLink(true);
}

void IO1Hndlr_SwiftLink(uint8_t Address, bool R_Wn)
{
   uint8_t Data;
   
   if (R_Wn) //IO1 Read  -------------------------------------------------
   {
      switch(Address)
      {
         case IORegSwiftData:   
            DataPortWriteWaitLog(SwiftRxBuf);
            //SetNMIDeassert;
            //SwiftRegStatus &= ~(SwiftStatusRxFull | SwiftStatusIRQ); //no longer full, IRQ de-asserted
            SwiftRegStatus &= ~SwiftStatusRxFull; //no longer full
            break;
         case IORegSwiftStatus:  
            DataPortWriteWaitLog(SwiftRegStatus);
            SetNMIDeassert;
            SwiftRegStatus &= ~SwiftStatusIRQ; // IRQ de-asserted
            break;
         case IORegSwiftCommand:  
            DataPortWriteWaitLog(SwiftRegCommand);
            break;
         case IORegSwiftControl:
            DataPortWriteWaitLog(SwiftRegControl);
            break;
         case IORegEnhancedSpeed:
            TurboRegEnhancedSpeed = (TurboRegEnhancedSpeed & 0xfb) | ((SwiftRegControl & 0x0f)==0 ? 4:0); //bit 2: Read only
            DataPortWriteWaitLog(TurboRegEnhancedSpeed);
            break;
      }
   }
   else  // IO1 write    -------------------------------------------------
   {
      Data = DataPortWaitRead();
      switch(Address)
      {
         case IORegSwiftData:  
            //add to input buffer
            SwiftTxBuf=Data;
            SwiftRegStatus &= ~SwiftStatusTxEmpty; //Flag full until Tx processed
            break;
         case IORegSwiftStatus:  
            //Write to status reg is a programmed reset
            ResetSwiftLink();
            break;
         case IORegSwiftCommand:  
            SwiftRegCommand = Data;
            //check if change requires asserting an interrupt:
            //if ((SwiftRegStatus & SwiftStatusRxFull) && \       //There's an Rx byte waiting
            //    (SwiftRegStatus & SwiftStatusIRQ) == 0 && \     // IRQ(NMI) not currently asserted
            //    (SwiftRegCommand & SwiftCmndRxIRQDis) == 0 && \ // IRQ is enabled
            //    (SwiftRegCommand & SwiftCmndRTSTxMask) == SwiftCmndRTSTxRdy ) //RTS (flow control) is ready
            //combined:
            //  If there's an Rx byte waiting & IRQ(NMI) not currently asserted &
            //     IRQ is enabled & RTS (flow control) is ready
            if ( (SwiftRegStatus & (SwiftStatusRxFull | SwiftStatusIRQ)) == SwiftStatusRxFull && \
                (SwiftRegCommand & (SwiftCmndRxIRQDis | SwiftCmndRTSTxMask)) == SwiftCmndRTSTxRdy ) 
            {  
               CycleCountdown = C64CycBetweenRx;
               SwiftRegStatus |= SwiftStatusIRQ;
               SetNMIAssert;
               NMIassertMicros = micros();
            }
            break;
         case IORegSwiftControl:
            SwiftRegControl = Data;
            //Confirm setting 8N1?
            SetBaud(SwiftRegControl & 0x0f);
            break;
         case IORegEnhancedSpeed:  // Turbo232 Enhanced-Speed Reg
            TurboRegEnhancedSpeed = Data;     
            Printf_dbg_sw("EnhW:(%02x) ", TurboRegEnhancedSpeed);            
            SetBaud(SwiftRegControl & 0x0f);
            break;
      }
      TraceLogAddValidData(Data);
   }
}

void SendSwiftTxOut()
{  //send what the stack has room for now (never more: client.write() would wait for the rest), the rest on a later poll
   if (!client.connected())
   {
      SwiftTxOutLen = 0; //connection gone
      return;
   }
   int Room = client.availableForWrite();
   if (Room <= 0) return;
   uint16_t Sent = client.write(SwiftTxOut, (Room < SwiftTxOutLen) ? Room : SwiftTxOutLen);
   if (Sent == 0) return;
   SwiftTxOutLen -= Sent;
   memmove(SwiftTxOut, SwiftTxOut + Sent, SwiftTxOutLen);
}

void PollingHndlr_SwiftLink()
{
   //detect connection change
   if (ConnectedToHost != client.connected())
   {
      ConnectedToHost = client.connected();
      SwiftTxOutLen = 0; //Tx bytes for the old connection must not reach a new one
      //After a reset the client can still hold data the receive loop below left waiting for room (a normal close reads as
      //  connected until it is all taken). It goes ahead of the end of the connection.
      if (BrowserMode)
      {
         if (!ConnectedToHost)
         {
            while (RxQueueClientRoom && client.available()) AddRawCharToRxQueue(client.read());
            while (client.available()) client.read(); //no room for the rest, and it can't follow the end of the page
            AddRawStrToRxQueue("<eoftag>");  //add special tag to catch when complete
         }
      }
      else
      {
         if (ConnectedToHost) 
         {  //new connection
            //AddToPETSCIIStrToRxQueueLN("connected to host");
            FlushRxQueue();
            SwiftRegStatus &= ~SwiftStatusDCD; //indicate connected after message complete
         }
         else 
         {  //connection lost
            do
            {
               while (RxQueueClientRoom && client.available()) AddRawCharToRxQueue(client.read());
               FlushRxQueue();
            } while (client.available());
            SwiftRegStatus |= SwiftStatusDCD; //indicate disconnected before sending message
            //AddToPETSCIIStrToRxQueueLN("not connected");
            SendATresponse(ATRC_NO_CARRIER); 
         }
      }
   }
   
   //if client data available, add to Rx Queue while it has room. The rest waits in the stack, whose closing window slows the sender;
   //  a byte taken with no room would be dropped.
   #ifdef DbgMsgs_SW
      if(RxQueueClientRoom && client.available())
      {
         uint32_t StartMicros = micros();
         uint16_t Cnt = 0;
         //Serial.printf("RxIn %d+", RxQueueUsed);
         while (RxQueueClientRoom && client.available())
         {
            AddRawCharToRxQueue(client.read());
            Cnt++;
         }
         
         //toggle LED after each new packet received
         static bool LEDstate = true;
         if ( (LEDstate = !LEDstate) ) SetLEDOff;
         else SetLEDOn;
         
         StartMicros = micros() - StartMicros;
         Serial.printf("Rx %d in %duS\n", Cnt, StartMicros);
         if (RxQueueUsed>3000) Serial.printf("Lrg RxQueue add: %d  total: %d\n", Cnt, RxQueueUsed);
      }
   #else
      while (RxQueueClientRoom && client.available()) AddRawCharToRxQueue(client.read());
   #endif
   
   //send collected Tx data to host when full, when the C64 pauses, when the oldest byte has waited long enough,
   //  or when nothing sent earlier is still unacknowledged (FNET_SOCKET_DEFAULT_SIZE: the socket size, never changed with Ethernet.setSocketSize())
   if (SwiftTxOutLen && (SwiftTxOutLen == SwiftTxOutSize ||
                         micros() - SwiftTxOutLastMicros >= SwiftTxOutIdleMicros ||
                         micros() - SwiftTxOutFirstMicros >= SwiftTxOutMaxMicros ||
                         client.availableForWrite() >= FNET_SOCKET_DEFAULT_SIZE)) SendSwiftTxOut();

   //if Tx data available, get it from C64 (while SwiftTxOut is full, Tx stays not empty: the C64 waits until the stack has taken some)
   if ((SwiftRegStatus & SwiftStatusTxEmpty) == 0 && SwiftTxOutLen < SwiftTxOutSize)
   {
      if (client.connected() && !BrowserMode) //send Tx data to host
      {
         //Printf_dbg_sw("send %02x: %c\n", SwiftTxBuf, SwiftTxBuf);
         if (SwiftTxOutLen == 0) SwiftTxOutFirstMicros = micros();
         SwiftTxOutLastMicros = micros();
         SwiftTxOut[SwiftTxOutLen++] = SwiftTxBuf; //sent by SendSwiftTxOut()
         //client.flush(); //adds ~100mS!
         if(SwiftTxBuf=='+')
         {
            if(millis()-LastTxMillis>1000 || PlusCount!=0) //Must be preceded by at least 1 second of no characters
            {   
               if(++PlusCount>3) PlusCount=0;
            }
         }
         else PlusCount=0;
         
   #ifdef DbgMsgs_SW
         //toggle Debug Signal after every 2 bytes sent
         static uint8_t DBGstate = 0;
         if (++DBGstate==4) DBGstate=0;  // 0-3
         if (DBGstate & 2) {SetDebugDeassert;}
         else {SetDebugAssert;}
   #endif

         SwiftRegStatus |= SwiftStatusTxEmpty; //Ready for more
      }
      else  //off-line/at commands or BrowserMode..................................
      {         
         //Printf_dbg_sw("echo %02x: %c -> ", SwiftTxBuf, SwiftTxBuf);
         
         if(BrowserMode)
         {
            SendPETSCIICharImmediate(SwiftTxBuf); //echo it now, buffer may be paused or filling
            if (SwiftTxBuf & 0x80) SwiftTxBuf &= 0x7f; //Cap to ascii
            else if (SwiftTxBuf & 0x40) SwiftTxBuf |= 0x20;  //lower case to ascii
         }
         else 
         {
            if (EchoOn) AddRawCharToRxQueue(SwiftTxBuf); //echo it at end of buffer
            SwiftTxBufToLcaseASSCII();
         }
         //Printf_dbg_sw("%02x: %c\n", SwiftTxBuf);
         
         if (TxMsgOffset && (SwiftTxBuf==0x08 || SwiftTxBuf==0x14)) TxMsgOffset--; //Backspace in ascii  or  Delete in PETSCII
         else TxMsg[TxMsgOffset++] = SwiftTxBuf; //otherwise store it
         
         if (SwiftTxBuf == 13 || TxMsgOffset == TxMsgMaxSize) //return hit or max size
         {
            SwiftRegStatus |= SwiftStatusTxEmpty; //clear the flag after last SwiftTxBuf access
            TxMsg[TxMsgOffset-1] = 0; //terminate it
            Printf_dbg_sw("TxMsg: %s\n", TxMsg);
#ifdef Fab04_GlobalKernalReplace
            //SwiftLink can run while the KERNAL is replaced: AT commands (connect, DHCP, DNS) and browser commands (DNS) block here
            //waiting for the stack, which then needs its PIT poll timer (masked while the poll runs from loop(), see FnetLoopPollService in Teensy.ino)
            if (FnetLoopPoll) NVIC_ENABLE_IRQ(IRQ_PIT);
#endif
            if(BrowserMode) 
            {
               ProcessBrowserCommand();
               SendPETSCIICharImmediate(PETSCIIwhite); 
            }
            else
            {
               ATRespCode Resp = ProcessATCommand();
               if (!BrowserMode) SendATresponse(Resp);
            }
#ifdef Fab04_GlobalKernalReplace
            if (FnetLoopPoll) NVIC_DISABLE_IRQ(IRQ_PIT);
#endif
            TxMsgOffset = 0;
         }
         else SwiftRegStatus |= SwiftStatusTxEmpty; //clear the flag after last SwiftTxBuf access
      }
      LastTxMillis = millis();
   }
   
   //if Tx IRQ enabled, Tx Ready, & IRQ not currently asserted
   if ((SwiftRegCommand & SwiftCmndRTSTxMask) == SwiftCmndRTSTxIRQ && \
       (SwiftRegStatus & SwiftStatusTxEmpty) && \
       (SwiftRegStatus & SwiftStatusIRQ) == 0 ) // && CycleCountdown == 0) //concern for re-trigger pulse width...
   {  //set tx irq
      //Printf_dbg_sw(" +TxNMI\n");
      CycleCountdown = C64CycBetweenRx;
      SwiftRegStatus |= SwiftStatusIRQ;
      SetNMIAssert;
      NMIassertMicros = micros();
   }

   if(PlusCount==3 && millis()-LastTxMillis>1000) //Must be followed by one second of no characters
   {
      PlusCount=0;
      ClearClientStop();

      FlushRxQueue();
      SwiftRegStatus |= SwiftStatusDCD; //indicate disconnected before sending message
      AddToPETSCIIStrToRxQueueLN("*aborted by user*");
   }

   if (PageCharsReceived < 880 || PrintingHyperlink) CheckSendRxQueue();
   else
   {
      if (!PagePaused)
      {
         PagePaused = true;
         SendCommandSummaryImmediate(true);
      }
   }
}

void CycleHndlr_SwiftLink(bool R_Wn)
{
   if (CycleCountdown) CycleCountdown--;
}
