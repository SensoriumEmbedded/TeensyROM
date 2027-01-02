// SPDX-License-Identifier: MIT
// The GEOS versions the TR sets up from a boot disk image the user puts on the SD card.
#pragma once
#include "GeosBoot.h"
#include "GeosDiskPatch.h"
#include "GdosSettings.h"
#include "TRConfigure.h"
#include "TRDriver.h"
#include "TRDriver128.h"
#include "TRDriverWheels64.h"
#include "TRDriverWheels128.h"
#include "TRMouse64.h"
#include "TRMouse128.h"
#include "WheelsBoot.h"

#define GEOS_INPUT_64  10
#define GEOS64_BOOT_FILE  "GEOBOOT"
#define GEOS64_BOOT_ENTRY 0x2f3c

#define GEOS_INPUT_128 15
#define GEOS128_BOOT_FILE  "GEOBOOT128"
#define GEOS128_BOOT_ENTRY 0x2f3c
#define GEOS128_RESET_KEY  0x6ff5

#define WHEELS64_BOOT_FILE   "SYSTEM1"
#define WHEELS64_BOOT_ENTRY  0x0b00
#define WHEELS128_BOOT_FILE  "128SYSTEM1"
#define WHEELS128_BOOT_ENTRY 0x2800

// What the TR starts: a PRG on the C64 or the C128 boot ROM, which a C64 cannot run, from a boot disk image, or
// GDOS64's own PRG, whose disk is in the REU
enum GeosMachine { GeosC64, GeosC128, GeosInReu };

struct GeosLauncher
{
   const char *Title, *Folder;
   enum GeosMachine Machine;
   struct GeosTarget Target;
};

static const struct GeosDiskDriver TRDiskDriver64 PROGMEM =
{
   TRDriverCode, sizeof TRDriverCode, TR_DRIVER_BASE,
   TRDriverRelocations, sizeof TRDriverRelocations / sizeof TRDriverRelocations[0], TRDriverEntries,
};

static const struct GeosDiskDriver TRDiskDriver128 PROGMEM =
{
   TRDriver128Code, sizeof TRDriver128Code, TR_DRIVER128_BASE,
   TRDriver128Relocations, sizeof TRDriver128Relocations / sizeof TRDriver128Relocations[0], TRDriver128Entries,
};

static const char Geos64ConfigureName[] PROGMEM = "CONFIGURE";
static const char Geos128ConfigureName[] PROGMEM = "128 CONFIGURE";

static const char Geos64Title[] PROGMEM = "GEOS 64";
static const char Geos64Folder[] PROGMEM = "/GEOS64";
static const char Geos64DeskTopName[] PROGMEM = "DESK TOP";
static const char Geos64BootFile[] PROGMEM = GEOS64_BOOT_FILE;

static const struct GeosLauncher Geos64Launcher PROGMEM =
{
   Geos64Title, Geos64Folder, GeosC64,
   { Geos64DeskTopName, TRMouse64Name, TRMouse64Code, TRMouse64Info, sizeof TRMouse64Code, GEOS_INPUT_64,
     Geos64BootFile, GEOS64_BOOT_ENTRY, &TRDiskDriver64,
     Geos64ClockRuns, sizeof Geos64ClockRuns / sizeof Geos64ClockRuns[0], 0, Geos64ConfigureName,
     Geos64ConfigureRuns, sizeof Geos64ConfigureRuns / sizeof Geos64ConfigureRuns[0],
     GeosPrepareConfigure, GeosPlaceDriver, 0 },
};

static const char Geos128Title[] PROGMEM = "GEOS 128";
static const char Geos128Folder[] PROGMEM = "/GEOS128";
static const char Geos128DeskTopName[] PROGMEM = "128 DESKTOP";
static const char Geos128BootFile[] PROGMEM = GEOS128_BOOT_FILE;

