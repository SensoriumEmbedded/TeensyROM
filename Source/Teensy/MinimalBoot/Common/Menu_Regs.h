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


//  !!!!!!!!!!!!!!!!!!!!These need to match C64 Code: MainMenu.asm !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!

#define MaxItemDispLength  35
#define MaxItemsPerPage    19
#define NumHotKeys          5

enum IO1_Registers  //offset from 0xDE00
{
   //skipping 0: Used by many others and accessed on reset
   rwRegStatus         =  1 , // Indicates busy when waiting for FW to complete something
   rRegStrAvailable    =  2 , // Stream PRG: zero when inactive/complete 
   rRegStreamData      =  3 , // Stream PRG: next byte of data to transfer, auto increments when read
   wRegControl         =  4 , // RegCtlCommands: execute specific functions
   rRegPresence1       =  5 , // HW detect: 0x55
   rRegPresence2       =  6 , // HW detect: 0xAA
   rRegLastHourBCD     =  7 , // Last TOD: Hours read
   rRegLastMinBCD      =  8 , // Last TOD: Minutes read
   rRegLastSecBCD      =  9 , // Last TOD: Seconds read
   rWRegCurrMenuWAIT   = 10 , // enum RegMenuTypes: select Menu type: SD, USB, etc
   rwRegSelItemOnPage  = 11 , // Item sel/info: (zero based) select Menu Item On Current Page for name, type, execution, etc
   rwRegCursorItemOnPg = 12 , // Item sel/info: (zero based) Highlighted/cursor Menu Item On Current Page
   rRegNumItemsOnPage  = 13 , // Item sel/info: num items on current menu page
   rwRegPageNumber     = 14 , // Item sel/info: (one based) current page number
   rRegNumPages        = 15 , // Item sel/info: total number of pages
   rRegItemTypePlusIOH = 16 , // Item sel/info: regItemTypes: type of item, bit 7 indicates there's an assigned IOHandler (from TR mem menu), bit 6 that a /VMS package claims it (rsstItemExt) 
   rwRegMIDISettings   = 17 , // EEPROM stored: MIDI Settings reg, see RegMIDISettingsMasks
   rwRegMIDISettings2  = 18 , // EEPROM stored: MIDI Settings reg #2, see RegMIDISettingsMasks2
   rwRegPwrUpDefaults  = 19 , // EEPROM stored: power up default reg, see RegPowerUpDefaultMasks
   rwRegPwrUpDefaults2 = 20 , // EEPROM stored: power up default reg#2, see RegPowerUpDefaultMasks2
   rwRegTimezone       = 21 , // EEPROM stored: signed char for timezone: UTC +/-12 
   rwRegNextIOHndlr    = 22 , // EEPROM stored: Which IO handler will take over upone exit/execute/emulate
   rwRegSerialString   = 23 , // Write selected item (RegSerialStringSelect) to select/reset, then Serially read out until 0 read.
   wRegSearchLetterWAIT= 24 , // Put cursor on first menu item with letter written
   rRegSIDInitHi       = 25 , // SID Play Info: Init address Hi
   rRegSIDInitLo       = 26 , // SID Play Info: Init Address Lo
   rRegSIDPlayHi       = 27 , // SID Play Info: Play Address Hi
   rRegSIDPlayLo       = 28 , // SID Play Info: Play Address Lo
   rRegSIDDefSpeedHi   = 29 , // SID Play Info: Default CIA interrupt timer speed Hi
   rRegSIDDefSpeedLo   = 30 , // SID Play Info: Default CIA interrupt timer speed Lo
   rwRegSIDCurSpeedHi  = 31 , // SID Play Info: Current CIA interrupt timer speed Hi
   rwRegSIDCurSpeedLo  = 32 , // SID Play Info: Current CIA interrupt timer speed Lo
   wRegSIDSpeedChange  = 33 , // SID Play Control: Change speed as indicated by RegSIDSpeedChanges
   rwRegSIDSongNumZ    = 34 , // SID Play Info: Current Song Number (Zero Based)
   rRegSIDNumSongsZ    = 35 , // SID Play Info: Number of Songs in SID (Zero Based)
   wRegVid_TOD_Clks    = 36 , // C64/128 Video Standard and TOD clock frequencies, see RegVidTODClksMasks
   wRegIRQ_ACK         = 37 , // IRQ Ack from C64 app
   rwRegIRQ_CMD        = 38 , // IRQ Command from TeensyROM
   rwRegCodeStartPage  = 39 , // TR Code Start page in C64 RAM
   rwRegCodeLastPage   = 40 , // TR Code last page used in C64 RAM
   rwRegScratch        = 41 , // Bi-Directional Scratch Register
   rwRegColorRefStart  = 42 , // Color ref transfer eeprom<->C64, WAIT on Write
                              //offsets defined in enum ColorRefOffsets
   //NextReg = rwRegColorRefStart+NumColorRefs,
   wRegIRQNMITest      = 50 , // logs receipt of IRQ/DMA, and used for IO2 test via IO2Scratch
   wRegGameExROMCtl    = 51 , // Allows Exp Port test app to control Game and ExROM signals
   rwRegPwrUpDefaults3 = 52 , // EEPROM stored: power up default reg#3, see RegPowerUpDefaultMasks3
   rwRegMultiIOCfg2    = 53 , // EEPROM stored: Special IO config reg#2, see RegMultiIOCfg2Masks
   wRegMultiIOToggle   = 54 , // write a RegMultiIORows row (keys b-i, q, r): step that row of the Multi IO set to its next setting that fits (IOServices.h), and save it; nothing while Special IO is Off
  
