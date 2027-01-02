
//re-compile both minimal and full if anything changes here!


#include "Fab04FeatureCtl.h"  //determines if build is for Fab0.2/0.3 or Fab0.4+
#include "ChipSerial.h"       //TR_ChipSerialNum(): the UID in the USB names and build info

//fab 0.4 adds bi-dir data buffers, R/W Signal, Reset Signal and Special Button
#ifdef Fab04_Features   //see Fab04FeatureCtl.h
   #define Fab04_DataBufAlwaysEnabled //eliminates need for data buf enable/disable
   #define Fab04_FullDMACapable       //allow full DMA R/W (Addr dir/output control, R/*W bi-dir)
   #define Fab04_BiDirReset           //allow bi-directional Reset interface
   #define Fab04_SpecialButton        //Allow use of "Special" button for freeze, etc
   #define Fab04_REU                  //include REU  Special IO
   #define Fab04_Freezers             //include Freezer cart support
   #define Fab04_KernalReplace        //include Kernal Replacement support
   //#define Fab04_GlobalKernalReplace  //force kernal enable on all PRG launches, regardless of Special IO settings
   #define Fab04_DebugSignals         //For debug only
#endif

#if defined(DbgSnoopTap) && defined(Fab04_FullDMACapable) && !defined(MinimumBuild)
   #define SnoopTapBuild              //the snoop tap's hooks in isrPHI2 and the data port waits
#endif

#if !defined(MinimumBuild) || defined(VM_HOST_BUS_SNOOP)
   #define FeatBusSnoopLate           //fBusSnoopLate below; tools/build-firmware.mjs --host-bus-snoop puts it in a host
#endif

// The extension loader rides with the Fab 0.4 feature set: DoHostInstall blanks the screen
// through the full DMA Fab04_FullDMACapable gates, and tools/build-firmware.mjs only turns
// extensions on for --target tr-plus. If those two ever come apart, stop here rather than
// ship a build that freezes the menu for a 45 second erase it cannot blank.
#if defined(VM_EXTENSIONS_ENABLED) && !defined(Fab04_FullDMACapable)
   #error "VM_EXTENSIONS_ENABLED requires the Fab 0.4 features; build with --target tr-plus"
#endif

//fab 0.3 uses different debug signal and direct data buffer dir control
// enabling this on a fab 0.2x PBC could cause damage to your C64!
  // #define DbgFab0_3plus     //Only for fab 0.3 PCB! 
  
// Use debug signal line on 0.2.x PCBs to sense RESET on C64. Use this if you want to trigger
// an external reset and TeensyROM will boot into the menu again. This requires
// a hardware modification. On 0.2.x PCBs the trace from dot_clk to U4 needs to
// be cut and a jumper wire from RESET to the right pin on U4. 0.3.x PCBs require
// more changes, because this line is configured as output.
  // #define DbgSignalSenseReset


#define TRVersion              "0.9.1"    //*VERSION*
// Special builds: tools/build-firmware.mjs --tag <name> defines TRVersionSuffix as "-<name>",
// and a build with uncommitted edits to the image sources adds "*". Arduino IDE builds have
// none. Leave TRVersion to releases: it names the hex and the browser's User-Agent.
#ifndef TRVersionSuffix
   #define TRVersionSuffix ""
#endif
#ifdef Fab04_Features
   char strVersionNumber[] = "TeensyROM+ v" TRVersion TRVersionSuffix;
#else
   char strVersionNumber[] = "TeensyROM v" TRVersion TRVersionSuffix;
#endif
// The C64 banner row (MakeBannerRow in IOH_TeensyROM.c) is 40 columns. A page's word is
// left off it when the version fills them, but the version itself must fit.
static_assert(sizeof(strVersionNumber) <= 41, "strVersionNumber must fit the 40-column C64 banner row");

// For a function that masks interrupts while the C64 runs.  A flash cache miss inside the mask
// holds isrPHI2 off for longer than a bus cycle, and the C64's access in that cycle goes
// unanswered: a read sees open bus, a write is lost.  FASTRUN alone is not enough, because the
// compiler inlines a small FASTRUN function into its FLASHMEM caller and the mask lands in flash.
#define MASKEDRUN __attribute__((noinline)) FASTRUN

#define UpperAddr           0x060000  //address of upper (main) TR image, from FLASH_BASEADDRESS
#define FLASH_BASEADDRESS 0x60000000

//synch with win app:
//all commands must start with 0x64
#define SetColorToken     0x6422  //d"
#define SetRTCToken       0x6474  //dt
#define LaunchFileToken   0x6444  //dD
#define PingToken         0x6455  //dU
#define PauseSIDToken     0x6466  //df
#define SetSIDSongToken   0x6488
#define SIDSpeedLinToken  0x6499
#define SIDSpeedLogToken  0x649A
#define SIDVoiceMuteToken 0x6433  //d3
#define C64PauseOnToken   0x6431  //d1, C64 Paused
#define C64PauseOffToken  0x6430  //d0, C64 Unpaused
#define DebugToken        0x6467  //dg
#define VersionInfoToken  0x6476  //dv
#define SetEEPDefaultsToken 0x6465  //de
#define BusAnalysisToken  0x6462  //db
#define SendFileToken     0x64AA
#define PostFileToken     0x64BB
#define CopyFileToken     0x64FF
#define GetFileToken      0x64B0
#define DeleteFileToken   0x64CF
#define AckToken          0x64CC
#define GetDirectoryToken 0x64DD  // regular JSON format, to be deprecated
#define GetDirNDJSONToken 0x64DE  // NDJSON format
#define ResetC64Token     0x64EE
#define WriteC64MemToken  0x64FB
#define WriteC64SpansToken 0x64FC
#define WriteREUToken     0x64FA
#define SampleWatchToken  0x64F9
#define SnoopTapToken     0x64F8  // DbgSnoopTap builds only
#define ReadC64MemToken   0x64FD
#define RetryToken        0x9B7E
#define FailToken         0x9B7F
#define BadSIDToken       0x9B80
#define GoodSIDToken      0x9B81
#define FWCheckToken      0x64E0  // Check firmware type
#define FWMinimalToken    0x64E1  // Minimal firmware response
#define FWFullToken       0x64E2  // Full firmware response


