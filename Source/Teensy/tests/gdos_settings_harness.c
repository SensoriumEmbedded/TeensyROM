// SPDX-License-Identifier: MIT
// gdos_settings_harness REU_CHOSEN REU_BYTES REU_FILE: prints what keeps GDOS64 from starting, and whether
// GEOS or Wheels would write over it.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define FLASHMEM
#define PROGMEM

#include "../GEOS/GdosSettings.h"

int main(int argc, char **argv)
{
   static const char *const Names[] = { "ready", "no REU", "REU too small", "other REU file" };

   if (argc != 4) return 2;
   const bool ReuChosen = atoi(argv[1]);
   const uint32_t ReuSize = strtoul(argv[2], NULL, 10);
   printf("%s, %s\n", Names[GdosCheckSettings(ReuChosen, ReuSize, argv[3])],
          GdosWouldBeOverwritten(ReuChosen, ReuSize, argv[3]) ? "at risk" : "safe");
   return 0;
}