   // These are used for the MIDI2SID app, keep in synch or make separate handler
   StartSIDRegs        = 64 , // start of SID Regs, matching SID Reg order ($D400)
   rRegSIDFreqLo1      = StartSIDRegs +  0, 
   rRegSIDFreqHi1      = StartSIDRegs +  1,
   rRegSIDDutyLo1      = StartSIDRegs +  2,
   rRegSIDDutyHi1      = StartSIDRegs +  3,
   rRegSIDVoicCont1    = StartSIDRegs +  4,
   rRegSIDAttDec1      = StartSIDRegs +  5,
   rRegSIDSusRel1      = StartSIDRegs +  6,
                                         
   rRegSIDFreqLo2      = StartSIDRegs +  7, 
   rRegSIDFreqHi2      = StartSIDRegs +  8,
   rRegSIDDutyLo2      = StartSIDRegs +  9,
   rRegSIDDutyHi2      = StartSIDRegs + 10,
   rRegSIDVoicCont2    = StartSIDRegs + 11,
   rRegSIDAttDec2      = StartSIDRegs + 12,
   rRegSIDSusRel2      = StartSIDRegs + 13,
                       
   rRegSIDFreqLo3      = StartSIDRegs + 14, 
   rRegSIDFreqHi3      = StartSIDRegs + 15,
   rRegSIDDutyLo3      = StartSIDRegs + 16,
   rRegSIDDutyHi3      = StartSIDRegs + 17,
   rRegSIDVoicCont3    = StartSIDRegs + 18,
   rRegSIDAttDec3      = StartSIDRegs + 19,
   rRegSIDSusRel3      = StartSIDRegs + 20,
                       
   rRegSIDFreqCutLo    = StartSIDRegs + 21,
   rRegSIDFreqCutHi    = StartSIDRegs + 22,
   rRegSIDFCtlReson    = StartSIDRegs + 23,
   rRegSIDVolFltSel    = StartSIDRegs + 24,
   EndSIDRegs          = StartSIDRegs + 25,
                       
   rRegSIDStrStart     = StartSIDRegs + 26,
   //  9: 3 chars per voice (oct, note, shrp)
   //  1: Out of voices indicator
   //  3: spaces betw
   // 14 total w// term:  ON# ON# ON# X
   rRegSIDOutOfVoices  = StartSIDRegs + 38,
   rRegSIDStringTerm   = StartSIDRegs + 39,

   IO1Size             = StartSIDRegs + 40, //last entry, sets size
};

#define    IO2Scratch     0x7F    //;Used for Expansion Port Test

#define    rRegIOHSwapPoll  0xFE  // High IO1: poll for IO handler swap completion after rCtlRunningPRG (see HandshakeSnoop)

enum RegIOHSwapStates     //rRegIOHSwapPoll values
{
   rihsBusy            = 0x00, // IO handler swap not yet complete, keep polling
   rihsReady           = 0xff, // IO handler swap complete, safe to proceed
};

enum RegIRQCommands       //rwRegIRQ_CMD, echoed to wRegIRQ_ACK
{
   ricmdNone           = 0, // no command, always 0 (init)
   ricmdAck1           = 1, // Ack1 response from C64 IRQ routine
   ricmdLaunch         = 2, // Launch app (set up before IRQ assert)
   ricmdSIDPause       = 3, // SID pause/play
   ricmdSIDInit        = 4, // re-init current SID (sub song # change)
   ricmdSetSIDSpeed    = 5, // Apply CIA timer reg values (rRegSIDCurSpeedHi/Lo)
   ricmdSIDVoiceMute   = 6, // Apply SID Voice Mute Settings
};