#define eepLayoutVer        0xfeed     // MAJOR: the fields every extension host uses (magic, boot-name
                                       //   field with its @VM1 marker and machine pair, boot indicator:
                                       //   see VMHostABI.h). Changing it stops every installed .TRH.
                                       //   Never 0xffff, which is what blank EEPROM reads as.
#define eepSettingsVer      0x6416     // MINOR: any other field moved, resized or redefined, or new
                                       //   defaults everyone should get. Needs a row in
                                       //   SettingsUpgrade.c, which keeps the settings or resets
                                       //   them; hosts keep running.
                                       // Tell the extension host authors before a release that
                                       //   changes either version.
                                       // 01: 6/22/23  net settings added
                                       // 02: 9/07/23  Joy2 speed added
                                       // 03: 11/3/23  Browser Bookmarks added
                                       // 04: 11/4/23  Browser DL drive/path added
                                       // 05: 12/27/23 inverted default SID enable bit
                                       // 06: 3/13/24  Added eepAdDefaultSID
                                       // 07: 6/3/24   Added eepAdCrtBootName
                                       // 08: 7/7/24   Separate Min Boot Indicator
                                       // 09: 10/2/24  Autolaunch Indicator
                                       // 0a: 12/29/24 RW Delay default to on
                                       // 0b: 2/13/25  12 hour clock mode by default
                                       // 0c: 6/5/25   added eepAdColorRefStart
                                       // 0d: 9/12/25  Power up defaults: added file ext, removed, RW Read delay, moved 12/24 hr clk
                                       // 0e: 10/28/25 Hot key paths, Bookmark reduction
                                       // 0f: 11/12/25 Clear beta testers
                                       // 10: 2/24/26  REU added to IO Handlers list
                                       // 12: 4/12/26  New Default SID, unused/future space init to 0
                                       // 14: 5/8/26   MaxPathLength=256(from 300), EEP mapping refactor
                                       // 15: 6/22/26  Def time color Orange->LtRed, MIDI Settings
                                       // 16: 12/18/26 Swift-Turbo No Web added to IO Handlers list
#define eepMagicNum         (((uint32_t)eepLayoutVer << 16) | eepSettingsVer)
enum InternalEEPROMmap
{
   eepAdMagicNum      =    0, // (4:uint32_t)   Mismatch: the main image upgrades or resets the settings. LAYOUT FIELD: moving it needs a new eepLayoutVer
   eepAdPwrUpDefaults =    4, // (1:uint8_t)    power up default reg, see bit mask defs RegPowerUpDefaultMasks
   eepAdTimezone      =    5, // (1:int8_t)     signed char for timezone: UTC +14/-12 
   eepAdNextIOHndlr   =    6, // (1:uint8_t)    default IO handler to load upon TR exit
   eepAdDHCPEnabled   =    7, // (1:uint8_t)    non-0=DHCP enabled, 0=DHCP disabled
   eepAdMyMAC         =    8, // (6:uint8_t x6) My MAC address
   eepAdMyIP          =   14, // (4:uint8_t x4) My IP address (static)
   eepAdDNSIP         =   18, // (4:uint8_t x4) DNS IP address (static)
   eepAdGtwyIP        =   22, // (4:uint8_t x4) Gtwy IP address (static)
   eepAdMaskIP        =   26, // (4:uint8_t x4) Mask IP address (static)
   eepAdDHCPTimeout   =   30, // (2:uint16_t)   DNS Timeout
   eepAdDHCPRespTO    =   32, // (2:uint16_t)   DNS Response Timeout
   eepAdDLPathSD_USB  =   34, // (1:uint8_t)    Download path is on SD or USB per Drive_SD/USB
   eepAdDLPath        =   35, // (128:TxMsgMaxSize)  HTTP Download path
   eepAdBookmarks     =  163, // ((75+225)*5:(eepBMTitleSize+eepBMURLSize)*eepNumBookmarks)    Bookmark Titles and Full Paths
   eepAdDefaultSID    = 1663, // (256:MaxPathLength) Path/filename of Default SID to play in background
   eepAdCrtBootName   = 1919, // (256:MaxPathLength) Boot to minimal .crt path to launch. LAYOUT FIELD: moving it needs a new eepLayoutVer
   eepAdMinBootInd    = 2175, // (1:uint8_t)    Minimal/full boot indicator, see MinBootIndFlags. LAYOUT FIELD: moving it needs a new eepLayoutVer
   eepAdAutolaunchName= 2176, // (256:MaxPathLength) Autolaunch path to launch or zero length for off
   eepAdPwrUpDefaults2= 2432, // (1:uint8_t)    power up default reg2, see bit mask defs RegPowerUpDefaultMasks2
   eepAdColorRefStart = 2433, // (7:NumColorRefs)  UI color references, see ColorRefOffsets
   eepAdHotKeyPaths   = 2440, // (256*5:MaxPathLength*NumHotKeys)  Default Hot Key settings
   eepAdKERNALBinName = 3720, // (256:MaxPathLength) Kernal binary file/path
   eepAdREUFilename   = 3976, // (256:MaxPathLength) REU file/path
   eepAdMIDISettings  = 4232, // (1:uint8_t)    MIDI Settings reg#1, see RegMIDISettingsMasks
   eepAdMIDISettings2 = 4233, // (1:uint8_t)    MIDI Settings reg#2, see RegMIDISettingsMasks2
   eepAdPwrUpDefaults3= 4234, // (1:uint8_t)    power up default reg3, see bit mask defs RegPowerUpDefaultMasks3
   
