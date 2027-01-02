// SPDX-License-Identifier: MIT
#include "Settings.h"
#include "SettingsCatalog.h"

extern void EEPwriteStr(uint16_t addr, const char* buf);

FLASHMEM static int32_t ValueFromByte(const SettingDef &Def, uint8_t Stored)
{
   if (Def.Flags & sfSigned) return (int8_t)Stored;
   if (Def.Flags & sfInverted) Stored = ~Stored;
   const uint8_t Value = (Stored & Def.Mask) >> __builtin_ctz(Def.Mask);
   return Value == 0 && (Def.Flags & sfZeroIsDefault) ? Def.Default : Value;
}

FLASHMEM static uint8_t BitsFromValue(const SettingDef &Def, int32_t Value)
{
   uint8_t Bits = (uint8_t)Value << __builtin_ctz(Def.Mask);
   if (Def.Flags & sfInverted) Bits = ~Bits;
   return Bits & Def.Mask;
}

FLASHMEM static bool IsAllowed(const SettingDef &Def, int32_t Value)
{
   if (Def.NumChoices == 0) return Value >= Def.Min && Value <= Def.Max;
   for (uint8_t Num = 0; Num < Def.NumChoices; Num++)
      if (Def.Choices[Num].Value == Value) return true;
   return false;
}

FLASHMEM int32_t SettingGet(uint8_t Id)
{
   const SettingDef &Def = SettingDefs[Id];
   if (Def.Type == stService) return MultiIOGetRow(Def.ServiceRow);
   if (Def.Type == stWord)
   {
      uint16_t Word;
      EEPROM.get(Def.EepAddr, Word);
      return Word;
   }
   return ValueFromByte(Def, Def.MirrorReg == NoMirror ? EEPROM.read(Def.EepAddr) : IO1[Def.MirrorReg]);
}

FLASHMEM bool SettingSet(uint8_t Id, int32_t Value)
{
   const SettingDef &Def = SettingDefs[Id];
   if (!IsAllowed(Def, Value)) return false;
   if (Def.Type == stService) return MultiIOSetRow(Def.ServiceRow, Value);

   if (Def.Type == stWord)
   {
      EEPROM.put(Def.EepAddr, (uint16_t)Value);
      return true;
   }

   const uint8_t Bits = BitsFromValue(Def, Value);
   EEPROM.write(Def.EepAddr, (EEPROM.read(Def.EepAddr) & ~Def.Mask) | Bits);
   if (Def.MirrorReg != NoMirror) IO1[Def.MirrorReg] = (IO1[Def.MirrorReg] & ~Def.Mask) | Bits;
   return true;
}

FLASHMEM void SettingsLoadMirrors()
{
   for (const SettingDef &Def : SettingDefs)
      if (Def.MirrorReg != NoMirror) IO1[Def.MirrorReg] = EEPROM.read(Def.EepAddr);
}

FLASHMEM void SettingsSaveMirror(uint8_t MirrorReg)
{
   for (const SettingDef &Def : SettingDefs)
      if (Def.MirrorReg == MirrorReg)
      {
         EEPROM.write(Def.EepAddr, IO1[MirrorReg]);
         return;
      }
}

FLASHMEM static uint8_t DefaultByteAt(uint16_t EepAddr)
{
   uint8_t Byte = 0;
   for (const SettingDef &Def : SettingDefs)
      if (Def.Mask && Def.EepAddr == EepAddr) Byte |= BitsFromValue(Def, Def.Default);
   return Byte;
}

// Runs at boot before IO1 is allocated, and over an EEPROM that may never have been written
FLASHMEM void SettingsWriteDefaults(SettingGroup First, SettingGroup Last)
{
   for (const SettingDef &Def : SettingDefs)
   {
      if (Def.Group < First || Def.Group > Last) continue;
      if (Def.Mask) EEPROM.write(Def.EepAddr, DefaultByteAt(Def.EepAddr));
      else if (Def.Type == stWord) EEPROM.put(Def.EepAddr, (uint16_t)Def.Default);
   }
   for (const SettingTextDefault &Text : SettingTextDefaults)
   {
      const SettingDef &Def = SettingDefs[Text.Id];
      if (Def.Group >= First && Def.Group <= Last) EEPwriteStr(Def.EepAddr, Text.Text);
   }
}