enum ColorRefOffsets       //Order matches TblEscC:
{
   EscBackgndColor     = 0, // Black   Screen Background
   EscBorderColor      = 1, // Purple  Screen Border
   EscTRBannerColor    = 2, // Purple  Top of screen banner color
   EscTimeColor        = 3, // Orange  Time Display & Waiting msg
   EscOptionColor      = 4, // Yellow  Input key option indication
   EscSourcesColor     = 5, // LtBlue  General text/descriptions
   EscNameColor        = 6, // LtGreen FIle names & other text
   NumColorRefs        = 7, // Number of color references

   //local use only, could re-factor for permanent change:
   EscMenuMiscColor    = EscNameColor,    // Was Green: Menu alt color
   EscTypeColor        = EscSourcesColor, // Was Blue : File types(only)
};

enum  RegSIDSpeedChanges  // wRegSIDSpeedChange
{
   rsscIncMajor        = 1, // inc major % units
   rsscDecMajor        = 2, // dec major % units
   rsscIncMinor        = 3, // inc minor % units
   rsscDecMinor        = 4, // dec minor % units
   rsscSetDefault      = 5, // Set Default Speed
   rsscToggleLogLin    = 6, // Toggle control type
};

enum RegSerialStringSelect // rwRegSerialString
{
   rsstItemName        = 0,  // Name of selected item
   rsstNextIOHndlrName = 1,  // IOHandler Name selected in rwRegNextIOHndlr
   rsstSerialStringBuf = 2,  // build SerialStringBuf prior to selecting
   rsstVersionNum      = 3,  // bare version string; no bundled program reads it since the banners moved to rsstBanner* below, kept for C64 programs outside this repo
   rsstShortDirPath    = 4,  // printable current path
   rsstSIDInfo         = 5,  // Info on last SID loaded
   rsstMachineInfo     = 6,  // Info on current machine vid/TOD clk (set when SID loaded)
   rsstSIDSpeed        = 7,  // Current SID playback speed
   rsstSIDSpeedCtlType = 8,  // Current SID Speed Control Type (Log/Lin)
   rsstItemExt         = 9,  // Extension of selected item, the type shown when a /VMS package claims it
   rsstBannerMenu      = 10, // row 0 of the main menu: version string centered in 40 columns (MakeBannerRow)
   rsstBannerSettings  = 11, // row 0 of Settings: version + " Settings", centered; the word is left off if it won't fit
   rsstBannerHelp      = 12, // row 0 of Help: version + " Help", the same way
   rsstBannerTest      = 13, // row 0 of the port tests: version + " Test", the same way
   rsstMultiIO         = 14, // Special IO On/Off, then the setting of each RegMultiIORows row but TDrive's (On/Off/a type or size, or -- where none fits): ten 0-ended fields (IOServices.h)
};

enum RegMultiIOBits  // eepAdMultiIOMask1 (bits 0-7) and eepAdMultiIOMask2 (bits 8-15): the services the "Multi IO" Special IO runs together (IOServices.h, IOH_MultiIO.c)
{
   mioMIDI             = 0x0001, // MIDI interface, of the type in eepAdMultiIOCfg1
   mioSwiftLink        = 0x0002, // SwiftLink / Turbo232 modem, with or without the browser (eepAdMultiIOCfg1)
   mioREU              = 0x0004, // REU (TR+ only), of the size in eepAdMultiIOCfg2
   mioGeoRAM           = 0x0008, // GeoRAM, of the size in eepAdMultiIOCfg2
   mioUSBMouse         = 0x0010, // USB mouse in (alone: the TR block device is GEOS's, see GeosIOHandler)
   mioTDrive           = 0x0020, // TDrive (reserved: no board runs it yet): its KERNAL on a TR+ C64, the agent otherwise or with miocTDriveAgent (IOS_Run)
   //                    0x00C0  reserved
   mioDebug            = 0x0100, // Debug: logs IO1/IO2 accesses, and incoming MIDI while MIDI is off
   mioKernalReplace    = 0x0200, // Kernal Replace, the <Shift-K> file (TR+ only; TDrive would run as the agent beside it)
   mioUSBKbdOut        = 0x0400, // USB Keyboard Out (IOH_UsbKbd.c; needs the USB_MIDI_SERIAL_KEYBOARD USB type)
   //                    0xF800  reserved for future handlers
};

