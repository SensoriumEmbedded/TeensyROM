// SPDX-License-Identifier: MIT
// docs/Architecture/Settings-Catalog.md lists this table; Source/Teensy/tests/settings.test.js keeps the two in step.
#pragma once

#ifdef Fab04_REU
   #define sfNeedsREU 0
#else
   #define sfNeedsREU sfAbsent
#endif
#ifdef Fab04_KernalReplace
   #define sfNeedsKernalReplace 0
#else
   #define sfNeedsKernalReplace sfAbsent
#endif
#ifdef USB_MIDI_SERIAL_KEYBOARD
   #define sfNeedsUSBKeyboard 0
#else
   #define sfNeedsUSBKeyboard sfAbsent
#endif
#ifdef Fab04_Freezers
   #define sfNeedsFreezers 0
#else
   #define sfNeedsFreezers sfAbsent
#endif
#ifdef Fab04_BiDirReset
   #define sfNeedsBiDirReset 0
#else
   #define sfNeedsBiDirReset sfAbsent
#endif
#ifdef Fab04_SpecialButton
   #define sfNeedsSpecialButton 0
   #define DefAltButton abAutoLaunch
#else
   #define sfNeedsSpecialButton sfAbsent
   #define DefAltButton abNone
#endif

static const SettingChoice SpecialIOChoices[] PROGMEM =
{
   {IOH_None,    "off", "Off"},
   {IOH_MultiIO, "on",  "On"},
};

// A service's choices are the settings of its row in IOSSettings, in the same order
static const SettingChoice OffOnChoices[] PROGMEM =
{
   {0, "off", "Off"},
   {1, "on",  "On"},
};

static const SettingChoice MIDIChoices[] PROGMEM =
{
   {0, "off",        "Off"},
   {1, "datel",      "Datel/Siel"},
   {2, "sequential", "Sequential"},
   {3, "passport",   "Passport/Sent"},
   {4, "namesoft",   "Namesoft IRQ"},
};

static const SettingChoice SwiftLinkChoices[] PROGMEM =
{
   {0, "off", "Off"},
   {1, "on",  "On"},
   {2, "web", "Web"},
};

static const SettingChoice UntestedIOChoices[] PROGMEM =
{
   {0, "off", "Hide"},
   {1, "on",  "Allow"},
};

static const SettingChoice REUSizeChoices[] PROGMEM =
{
   {0,                  "auto",     "Auto (RAM)"},
   {rmio2RAMSizeMin,    "ram_128k", "128K (RAM)"},
   {8,                  "ram_256k", "256K (RAM)"},
   {rmio2RAMSizeMaxRAM, "ram_512k", "512K (RAM)"},
   {10,                 "sd_1m",    "1MB (SD)"},
   {11,                 "sd_2m",    "2MB (SD)"},
   {12,                 "sd_4m",    "4MB (SD)"},
   {13,                 "sd_8m",    "8MB (SD)"},
   {rmio2RAMSizeMax,    "sd_16m",   "16MB (SD)"},
};

static const SettingChoice HostSerialChoices[] PROGMEM =
{
   {hsNone,      "none",       "None"},
   {hsNFC,       "nfc",        "NFC"},
   {hsTRControl, "tr_control", "TRCont"},
};

static const SettingChoice AltButtonChoices[] PROGMEM =
{
   {abAutoLaunch, "autolaunch", "AutoLaunch"},
   {abPause,      "pause",      "Pause/Unp"},
   {abTRMenu,     "tr_menu",    "TR Menu"},
   {abRebootTR,   "reboot",     "Reboot TR"},
   {abNone,       "none",       "None"},
};

static const SettingChoice ColorChoices[] PROGMEM =
{
   {PokeBlack,   "black",       "Black"},
   {PokeWhite,   "white",       "White"},
   {PokeRed,     "red",         "Red"},
   {PokeCyan,    "cyan",        "Cyan"},
   {PokePurple,  "purple",      "Purple"},
   {PokeGreen,   "green",       "Green"},
   {PokeBlue,    "blue",        "Blue"},
   {PokeYellow,  "yellow",      "Yellow"},
   {PokeOrange,  "orange",      "Orange"},
   {PokeBrown,   "brown",       "Brown"},
   {PokeLtRed,   "light_red",   "Light Red"},
   {PokeDrkGrey, "dark_gray",   "Dark Gray"},
   {PokeMedGrey, "medium_gray", "Medium Gray"},
   {PokeLtGreen, "light_green", "Light Green"},
   {PokeLtBlue,  "light_blue",  "Light Blue"},
   {PokeLtGrey,  "light_gray",  "Light Gray"},
};

