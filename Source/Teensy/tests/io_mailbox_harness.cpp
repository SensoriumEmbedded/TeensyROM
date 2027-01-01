// SPDX-License-Identifier: MIT
// io_mailbox_harness: Multi IO's command mailbox (IO_Handlers/IOMailbox.h), its two rings and status, with the C64's accesses as
// IOH_MultiIO.c makes them (MIO_DescMboxIO2) and the main loop's side as MIO_MboxService and its CmdChannel use it. Commands
// from stdin, one a line, bytes in hex:
//   status          the C64 reads $DF3E: "status XX"
//   w XX..          the C64 writes each byte to $DF3F
//   clear           the C64 writes $DF3E
//   r N             the C64 reads $DF3F N times: "read XX XX .."
//   poll            the main loop's poll: "waiting N" (command bytes it would read), after finishing a clear
//   get N           the main loop reads N command bytes: "got XX .." (-1 when there was none)
//   drop            the main loop drops the rest of a refused command
//   reply XX..      the main loop writes reply bytes: "full" after the first that didn't fit (it then marks the reply lost)
//   busy 0|1        the main loop's busy flag
//   allowed XX      "yes" or "no": MBX_Allowed for a token's second byte
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

#include "../MinimalBoot/Common/IO_Handlers/IOMailbox.h"

static stcMailbox M;

int main()
{
   Mbx_Init(&M);
   std::string Line;
   char Buf[4096];
   while (fgets(Buf, sizeof Buf, stdin))
   {
      std::istringstream In(Buf);
      std::string Cmd;
      if (!(In >> Cmd)) continue;
      std::string Hex;
      if (Cmd == "status") printf("status %02X\n", Mbx_Status(&M));
      else if (Cmd == "w") { while (In >> Hex) Mbx_CmdPut(&M, (uint8_t)strtoul(Hex.c_str(), nullptr, 16)); }
      else if (Cmd == "clear") Mbx_Clear(&M);
      else if (Cmd == "r")
      {
         int N = 0;
         In >> N;
         printf("read");
         for (int i = 0; i < N; i++) { printf(" %02X", Mbx_ReplyPeek(&M)); Mbx_ReplyTaken(&M); }
         printf("\n");
      }
      else if (Cmd == "poll") { Mbx_Poll(&M); printf("waiting %u\n", Mbx_CmdCount(&M)); }
      else if (Cmd == "get")
      {
         int N = 0;
         In >> N;
         printf("got");
         for (int i = 0; i < N; i++)
         {
            const int b = Mbx_CmdGet(&M);
            if (b < 0) printf(" -1"); else printf(" %02X", b);
         }
         printf("\n");
      }
      else if (Cmd == "drop") Mbx_CmdDrop(&M);
      else if (Cmd == "reply")
      {
         while (In >> Hex)
            if (!Mbx_ReplyPut(&M, (uint8_t)strtoul(Hex.c_str(), nullptr, 16))) { Mbx_ReplyLost(&M); printf("full\n"); break; }
      }
      else if (Cmd == "busy") { int b = 0; In >> b; Mbx_SetBusy(&M, b != 0); }
      else if (Cmd == "allowed") { In >> Hex; printf("%s\n", MBX_Allowed((uint8_t)strtoul(Hex.c_str(), nullptr, 16)) ? "yes" : "no"); }
      else { fprintf(stderr, "unknown command %s\n", Cmd.c_str()); return 1; }
   }
   return 0;
}
