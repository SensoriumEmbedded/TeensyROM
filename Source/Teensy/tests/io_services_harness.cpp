// SPDX-License-Identifier: MIT
// io_services_harness: the Multi IO service sets of IO_Handlers/IOServices.h with the real Menu_Regs.h, built once with the
// TR+ flags (-DTRPLUS) and once without (the TR). Commands from stdin, one a line; masks and cfgs as 16-bit numbers (RegMultiIOBits,
// RegMultiIOCfgMasks), handlers and menu sets by name. A MASK is a picked set (EEPROM layout, one TDrive bit) unless it says RUN,
// a running set (IOS_Run: TDrive KERNAL $20 or agent $40):
//   board                    IOS_BoardBits
//   runboard                 IOS_RunBoardBits
//   run MASK CFG             IOS_Run: the running set
//   fits RUN CFG             "fits" or "no" (IOS_Fits)
//   possible MASK CFG        "yes" or "no" (IOS_Possible: on the compatibility list and fits)
//   fitting CFG              every running set 0..2047 that fits with CFG, space separated
//   rambanks CFG MAX         IOS_RAMBanks
//   steprow MASK CFG ROW     "MASK CFG" after wRegMultiIOToggle is written with ROW (RegMultiIORows)
//   map RUN CFG              "IO1|IO2 LO HI SERVICE" for each run of registers one service answers
//   describe ON MASK CFG     the rsstMultiIO fields, each in quotes, space separated, then the bytes they take
//   list                     the a/A list from IOH_None, stepping up until it wraps
//   step OLD NEW             rwRegNextIOHndlr after the settings page writes NEW over OLD
//   menuset MIO              "MASK CFG" a menu program's own set (IOS_MenuSet), from cfg 0
//   status MASK CFG          IOS_SetStatus: 1 possible, plus 2 tested
//   direct RUN CFG           "IO1 / IO2": what each page goes to (IOS_Direct): none, a service, or table
//   launch DEFMASK MIO CFG   "MASK CFG" the set a menu program with that set runs under the default set DEFMASK and saved CFG
//                            (IOS_LaunchSet), or "none"
//   describesize             IOS_DescribeSize
//   desc RUN CFG             the descriptor's six bytes as hex (IOS_DescFill)
//   saved M1 M2 C1 C2        "MASK CFG" the set and cfg that saved EEPROM bytes 4241-4244 give (IOS_SavedMask, IOS_SavedCfg)
//   num IOH                  the handler's number, as EEPROM saves it
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef TRPLUS
   #define Fab04_REU
   #define Fab04_KernalReplace
   #define Fab04_Freezers
#endif
#define IOS_HOST   // IOServices.h without its firmware part (IOSDesc, IOS_DescIO2)
#define USB_MIDI_SERIAL_KEYBOARD   // the USB type of every tools/build-firmware.mjs image, which offers USB Keyboard Out

#include "../MinimalBoot/Common/Menu_Regs.h"
#include "../MinimalBoot/Common/IO_Handlers/IOServices.h"

struct Named { const char *Name; int Id; };
static const Named Names[] =
{
#define N(x) { #x, x }
   N(IOH_None), N(IOH_Swiftlink), N(IOH_MIDI_Datel), N(IOH_MIDI_Sequential), N(IOH_MIDI_Passport), N(IOH_MIDI_NamesoftIRQ),
   N(IOH_Debug), N(IOH_GeoRAM), N(IOH_USBMouse), N(IOH_UsbKbd),
#ifdef TRPLUS
   N(IOH_REU), N(IOH_KernalReplace), N(IOH_REU_TRPage),
#endif
   N(IOH_MultiIO), N(IOH_TeensyROM), N(IOH_EasyFlash),
   N(MIO_SwiftLink), N(MIO_USBMouse), N(MIO_REU), N(MIO_MIDIDatel), N(MIO_MIDISequential), N(MIO_MIDIPassport),
#undef N
};

static const char *NameOf(int Id)
{
   for (const Named &n : Names) if (n.Id == Id) return n.Name;
   static char Buf[16];
   snprintf(Buf, sizeof Buf, "#%d", Id);
   return Buf;
}

static int IdOf(const char *Name)
{
   for (const Named &n : Names) if (!strcmp(n.Name, Name)) return n.Id;
   fprintf(stderr, "unknown handler %s\n", Name);
   exit(1);
}

static uint8_t Num(const char *s) { return (uint8_t)strtoul(s, nullptr, 0); }
static IOSMask Mask16(const char *s) { return (IOSMask)strtoul(s, nullptr, 0); }

static void PrintRuns(const char *Page, const uint8_t *Own)
{
   uint16_t a = 0;
   while (a < 256)
   {
      const uint8_t s = Own[a];
      uint16_t e = a;
      while (e + 1 < 256 && Own[e + 1] == s) e++;
      if (s != IOS_Free) printf("%s %u %u %s\n", Page, a, e, IOSServices[s].Label);
      a = e + 1;
   }
}