   // 4235-4240: currently used by MPE.TRH for its desktop settings. Avoid them, or tell John S before reusing them.
   eepAdMPESettings   = 4235, // (6)            MPE.TRH; 0 on a settings reset, as is everything from here on
   // All but the REU size of these are reserved for selecting more than one Special IO, and nothing reads them yet:
   eepAdMultiIOMask1  = 4241, // (1:uint8_t)    Special IO enabled: 01 MIDI, 02 SwiftLink, 04 REU, 08 GeoRAM, 10 USB Mouse In, 20 TDrive
   eepAdMultiIOMask2  = 4242, // (1:uint8_t)    Special IO enabled: 01 Debug, 02 Kernal Replace, 04 USB Keyboard Out
   eepAdMultiIOCfg1   = 4243, // (1:uint8_t)    07 MIDI: 0 Datel/Siel, 1 Sequential, 2 Passport/Sentech, 3 Namesoft IRQ
                              //                18 SwiftLink: 00 SwiftLink/Turbo, 08 No Web
                              //                e0 TDrive: 20 always use the agent on the C64, 40 DMA enabled
   eepAdMultiIOCfg2   = 4244, // (1:uint8_t)    0f REU/GeoRAM size, see RegMultiIOCfg2Masks (GeoRAM: 0 and 7-9 only)
   eepAdTDriveSD      = 4245, // (1:uint8_t)    1f TDrive's device number for the SD card: 0 auto, or 8-30
   eepAdTDriveUSB     = 4246, // (1:uint8_t)    1f TDrive's device number for the USB drive: 0 auto, or 8-30
   eepAdNext          = 4247, // Next address to be used
   eepAdUnused        = eepAdNext, // Reserved for future use, initialized to 0
   eepAdUnusedSize    = (4284-eepAdUnused), //Max size = 4284 (emulated in flash)
};

enum MinBootIndFlags
{
   MinBootInd_SkipMin    = 0, // skip minimal and go to main as normal first power up (and autolaunch, if enabled)
   MinBootInd_ExecuteMin = 1, // minimal boot called from main, launch CRT in minimal
   MinBootInd_FromMin    = 2, // Min returning to main menu, skip of autolaunch (if enabled)
   MinBootInd_LaunchFull = 3, // Launch command received in minimal, launch it from full
};

enum DMA_States  //used with DMA_State
{
   DMA_S_DisableReady,     //Disabled/default state
   DMA_S_ActiveReady,      //DMA asserted state, ready for action from DMA_S_StartImmediate
   DMA_S_TransferReady,    //DMA asserted, ready for action from DMA_S_StartAsynch
   DMA_S_TransferExecuting,//DMA asserted, DMATransferISR hook active, transfer in progress,
   DMA_S_TransferComplete, //DMA asserted, transfer complete
   
   DMA_S_BeginStartStates, //states higher than this request action during phi1 vic cycle
   
   DMA_S_StartDisable,         //deactivate/end DMA                              -> DMA_S_DisableReady
   
   //used by PerformDMA (Remote DMA and Serial U/V/W) as well as special button and remote pause:
   DMA_S_StartAsynch,          //activate DMA for transfer asynch/safely,        -> DMA_S_StartAsynch_Wait_LRd/LWr
   DMA_S_StartAsynch_Wait_LRd, //  waiting to activate DMA, Last Cycle was Read  -> DMA_S_TransferReady
   DMA_S_StartAsynch_Wait_LWr, //  waiting to activate DMA, Last Cycle was Write -> DMA_S_TransferReady

   //used by REU and CRT pause/bank swap:
   DMA_S_StartImmediate,        //activate immediately (current cycle)            -> DMA_S_ActiveReady
   
};

#define DMA_TIMEOUT_CYCLES  5000
uint32_t DMACycleCount;
volatile uint8_t DMA_State = DMA_S_DisableReady;
//isrPHI2 starts the staged transfer as soon as DMA is asserted and releases the bus as soon as it
//lands, rather than waiting on thread mode for each step.  Only a job that stages its transfer
//before starting DMA may set it: a pause started while it is set would run the last staged transfer.
volatile bool DMA_AutoRun = false;

bool (*fBusSnoop)(uint16_t Address, bool R_Wn) = NULL;    //Bus snoop routine, return true to skip out of phi2 isr
#if defined(Fab04_FullDMACapable) && defined(FeatBusSnoopLate)
// Late bus snoop routine: sees each cycle but cannot take it, so isrPHI2 calls it after the handlers.
// Called through fBusSnoop, between the GPIO6 (address) and GPIO9 (derived signals) reads, the
// sample store watch delayed the GPIO9 read and the data drive by about 30 nS.
void (*fBusSnoopLate)(uint16_t Address, bool R_Wn) = NULL;
#endif

//PRG-load IO handler swap handshake (see HandshakeSnoop in IOH_TeensyROM.c):
bool (*PendingfBusSnoop)(uint16_t Address, bool R_Wn) = NULL;  //staged by an IO handler's InitHndlr instead of touching fBusSnoop directly
volatile bool HandshakeReady = false;    //true once IOHandlerInit has completed the current IO handler swap

#ifdef Dbg_SerLog 
   #define BigBufSize          1000
#else
   #define BigBufSize          1
#endif
uint16_t BigBufCount = 0;
uint32_t* BigBuf = NULL;

#ifdef DbgMsgs_SW  //Swiftlink debug msgs
   #define Printf_dbg_sw Serial.printf
#else
   __attribute__((always_inline)) inline void Printf_dbg_sw(...) {};
#endif

#ifdef DbgMsgs_IO  //Debug msgs mode: reduced RAM_ImageSize
   #define Printf_dbg Serial.printf
   #define RAM_ImageSize       ((MaxRAM_ImageSize-24)*1024)
#else //Normal mode: maximize RAM_ImageSize
   __attribute__((always_inline)) inline void Printf_dbg(...) {};
   #define RAM_ImageSize       (MaxRAM_ImageSize*1024)
#endif

#define IOTLRead            0x10000
#define IOTLDataValid       0x20000
#define AdjustedCycleTiming 0x40000
#define DbgSpecialData      0x80000
#define IOTLIO2             0x100000  //IO2 ($DFxx) access, IO1 if not set
#define IOTLMarker          0x200000  //not a bus access: phase marker, code in low byte

