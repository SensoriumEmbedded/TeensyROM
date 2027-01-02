// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <strings.h>

#define GDOS_FOLDER       "/GDOS64"
#define GDOS_START_FILE   "gdos64.prg"
#define GDOS_REU_SIZE     (16ul * 1024 * 1024)

enum GdosProblem { GdosReady, GdosNoReu, GdosReuTooSmall, GdosOtherReuFile };

// GDOS64 runs from the REU's file, and whatever else runs with that file chosen writes over it, so the launch
// checks the user's choice and does not change it. ReuFile is the path <Shift-R> stores.
FLASHMEM static inline enum GdosProblem GdosCheckSettings(bool ReuChosen, uint32_t ReuSize, const char *ReuFile)
{
   static const char Folder[] PROGMEM = "SD:" GDOS_FOLDER "/";

   if (!ReuChosen) return GdosNoReu;
   if (ReuSize != GDOS_REU_SIZE) return GdosReuTooSmall;
   return strncasecmp(ReuFile, Folder, sizeof Folder - 1) ? GdosOtherReuFile : GdosReady;
}
