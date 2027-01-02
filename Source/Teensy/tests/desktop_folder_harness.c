// SPDX-License-Identifier: MIT
// desktop_folder_harness FOLDER ITEM: prints the TR menu folder a stored launch path is looked up in.
#include <stdbool.h>
#include <stdio.h>

#define FLASHMEM
#define PROGMEM
#define PSTR(Text) (Text)

#include "../DesktopFolder.h"

int main(int argc, char **argv)
{
   if (argc != 3) return 2;
   puts(MovedToDesktopFolder(argv[1], argv[2]) ? DesktopFolder : argv[1]);
   return 0;
}
