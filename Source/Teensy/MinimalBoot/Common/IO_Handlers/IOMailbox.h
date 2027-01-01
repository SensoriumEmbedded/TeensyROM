// SPDX-License-Identifier: MIT
// Multi IO's command mailbox: a C64 program sends the same two-byte $64xx commands the TR takes over USB serial, USB host serial
// and TCP, and reads the replies, through two IO2 registers beside the descriptor:
//
//   $DF3E read   status: MBX_Idle ($A0) with nothing pending, plus the bits below. A fixed idle value, so a program can tell the
//                mailbox exists (with 'T' 'R' at $DF38-$DF39) before it sends anything
//   $DF3E write  any value: clear both directions (a program's fresh start; the TR finishes the clear at its next poll)
//   $DF3F write  the next command byte to the TR
//   $DF3F read   the next reply byte, when status bit 0 says one is there ($00 otherwise)
//
// The firmware side (IOH_MultiIO.c) is one more CmdChannel for ProcessCommand(), so there is one command processor. It accepts
// only $64xx tokens, and of those only the ones ProcessCommand() takes while a Special IO runs and that make sense from the C64
// itself (MBX_Allowed): no EEPROM reset (SetEEPDefaultsToken), no pause (the C64 couldn't un-pause itself),
// no DMA into the memory of the program that is asking.
//
// Two rings, each with one writer and one reader: commands from the PHI2 ISR (writer) to the main loop (reader), replies the
// other way. The ISR side is a few loads and stores; nothing here waits. No Teensy dependencies: tests/io_mailbox_harness.cpp
// builds it on the host. C++ (constexpr), as the firmware's unity build is.

#ifndef IOMAILBOX_H
#define IOMAILBOX_H

#include <stdint.h>

#define MBX_Base         0x3E   // IO2: right after the descriptor's six bytes (IOS_DescBase + IOS_DescRegs)
#define MBX_StatusReg    0x3E
#define MBX_DataReg      0x3F
#define MBX_Regs         2

#define MBX_Idle         0xA0   // status with nothing pending: the top nibble is always $A
#define MBX_ReplyReady   0x01   // $DF3F holds a reply byte
#define MBX_CmdFull      0x02   // the command ring is full: a byte written now is dropped (and MBX_Lost set)
#define MBX_Busy         0x04   // the TR is working on a command; its reply may still be coming
#define MBX_Lost         0x08   // a command byte was dropped, or a reply byte the C64 didn't read in time; cleared by a $DF3E write

#define MBX_RingSize     128    // each way; a power of two. Holds the longest launch path (MaxNamePathLength) only if the
#define MBX_RingMask     (MBX_RingSize - 1)   //   C64 waits on MBX_CmdFull, which the main loop empties in microseconds

struct stcMailbox
{
   volatile uint8_t Cmd[MBX_RingSize];     // C64 -> TR
   volatile uint8_t CmdIn, CmdOut;         // CmdIn: the ISR's; CmdOut: the main loop's
   volatile uint8_t Reply[MBX_RingSize];   // TR -> C64
   volatile uint8_t ReplyIn, ReplyOut;     // ReplyIn: the main loop's; ReplyOut: the ISR's
   volatile uint8_t IsrLost;               // the ISR's: a command byte dropped
   volatile uint8_t LoopFlags;             // the main loop's: MBX_Busy, MBX_Lost (a reply byte dropped)
   volatile uint8_t ClearAsked;            // the ISR's: a $DF3E write the main loop hasn't finished
};

// ---- Either side ---------------------------------------------------------------------------------------------------------------

static inline void Mbx_Init(stcMailbox *m)
{  // before the handler runs, so nothing else touches it
   m->CmdIn = m->CmdOut = m->ReplyIn = m->ReplyOut = 0;
   m->IsrLost = m->LoopFlags = m->ClearAsked = 0;
}

static inline uint8_t Mbx_CmdCount(const stcMailbox *m) { return (uint8_t)((m->CmdIn - m->CmdOut) & MBX_RingMask); }
static inline uint8_t Mbx_ReplyCount(const stcMailbox *m) { return (uint8_t)((m->ReplyIn - m->ReplyOut) & MBX_RingMask); }