//IOTLMarker codes:
#define IOTLMrkHndlrSwitch  1  //InitHndlr returned, about to switch CurrentIOHandler
#define IOTLMrkResetAssert  2  //C64 reset asserted
#define IOTLMrkResetRelease 3  //C64 reset released

#ifdef DbgIOTraceLog
   __attribute__((always_inline)) inline void TraceLogAddValidData(uint8_t data) {BigBuf[BigBufCount] |= (data<<8) | IOTLDataValid;};
   MASKEDRUN void TraceLogMarker(uint8_t code)
   {  //called from main loop: block the Phi2 ISR so it can't be mid-entry
      noInterrupts();
      if (BigBuf != NULL && BigBufCount < BigBufSize-1) BigBuf[BigBufCount++] = code | IOTLMarker; //last entry is scratch
      interrupts();
   };
#else
   __attribute__((always_inline)) inline void TraceLogAddValidData(...) {};
#endif

#define MaxItemNameLength   100
#define MaxPathLength       256 // LAYOUT: the boot name field's size; changing it needs a new eepLayoutVer
#define MaxNamePathLength   (MaxPathLength+MaxItemNameLength+2)
#define SIDRecordUnstorable 0xff  //LatestSIDLoaded source byte: path did not fit (no RegMenuTypes value)
#define MaxMenuItems        4000  //(Max Pages * MaxItemsPerPage) = 255 * 19 = 4845 max to keep page # 8-bit
#define SerialTimoutMillis  500
#define UpDirString         "/.. <Up Dir>"
#define NTSCBusFreq         1022730
#define PALBusFreq          985250


volatile uint32_t StartCycCnt, LastCycCnt=0;
   
#define PHI2_PIN            1  
#define Menu_Btn_In_PIN    31 
#define Special_Btn_In_PIN 28  //Used in v0.4+ only (Fab04_SpecialButton)
#define DotClk_Debug_PIN   28 
#ifdef Fab04_BiDirReset
   #define BiDir_Reset_PIN  6
#endif
const uint8_t InputPins[] = {
   19,18,14,15,40,41,17,16,22,23,20,21,38,39,26,27,  //address bus
   2, 3, 4, 5, PHI2_PIN, 0,   // IO1n, IO2n, ROML, ROMH, PHI2_PIN, R_Wn
   29, Menu_Btn_In_PIN,  // BA, Reset button
   };

const uint8_t OutputPins[] = {
   35, 9, 32,   // DataCEn(0.2/3)/AddrBufDirControl(0.4), ExROM, Game
   30, 25, 24,  // DMA, NMI, IRQ
   34, 33,      // LED, debug(0.2)/RnW(0.3)
#ifndef Fab04_BiDirReset
   6,   //Reset_Out_PIN,
#endif
#ifdef Fab04_DebugSignals
   52,  //Debug pin on bottom pads
#endif
   };

#ifdef Fab04_DebugSignals
   #define SetDebugAssert      CORE_PIN52_PORTSET = CORE_PIN52_BITMASK
   #define SetDebugDeassert    CORE_PIN52_PORTCLEAR = CORE_PIN52_BITMASK 
#else
   #ifdef DbgFab0_3plus
      #define SetDebugAssert      CORE_PIN28_PORTSET = CORE_PIN28_BITMASK
      #define SetDebugDeassert    CORE_PIN28_PORTCLEAR = CORE_PIN28_BITMASK 
   #else  //fab 0.2x
      //debug on pin 33, but could be blue-wired to drive DataBufIn/Out as on fab 0.3
      //   let it be driven as SetDataBufIn/Out for blue-wired 0.2x boards
      #define SetDebugAssert      {} //CORE_PIN33_PORTSET = CORE_PIN33_BITMASK
      #define SetDebugDeassert    {} //CORE_PIN33_PORTCLEAR = CORE_PIN33_BITMASK 
   #endif
#endif

#define ReadGPIO6           (*(volatile uint32_t *)IMXRT_GPIO6_ADDRESS)
#define GP6_R_Wn(r)         (r & CORE_PIN0_BITMASK)
#define GP6_Phi2(r)         (r & CORE_PIN1_BITMASK)
#define GP6_Address(r)      ((r >> CORE_PIN19_BIT) & 0xFFFF)  // bits 16-31 contain address bus, in order 
                            
#define ReadGPIO7           (*(volatile uint32_t *)IMXRT_GPIO7_ADDRESS)
#define GP7_DataMask        0xF000F   //CORE_PIN10,12,11,13,8,7,36,37_BITMASK
#define SetDataPortDirOut   CORE_PIN10_DDRREG |= GP7_DataMask
#define SetDataPortDirIn    CORE_PIN10_DDRREG &= ~GP7_DataMask
                            
#define ReadGPIO8           (*(volatile uint32_t *)IMXRT_GPIO8_ADDRESS)
#define ReadButton          (ReadGPIO8 & CORE_PIN31_BITMASK)
#define ReadDotClkDebug     (ReadGPIO8 & CORE_PIN28_BITMASK)
                            
#define ReadGPIO9           (*(volatile uint32_t *)IMXRT_GPIO9_ADDRESS)
#define GP9_IO1n(r)         (r & CORE_PIN2_BITMASK)
#define GP9_IO2n(r)         (r & CORE_PIN3_BITMASK)
#define GP9_ROML(r)         (r & CORE_PIN4_BITMASK)
#define GP9_ROMH(r)         (r & CORE_PIN5_BITMASK)
#define GP9_BA(r)           (r & CORE_PIN29_BITMASK)
             
#ifdef Fab04_FullDMACapable
   #define SetAddrBufsOut      CORE_PIN35_PORTSET = CORE_PIN35_BITMASK
   #define SetAddrBufsIn       CORE_PIN35_PORTCLEAR = CORE_PIN35_BITMASK