enum RegMultiIOCfgMasks  // eepAdMultiIOCfg1 (bits 0-7) and eepAdMultiIOCfg2 (bits 8-15): settings of services in the Multi IO set
{
   miocMIDITypeMask    = 0x0007,     // MIDI interface type, the registers and IRQ of one of the MIDI Special IOs (4-7 reserved):
   miocMIDIDatel       = 0,          //    Datel/Siel $DE04-$DE07
   miocMIDISequential  = 1,          //    Sequential $DE00-$DE03
   miocMIDIPassport    = 2,          //    Passport/Sentech $DE08-$DE09
   miocMIDINamesoftIRQ = 3,          //    Namesoft $DE00-$DE03, IRQ
   miocSwiftMask       = 0x0018,     // SwiftLink (0x10 and 0x18 reserved):
   miocSwiftNoWeb      = 0x0008,     //    a terminal without the browser (ATBROWSE) and its 320 KB queue; clear: Turbo/Modem with it
   miocTDriveMask      = 0x00E0,     // TDrive (reserved with it; 0x80 reserved):
   miocTDriveAgent     = 0x0020,     //    always run the agent on a C64; clear: its KERNAL where that can run
   miocTDriveDMA       = 0x0040,     //    DMA (when ready; nothing reads it yet)
   miocRAMSizeMask     = 0x0F00,     // REU / GeoRAM size: 0 autosize (what RAM the rest of the set leaves), 7-14 (0x0700-0x0E00)
   miocRAMSizeShift    = 8,          //    128 KB-16 MB, 2^(10+value) bytes; 1-6 and 15 unused
   miocAllowUntested   = 0x8000,     // offer and run sets that fit but no one has tested on hardware (IOS_Allowed); the top bit of
   //                                   eepAdMultiIOCfg2, beside the REU / GeoRAM size
};

enum RegMultiIORows  // wRegMultiIOToggle: the rows of the settings page; its keys are in Pg_TRSettings.asm MultiIOKeyRows (IOServices.h IOSRows)
{
   mrowMIDI            = 0,          // b  Off, Datel/Siel, Sequential, Passport/Sent, Namesoft IRQ
   mrowSwiftLink       = 1,          // c  Off, On (no browser), Web (with the browser)
   mrowREU             = 2,          // d  Off, On
   mrowGeoRAM          = 3,          // e  Off, On
   mrowKernalReplace   = 4,          // g  Off, On
   mrowTDrive          = 5,          // h  reserved for TDrive: no row on the page yet
   mrowDebug           = 6,          // i  Off, On
   mrowUSBMouse        = 7,          // f  USB Mouse In: Off, On
   mrowUntested        = 8,          // r  Hide, Allow: sets that fit but aren't tested (miocAllowUntested)
   mrowUSBKbdOut       = 9,          // q  USB Keyboard Out: Off, On
   mrowNum             = 10,
};

enum RegVidTODClksMasks
{  //wRegVid_TOD_Clks, set once by MainMenu.asm on startup
   rvtcNTSC            = 0b00000001, // bit 0, 1=NTSC, 0=PAL  <- do not change location
   rvtc60Hz            = 0b00000010, // bit 1, 1=60Hz TOD, 0=50Hz
   rvtcC128            = 0b00000100, // bit 2, 1=C128 (VIC-IIe), from $D030 bit 1 reading 0 and $D03F bit 7 reading 1
};

enum RegPowerUpDefaultMasks
{  //eepAdPwrUpDefaults, rwRegPwrUpDefaults
   rpudSIDPauseMask    = 0b00000001, // rwRegPwrUpDefaults bit 0, 1=SID music paused
   rpudNetTimeMask     = 0b00000010, // rwRegPwrUpDefaults bit 1, 1=synch RTC to net time
   rpudShowExtension   = 0b00000100, // rwRegPwrUpDefaults bit 2, 1=show file extensions
   rpudClock12_24hr    = 0b00001000, // rwRegPwrUpDefaults bit 3, 1=24 hour clock displayed
   rpudJoySpeedMask    = 0b11110000, // rwRegPwrUpDefaults bits 4-7=Joystick2 speed setting
};

enum RegPowerUpDefaultMasks2  //SerCtl bits match TblMsgHostSerCtl and TblAltButtons
{  //eepAdPwrUpDefaults2, rwRegPwrUpDefaults2