static const struct GeosLauncher Geos128Launcher PROGMEM =
{
   Geos128Title, Geos128Folder, GeosC128,
   { Geos128DeskTopName, TRMouse128Name, TRMouse128Code, TRMouse128Info, sizeof TRMouse128Code, GEOS_INPUT_128,
     Geos128BootFile, GEOS128_BOOT_ENTRY, &TRDiskDriver128,
     Geos128ClockRuns, sizeof Geos128ClockRuns / sizeof Geos128ClockRuns[0], GEOS128_RESET_KEY,
     Geos128ConfigureName, Geos128ConfigureRuns, sizeof Geos128ConfigureRuns / sizeof Geos128ConfigureRuns[0],
     GeosPrepareConfigure, GeosPlaceDriver, GEOS128_BANK_1_IO },
};

static const struct GeosDiskDriver TRDiskDriverWheels64 PROGMEM =
{
   TRDriverWheels64Code, sizeof TRDriverWheels64Code, TR_DRIVER_WHEELS64_BASE,
   TRDriverWheels64Relocations, sizeof TRDriverWheels64Relocations / sizeof TRDriverWheels64Relocations[0],
   TRDriverWheels64Entries,
};

static const struct GeosDiskDriver TRDiskDriverWheels128 PROGMEM =
{
   TRDriverWheels128Code, sizeof TRDriverWheels128Code, TR_DRIVER_WHEELS128_BASE,
   TRDriverWheels128Relocations, sizeof TRDriverWheels128Relocations / sizeof TRDriverWheels128Relocations[0],
   TRDriverWheels128Entries,
};

static const char Wheels64Title[] PROGMEM = "Wheels 64";
static const char Wheels64Folder[] PROGMEM = "/WHEELS64";
static const char Wheels64DeskTopName[] PROGMEM = "Toolbox 64";
static const char Wheels64BootFile[] PROGMEM = WHEELS64_BOOT_FILE;

static const struct GeosLauncher Wheels64Launcher PROGMEM =
{
   Wheels64Title, Wheels64Folder, GeosC64,
   { Wheels64DeskTopName, TRMouse64Name, TRMouse64Code, TRMouse64Info, sizeof TRMouse64Code, GEOS_INPUT_64,
     Wheels64BootFile, WHEELS64_BOOT_ENTRY, &TRDiskDriverWheels64,
     Wheels64ClockRuns, sizeof Wheels64ClockRuns / sizeof Wheels64ClockRuns[0], 0, NULL, NULL, 0,
     WheelsPrepareToolbox, WheelsPlaceDriver, 0 },
};

static const char Wheels128Title[] PROGMEM = "Wheels 128";
static const char Wheels128Folder[] PROGMEM = "/WHEELS128";
static const char Wheels128DeskTopName[] PROGMEM = "Toolbox 128";
static const char Wheels128BootFile[] PROGMEM = WHEELS128_BOOT_FILE;

static const struct GeosLauncher Wheels128Launcher PROGMEM =
{
   Wheels128Title, Wheels128Folder, GeosC128,
   { Wheels128DeskTopName, TRMouse128Name, TRMouse128Code, TRMouse128Info, sizeof TRMouse128Code, GEOS_INPUT_128,
     Wheels128BootFile, WHEELS128_BOOT_ENTRY, &TRDiskDriverWheels128,
     Wheels128ClockRuns, sizeof Wheels128ClockRuns / sizeof Wheels128ClockRuns[0], GEOS128_RESET_KEY, NULL, NULL, 0,
     WheelsPrepareToolbox, WheelsPlaceDriver, GEOS128_BANK_0_IO },
};

static const char Gdos64Title[] PROGMEM = "GDOS64";
static const char Gdos64Folder[] PROGMEM = GDOS_FOLDER;

static const struct GeosLauncher Gdos64Launcher PROGMEM = { .Title = Gdos64Title, .Folder = Gdos64Folder, .Machine = GeosInReu };
