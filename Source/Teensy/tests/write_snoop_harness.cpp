// SPDX-License-Identifier: MIT
// Runs Common/WriteSnoop.h with a small ring and two pages, one command a line.
#include "../MinimalBoot/Common/WriteSnoop.h"

#include <cstdio>
#include <cstring>

int main()
{
   static WriteSnoop<4, 2> Snoop;
   char Command[16];
   while (scanf("%15s", Command) == 1)
   {
      unsigned First = 0, Second = 0, Third = 0;
      if (!strcmp(Command, "watch") && scanf("%x %x", &First, &Second) == 2) printf("%d ", Snoop.watch(First, Second));
      else if (!strcmp(Command, "watched"))
      {
         for (uint32_t Address = 0; Address < 0x10000; Address++)
         {
            const bool Before = Address && Snoop.watches(Address - 1), Now = Snoop.watches(Address);
            if (Now && !Before) printf("%04x-", Address);
            if (Now && (Address == 0xFFFF || !Snoop.watches(Address + 1))) printf("%04x ", Address);
         }
      }
      else if (!strcmp(Command, "push") && scanf("%x %x %x", &First, &Second, &Third) == 3)
         Snoop.push({First, (uint16_t)Second, (uint8_t)Third});
      else if (!strcmp(Command, "pop"))
      {
         const SnoopedWrite *Write = Snoop.front();
         if (!Write) { printf("empty "); continue; }
         printf("%x:%04x=%02x ", (unsigned)Write->Stamp, Write->Address, Write->Data);
         Snoop.pop();
      }
      else if (!strcmp(Command, "counts")) printf("dropped %u high %u ", (unsigned)Snoop.dropped(), (unsigned)Snoop.highWater());
      else return 1;
   }
   return 0;
}
