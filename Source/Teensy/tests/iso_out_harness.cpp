// SPDX-License-Identifier: MIT
//
// Drives USBHost_t36's isochronous OUT arithmetic, one command a line:
//   route <device> <endpoint> <hub> <port> <length> <first microframe> <buffer>
//   start <splits> <bandwidth> <used in microframes 0 to 7 of the last slot>
//   plan <current slot> <next slot> <depth>   of a 32-slot schedule
//   play <depth> <frames until each refill>...   a controller playing a 32-slot schedule
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

#define FLASHMEM
#include "../MinimalBoot/Common/USBHost_t36/iso_out_frames.h"

static_assert(sizeof(iso_sitd_t) == 32, "a siTD must be 32-byte aligned in an array");

static void route(std::istringstream &in)
{
   unsigned device, endpoint, hub, port, length, first, buffer;
   in >> std::hex >> device >> endpoint >> hub >> port >> length >> first >> buffer;
   const iso_route_t route = {(uint8_t)device, (uint8_t)endpoint, (uint8_t)hub, (uint8_t)port, length, first};
   iso_sitd_t sitd = {};
   sitd_set_route(&sitd, &route, buffer);
   printf("%08x %08x %08x %08x %08x %08x\n", sitd.address, sitd.masks, sitd_active_state(length),
      sitd.buffer, sitd.buffer_end, sitd.back);
}

static void start(std::istringstream &in)
{
   constexpr uint32_t Slots = 32;
   uint8_t Used[Slots * 8] = {};
   uint32_t Splits, Bandwidth, First = 0;
   in >> Splits >> Bandwidth;
   for (uint32_t Num = 0, Value; Num < 8 && in >> Value; Num++) Used[(Slots - 1) * 8 + Num] = Value;
   if (iso_find_microframe(Used, Slots, Splits, Bandwidth, &First)) printf("microframe %u\n", First);
   else printf("no room\n");
}

static void plan(std::istringstream &in)
{
   uint32_t Current, Next, Depth;
   in >> Current >> Next >> Depth;
   const iso_plan_t Plan = iso_plan(Current, &Next, 32, Depth);
   printf("fill %u from %u missed %u\n", Plan.fill, Next, Plan.missed);
}

static void play(std::istringstream &in)
{
   constexpr uint32_t Slots = 32;
   bool Queued[Slots] = {};
   uint32_t Depth, Frame = 0, Next = 2, Silent = 0, Missed = 0, Furthest = 0;
   in >> Depth;

   auto refill = [&]
   {
      const iso_plan_t Plan = iso_plan(Frame % Slots, &Next, Slots, Depth);
      Missed += Plan.missed;
      for (uint32_t Num = 0; Num < Plan.fill; Num++, Next = (Next + 1) % Slots) Queued[Next] = true;
      const uint32_t Ahead = (Next - 1 - Frame) % Slots;
      if (Ahead > Furthest) Furthest = Ahead;
   };

   refill();
   Frame = 1;
   for (uint32_t Wait; in >> Wait; refill())
   {
      while (Wait--)
      {
         Frame++;
         if (!Queued[Frame % Slots]) Silent++;
         Queued[Frame % Slots] = false;
      }
   }
   printf("silent %u missed %u furthest %u\n", Silent, Missed, Furthest);
}

int main()
{
   for (std::string Line; std::getline(std::cin, Line);)
   {
      std::istringstream In(Line);
      std::string Command;
      In >> Command;
      if (Command == "route") route(In);
      else if (Command == "start") start(In);
      else if (Command == "plan") plan(In);
      else if (Command == "play") play(In);
      else return 1;
   }
   return 0;
}
