// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Wes Biggs, Kelly Fox
//
// Captures the C64's writes to chosen addresses, for code that plays, logs or
// forwards what a program sends to a chip the cartridge port does not select,
// such as the SID. It needs fBusSnoopLate: the TR+ main image always has it, and
// an extension host has it when built with --host-bus-snoop.
//
//    WriteSnoop<> SidWrites;
//
//    FASTRUN void SnoopSid(uint16_t Address, bool R_Wn)
//    {
//       if (!R_Wn && SidWrites.watches(Address)) SidWrites.push({StartCycCnt, Address, DataPortWaitRead()});
//    }
//
//    SidWrites.watch(0xD400, 0xD7FF);   // before the hook is set
//    fBusSnoopLate = &SnoopSid;
//
// then front() and pop() from loop(). A write is captured by its address alone:
// one to the RAM under the I/O area looks the same. The TeensyROM's own DMA
// writes never reach the hook.
//
// From Wes Biggs's teensyrom-snoop (MIT).
#pragma once

#include <atomic>
#include <stdint.h>

struct SnoopedWrite
{
   uint32_t Stamp;   // ARM_DWT_CYCCNT
   uint16_t Address;
   uint8_t Data;
};

// One producer, the PHI2 interrupt, and one consumer on the same core.
template <uint32_t Capacity = 1024, uint32_t PagesMax = 16>
class WriteSnoop
{
   static_assert(Capacity && !(Capacity & (Capacity - 1)), "Capacity must be a power of two");
   static_assert(PagesMax && PagesMax <= 255, "a page number is one byte, and 0 means unwatched");

public:
   // Adds First to Last, both included. False, with nothing added, when they
   // would take the watched addresses past PagesMax pages.
   bool watch(uint16_t First, uint16_t Last)
   {
      const uint32_t FirstPage = First >> 8, LastPage = Last >> 8;
      uint32_t Needed = PagesUsed;
      for (uint32_t Page = FirstPage; Page <= LastPage; Page++) Needed += !PageSlot[Page];
      if (Needed > PagesMax) return false;
      for (uint32_t Page = FirstPage; Page <= LastPage; Page++)
         if (!PageSlot[Page]) PageSlot[Page] = ++PagesUsed;
      for (uint32_t Address = First; Address <= Last; Address++) wordFor(Address) |= bitFor(Address);
      std::atomic_signal_fence(std::memory_order_release);   // the hook may be set on the next line
      return true;
   }

   __attribute__((always_inline)) inline bool watches(uint16_t Address) const
   {
      const uint8_t Slot = PageSlot[Address >> 8];
      return Slot && (Watched[Slot - 1][(Address & 0xFF) / 32] & bitFor(Address));
   }

   __attribute__((always_inline)) inline void push(const SnoopedWrite &Write)
   {
      const uint32_t Used = Head - Tail;
      if (Used == Capacity)
      {
         Dropped = Dropped + 1;
         return;
      }
      Ring[Head % Capacity] = Write;
      std::atomic_signal_fence(std::memory_order_release);
      Head = Head + 1;
      if (Used >= HighWater) HighWater = Used + 1;
   }

   const SnoopedWrite *front() const
   {
      if (Head == Tail) return nullptr;
      std::atomic_signal_fence(std::memory_order_acquire);
      return &Ring[Tail % Capacity];
   }

   void pop()
   {
      std::atomic_signal_fence(std::memory_order_release);
      Tail = Tail + 1;
   }

   uint32_t dropped() const { return Dropped; }
   uint32_t highWater() const { return HighWater; }

private:
   static constexpr uint32_t bitFor(uint16_t Address) { return 1u << (Address % 32); }
   uint32_t &wordFor(uint16_t Address) { return Watched[PageSlot[Address >> 8] - 1][(Address & 0xFF) / 32]; }

   uint8_t PageSlot[256] = {};   // 0: not watched, else 1 + its index in Watched
   uint32_t Watched[PagesMax][8] = {};
   SnoopedWrite Ring[Capacity];
   uint32_t PagesUsed = 0;
   volatile uint32_t Head = 0, Tail = 0;
   volatile uint32_t HighWater = 0, Dropped = 0;
};