#define BoolSetting(Key, Label, Group, Flags, Mask, Mirror, EepAddr, Default) \
   {Key, Label, Group, stBool, Flags, Mask, Mirror, EepAddr, 0, 0, 1, Default, NULL, 0}
#define EnumSetting(Key, Label, Group, Flags, Mask, Mirror, EepAddr, Default, Table) \
   {Key, Label, Group, stEnum, Flags, Mask, Mirror, EepAddr, 0, 0, 0xff, Default, Table, sizeof(Table)/sizeof(Table[0])}
#define IntSetting(Key, Label, Group, Type, Flags, Mask, Mirror, EepAddr, Min, Max, Default) \
   {Key, Label, Group, Type, Flags, Mask, Mirror, EepAddr, 0, Min, Max, Default, NULL, 0}
#define BlockSetting(Key, Label, Group, Type, Flags, EepAddr, Size) \
   {Key, Label, Group, Type, Flags, 0, NoMirror, EepAddr, 0, 0, Size, 0, NULL, 0}
// Its default, off, is the 0 that SetEEPDefaults writes to everything from eepAdMPESettings on
#define ServiceSetting(Key, Label, Flags, Row, Table) \
   {Key, Label, sgGeneral, stService, Flags, 0, NoMirror, eepAdMultiIOMask1, Row, 0, sizeof(Table)/sizeof(Table[0]) - 1, 0, Table, sizeof(Table)/sizeof(Table[0])}

