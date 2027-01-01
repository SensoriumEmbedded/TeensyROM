// MIT License
// 
// Copyright (c) 2023 Travis Smith
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software 
// and associated documentation files (the "Software"), to deal in the Software without 
// restriction, including without limitation the rights to use, copy, modify, merge, publish, 
// distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom 
// the Software is furnished to do so, subject to the following conditions:
// 
// The above copyright notice and this permission notice shall be included in all copies or 
// substantial portions of the Software.
// 
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING 
// BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND 
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, 
// DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, 
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#ifdef DbgIOTraceLog
uint32_t TraceInitHndlruS = 0;  //time spent in the last InitHndlr, C64 not in reset

//active-low control line, reads the output latch
#define LineAsserted(pin) (!(CORE_PIN##pin##_PORTREG & CORE_PIN##pin##_BITMASK))

FLASHMEM void PrintResetSnapshot()
{  //called while the C64 is held in reset: this is the state it will boot into
   CmdChannel->printf("Reset snapshot, IO handler: %s\n", IOHandler[CurrentIOHandler]->Name);
   CmdChannel->printf(" Last InitHndlr took %lu uS, %u log entries so far\n", TraceInitHndlruS, BigBufCount);
   CmdChannel->printf(" Asserted: %s%s%s%s%s\n",
      LineAsserted(32) ? "GAME " : "", LineAsserted(9) ? "EXROM " : "", LineAsserted(25) ? "NMI " : "",
      LineAsserted(24) ? "IRQ " : "", LineAsserted(30) ? "DMA " : "");
   CmdChannel->printf(" LOROM:%08x HIROM:%08x fBusSnoop:%08x DMA_State:%d CycleCountdown:%lu\n",
      (uint32_t)LOROM_Image, (uint32_t)HIROM_Image, (uint32_t)fBusSnoop, DMA_State, CycleCountdown);
}
#endif

//menu programs paired with a Multi IO set run it, with the default set's Kernal Replace and Debug; Multi IO runs the saved
//set (MultiIO_Remap, IOH_MultiIO.c)
#define IOHandlerInit(h) IOHandlerInit(MultiIO_Remap(h))
void IOHandlerNextInit()
{
   Printf_dbg("Default IO Handler\n");
   IOHandlerInit(IO1[rwRegNextIOHndlr]);
}

void IOHandlerSelectInit()
{ //called after cart loaded, PRG x-fer finished, or exit to basic (rsIOHWSelInit)
   PendingfBusSnoop = NULL; //clean slate for whatever InitHndlr below is about to stage
   //GEOS's own handler as it is: (IOHandlerInit) skips the macro, so no Multi IO set takes its place
   if (IO1[rWRegCurrMenuWAIT] == rmtTeensy && MenuSource[SelItemFullIdx].ItemType == rtGEOS) (IOHandlerInit)(GeosIOHandler());
   else if (IO1[rWRegCurrMenuWAIT] == rmtTeensy && MenuSource[SelItemFullIdx].IOHndlrAssoc != IOH_None)
   {
      Printf_dbg("IO Handler set by Teensy Menu\n");
      IOHandlerInit(MenuSource[SelItemFullIdx].IOHndlrAssoc);
   }
   else IOHandlerNextInit();
}
#undef IOHandlerInit

void IOHandlerInit(uint8_t NewIOHandler)
{ //called from above and directly from SetUpMainMenuROM
   SetMIDIHandlersNULL();
   MIDIRxIRQEnabled = false;
   MIDIRxBytesToSend = 0;
   rIORegMIDIStatus = 0;
   BigBufCount = 0;
   
   if (NewIOHandler>=IOH_Num_Handlers)
   {
      //Reachable from an EEPROM byte written by a build with more handlers.  No early return:
      //the handoff below is all that releases the C64's untimed rRegIOHSwapPoll loop.
      Serial.printf("***IOHandler out of range: %d\n", NewIOHandler);
   }
   else
   {
      Serial.printf("Loading IO handler: %s\n", IOHandler[NewIOHandler]->Name);

#ifdef DbgIOTraceLog
      uint32_t InitStartuS = micros();
#endif

      if (IOHandler[NewIOHandler]->InitHndlr != NULL) IOHandler[NewIOHandler]->InitHndlr();

      Serial.flush();
#ifdef DbgIOTraceLog
      //no printing here: it would widen the window being measured, see PrintResetSnapshot
      TraceInitHndlruS = micros() - InitStartuS;
      TraceLogMarker(IOTLMrkHndlrSwitch);
#endif
      CurrentIOHandler = NewIOHandler;
   }

   //PRG-load handshake handoff (see HandshakeSnoop in IOH_TeensyROM.c):
   //if the handshake currently owns fBusSnoop, let its own completion-read do the handoff later;
   //otherwise (e.g. a cart loaded directly from the menu, no handshake involved) apply it now,
   //since nothing else will.
   if (fBusSnoop == &HandshakeSnoop) HandshakeReady = true;
   else fBusSnoop = PendingfBusSnoop;
}

// F0 SysEx single call, message larger than buffer is truncated
void NothingOnSystemExclusive(uint8_t *data, unsigned int size) 
{
   //Setting handler to NULL creates ambiguous error
}

void SetMIDIHandlersNULL()
{
   usbHostMIDI.setHandleNoteOff             (NULL); // 8x
   usbHostMIDI.setHandleNoteOn              (NULL); // 9x
   usbHostMIDI.setHandleAfterTouchPoly      (NULL); // Ax
   usbHostMIDI.setHandleControlChange       (NULL); // Bx
   usbHostMIDI.setHandleProgramChange       (NULL); // Cx
   usbHostMIDI.setHandleAfterTouch          (NULL); // Dx
   usbHostMIDI.setHandlePitchChange         (NULL); // Ex
   usbHostMIDI.setHandleSystemExclusive     (NothingOnSystemExclusive); // F0   
   usbHostMIDI.setHandleTimeCodeQuarterFrame(NULL); // F1
   usbHostMIDI.setHandleSongPosition        (NULL); // F2
   usbHostMIDI.setHandleSongSelect          (NULL); // F3
   usbHostMIDI.setHandleTuneRequest         (NULL); // F6
   usbHostMIDI.setHandleRealTimeSystem      (NULL); // F8-FF (except FD)

   usbDevMIDI.setHandleNoteOff              (NULL); // 8x
   usbDevMIDI.setHandleNoteOn               (NULL); // 9x
   usbDevMIDI.setHandleAfterTouchPoly       (NULL); // Ax
   usbDevMIDI.setHandleControlChange        (NULL); // Bx
   usbDevMIDI.setHandleProgramChange        (NULL); // Cx
   usbDevMIDI.setHandleAfterTouch           (NULL); // Dx
   usbDevMIDI.setHandlePitchChange          (NULL); // Ex
   usbDevMIDI.setHandleSystemExclusive      (NothingOnSystemExclusive); // F0   
   usbDevMIDI.setHandleTimeCodeQuarterFrame (NULL); // F1
   usbDevMIDI.setHandleSongPosition         (NULL); // F2
   usbDevMIDI.setHandleSongSelect           (NULL); // F3
   usbDevMIDI.setHandleTuneRequest          (NULL); // F6
   usbDevMIDI.setHandleRealTimeSystem       (NULL); // F8-FF (except FD)
}