// ---- The PHI2 ISR's side (the C64's accesses) ------------------------------------------------------------------------------------

static inline uint8_t Mbx_Status(const stcMailbox *m)
{
   uint8_t s = MBX_Idle | m->LoopFlags | m->IsrLost;
   if (m->ReplyIn != m->ReplyOut) s |= MBX_ReplyReady;
   if (((m->CmdIn + 1) & MBX_RingMask) == m->CmdOut) s |= MBX_CmdFull;
   return s;
}

// The byte a read of $DF3F answers; Mbx_ReplyTaken() once it is on the bus, so the read costs nothing before the data goes out
static inline uint8_t Mbx_ReplyPeek(const stcMailbox *m) { return (m->ReplyIn != m->ReplyOut) ? m->Reply[m->ReplyOut] : 0; }
static inline void Mbx_ReplyTaken(stcMailbox *m)
{
   if (m->ReplyIn != m->ReplyOut) m->ReplyOut = (uint8_t)((m->ReplyOut + 1) & MBX_RingMask);
}

static inline void Mbx_CmdPut(stcMailbox *m, uint8_t b)
{
   const uint8_t Next = (uint8_t)((m->CmdIn + 1) & MBX_RingMask);
   if (Next == m->CmdOut) { m->IsrLost = MBX_Lost; return; }
   m->Cmd[m->CmdIn] = b;
   m->CmdIn = Next;
}

// A $DF3E write: the replies go at once (the ISR reads them); the commands the main loop hasn't read go at its next poll (Mbx_Poll)
static inline void Mbx_Clear(stcMailbox *m)
{
   m->ReplyOut = m->ReplyIn;
   m->IsrLost = 0;
   m->ClearAsked = 1;
}

// ---- The main loop's side ------------------------------------------------------------------------------------------------------

// Finishes a clear the C64 asked for. True when a command byte is waiting.
static inline bool Mbx_Poll(stcMailbox *m)
{
   if (m->ClearAsked)
   {
      m->ClearAsked = 0;
      m->CmdOut = m->CmdIn;
      m->LoopFlags &= (uint8_t)~MBX_Lost;
   }
   return m->CmdIn != m->CmdOut;
}

static inline int Mbx_CmdPeek(const stcMailbox *m) { return (m->CmdIn != m->CmdOut) ? m->Cmd[m->CmdOut] : -1; }
static inline int Mbx_CmdGet(stcMailbox *m)
{
   if (m->CmdIn == m->CmdOut) return -1;
   const uint8_t b = m->Cmd[m->CmdOut];
   m->CmdOut = (uint8_t)((m->CmdOut + 1) & MBX_RingMask);
   return b;
}
static inline void Mbx_CmdDrop(stcMailbox *m) { m->CmdOut = m->CmdIn; }   // what's left of a refused command

// False when the ring is full (the caller may wait for the C64 to read, then calls Mbx_ReplyLost if it gives up)
static inline bool Mbx_ReplyPut(stcMailbox *m, uint8_t b)
{
   const uint8_t Next = (uint8_t)((m->ReplyIn + 1) & MBX_RingMask);
   if (Next == m->ReplyOut) return false;
   m->Reply[m->ReplyIn] = b;
   m->ReplyIn = Next;
   return true;
}
static inline void Mbx_ReplyLost(stcMailbox *m) { m->LoopFlags |= MBX_Lost; }
static inline void Mbx_SetBusy(stcMailbox *m, bool Busy)
{
   if (Busy) m->LoopFlags |= MBX_Busy;
   else m->LoopFlags &= (uint8_t)~MBX_Busy;
}

// The second byte of a $64xx token the mailbox passes to ProcessCommand(): only ones it answers while a Special IO runs, and of
// those, not pause (the C64 couldn't un-pause itself) or the DMA and REU transfers (into or behind the program that is asking).
// Reset goes back to the TR menu, as the menu button does.
static constexpr bool MBX_Allowed(uint8_t TokenLo)
{
   return TokenLo == 0xEE     // ResetC64Token 0x64EE
       || TokenLo == 0x76     // VersionInfoToken 0x6476
       || TokenLo == 0x44;    // LaunchFileToken 0x6444
}

#endif
