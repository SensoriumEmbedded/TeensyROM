// SPDX-License-Identifier: MIT
#pragma once

#include <string.h>

// The name MainMenuItems.h gives the folder
static const char DesktopFolder[] PROGMEM = "/Desktop Environments";

// Firmware 0.9.1 and its betas listed these in /Utilities. Hot keys, the autolaunch setting and NFC tags store the
// path, and so can a host that launches by it.
FLASHMEM static bool MovedToDesktopFolder(const char *Folder, const char *Item)
{
   return strcmp(Folder, PSTR("/Utilities")) == 0 && strncmp(Item, PSTR("GEOS "), 5) == 0;
}
