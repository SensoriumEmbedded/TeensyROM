// The REU (IOH_REU.c) in a Multi IO set (IOH_MultiIO.c) with a service that owns the bus snoop: Kernal Replace,
// which serves its KERNAL through KernalCheck (IOH_KernalReplace.c). TeensyROM+ only. Multi IO calls IO2Hndlr_SnoopREU
// for the REU's registers when it is in the set; the IO map (IOServices.h) gives every other IO2 register to its own service.
// Included from IOHandlers.h after IOH_REU.c (unity build, compiled as C++).

void IO2Hndlr_SnoopREU(uint8_t Address, bool R_Wn);

// fBusSnoop is one pointer, and both sides want it: KernalCheck serves the replacement KERNAL on every cycle, and an REU command
// that waits for a write to $FF00 points it at REU_FF00_W_Check, which sets it to NULL when the transfer starts. Either would
// stop the KERNAL being served. So after every REU register access the hook is put back: while a $FF00 trigger is armed,
// REUShare_Snoop watches for it and otherwise runs the snoop that was there before (KernalCheck); after the trigger, or once an
// immediate command has cleared the hook, that snoop is back on its own.
static bool (*reuShareBase)(uint16_t Address, bool R_Wn) = NULL;   // the snoop the REU displaced (KernalCheck)

FASTRUN bool REUShare_Snoop(uint16_t Address, bool R_Wn)
{
   if (Address == 0xff00 && !R_Wn)
   {
      bool Skip = REU_FF00_W_Check(Address, R_Wn);   // starts the transfer (sets fBusSnoop = NULL)
      fBusSnoop = reuShareBase;
      return Skip;
   }
   return reuShareBase != NULL && reuShareBase(Address, R_Wn);
}

FASTRUN void IO2Hndlr_SnoopREU(uint8_t Address, bool R_Wn)
{
   if (R_Wn) { IO2Hndlr_REU(Address, R_Wn); return; }   // a read never arms or clears the trigger
   bool (*Prev)(uint16_t, bool) = fBusSnoop;
   // while armed, IO2Hndlr_REU is shown its own hook, so a write that leaves the trigger alone or re-arms it hands REU_FF00_W_Check
   // back and stays armed below; shown REUShare_Snoop, every register write while armed would drop the trigger
   if (Prev == &REUShare_Snoop) fBusSnoop = &REU_FF00_W_Check;
   else reuShareBase = Prev;                          // not armed: what to go back to
   IO2Hndlr_REU(Address, R_Wn);
   fBusSnoop = (fBusSnoop == &REU_FF00_W_Check) ? &REUShare_Snoop   // armed: watch for $FF00, keep serving the KERNAL meanwhile
                                                 : reuShareBase;    // not armed, or cleared by an immediate start
}
