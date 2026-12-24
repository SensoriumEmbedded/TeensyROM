// SPDX-License-Identifier: MIT
// Brings the settings an older firmware stored up to this one's eepSettingsVer, so an update keeps them.
#include "Settings.h"

extern void EEPreadStr(uint16_t addr, char* buf);

// 0x6415 to 0x6416: Swift-Turbo No Web took number 2. The numbers are the ones those versions
// stored, so they stay as they are when enumIOHandlers changes again.
FLASHMEM static void MakeRoomForSwiftlinkLite()
{
   const uint8_t FirstMovedHandler = 2;
   const uint8_t Handler = EEPROM.read(eepAdNextIOHndlr);
   if (Handler >= FirstMovedHandler) EEPROM.write(eepAdNextIOHndlr, Handler + 1);
}

FLASHMEM static char *SkipText(char *Text, const char *Expected)
{
   const size_t Len = strlen(Expected);
   return strncasecmp(Text, Expected, Len) == 0 ? Text + Len : NULL;
}

FLASHMEM static void ReplaceStart(char *Text, const char *From, const char *To)
{
   const char *Rest = SkipText(Text, From);
   if (Rest == NULL) return;
   const size_t ToLen = strlen(To);
   memmove(Text + ToLen, Rest, strlen(Rest) + 1);
   memcpy(Text, To, ToLen);
}

FLASHMEM static char *AfterFrogFindHost(char *URL)   // NULL for any other site
{
   char *Host = SkipText(URL, PSTR("http://"));
   if (Host == NULL) return NULL;
   char *NoWWW = SkipText(Host, PSTR("www."));
   if (NoWWW != NULL) Host = NoWWW;
   char *Rest = SkipText(Host, PSTR("frogfind.com"));
   if (Rest == NULL) Rest = SkipText(Host, PSTR("frogfind.de"));
   return Rest != NULL && (*Rest == ':' || *Rest == '/' || *Rest == 0) ? Rest : NULL;
}

// 0x6415 to 0x6416: the firmware before saved the addresses of frogfind.de, which is gone, and of
// FrogFind 1's /read.php, which now only answers that the page has moved.
FLASHMEM static void MoveBookmarksToFrogFind2()
{
   for (uint8_t BMNum = 0; BMNum < eepNumBookmarks; BMNum++)
   {
      char URL[eepBMURLSize];
      EEPreadStr(eepAdBMURL(BMNum), URL);
      char *Rest = AfterFrogFindHost(URL);
      if (Rest == NULL) continue;

      // Only at these two places: the address of the page being read follows, and can hold the same text
      char *Path = Rest + strcspn(Rest, PSTR("/"));
      ReplaceStart(Path, PSTR("/read.php?"), PSTR("/read?"));
      ReplaceStart(Path + strcspn(Path, PSTR("?")), PSTR("?lg=en-us&"), PSTR("?"));

      const char *NewHost = PSTR("http://frogfind.com");
      const size_t NewHostLen = strlen(NewHost);
      if (NewHostLen + strlen(Rest) >= eepBMURLSize) continue;   // frogfind.com is one longer than frogfind.de
      EEPwriteStr(eepAdBMURL(BMNum), NewHost);
      EEPwriteStr(eepAdBMURL(BMNum) + NewHostLen, Rest);
   }
}

FLASHMEM static void UpgradeTo6416()
{
   MakeRoomForSwiftlinkLite();
   MoveBookmarksToFrogFind2();
}

struct SettingsVersion
{
   uint16_t Version;
   void (*Upgrade)();   // turns the version above's settings into this one's; NULL when they can't be kept
};

static constexpr SettingsVersion SettingsVersions[] PROGMEM =
{
   {0x6415, NULL},
   {0x6416, UpgradeTo6416},
};
static constexpr uint8_t NumSettingsVersions = sizeof(SettingsVersions) / sizeof(SettingsVersions[0]);
static_assert(SettingsVersions[NumSettingsVersions - 1].Version == eepSettingsVer,
   "a new eepSettingsVer needs a row in SettingsVersions: the function that keeps the settings, or NULL to reset them");

FLASHMEM static bool CanUpgradeFrom(uint8_t Num)
{
   while (++Num < NumSettingsVersions)
      if (SettingsVersions[Num].Upgrade == NULL) return false;
   return true;
}

FLASHMEM bool SettingsUpgrade()
{
   uint32_t Magic;
   EEPROM.get(eepAdMagicNum, Magic);
   if (Magic == eepMagicNum) return true;
   if (Magic >> 16 != eepLayoutVer) return false;

   uint8_t Num = 0;
   while (Num < NumSettingsVersions && SettingsVersions[Num].Version != (Magic & 0xffff)) Num++;
   if (Num == NumSettingsVersions || !CanUpgradeFrom(Num)) return false;

   // No version while the steps run: if power is lost part-way the next start resets the settings
   // instead of applying a step twice.
   EEPROM.put(eepAdMagicNum, (uint32_t)eepLayoutVer << 16);
   while (++Num < NumSettingsVersions) SettingsVersions[Num].Upgrade();
   EEPROM.put(eepAdMagicNum, (uint32_t)eepMagicNum);
   return true;
}
