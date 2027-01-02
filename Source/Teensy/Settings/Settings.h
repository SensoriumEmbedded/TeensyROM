// SPDX-License-Identifier: MIT
// The settings catalog: every user setting's name, type, choices, default and place in EEPROM.
// Thread mode only. The ISR reads the IO1 registers, which hold the byte as it is stored.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum SettingId : uint8_t  // same order as SettingDefs[]
{
   stgSpecialIO,
   stgMIDI,
   stgSwiftLink,
   stgREU,
   stgGeoRAM,
   stgUSBMouse,
   stgKernalReplace,
   stgUSBKeyboard,
   stgDebug,
   stgUntestedIO,
   stgKernalFile,
   stgREUFile,
   stgREUSize,
   stgHostSerial,
   stgAltButton,
   stgJoystick2Speed,
   stgShowExtensions,
   stgResetDetect,
   stgFreezerREU,
   stgMouseDivider,

   stgBackgroundSID,
   stgBackgroundSIDFile,
   stgTCPListen,
   stgNetTime,
   stgAutolaunch,
   stgAutolaunchFile,

   stgHotKey1,
   stgHotKey2,
   stgHotKey3,
   stgHotKey4,
   stgHotKey5,

   stgColorBackground,     // the colors follow ColorRefOffsets
   stgColorBorder,
   stgColorBanner,
   stgColorTime,
   stgColorOption,
   stgColorText,
   stgColorName,

   stgMIDINoteOnOff,
   stgMIDIPolyAftertouch,
   stgMIDIControlChange,
   stgMIDIProgramChange,
   stgMIDIAftertouch,
   stgMIDIPitchBend,
   stgMIDISysEx,
   stgMIDITimeCode,
   stgMIDISongPosition,
   stgMIDISongSelect,
   stgMIDITuneRequest,
   stgMIDIRealTime,

   stgClock24h,
   stgTimezone,

   stgDHCP,
   stgMAC,
   stgIP,
   stgDNSIP,
   stgGatewayIP,
   stgSubnetMask,
   stgDHCPTimeout,
   stgDHCPResponseTimeout,
   stgDownloadPath,

   NumSettings
};

enum SettingGroup : uint8_t
{
   sgGeneral,
   sgStartup,
   sgHotKeys,
   sgColors,
   sgMIDI,
   sgTime,
   sgNetwork,
};

enum SettingType : uint8_t
{
   stBool,
   stEnum,
   stInt,
   stWord,        // uint16_t
   stPath,        // "SD:/folder/file", terminated
   stDrivePath,   // RegMenuTypes drive byte, then a terminated path
   stDriveFile,   // RegMenuTypes drive byte, then a terminated folder and a terminated file name
   stIPv4,
   stMAC,
   stService,     // a row of the Multi IO set (IOSRows): the value is the setting's place in the row
};

enum SettingFlags : uint8_t
{
   sfLaunch   = 0x01, // can be set for a single launch
   sfReboot   = 0x02, // a restart applies it; until then the old value may still be in use
   sfInverted = 0x04, // the stored bit is the opposite of the value
   sfSigned   = 0x08,
   sfAbsent   = 0x10, // this board lacks the hardware; the bytes are still kept
   sfZeroIsDefault = 0x20, // a stored 0, which boards from before the setting hold, reads as the default
};

struct SettingChoice
{
   uint8_t Value;
   char Key[16];
   char Label[20];
};

// The text is inside the struct because a string literal behind a pointer lands in RAM1, even from a PROGMEM table.
struct SettingDef
{
   char Key[24];                 // a public name: never changed or reused once the remote protocol lists it
   char Label[27];
   SettingGroup Group;
   SettingType Type;
   uint8_t Flags;                // SettingFlags
   uint8_t Mask;                 // the setting's bits in its byte; 0 when it owns whole bytes
   uint8_t MirrorReg;            // the IO1 register that holds the byte, or NoMirror
   uint16_t EepAddr;
   uint8_t ServiceRow;           // RegMultiIORows, for stService
   int32_t Min, Max;             // Max is the stored size for the path types
   int32_t Default;
   const SettingChoice *Choices;
   uint8_t NumChoices;
};

#define NoMirror 0

enum HostSerialSetting : uint8_t
{
   hsNone,
   hsNFC       = rpud2NFCEnabled >> 1,
   hsTRControl = rpud2TRContEnabled >> 1,
};

enum AltButtonSetting : uint8_t
{
   abAutoLaunch = rpud2AltBtnAutoLaunch >> 3,
   abPause      = rpud2AltBtnPause >> 3,
   abTRMenu     = rpud2AltBtnTRMenu >> 3,
   abRebootTR   = rpud2AltBtnRebootTR >> 3,
   abNone       = rpud2AltBtnNone >> 3,
};

int32_t SettingGet(uint8_t Id);
bool SettingSet(uint8_t Id, int32_t Value);  // false, with nothing written, when Value isn't allowed

void SettingsLoadMirrors();
void SettingsSaveMirror(uint8_t MirrorReg);  // the C64 wrote this register: store its byte
void SettingsWriteDefaults(SettingGroup First, SettingGroup Last);  // the addresses, the MAC, the SID and the download path have theirs in code
