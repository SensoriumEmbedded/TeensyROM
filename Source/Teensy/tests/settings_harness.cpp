// SPDX-License-Identifier: MIT
// settings_harness: the settings catalog over an in-memory EEPROM. settings.test.js writes
// settings_firmware_defs.h from the firmware's own EEPROM map and colors, and settings_at_commands.h
// from its AT commands with a numeric argument. Arguments:
//   catalog            one JSON object per setting
//   defaults           "address value" for every byte SettingsWriteDefaults writes, with IO1 not allocated yet
//   network-defaults   the same, for the network group alone
//   run                reads commands from stdin, over an EEPROM of defaults and empty bookmarks, with the IO1 registers loaded:
//                        get <key>, set <key> <value>, eeprom <address>, poke <address> <byte>,
//                        reg <register>, c64 <register> <byte> (what the IO1 handler and main loop do), load,
//                        text <address> <text>, readtext <address>, magic <hex>, upgrade, cutpower <writes> (later
//                        EEPROM writes are lost), power,
//                        dhcptime <text>, dhcpresp <text>, mac <text> (the AT commands' argument)
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <strings.h>

#define FLASHMEM
#define PROGMEM
#define PSTR(Text) Text
#include "settings_firmware_defs.h"
#include "../MinimalBoot/Common/Menu_Regs.h"
#include "../Settings/Settings.h"

static constexpr int EEPROMSize = 4284;
static uint8_t Bytes[EEPROMSize];
static bool Written[EEPROMSize];
static constexpr int Unlimited = -1;
static int WritesLeft = Unlimited;

static struct
{
   uint8_t read(int Addr) { return Bytes[Addr]; }
   void write(int Addr, uint8_t Byte)
   {
      if (WritesLeft == 0) return;
      if (WritesLeft != Unlimited) WritesLeft--;
      Bytes[Addr] = Byte;
      Written[Addr] = true;
   }
   template <typename T> T &get(int Addr, T &Value) { std::memcpy(&Value, Bytes + Addr, sizeof Value); return Value; }
   template <typename T> void put(int Addr, const T &Value)
   {
      uint8_t Raw[sizeof Value];
      std::memcpy(Raw, &Value, sizeof Value);
      for (size_t Num = 0; Num < sizeof Value; Num++) write(Addr + Num, Raw[Num]);
   }
} EEPROM;

static volatile uint8_t *IO1;

void EEPwriteStr(uint16_t addr, const char *buf)
{
   do EEPROM.write(addr++, *buf); while (*buf++);
}

void EEPreadStr(uint16_t addr, char *buf)
{
   do *buf = EEPROM.read(addr++); while (*buf++);
}

static void EEPwriteNBuf(uint16_t addr, const uint8_t *buf, uint16_t len)
{
   while (len--) EEPROM.write(addr + len, buf[len]);
}

#include "../Settings/Settings.c"
#include "../Settings/SettingsUpgrade.c"

enum ATRespCode { ATRC_OK, ATRC_ERROR };
static void AddInvalidFormatToRxQueueLN() {}
static void AddUpdatedToRxQueueLN() {}
static void AddDHCPTimeoutToRxQueueLN() {}
static void AddDHCPRespTOToRxQueueLN() {}
static void AddToPETSCIIStrToRxQueueLN(const char *) {}
static void AddMACToRxQueueLN(const uint8_t *) {}
#include "settings_at_commands.h"