#define HotKeySetting(Num) \
   BlockSetting("hot_key_" #Num, "Hot Key #" #Num, sgHotKeys, stPath, 0, eepAdHotKeyPaths + (Num-1)*MaxPathLength, MaxPathLength)
#define ColorSetting(Key, Label, Ref, Default) \
   EnumSetting(Key, Label, sgColors, 0, 0xff, rwRegColorRefStart + Ref, eepAdColorRefStart + Ref, Default, ColorChoices)
#define MIDISetting(Key, Label, Mask) \
   BoolSetting(Key, Label, sgMIDI, sfLaunch, Mask, rwRegMIDISettings, eepAdMIDISettings, 1)
#define MIDISetting2(Key, Label, Mask) \
   BoolSetting(Key, Label, sgMIDI, sfLaunch, Mask, rwRegMIDISettings2, eepAdMIDISettings2, 1)

static const SettingDef SettingDefs[NumSettings] PROGMEM =
{
   [stgSpecialIO]      = EnumSetting("special_io", "Special IO", sgGeneral, sfLaunch, 0xff, rwRegNextIOHndlr, eepAdNextIOHndlr, IOH_None, SpecialIOChoices),
   [stgMIDI]           = ServiceSetting("midi", "MIDI", sfLaunch, mrowMIDI, MIDIChoices),
   [stgSwiftLink]      = ServiceSetting("swiftlink", "SwiftLink", sfLaunch, mrowSwiftLink, SwiftLinkChoices),
   [stgREU]            = ServiceSetting("reu", "REU", sfLaunch | sfNeedsREU, mrowREU, OffOnChoices),
   [stgGeoRAM]         = ServiceSetting("georam", "GeoRAM", sfLaunch, mrowGeoRAM, OffOnChoices),
   [stgUSBMouse]       = ServiceSetting("usb_mouse", "USB Mouse In", sfLaunch, mrowUSBMouse, OffOnChoices),
   [stgKernalReplace]  = ServiceSetting("kernal_replace", "Kernal Repl", sfLaunch | sfNeedsKernalReplace, mrowKernalReplace, OffOnChoices),
   [stgUSBKeyboard]    = ServiceSetting("usb_keyboard", "USB Keyboard Out", sfLaunch | sfNeedsUSBKeyboard, mrowUSBKbdOut, OffOnChoices),
   [stgDebug]          = ServiceSetting("debug", "Debug", sfLaunch, mrowDebug, OffOnChoices),
   [stgUntestedIO]     = ServiceSetting("untested_io", "Untested IO combos", 0, mrowUntested, UntestedIOChoices),
   [stgKernalFile]     = BlockSetting("kernal_file", "Kernal replace file", sgGeneral, stPath, sfLaunch | sfNeedsKernalReplace, eepAdKERNALBinName, MaxPathLength),
   [stgREUFile]        = BlockSetting("reu_file", "REU Pre-load/save file", sgGeneral, stPath, sfLaunch | sfNeedsREU, eepAdREUFilename, MaxPathLength),
   [stgREUSize]        = EnumSetting("reu_size", "REU Size", sgGeneral, sfLaunch | sfNeedsREU, rmio2RAMSizeMask, rwRegMultiIOCfg2, eepAdMultiIOCfg2, 0, REUSizeChoices),
   [stgHostSerial]     = EnumSetting("host_serial", "USB Host Serial Dev", sgGeneral, sfReboot, rpud2HostSerCtlMask, rwRegPwrUpDefaults2, eepAdPwrUpDefaults2, hsNone, HostSerialChoices),
   [stgAltButton]      = EnumSetting("alt_button", "Alt Btn Action", sgGeneral, sfLaunch | sfNeedsSpecialButton, rpud2AltBtnActionMask, rwRegPwrUpDefaults2, eepAdPwrUpDefaults2, DefAltButton, AltButtonChoices),
   [stgJoystick2Speed] = IntSetting("joystick2_speed", "Joystick2 Speed", sgGeneral, stInt, 0, rpudJoySpeedMask, rwRegPwrUpDefaults, eepAdPwrUpDefaults, 0, 15, 9),
   [stgShowExtensions] = BoolSetting("show_extensions", "Show File Extensions", sgGeneral, 0, rpudShowExtension, rwRegPwrUpDefaults, eepAdPwrUpDefaults, 0),
   [stgResetDetect]    = BoolSetting("reset_detect", "Ext Reset Detect", sgGeneral, sfLaunch | sfInverted | sfNeedsBiDirReset, rpud3ResetDetectDisable, rwRegPwrUpDefaults3, eepAdPwrUpDefaults3, 1),
   [stgFreezerREU]     = BoolSetting("freezer_reu", "RR/FC3-101/SS REU", sgGeneral, sfLaunch | sfInverted | sfNeedsFreezers, rpud3FreezerREUDisable, rwRegPwrUpDefaults3, eepAdPwrUpDefaults3, 1),
   [stgMouseDivider]   = IntSetting("usb_mouse_divider", "USB Mouse Divider", sgGeneral, stInt, sfLaunch | sfZeroIsDefault, rpud3MouseDividerMask, rwRegPwrUpDefaults3, eepAdPwrUpDefaults3, 1, rpud3MouseDividerMask, rpud3MouseDividerDefault),

   [stgBackgroundSID]     = BoolSetting("background_sid", "Play selected SID", sgStartup, sfInverted, rpudSIDPauseMask, rwRegPwrUpDefaults, eepAdPwrUpDefaults, 1),
   [stgBackgroundSIDFile] = BlockSetting("background_sid_file", "SID file", sgStartup, stDriveFile, 0, eepAdDefaultSID, MaxPathLength),
   [stgTCPListen]         = BoolSetting("tcp_listen", "Enable TCP Listener", sgStartup, sfReboot, rpud2TRTCPListen, rwRegPwrUpDefaults2, eepAdPwrUpDefaults2, 0),
   [stgNetTime]           = BoolSetting("net_time", "Synch RTC via net", sgStartup, 0, rpudNetTimeMask, rwRegPwrUpDefaults, eepAdPwrUpDefaults, 0),
   [stgAutolaunch]        = BoolSetting("autolaunch", "Auto-Launch Enable", sgStartup, 0, rpud2TRAutoLaunch, rwRegPwrUpDefaults2, eepAdPwrUpDefaults2, 0),
   [stgAutolaunchFile]    = BlockSetting("autolaunch_file", "Auto-Launch file", sgStartup, stPath, 0, eepAdAutolaunchName, MaxPathLength),

   [stgHotKey1] = HotKeySetting(1),
   [stgHotKey2] = HotKeySetting(2),
   [stgHotKey3] = HotKeySetting(3),
   [stgHotKey4] = HotKeySetting(4),
   [stgHotKey5] = HotKeySetting(5),

   [stgColorBackground] = ColorSetting("color_background", "Screen Background", EscBackgndColor, PokeBlack),
   [stgColorBorder]     = ColorSetting("color_border", "Screen Border", EscBorderColor, PokePurple),
   [stgColorBanner]     = ColorSetting("color_banner", "Top of screen banner color", EscTRBannerColor, PokePurple),
   [stgColorTime]       = ColorSetting("color_time", "Time Display & Headings", EscTimeColor, PokeLtRed),
   [stgColorOption]     = ColorSetting("color_option", "Input key option indicator", EscOptionColor, PokeYellow),
   [stgColorText]       = ColorSetting("color_text", "General text/descriptions", EscSourcesColor, PokeLtBlue),
   [stgColorName]       = ColorSetting("color_name", "File names & Values", EscNameColor, PokeLtGreen),

   [stgMIDINoteOnOff]      = MIDISetting("midi_note_on_off", "Note Off/On", rMIDISetNoteOffOnEn),
   [stgMIDIPolyAftertouch] = MIDISetting("midi_poly_aftertouch", "AfterTouch Poly", rMIDISetAfterTouchPolyEn),
   [stgMIDIControlChange]  = MIDISetting("midi_control_change", "Control Change", rMIDISetControlChangeEn),
   [stgMIDIProgramChange]  = MIDISetting("midi_program_change", "Program Change", rMIDISetProgramChangeEn),
   [stgMIDIAftertouch]     = MIDISetting("midi_aftertouch", "AfterTouch", rMIDISetAfterTouchEn),
   [stgMIDIPitchBend]      = MIDISetting("midi_pitch_bend", "Pitch Change", rMIDISetPitchChangeEn),
   [stgMIDISysEx]          = MIDISetting("midi_sysex", "System Exclusive", rMIDISetSystemExclusiveEn),
   [stgMIDITimeCode]       = MIDISetting("midi_time_code", "TimeCode QuarterFrame", rMIDISetTimeCodeQuarterFrameEn),
   [stgMIDISongPosition]   = MIDISetting2("midi_song_position", "Song Position", rMIDISet2SongPositionEn),
   [stgMIDISongSelect]     = MIDISetting2("midi_song_select", "Song Select", rMIDISet2SongSelectEn),
   [stgMIDITuneRequest]    = MIDISetting2("midi_tune_request", "Tune Request", rMIDISet2TuneRequestEn),
   [stgMIDIRealTime]       = MIDISetting2("midi_real_time", "Real Time System", rMIDISet2RealTimeSystemEn),

   [stgClock24h] = BoolSetting("clock_24h", "24 hour clock", sgTime, 0, rpudClock12_24hr, rwRegPwrUpDefaults, eepAdPwrUpDefaults, 0),
   [stgTimezone] = IntSetting("timezone", "Local Time Zone", sgTime, stInt, sfSigned, 0xff, rwRegTimezone, eepAdTimezone, -24, 28, 0),

   [stgDHCP]                = BoolSetting("dhcp", "DHCP", sgNetwork, sfReboot, 0x01, NoMirror, eepAdDHCPEnabled, 1),
   [stgMAC]                 = BlockSetting("mac", "MAC Address", sgNetwork, stMAC, sfReboot, eepAdMyMAC, 6),
   [stgIP]                  = BlockSetting("ip", "Static IP", sgNetwork, stIPv4, sfReboot, eepAdMyIP, 4),
   [stgDNSIP]               = BlockSetting("dns_ip", "DNS IP", sgNetwork, stIPv4, sfReboot, eepAdDNSIP, 4),
   [stgGatewayIP]           = BlockSetting("gateway_ip", "Gateway IP", sgNetwork, stIPv4, sfReboot, eepAdGtwyIP, 4),
   [stgSubnetMask]          = BlockSetting("subnet_mask", "Subnet Mask", sgNetwork, stIPv4, sfReboot, eepAdMaskIP, 4),
   [stgDHCPTimeout]         = IntSetting("dhcp_timeout", "Init Timeout", sgNetwork, stWord, sfReboot, 0, NoMirror, eepAdDHCPTimeout, 1, 0xffff, 15000),
   [stgDHCPResponseTimeout] = IntSetting("dhcp_response_timeout", "DHCP Resp Timeout", sgNetwork, stWord, sfReboot, 0, NoMirror, eepAdDHCPRespTO, 1, 0xffff, 4000),
   [stgDownloadPath]        = BlockSetting("download_path", "Browser download folder", sgNetwork, stDrivePath, 0, eepAdDLPathSD_USB, 1 + TxMsgMaxSize),
};

struct SettingTextDefault
{
   uint8_t Id;
   char Text[52];
};

static const SettingTextDefault SettingTextDefaults[] PROGMEM =
{
   {stgAutolaunchFile, "TR:/Test+Diags/DesTestMAX:  Desmond's RAM Test"},
   {stgHotKey1,        "TR:/MIDI + ASID/Cynthcart 2.0.1       +Datel MIDI"},
#ifdef Fab04_REU
   {stgHotKey2,        "TR:/Test+Diags/REU-Checker v1.0            +REU"},
   {stgKernalFile,     ""},
   {stgREUFile,        "SD:/reu.reu"},
#else
   {stgHotKey2,        "TR:/MIDI + ASID/Station64 2.6      +Passport MIDI"},
   {stgKernalFile,     "TR+ Only"},
   {stgREUFile,        "TR+ Only"},
#endif
   {stgHotKey3,        "TR:/Utilities/CCGMS 2021 Term       +SwiftLink "},
   {stgHotKey4,        "TR:/MIDI + ASID/TeensyROM ASID Player    +TR ASID"},
   {stgHotKey5,        "TR:/Games/Jupiter Lander"},
};