                                        // bit 0 unused, for future hosted serial devices(?)
   rpud2HostSerCtlMask    = 0b00000110, // mask of all host serial control devices
   rpud2HostSerCtlMaskInv = 0b11111001, // Inverted mask of all host serial control devices
   //match TblMsgHostSerCtl
   rpud2NFCEnabled        = 0b00000010, // bit 1, 1=NFC Enabled
   rpud2TRContEnabled     = 0b00000100, // bit 2, 1=TRCont Enabled
   
   rpud2AltBtnActionMask  = 0b00111000, // mask of all Alternate Button Action options
  rpud2AltBtnActionMaskInv= 0b11000111, // Inverted mask of all Alternate Button Action options
   //match TblMsgAltBtnAction
   rpud2AltBtnAutoLaunch  = 0b00000000, // bits 5:3, 000 = AutoLaunch (default = 0)
   rpud2AltBtnPause       = 0b00001000, // bits 5:3, 001 = Pause C64
   rpud2AltBtnTRMenu      = 0b00010000, // bits 5:3, 010 = TRMenu    
   rpud2AltBtnRebootTR    = 0b00011000, // bits 5:3, 011 = Reboot    
   rpud2AltBtnNone        = 0b00100000, // bits 5:3, 100 = None      
   NumAltButtons          =          5, // Update to indicate number of alt button options
   rpud2AltBtnUnused1     = 0b00101000, // bits 5:3, 101 = Unused1   
   rpud2AltBtnUnused2     = 0b00110000, // bits 5:3, 110 = Unused2   
   rpud2AltBtnUnused3     = 0b00111000, // bits 5:3, 111 = Unused3   
   
   rpud2TRAutoLaunch      = 0b01000000, // bit 6, 1=Auto-Launch Enabled
   rpud2TRTCPListen       = 0b10000000, // bit 7, 1=TCP Listen Enabled
};

enum RegPowerUpDefaultMasks3
{  //eepAdPwrUpDefaults3, rwRegPwrUpDefaults3
   rpud3ResetDetectDisable= 0b10000000, // bit 7, 1=External Reset Detect Disabled (0=enabled/default)
   rpud3FreezerREUDisable = 0b01000000, // bit 6, 1=TR+ REU not added to SSv5/RetroReplay/FC3 101% (0=added/default)
                                        // bit 5 unused
   rpud3MouseDividerMask  = 0b00011111, // bits 4:0, USB mouse step divider 1-31 (0=rpud3MouseDividerDefault)
  rpud3MouseDividerMaskInv= 0b11100000, // Inverted mask of the USB mouse step divider
 rpud3MouseDividerDefault =          4, // USB mice count ~1000 per inch; GEOS's screen is 320 wide
};

enum RegMultiIOCfg2Masks
{  //eepAdMultiIOCfg2, rwRegMultiIOCfg2
   rmio2RAMSizeMask    = 0b00001111, // bits 3:0, REU/GeoRAM size: 2^(10+value) bytes, 0=as much RAM as fits (default)
  rmio2RAMSizeMaskInv  = 0b11110000, // Inverted mask of the REU/GeoRAM size
   rmio2RAMSizeMin     =          7, // 128K; 1-6 and 15 are unused, and read as 0
   rmio2RAMSizeMaxRAM  =          9, // 512K, the most kept in RAM and the most GeoRAM can have; above it the REU is on the SD card
   rmio2RAMSizeMax     =         14, // 16M
                                     // bits 6:4 unused; bit 7 is the Multi IO set's miocAllowUntested (key r)
};

enum RegMIDISettingsMasks
{  //eepAdMIDISettings, rwRegMIDISettings
   rMIDISetNoteOffOnEn           = 0b00000001, 
   rMIDISetAfterTouchPolyEn      = 0b00000010, 
   rMIDISetControlChangeEn       = 0b00000100, 
   rMIDISetProgramChangeEn       = 0b00001000, 
   rMIDISetAfterTouchEn          = 0b00010000, 
   rMIDISetPitchChangeEn         = 0b00100000, 
   rMIDISetSystemExclusiveEn     = 0b01000000, 
   rMIDISetTimeCodeQuarterFrameEn= 0b10000000, 
};

enum RegMIDISettingsMasks2
{  //eepAdMIDISettings2, rwRegMIDISettings2
   rMIDISet2SongPositionEn       = 0b00000001, 
   rMIDISet2SongSelectEn         = 0b00000010, 
   rMIDISet2TuneRequestEn        = 0b00000100, 
   rMIDISet2RealTimeSystemEn     = 0b00001000, 
   //bits 7:4 unused, initialized to 0
};