static void PrintCatalog()
{
   static const char *Groups[] = {"General", "Startup", "Hot keys", "Colors", "MIDI", "Time", "Network"};
   static const char *Types[] = {"bool", "enum", "int", "word", "path", "drive_path", "drive_file", "ipv4", "mac"};
   for (int Id = 0; Id < NumSettings; Id++)
   {
      const SettingDef &Def = SettingDefs[Id];
      const char *Text = "";
      for (const SettingTextDefault &Default : SettingTextDefaults)
         if (Default.Id == Id) Text = Default.Text;
      std::printf("{\"key\":\"%s\",\"label\":\"%s\",\"group\":\"%s\",\"type\":\"%s\",\"flags\":%d,\"mask\":%d,\"mirror\":%d,"
         "\"address\":%d,\"min\":%d,\"max\":%d,\"default\":%d,\"text\":\"%s\",\"choices\":[",
         Def.Key, Def.Label, Groups[Def.Group], Types[Def.Type], Def.Flags, Def.Mask, Def.MirrorReg,
         Def.EepAddr, (int)Def.Min, (int)Def.Max, (int)Def.Default, Text);
      for (int Num = 0; Num < Def.NumChoices; Num++)
         std::printf("%s{\"value\":%d,\"key\":\"%s\",\"label\":\"%s\"}", Num ? "," : "",
            Def.Choices[Num].Value, Def.Choices[Num].Key, Def.Choices[Num].Label);
      std::printf("]}\n");
   }
}

static int IdOf(const std::string &Key)
{
   for (int Id = 0; Id < NumSettings; Id++)
      if (Key == SettingDefs[Id].Key) return Id;
   std::fprintf(stderr, "no setting %s\n", Key.c_str());
   std::exit(2);
}

static void Run()
{
   std::string Command, Key;
   int Where, Value;
   while (std::cin >> Command)
   {
      if (Command == "get" && std::cin >> Key) std::printf("%d\n", (int)SettingGet(IdOf(Key)));
      else if (Command == "set" && std::cin >> Key >> Value) std::printf("%s\n", SettingSet(IdOf(Key), Value) ? "ok" : "refused");
      else if (Command == "eeprom" && std::cin >> Where) std::printf("%d\n", Bytes[Where]);
      else if (Command == "poke" && std::cin >> Where >> Value) Bytes[Where] = Value;
      else if (Command == "reg" && std::cin >> Where) std::printf("%d\n", IO1[Where]);
      else if (Command == "c64" && std::cin >> Where >> Value) { IO1[Where] = Value; SettingsSaveMirror(Where); }
      else if (Command == "text" && std::cin >> Where >> Key) EEPwriteStr(Where, Key.c_str());
      else if (Command == "readtext" && std::cin >> Where) std::printf("%s\n", (const char *)Bytes + Where);
      else if (Command == "magic" && std::cin >> Key) EEPROM.put(eepAdMagicNum, (uint32_t)std::stoul(Key, nullptr, 16));
      else if (Command == "upgrade") std::printf("%s\n", SettingsUpgrade() ? "kept" : "reset");
      else if (Command == "cutpower" && std::cin >> Value) WritesLeft = Value;
      else if (Command == "power") WritesLeft = Unlimited;
      else if (Command == "dhcptime" && std::cin >> Key) std::printf("%s\n", AT_DHCPTIME(&Key[0]) == ATRC_OK ? "ok" : "refused");
      else if (Command == "dhcpresp" && std::cin >> Key) std::printf("%s\n", AT_DHCPRESP(&Key[0]) == ATRC_OK ? "ok" : "refused");
      else if (Command == "mac" && std::cin >> Key) std::printf("%s\n", AT_MAC(&Key[0]) == ATRC_OK ? "ok" : "refused");
      else if (Command == "load") SettingsLoadMirrors();
      else std::exit(2);
   }
}

int main(int argc, char **argv)
{
   const std::string Mode = argc > 1 ? argv[1] : "";
   std::memset(Bytes, 0xff, sizeof Bytes);
   if (Mode == "catalog") { PrintCatalog(); return 0; }

   const bool NetworkOnly = Mode == "network-defaults";
   SettingsWriteDefaults(NetworkOnly ? sgNetwork : sgGeneral, sgNetwork);
   if (NetworkOnly || Mode == "defaults")
   {
      for (int Addr = 0; Addr < EEPROMSize; Addr++)
         if (Written[Addr]) std::printf("%d %d\n", Addr, Bytes[Addr]);
      return 0;
   }

   for (int BMNum = 0; BMNum < eepNumBookmarks; BMNum++) EEPwriteStr(eepAdBMURL(BMNum), "");
   static uint8_t Registers[256];
   IO1 = Registers;
   SettingsLoadMirrors();
   Run();
   return 0;
}