int main()
{
   char Line[160], A[48], B[48], C[48], D[48];
   while (fgets(Line, sizeof Line, stdin))
   {
      char Cmd[16] = "";
      A[0] = B[0] = C[0] = D[0] = 0;
      if (sscanf(Line, "%15s %47s %47s %47s %47s", Cmd, A, B, C, D) < 1) continue;
      std::string c = Cmd;
      if (c == "board") printf("%u\n", IOS_BoardBits);
      else if (c == "runboard") printf("%u\n", IOS_RunBoardBits);
      else if (c == "run") printf("%u\n", IOS_Run(Mask16(A), Mask16(B)));
      else if (c == "fits") printf("%s\n", IOS_Fits(Mask16(A), Mask16(B)) ? "fits" : "no");
      else if (c == "possible") printf("%s\n", IOS_Possible(Mask16(A), Mask16(B)) ? "yes" : "no");
      else if (c == "rambanks") printf("%u\n", IOS_RAMBanks(Mask16(A), Num(B)));
      else if (c == "ethroom") printf("%u\n", (unsigned)IOS_EthernetRoom(Mask16(A), Num(B) != 0));
      else if (c == "status") printf("%u\n", IOS_SetStatus(Mask16(A), Mask16(B)));
      else if (c == "direct")
      {
         uint8_t Own1[256], Own2[256];
         if (!IOS_Map(Mask16(A), Mask16(B), Own1, Own2)) { printf("no\n"); continue; }
         auto Name = [](uint8_t d) { return d == IOS_Free ? "none" : d == IOS_Table ? "table" : IOSServices[d].Label; };
         printf("%s / %s\n", Name(IOS_Direct(Own1, IOSD_IO1)), Name(IOS_Direct(Own2, IOSD_IO2)));
      }
      else if (c == "fitting")
      {
         std::string Out;
         for (uint16_t m = 0; m < (1u << IOS_NumServices); m++)
            if (IOS_Fits(m, Mask16(A))) { if (!Out.empty()) Out += ' '; Out += std::to_string(m); }
         printf("%s\n", Out.c_str());
      }
      else if (c == "steprow")
      {
         IOSMask Mask = Mask16(A);
         IOSCfg  Cfg = Mask16(B);
         IOS_StepRow(&Mask, &Cfg, Num(C));
         printf("%u %u\n", Mask, Cfg);
      }
      else if (c == "map")
      {
         uint8_t Own1[256], Own2[256];
         IOS_Map(Mask16(A), Mask16(B), Own1, Own2);
         PrintRuns("IO1", Own1);
         PrintRuns("IO2", Own2);
      }
      else if (c == "describe")
      {
         char Buf[IOS_DescribeSize];
         IOS_Describe(Buf, Num(A) != 0, Mask16(B), Mask16(C));
         const char *p = Buf;
         uint8_t Fields = 1;   // On / Off, then a field for each row but a reserved one (width 0)
         for (uint8_t Row = 0; Row < mrowNum; Row++) if (IOSRows[Row].Width) Fields++;
         for (uint8_t f = 0; f < Fields; f++) { printf(f ? " \"%s\"" : "\"%s\"", p); p += strlen(p) + 1; }
         printf(" %d\n", (int)(p - Buf));
      }
      else if (c == "list")
      {
         uint8_t ioh = IOH_None;
         do { printf("%s\n", NameOf(ioh)); ioh = IOS_Step(ioh, (uint8_t)(ioh + 1), LastSelectableIOH); } while (ioh != IOH_None);
      }
      else if (c == "step") printf("%s\n", NameOf(IOS_Step((uint8_t)IdOf(A), (uint8_t)IdOf(B), LastSelectableIOH)));
      else if (c == "menuset")
      {
         IOSCfg Cfg = 0;
         const IOSMask Mask = IOS_MenuSet((uint8_t)IdOf(A), &Cfg);
         printf("%u %u\n", Mask, Cfg);
      }
      else if (c == "launch")
      {
         IOSMask Mask;
         IOSCfg  Cfg;
         if (IOS_LaunchSet((uint8_t)IdOf(B), Mask16(A), Mask16(C), &Mask, &Cfg)) printf("%u %u\n", Mask, Cfg);
         else printf("none\n");
      }
      else if (c == "describesize") printf("%d\n", (int)IOS_DescribeSize);
      else if (c == "saved")
      {
         const IOSCfg Cfg = IOS_SavedCfg(Num(C), Num(D));
         printf("%u %u\n", IOS_SavedMask(Num(A), Num(B), Cfg), Cfg);
      }
      else if (c == "desc")
      {
         uint8_t Desc[IOS_DescRegs];
         IOS_DescFill(Desc, Mask16(A), Mask16(B));
         for (uint8_t i = 0; i < IOS_DescRegs; i++) printf(i ? " %02X" : "%02X", Desc[i]);
         printf("\n");
      }
      else if (c == "num") printf("%d\n", IdOf(A));
      else { fprintf(stderr, "unknown command %s\n", Cmd); return 1; }
   }
   return 0;
}