enum RegStatusTypes  //rwRegStatus, match StatusFunction order
{
   rsChangeMenu         = 0x00,
   rsStartItem          = 0x01,
   rsSetRTCfromNet      = 0x02,
   rsC64TODfromRTC      = 0x03,
   rsIOHWSelInit        = 0x04, //C64 code is executing transferred PRG, change IO1 handler
   rsWriteEEPROM        = 0x05,
   rsMakeBuildCPUInfoStr= 0x06,
   rsUpDirectory        = 0x07,
   rsSearchForLetter    = 0x08,
   rsLoadSIDforXfer     = 0x09,
   rsNextPicture        = 0x0a,
   rsLastPicture        = 0x0b,
   rsWriteNFCTagCheck   = 0x0c,
   rsWriteNFCTag        = 0x0d,
   rsNFCReEnable        = 0x0e,
   rsSetBackgroundSID   = 0x0f,
   rsSetAutoLaunch      = 0x10,
   rsClearAutoLaunch    = 0x11, //no longer used
   rsNextTextFile       = 0x12,
   rsLastTextFile       = 0x13,
   rsIOHWNextInit       = 0x14, //no longer used
   rsMountDxxFile       = 0x15,
   rsHotKeySetLaunch    = 0x16,
   rsNetListenInit      = 0x17,
   rsSetKERNALBin       = 0x18,
   rsKERNALPreStart     = 0x19,
   rsSetREUFile         = 0x1a,
   rsMakeFilenameStr    = 0x1b,
   rsRTCAdjust          = 0x1c,
   rsForceEthInit       = 0x1d,
   rsExtPortCheck       = 0x1e,
   rsExpPortDMA         = 0x1f,
   //Extension host management, driven from the Installed Extensions page. All
   //three are present in every main image so the dispatch table keeps its indices;
   //without the loader compiled in they say so and change nothing.
   rsMakeExtHostStr     = 0x20,
   rsUninstallExtHost   = 0x21,
   rsShowExtPackages    = 0x22,
   rsDeleteFileCheck    = 0x23, //the highlighted SD/USB file: show it, and in rwRegScratch whether it can go
   rsDeleteFile         = 0x24, //remove it and reload the listing; rwRegScratch reports success
   rsOpenInHost         = 0x25, //open the selected file in the installed extension host (today an SD .sid in SIDHost), or say why not
   rsMakeRTCDateStr     = 0x26, //the RTC's local date
   rsMultiIOChange      = 0x27, //step a row of the Multi IO set (wRegMultiIOToggle) and save it

   rsNumStatusTypes     = 0x28,

   rsReady              = 0x5a, //FW->64 (Rd) update finished (done, abort, or otherwise)
   rsC64Message         = 0xa5, //FW->64 (Rd) message for the C64, set to continue when finished
   rsContinue           = 0xc3, //64->FW (Wr) Tells the FW to continue with update

};

enum RegMenuTypes //must match TblMsgMenuName order/qty, also used by UI/serial for DriveType
{
   rmtUSBDrive  = 0,
   rmtSD        = 1,
   rmtTeensy    = 2,
   
   rmtNumTypes  = 3
};

enum RegCtlCommands
{
   rCtlVanishROM            =  0,
   rCtlBasicReset           =  1, // No longer Used!
   rCtlStartSelItemWAIT     =  2,
   rCtlSetRTCfromNetWAIT    =  3, // Synchs the Teensy RTC with time acquired from Ethernet
   rCtlC64TODfromRTCWAIT    =  4, // Sets the IO1 TOD regs with the current RTC Time
   rCtlRunningPRG           =  5, // final signal before running prg, allows IO1 handler change
   rCtlMakeInfoStrWAIT      =  6, // MakeBuildCPUInfo
   rCtlUpDirectoryWAIT      =  7,
   rCtlLoadSIDWAIT          =  8, //load .sid file to RAM buffer and prep for x-fer
   rCtlNextPicture          =  9, 
   rCtlLastPicture          = 10, 
   rCtlRebootTeensyROM      = 11, 
   rCtlWriteNFCTagCheckWAIT = 12,
   rCtlWriteNFCTagWAIT      = 13,
   rCtlNFCReEnableWAIT      = 14,
   rCtlSetBackgroundSIDWAIT = 15,
   rCtlSetAutoLaunchWAIT    = 16,
   rCtlClearAutoLaunchWAIT  = 17,
   rCtlNextTextFile         = 18,
   rCtlLastTextFile         = 19,
   rCtlMountDxxFileWAIT     = 20,
   rCtlHotKeySetLaunch      = 21,
   rCtlNetListenInitWAIT    = 22,
   rCtlSetKERNALBinWAIT     = 23,
   rCtlKERNALPreStartWAIT   = 24,
   rCtlSetREUFileWAIT       = 25,
   rCtlReturnToMainMenu     = 26, 
   