#else             
   #define DataBufDisable      CORE_PIN35_PORTSET = CORE_PIN35_BITMASK
   #define DataBufEnable       CORE_PIN35_PORTCLEAR = CORE_PIN35_BITMASK
#endif
                           
#ifdef Fab04_BiDirReset
   #define SetResetAssert      CORE_PIN6_PORTCLEAR = CORE_PIN6_BITMASK; CORE_PIN6_DDRREG |= CORE_PIN6_BITMASK   //output, active low
   #define SetResetInput       CORE_PIN6_DDRREG &= ~CORE_PIN6_BITMASK  //set as input
#else
   #define SetResetAssert      CORE_PIN6_PORTCLEAR = CORE_PIN6_BITMASK  //active low
   #define SetResetDeassert    CORE_PIN6_PORTSET = CORE_PIN6_BITMASK
#endif

#define SetExROMAssert      CORE_PIN9_PORTCLEAR = CORE_PIN9_BITMASK  //active low
#define SetExROMDeassert    CORE_PIN9_PORTSET = CORE_PIN9_BITMASK
#define SetGameAssert       CORE_PIN32_PORTCLEAR = CORE_PIN32_BITMASK //active low
#define SetGameDeassert     CORE_PIN32_PORTSET = CORE_PIN32_BITMASK 
#define SetDMAAssert        CORE_PIN30_PORTCLEAR = CORE_PIN30_BITMASK  //active low
#define SetDMADeassert      CORE_PIN30_PORTSET = CORE_PIN30_BITMASK
#define DMAIsAsserted       (!(CORE_PIN30_PORTREG & CORE_PIN30_BITMASK))  //the output latch: this board holds /DMA low
#define SetNMIAssert        CORE_PIN25_PORTCLEAR = CORE_PIN25_BITMASK //active low
#define SetNMIDeassert      CORE_PIN25_PORTSET = CORE_PIN25_BITMASK 
#define SetIRQAssert        CORE_PIN24_PORTCLEAR = CORE_PIN24_BITMASK //active low
#define SetIRQDeassert      CORE_PIN24_PORTSET = CORE_PIN24_BITMASK 
                            
#define SetLEDOn            CORE_PIN34_PORTSET = CORE_PIN34_BITMASK
#define SetLEDOff           CORE_PIN34_PORTCLEAR = CORE_PIN34_BITMASK 
#define SetDataBufOut       CORE_PIN33_PORTSET = CORE_PIN33_BITMASK
#define SetDataBufIn        CORE_PIN33_PORTCLEAR = CORE_PIN33_BITMASK 

#ifdef Fab04_FullDMACapable
   #define SetRWOutWrite       CORE_PIN0_PORTCLEAR = CORE_PIN0_BITMASK; CORE_PIN0_DDRREG |= CORE_PIN0_BITMASK   //output, low=write
   #define SetRWInput          CORE_PIN0_DDRREG &= ~CORE_PIN0_BITMASK   //set as input

   #define GP6_AddrMask        0xFFFF0000  // bits 16-31 contain address bus, in order
   #define SetAddrPortDirOut   CORE_PIN19_DDRREG |= GP6_AddrMask
   #define SetAddrPortDirIn    CORE_PIN19_DDRREG &= ~GP6_AddrMask

#endif

//N parenthesized - an unparenthesized N silently only multiplies the last term of an
//   expression argument (e.g. nSToCyc(X-90) becomes X - nSToCyc(90), not nSToCyc(X-90)).
#define CycTonS(N)          ((N)*(1000000000UL>>16)/(F_CPU_ACTUAL>>16))
#define nSToCyc(N)          ((N)*(F_CPU_ACTUAL>>16)/(1000000000UL>>16))

//#define RESET_CYCLECOUNT   { ARM_DEMCR |= ARM_DEMCR_TRCENA; ARM_DWT_CTRL |= ARM_DWT_CTRL_CYCCNTENA; ARM_DWT_CYCCNT = 0; }
//F_CPU_ACTUAL is volatile, so a conversion inside the loop condition is redone on every pass
//   (~12 nS), and where a wait exits then depends on the loop's alignment to the target.
#define WaitUntil_nS(N)     do{uint32_t Cycles = nSToCyc(N); while((ARM_DWT_CYCCNT-StartCycCnt) < Cycles);}while(0)
       
#define Def_nS_MaxAdjPAL    1030  //    above this nS since last int causes adjustment
#define Def_nS_MaxAdjNTSC    993  //    NTSC's shorter nominal cycle (~978nS vs PAL's ~1015nS) leaves less slack before this must trigger;
                                  //       restored as its own value - was merged into one shared 1030 constant for a while

//Until 11/24/26 WaitUntil_nS converted nS to cycles on every pass and exited a few nS past its value, by an
//   amount each build's code layout decided.  The values below that were tuned that way are raised by the
//   mean of that overshoot, so they land where they were tuned: RWnReady +8 and DataSetup +1, measured on an
//   NTSC C64 (Kawari) + TR+; PLAprop measured no shift; VICStart and VICDHold +5, half the old ~12 nS pass, unmeasured.
// Times from Phi2 rising (interrupt start):
#define Def_nS_RWnReady     135  //    Phi2 rise to RWn valid.  
                                 //       2/4/24: Jupiter Lander ship requires 135 on NTSC Reloaded MKII (via alterationx10) 
                                 //       12/14/24: C128 & C64C JL also needs this
                                 //       9/12/25: Removing non-delay (95nS) option in settings, set to 135nS (delayed)
                                 //       12/1/26: 143 to 135. This read only has to leave nS_PLAprop room for the code between
                                 //          the two reads: 34nS on a quiet bus, so at 143 the select read was the knob's by 1nS.
                                 //          No edge of its own found: register reads beside host DMA jobs clean 119 to 149 on
                                 //          five machines, the bus counters never saw the address or R/W change after the read.
                                 //          Below about 80 the wait has run out when it is reached (snoop tap). With the REU's
                                 //          $FF00 check in the bus snoop the stretch is 58 to 64nS and the select read lands 193
                                 //          to 199, inside its window (earliest late edge 214); an inline check would fix that.
