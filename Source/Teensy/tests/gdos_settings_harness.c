// SPDX-License-Identifier: MIT
// gdos_settings_harness REU_CHOSEN REU_BYTES REU_FILE: prints what keeps GDOS64 from starting.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#define FLASHMEM
#define PROGMEM

#include "../GEOS/GdosSettings.h"

int main(int argc, char **argv)
{
   static const char *const Names[] = { "ready", "no REU", "REU too small", "other REU file" };

   if (argc != 4) return 2;
   puts(Names[GdosCheckSettings(atoi(argv[1]), strtoul(argv[2], NULL, 10), argv[3])]);
   return 0;
}