   rCtlMakeStrWAIT_First    = 27, // FIRST of a linear series that uses MakeFilenameStr
      rCtlMakeKernalStrWAIT    = 27, 
      rCtlMakeREUStrWAIT       = 28, 
      rCtlMakeSIDStrWAIT       = 29, 
      rCtlMakeAutoLStrWAIT     = 30, 
      rCtlMakeHotKey1WAIT      = 31, 
      rCtlMakeHotKey2WAIT      = 32, 
      rCtlMakeHotKey3WAIT      = 33, 
      rCtlMakeHotKey4WAIT      = 34, 
      rCtlMakeHotKey5WAIT      = 35, 
      rCtlMakeEthMACWAIT       = 36, 
      rCtlMakeEthIPAcqTypeWAIT = 37, 
      rCtlMakeEthDHCPTOWAIT    = 38, 
      rCtlMakeEthDHCPRespTOWAIT= 39, 
      rCtlMakeEthStatDNSIPWAIT = 40, 
      rCtlMakeEthStatGatewWAIT = 41, 
      rCtlMakeEthStatSubMskWAIT= 42, 
      rCtlMakeEthStatIPWAIT    = 43, 
      rCtlMakeEthLocalIPWAIT   = 44,
      rCtlMakeEthLocalSubMskWAIT=45,  
      rCtlMakeEthLocalGatewWAIT= 46, 
   rCtlMakeStrWAIT_Last     = 46, // LAST of a linear series that uses MakeFilenameStr

   rCtlRTCAdjWAIT_First     = 47, // FIRST of a linear series that uses RTCAdjust
      rCtlRTCAdj_Hrs_Up_WAIT   = 47, 
      rCtlRTCAdj_Hrs_Dn_WAIT   = 48, 
      rCtlRTCAdj_Min_Up_WAIT   = 49, 
      rCtlRTCAdj_Min_Dn_WAIT   = 50, 
      rCtlRTCAdj_Sec_Up_WAIT   = 51, 
      rCtlRTCAdj_Sec_Dn_WAIT   = 52, 
   rCtlRTCAdjWAIT_Last      = 52, // LAST of a linear series that uses RTCAdjust
   rCtlForceEthInitWAIT     = 53,
   rCtlExtPortCheckWAIT     = 54,
   rCtlExpPortDMAWAIT       = 55,
   rCtlMakeExtHostStrWAIT   = 56, // installed host name, ABI and services, into SerialStringBuf
   rCtlUninstallExtHostWAIT = 57, // erase the host slot; reboots unless it was already blank
   rCtlBootComplete         = 58, // menu finished booting: sets BootComplete, reported by the version command
   rCtlBootInProgress       = 59, // clears BootComplete: a remote launch on reset returned and the menu is finishing its boot
   rCtlShowExtPackagesWAIT  = 60, // the /VMS packages on SD, sent as one message per row
   rCtlDeleteFileCheckWAIT  = 61, // show the highlighted SD/USB file and, in rwRegScratch, whether it can be deleted
   rCtlDeleteFileWAIT       = 62, // delete it and reload the listing; rwRegScratch reports success
   rCtlOpenInHostWAIT       = 63, // Shift+S: open the selected file in the installed extension host (reboots), or say why not

   rCtlRTCDateAdjWAIT_First = 64, // FIRST of a second linear series that uses RTCAdjust
      rCtlRTCAdj_Year_Up_WAIT  = 64,
      rCtlRTCAdj_Year_Dn_WAIT  = 65,
      rCtlRTCAdj_Mon_Up_WAIT   = 66,
      rCtlRTCAdj_Mon_Dn_WAIT   = 67,
      rCtlRTCAdj_Day_Up_WAIT   = 68,
      rCtlRTCAdj_Day_Dn_WAIT   = 69,
   rCtlRTCDateAdjWAIT_Last  = 69, // LAST of that series
   rCtlMakeRTCDateStrWAIT   = 70, // the RTC's local date as YYYY-MM-DD, into SerialStringBuf; also sets the IO1 TOD regs

};                               
                                 