#define Def_nS_PLAprop      178  //    delay through PLA to decode address (IO1/2, ROML/H)
                                 //       12/1/26: 150 to 178. At 150 the wait had run out before it was reached, so the
                                 //          selects were read about 168nS in, 2nS past a C64C's edge (PAL: wrong below 166).
                                 //          Window across a C64, a C64C, a Kawari C64 and a C128, PAL and NTSC: 166 to 214
                                 //          (an NTSC C64 drives IO2 data too late above 214).
#define Def_nS_DataSetup    221  //    On a C64 write, when to latch data bus.
#define Def_nS_DataHold     390  //    On a C64 read, when to stop driving the data bus
                                 //       02/01/24 v0.5.10+:    From 350 to 365 to accommodate prg load on NTSC Reloaded MKII (via alterationx10)
                                 //       12/03/24 v0.6.3+M65:  365 to 375 special build to accommodate Mega65 ROML read
                                 //       12/12/24 v0.6.3+T390: Set to 390 special build for a Reloaded Mk2 using FW 20180227 from CryzleR/Frank.  V20231101 (latest) still fails below ~385  https://wiki.icomp.de/wiki/C64_reloaded_mk2#Firmware_updates
                                 //                             Also: Digitalman saw Mega65 improvements on Fiendish Freddy & Orbitz
                                 //       12/31/24 v0.6.4:      365 to 390 release build to accommodate all. Measurement show this is the max for staying within the Phi2 half cycle
                                 
// Times from Phi2 falling:
#define Def_nS_VICStart     220  //    delay from Phi2 falling to look for ROMH.  Too long or short will manifest as general screen noise (missing data) on ROMH games such as JupiterLander and RadarRatRace
                                 //       12/1/26: 215 to 220. A C64C (PAL) fetches ROMH wrong at 208 and right from 210
                                 //          (bus counters, vicrom's picture), so 215 left 7nS. The other machines' edges
                                 //          sit at 193 and below; the late side is clean to 280 on the tightest (NTSC C64).
#define Def_nS_VICDHold     370  //    On a C64 VIC cycle read, when to stop driving the data bus.  Higher breaks UltiMax carts on NTSC
//DMA timing, from here through the NTSC C128 set: docs/Architecture/DMA-Phi2-Timing.md copies these values
//   into per-cycle positions and a diagram - update it when they change
#define Def_nS_DMAAssert     40  //    delay from Phi2 falling to DMA assertion when activating
                                       // Initial val was 200, 80nS recommended. In scope analysis, min is ~108nS, when val is 40 or lower
#define Def_nS_DMABAWait    200  //    delay from Phi2 falling to sampling BA in DMAByte(), before deciding whether to steal the cycle.
                                       //   9/12/26: was a hardcoded literal (not runtime-pokeable) characterized against C64 VIC-II;
                                       //   exposed as a global to test whether the C128's VIC-IIe samples BA at a different point -
                                       //   its BA signal reaches the expansion port through the C128's gate array/MMU, unlike a C64's
                                       //   more direct routing, and C128-only DMA failures have shown up here before (see the bank-swap
                                       //   DMA-pause reliability note in Known-Issues.md).  Swept 60-400 on a flat NTSC C128 (in 64
                                       //   mode): worse at both ends, no better than 200 in between.  Not the C128 fault, see DMASetupNTSC128.
//Every dated measurement from here to the NTSC C128 set before 11/11/26 was taken while DMAByte() waited
//   nS_DMASetup with a WaitUntil_nS that converted on every pass, which drove R/W and the address 9-20 nS
//   (mean 14) later than the value.  PAL is its old value + 14, the drive point it was tuned at, and is
//   not re-measured.  The NTSC C64 data setup and hold are their old values + 14 for the same reason: they
//   are measured from the drive point, which moved 14 earlier.
#define Def_nS_DMASetupPAL  454  //400 delay from Phi2 falling to Addr setup
#define Def_nS_DMASetupNTSC 430  //380    too early will mess up VIC cycle (screen noise), too late will not set up the addr lines fast enough (Write error)
                                 //   5/18/26: 440 not working for Rat NTSC for remote mem, reduced to 430
                                 //   11/11/26, NTSC C64 (Kawari) + TR+, fine wait, REU stash/fetch loop: Phi2 reads high
                                 //   from about 415, writes clean 310-430, fail from 440 (2 pages in 2,670) and 450 (254).
                                 //   The coarse 430 drove at 439-450 and lost the first byte of an REU fetch.

//The rest are measured from StartCycCnt, which DMAByte() re-latches nS_DMASetup after Phi2 falling, not from Phi2 rising
#define Def_nS_DMARWDelay        30  //when R/W goes low on a DMA write, counted from the setup point like the values below; the
                                     //   address and data go out first.  Too early, and it goes low while the VIC is still
                                     //   reading: 12/22/26, on an NTSC C64 (250407), R/W low 400-425 after Phi2 fell changed bits in
                                     //   the RAM cells the VIC was refreshing, wherever the DMA itself wrote.  430, the DMA setup, was
                                     //   right at the edge of that.  Clean there from 10 up,
                                     //   but 60 loses room at the late end (setup 480-495 fails now and then), 30 does not.
#define Def_nS_DMADataSetupPAL  390  //delay to latching the data bus on a DMA read, too soon = bad reads
#define Def_nS_DMADataSetupNTSC 404  //   9/9/26: swept 310-450 on a flat NTSC C128 + TR+, clean at 350+, left at 390
#define Def_nS_DMADataHoldPAL   430  //delay to releasing the data bus on a DMA write.  390 (err), 470 OK, 430 OK(?)
#define Def_nS_DMADataHoldNTSC  424  //   9/9/26: same rig, 455+ overruns Phi2 falling and collapses, 430-450 gives
                                     //      intermittent partial-byte errors, <=425 clean.  PAL collapses at 485 (9/10/26,
                                     //      C64+Kawari in PAL, Ultimate agrees) and swept 385-475 clean over 12MB, but that
                                     //      board won't repro the 390 err above - it's forgiving, so PAL's partial-byte
                                     //      mode is untested rather than absent.
