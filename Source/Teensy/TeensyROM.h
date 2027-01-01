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

#include "TRMenuFiles/ROMs/TeensyROMC64.h" //TeensyROM Menu cart, stored in RAM

#define DefSIDSource        rmtTeensy  // Default, should always be local (rmtTeensy)
#define DefSIDPath          "/Featured SIDs" 
#define DefSIDName          "DivertigO:   Death Is No Evil" 

#define MaxRAM_ImageSize  (128)  // RAM1 space (in kB) used for CRT & Transfer buffer
// Test case: Random(?) NFC tag with large directory, crash when tapped
//    20000 free got further, but still crashes.  Less always crashes
//    *Need >24000 RAM1 free for local
// 9/25/2025(v6.8+) reduced 16k from 144 to 128, now 36476 free (from 20k)

//Build options: 

//Feature enables
   #define FeatTCPListen //Enable TCP Listen capability for remote commands

//Debug messaging: enable at your own risk, can cause emulation interference/fails
  // #define DbgMsgs_IO    //All other Serial out messages (Printf_dbg)
  // #define DbgMsgs_SW    //Swiftlink Serial out messages (Printf_dbg_sw)
  // #define DbgMsgs_M2S   //MIDI2SID MIDI handler messages

//Special use serial commands:
  // #define Dbg_SerDMA    //Serial commands that do direct DMAs.
  // #define Dbg_SerTimChg //Serial commands that tweak timing parameters.
  // #define Dbg_SerSwift  //Serial commands that tweak SwiftLink parameters.
  // #define Dbg_SerMem    //Serial commands that display memory info
  // #define Dbg_SerASID   //Serial commands that test the ASID player + queue adjust info
  // #define Dbg_SerSD     //Serial command 'o': SD card info + speed test (writes, then deletes, an 8 MiB file)
  // #define Dbg_SerBusLat //Serial command 'U': time GPIO and USB controller register accesses, min/max
  // #define Dbg_SerIsrWait //Serial commands W1/W2/W0: count late and overrunning PHI2 interrupts (IsrWait.h)
 
//logging:
  // #define Dbg_SerLog    //Serial commands that display log info
  // #define DbgIOTraceLog //Logs Reads/Writes to/from IO1 to BigBuf. Like debug handler but can use for others
  // #define DbgCycAdjLog  //Logs ISR timing adjustments to BigBuf.
  // #define DbgSpecial    //Special case logging to BigBuf
  // #define DbgSnoopTap   //Records C64 cycles on chosen pages; serial SnoopTapToken sets the pages and takes them
  // #define DbgSnoopTapBigRing //With DbgSnoopTap: a ring of 32,768 entries (256 KB of RAM2) in place of 1,024, for its bus detail pages
  // #define DbgDoubleSample //isrPHI2 reads the bus again later in each half cycle and counts what changed; serial tq (Dbg_SerTimChg) prints and clears
 
//Debug HW signal enables: Recommend using only 1 at a time.
  // DbgMsgs_SW (above) includes LED/DBG signal control
  // #define DbgSignalASIDIRQ  //state toggles on each IRQ triggered to C64 (timed or untimed)
  // #define DbgSignalIsrPHI2  //high at start of Phi2 ISR, low when exits
  // #define DbgLEDSignalPolling //toggles LED each pass through main loop()