enum regItemTypes //synch with TblItemType
{
   rtNone        = 0,
   rtUnknown     = 1,
   rtDirectory   = 2,  //file extensions hideable higher than this
   rtD64         = 3,
   rtD71         = 4, 
   rtD81         = 5, 
   rtFilePrg     = 6,   //always first valid executable file type
   rtFileCrt     = 7, 
   rtFileHex     = 8, 
   rtFileP00     = 9, 
   rtFileSID     = 10,
   rtFileKla     = 11,
   rtFileArt     = 12, 
   rtFileTxt     = 13, 
   rtFilePETSCII = 14, 
   rtBin16k      = 15, 
   rtBin8kHi     = 16, 
   rtBin8kLo     = 17, 
   rtBinC128     = 18, 
   rtFileREU     = 19,
   rtFileTRH     = 20,
   rtGEOS        = 21,
   rtFileZip     = 22,

   //63 max: rRegItemTypePlusIOH uses bit 7 (assigned IOH) and bit 6 (/VMS claim),
   //and TblItemType's mult by 4 limits it to 63 as well
};

//   !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!  End C64 matching  !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!


struct StructMenuItem
{
  unsigned char ItemType;       //1  regItemTypes 
  uint8_t IOHndlrAssoc;         //1  enumIOHandlers (Teensy Mem Menu only)
  char *Name;                   //4
  uint8_t *Code_Image;          //1
  uint32_t Size;                //4
};

enum enumIOHandlers //Synch order/qty with IOHandler[] (IOHandlers.h)
{
//manually selectable:
   IOH_None,   //always 0
#ifndef MinimumBuild
   // only supported in full build:
      IOH_Swiftlink,
      IOH_SwiftlinkLite,
      IOH_MIDI_Datel,      
      IOH_MIDI_Sequential, 
      IOH_MIDI_Passport,   
      IOH_MIDI_NamesoftIRQ,
   #ifdef Fab04_REU
      IOH_REU,
   #endif 
   #ifdef Fab04_KernalReplace
      IOH_KernalReplace,
   #endif  
      IOH_Debug,
   #ifdef Fab04_REU
      IOH_REU_TRPage,
   #endif
      IOH_GeoRAM,
      IOH_USBMouse,
      IOH_UsbKbd,   //held in every build, so Multi IO keeps its number (runs as None without USB_MIDI_SERIAL_KEYBOARD)
      IOH_MultiIO,         //the services in eepAdMultiIOMask1/2 together (IOH_MultiIO.c): with None, all the a/A list has (Special IO On/Off). The single services above still run for GEOS, the C128, the freezers

   //*not* manually selectable, see LastSelectableIOH
      
      IOH_TeensyROM, 
   #ifdef Fab04_Freezers
      IOH_SuperSnapshotV5,
      IOH_RetroReplay,
      IOH_FinalCartridgeIII,
      IOH_ActionReplay,
      IOH_RetroReplay_REU,
      IOH_FCIII_101_REU,
      IOH_SuperSnapshotV5_REU,
   #endif
      IOH_ASID,
      IOH_TR_BASIC,
#endif  //full build only above here

   IOH_EpyxFastLoad,
   IOH_MagicDesk,
   IOH_Dinamic,
   IOH_Ocean1,
   IOH_FunPlay,
   IOH_SuperGames,
   IOH_C64GameSystem3,
   IOH_EasyFlash,
   IOH_ZaxxonSuper,
   IOH_GMod2,
   IOH_MagicDesk2,
   
   
   IOH_Num_Handlers       //always last
};

// StructMenuItem.IOHndlrAssoc from IOH_MIOSet up: the program runs as Multi IO with this set, merged with some of the default set
// when Special IO is On (IOSMenuSets and IOS_LaunchSet in IOServices.h, one row each, in this order)
#define IOH_MIOSet 0x80
enum enumMenuMIOSets
{
   MIO_SwiftLink = IOH_MIOSet,
   MIO_USBMouse,
   MIO_REU,
   MIO_MIDIDatel,
   MIO_MIDISequential,
   MIO_MIDIPassport,
   MIO_NumSets            //always last
};

#define LastSelectableIOH  IOH_USBMouse  //127 max.  Used in IOH_TeensyROM.c for Special IO display/select
#ifndef MinimumBuild
   #undef LastSelectableIOH
   #define LastSelectableIOH  IOH_MultiIO   //a/A steps between None and Multi IO only (IOS_InList, IOServices.h)
#endif
