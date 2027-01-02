// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#define GDOS_FOLDER       "/GDOS64"
#define GDOS_START_FILE   "gdos64.prg"
#define GDOS_REU_SIZE     (16ul * 1024 * 1024)
#define GDOS_LARGEST_RAM_REU (512ul * 1024)

enum GdosProblem { GdosReady, GdosNoReu, GdosReuTooSmall, GdosOtherReuFile };

// ReuFile is the path <Shift-R> stores, with two slashes before a folder opened from the card's root
FLASHMEM static inline bool GdosHasReuFile(const char *ReuFile)
{
   static const char Drive[] PROGMEM = "SD:", Folder[] PROGMEM = GDOS_FOLDER "/";

   if (strncasecmp(ReuFile, Drive, sizeof Drive - 1)) return false;
   ReuFile += sizeof Drive - 1;
   while (ReuFile[0] == '/' && ReuFile[1] == '/') ReuFile++;
   return !strncasecmp(ReuFile, Folder, sizeof Folder - 1);
}

// GDOS64 runs from the REU's file, and whatever else runs with that file chosen writes over it, so the launch
// checks the user's choice and does not change it.
FLASHMEM static inline enum GdosProblem GdosCheckSettings(bool ReuChosen, uint32_t ReuSize, const char *ReuFile)
{
   if (!ReuChosen) return GdosNoReu;
   if (ReuSize != GDOS_REU_SIZE) return GdosReuTooSmall;
   return GdosHasReuFile(ReuFile) ? GdosReady : GdosOtherReuFile;
}

// An REU in RAM only reads its file
FLASHMEM static inline bool GdosWouldBeOverwritten(bool ReuChosen, uint32_t ReuSize, const char *ReuFile)
{
   return ReuChosen && ReuSize > GDOS_LARGEST_RAM_REU && GdosHasReuFile(ReuFile);
}
