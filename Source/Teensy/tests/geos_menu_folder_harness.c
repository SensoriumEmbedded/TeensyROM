// SPDX-License-Identifier: MIT
// geos_menu_folder_harness FOLDER ITEM: prints the TR menu folder a stored launch path is looked up in.
#include <stdbool.h>
#include <stdio.h>

#define FLASHMEM
#define PROGMEM
#define PSTR(Text) (Text)

#include "../GEOS/GeosMenuFolder.h"

int main(int argc, char **argv)
{
   if (argc != 3) return 2;
   puts(MovedToGeosFolder(argv[1], argv[2]) ? GeosMenuFolder : argv[1]);
   return 0;
}