//NTSC C128 (MainMenu.asm reports rvtcC128): the NTSC set above gives intermittent write errors, fixed by
//   asserting R/W+address later.  9/12/26, flat NTSC C128 in 64 mode, te swept with release/latch held
//   (hold = 840-setup, data setup = 820-setup): 380 collapses, 405-430 intermittent, 440-450 clean,
//   455-460 errors creep back, 465+ collapses.  Blanking the screen (no badlines) and moving the BA sample
//   point did not fix it; readback showed reads are clean, so it's write-side.  Keeping the address
//   bus driven between bytes doubled the errors.  What errors remain only show while the C64 program is writing
//   RAM.  In 256-byte sessions they clustered on addresses whose low byte has a single 0 bit ($xxEF, $xxF7, ...),
//   but lone writes to $C0FF fail about as often as to $C0EF.  C64s keep the NTSC set.
//   PAL C128 is untested (no rig) and keeps the PAL set.
//   11/12/26, the same C128 since its U55 was replaced with an LS245, fine wait, release/latch held at 854/834:
//   REU stash/fetch (about 10k rounds per point) clean 359-449, bad at 349 (16) and 459 (2), 479 (11), 499 (104);
//   lone writes clean 379-469, bad at 369 and below.  Outside the window an REU transfer can also break the
//   C64 program it runs under: every later round failed at 339, the C64 crashed at 479.
//   11/13/26, the LS245 window and a factory C128's do not overlap, so the set fits factory U55s (74F245): one
//   with its F245 checked is clean only at 370-380 and 460-480 (bad writes in 2 of 3 lone-write passes at 400-455);
//   one not opened is never fully clean, best at 450-470.  The 9/12/26 sweep above, on factory U55 with the coarse
//   wait, is about 454-464 at the fine wait.  reuspans.py 600 (REU pages wrong alone / beside host jobs, host
//   jobs wrong): factory F245 at 414 17/17/20, at 460 1/1/1; the LS245 C128 at 414 0/0/0, at 460 1/4/1.
//   An LS245 at U55 is the fix for a C128 that needs DMA without errors.
#define Def_nS_DMASetupNTSC128     460
#define Def_nS_DMADataSetupNTSC128 374
#define Def_nS_DMADataHoldNTSC128  394
//Other critical Timing
#define Def_Cyc_KernProp    35  // Propagation delay for Kernal replace to sample ROMH to determine if HIRAM is asserted
#define Def_nS_KSenseSample 250 // Kernal replace DMA HIRAM sense (C128): when ROMH is read, from the nS_DMASetup re-latch of the
                                //   DMA read (like nS_DMADataSetup), about 29nS before Phi2 rises on an NTSC C128.
                                //   10/28/26 flat NTSC C128 (Teensy cycle counter, same time base): ROMH seen low at 98-136nS
                                //   over 180 senses, 98-116nS in 174, with the re-latch at coarse 445, which drove about where
                                //   460 does now.  Must stay below nS_DMADataSetup.
      //C64 long bd/PAL: 10 fails (occasional misdetect of ram on rom cycle) 11 passes
      //C64c/PAL: 19 fails (occasional misdetect of ram on rom cycle) 20 passes
      //was set to 21, but testing on another C64c NTSC (short) was marginal after warmup.

//PAL defaults until PHI2 is timed at boot with the C64 held in reset (MachineDetect.h), and re-timed
//   from loop() to follow a later change.  MaxAdj has to default to PAL: NTSC's 993 is under PAL's
//   1015nS cycle, so a PAL machine would re-adjust on every interrupt.
//C64/C128 still comes from the menu's wRegVid_TOD_Clks write, so a CRT started without the menu
//   (Teensy.ino -> RemoteLaunch w/ DoCartDirect) gets the non-C128 set for its standard.  Only DMA
//   transfers use it there: Write/ReadC64MemToken, which ProcessCommand() answers ahead of the busy check.
uint32_t nS_MaxAdj    = Def_nS_MaxAdjPAL;
uint32_t nS_RWnReady  = Def_nS_RWnReady;  
uint32_t nS_PLAprop   = Def_nS_PLAprop;  
uint32_t nS_DataSetup = Def_nS_DataSetup;  
uint32_t nS_DataHold  = Def_nS_DataHold;  
uint32_t nS_VICStart  = Def_nS_VICStart;  
uint32_t nS_VICDHold  = Def_nS_VICDHold;
uint32_t nS_DMAAssert = Def_nS_DMAAssert;
uint32_t nS_DMABAWait = Def_nS_DMABAWait;
uint32_t nS_DMASetup  = Def_nS_DMASetupPAL;
uint32_t nS_DMARWDelay   = Def_nS_DMARWDelay;
uint32_t nS_DMADataSetup = Def_nS_DMADataSetupPAL;
uint32_t nS_DMADataHold  = Def_nS_DMADataHoldPAL;
uint32_t Cyc_KernProp = Def_Cyc_KernProp;
uint32_t nS_KSenseSample = Def_nS_KSenseSample;

#ifdef SnoopTapBuild
// ARM cycle stamps of this cycle's data port drive, release and write sample, and the GPIO7 word
// sampled, for the snoop tap (DMAControl.c), which runs after the handlers.
extern volatile uint32_t SnoopDriveAt, SnoopReleaseAt, SnoopSampleAt, SnoopSampled;
extern volatile bool SnoopReleasedOnFall;
extern volatile uint8_t SnoopDrove;  // the byte this cycle's data port drive put out
// Firmware steps marked in the ring while a SnoopBusDetail page is armed (SnoopMark entries, the code in Data).
enum : uint8_t { SnoopMkLaunch = 1, SnoopMkFreed, SnoopMkFallback, SnoopMkBtnAssert, SnoopMkResetAssert,
                 SnoopMkLines, SnoopMkHandler, SnoopMkResetRelease, SnoopMkResetDone };
void SnoopMarkPoint(uint8_t Code);
   #define DbgSnoopTap_Mark(Code)  SnoopMarkPoint(Code)

   #define DbgSnoopTap_Stamp(At)   ((At) = ARM_DWT_CYCCNT)
   __attribute__((always_inline)) inline void DbgSnoopTap_Driven(uint8_t Data)
   {
      SnoopDriveAt = ARM_DWT_CYCCNT;
      SnoopReleasedOnFall = false;
      SnoopDrove = Data;
   }
   __attribute__((always_inline)) inline void DbgSnoopTap_ReleasedOnFall() { SnoopReleasedOnFall = true; }
   __attribute__((always_inline)) inline void DbgSnoopTap_Sampled(uint32_t GPIO7)
   {
      SnoopSampleAt = ARM_DWT_CYCCNT;
      SnoopSampled = GPIO7;
   }
#else
   #define DbgSnoopTap_Stamp(At)
   #define DbgSnoopTap_Mark(Code)
   __attribute__((always_inline)) inline void DbgSnoopTap_Driven(uint8_t) {}
   __attribute__((always_inline)) inline void DbgSnoopTap_ReleasedOnFall() {}
   __attribute__((always_inline)) inline void DbgSnoopTap_Sampled(uint32_t) {}
#endif

__attribute__((always_inline)) inline void DataPortWriteWait(uint8_t Data)
{  // for "normal" (non-VIC) C64 read cycles only
#ifdef Fab04_DataBufAlwaysEnabled
   SetDataBufOut; //buffer out first
   SetDataPortDirOut; //then set data ports to outputs
#else
   DataBufEnable; 
#endif

   uint32_t RegBits = (Data & 0x0F) | ((Data & 0xF0) << 12);
   CORE_PIN10_PORTSET = RegBits;
   CORE_PIN10_PORTCLEAR = ~RegBits & GP7_DataMask;
   DbgSnoopTap_Driven(Data);
   
   //WaitUntil_nS(nS_DataHold);  
   uint32_t Cyc_DataHold = nSToCyc(nS_DataHold); //avoid calculating every time
   while((ARM_DWT_CYCCNT-StartCycCnt) < Cyc_DataHold)
      if(!GP6_Phi2(ReadGPIO6))
      {
         DbgSnoopTap_ReleasedOnFall();
         break; //make sure Phi2 is still high, about 50nS of overshoot into VIC cycle if detected
      }
   DbgSnoopTap_Stamp(SnoopReleaseAt);
   
#ifdef Fab04_DataBufAlwaysEnabled
   SetDataPortDirIn; //set data ports back to inputs/default
   SetDataBufIn;     //then set buffer dir to input
#else
   DataBufDisable;
#endif
}

__attribute__((always_inline)) inline void DataPortWriteWaitVIC(uint8_t Data)
{  // for C64 VIC read cycles only
#ifdef Fab04_DataBufAlwaysEnabled
   SetDataBufOut; //buffer out first
   SetDataPortDirOut; //then set data ports to outputs
#else
   DataBufEnable; 
#endif

   uint32_t RegBits = (Data & 0x0F) | ((Data & 0xF0) << 12);
   CORE_PIN10_PORTSET = RegBits;
   CORE_PIN10_PORTCLEAR = ~RegBits & GP7_DataMask;
   WaitUntil_nS(nS_VICDHold);  

#ifdef Fab04_DataBufAlwaysEnabled
   SetDataPortDirIn; //set data ports back to inputs/default
   SetDataBufIn;     //then set buffer dir to input
#else
   DataBufDisable;
#endif
}

__attribute__((always_inline)) inline void DataPortWriteWaitLog(uint8_t Data)
{  // for "normal" (non-VIC) C64 read cycles only
   DataPortWriteWait(Data);
   TraceLogAddValidData(Data);
}

#define GP7_DataByte(GPIO7)  (((GPIO7) & 0x0F) | (((GPIO7) >> 12) & 0xF0))

__attribute__((always_inline)) inline uint8_t DataPortWaitRead()
{  // for "normal" (non-VIC) C64 write cycles
#ifndef Fab04_DataBufAlwaysEnabled
   SetDataPortDirIn; //set data ports to inputs         //data port set to read previously
   DataBufEnable; //enable external buffer
#endif
   WaitUntil_nS(nS_DataSetup);  //could poll Phi2 for falling edge...  only 30nS typ hold time
   uint32_t DataIn = ReadGPIO7;
   DbgSnoopTap_Sampled(DataIn);
#ifndef Fab04_DataBufAlwaysEnabled
   DataBufDisable;
   SetDataPortDirOut; //set data ports to outputs (default)
#endif
   return GP7_DataByte(DataIn);
}

// reboot is the same for all ARM devices
#define CPU_RESTART_ADDR   ((uint32_t *)0xE000ED0C)
#define CPU_RESTART_VAL    (0x5FA0004)
// Raw MCU reset -- Use RebootTR() below instead
#define REBOOT             (*CPU_RESTART_ADDR = CPU_RESTART_VAL)

// Assert the C64's own /RESET before rebooting the Teensy, to reduce screen garbage 
// do/while(0)-wrapped: several call sites are unbraced (e.g. `if (x) REBOOT;`), and a bare
// multi-statement macro would execute its second half unconditionally there.
#define RebootTR()         do { SetResetAssert; REBOOT; } while(0)

//C64 specific:
enum PokeColors
{
   PokeBlack   = 0 ,
   PokeWhite   = 1 ,
   PokeRed     = 2 ,
   PokeCyan    = 3 ,
   PokePurple  = 4 ,
   PokeGreen   = 5 ,
   PokeBlue    = 6 ,
   PokeYellow  = 7 ,
   PokeOrange  = 8 ,
   PokeBrown   = 9 ,
   PokeLtRed   = 10,
   PokeDrkGrey = 11,
   PokeMedGrey = 12,
   PokeLtGreen = 13,
   PokeLtBlue  = 14,
   PokeLtGrey  = 15,
};
