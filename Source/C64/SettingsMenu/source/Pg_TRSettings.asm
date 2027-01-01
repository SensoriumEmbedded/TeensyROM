; MIT License
; 
; Copyright (c) 2026 Travis Smith
; 
; Permission is hereby granted, free of charge, to any person obtaining a copy of this software 
; and associated documentation files (the "Software"), to deal in the Software without 
; restriction, including without limitation the rights to use, copy, modify, merge, publish, 
; distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom 
; the Software is furnished to do so, subject to the following conditions:
; 
; The above copyright notice and this permission notice shall be included in all copies or 
; substantial portions of the Software.
; 
; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING 
; BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND 
; NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, 
; DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, 
; OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

SetValColumn = 29   ;Column for TR setting values

TRSettings:
   jsr CommonInit ;print banner and common keys/page#

   lda #<MsgTRSettings
   ldy #>MsgTRSettings
   jsr PrintString 

;print kernal file name:
   lda #rCtlMakeKernalStrWAIT
   ldx #11 ;row
   ldy #2 ;col
   jsr PrintFileName
   
;print REU file name:
   lda #rCtlMakeREUStrWAIT
   ldx #13 ;row
   ldy #2 ;col
   jsr PrintFileName


!macro MultiIOField .row, .col {   ;print the next field of the selected serial string at row/col
   ldx #.row
   ldy #.col
   clc
   jsr SetCursor
   jsr PrintSerialStringLoaded
}

ShowTRSettings:
   lda TblEscC+EscNameColor
   sta $0286  ;set text color

   ;rows 5-9, 14 and 15: Special IO and the Multi IO set. rsstMultiIO holds ten fields, each ending in a 0: Special IO On or Off (a),
   ;then the setting of each RegMultiIORows row in order but TDrive's (h, reserved), then USB Keyboard Out (q) (Off, On, a MIDI type,
   ;or -- where it can't fit beside the rest; r: whether sets no one has tested are offered). The services at the top take b-i, and
   ;j-p are kept for services still to come, so the rows further down start at q.
   ;Print each field next to its key in turn; while Special IO is Off the settings are kept, and shown in dark grey.
   lda #rsstMultiIO
   sta rwRegSerialString+IO1Port   ;selects message and resets to start of string
   +MultiIOField 5, 14  ;a Special IO
   lda rwRegNextIOHndlr+IO1Port
   bne +
   lda #PokeDrkGrey
   sta $0286  ;Special IO is Off: grey the settings
+  +MultiIOField 6, 14  ;b MIDI
   +MultiIOField 7, 14  ;c SwiftLink
   +MultiIOField 8, 14  ;d REU
   +MultiIOField 9, 14  ;e GeoRAM
   +MultiIOField 7, 34  ;g Kernal Replace
   +MultiIOField 9, 34  ;i Debug
   +MultiIOField 5, 34  ;f USB Mouse In
   +MultiIOField 15, 29 ;r untested sets: Hide / Allow
   +MultiIOField 14, 29 ;q USB Keyboard Out
   lda TblEscC+EscNameColor
   sta $0286  ;set text color back

   ldx #16 ;row REU Size
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   jsr GetREUSizeIdx
   asl
   tax
   lda TblMsgREUSize,x
   ldy TblMsgREUSize+1,x
   jsr PrintString

   ldx #17 ;row RR/FC3-101% TR+ REU
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults3+IO1Port
   and #rpud3FreezerREUDisable
   eor #rpud3FreezerREUDisable  ;invert to show enabled (not disabled)
   jsr PrintOnOff

WaitTRSettingsKey:
   jsr DisplayTime   
   jsr GetIn    
   beq WaitTRSettingsKey

+  cmp #'a'  ;Special IO Increment (the list is Off and On, so a and A both switch it)
   bne +
   ;inc rwRegNextIOHndlr+IO1Port ;inc causes Rd(old),Wr(old),Wr(new)   sequential writes=bad for waiting function
   ldx rwRegNextIOHndlr+IO1Port
   inx
   stx rwRegNextIOHndlr+IO1Port ;TR code will roll-over overflow
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'A'  ;Special IO Decrement
   bne +
   ;dec rwRegNextIOHndlr+IO1Port ;dec causes Rd(old),Wr(old),Wr(new)   sequential writes=bad for waiting function
   ldx rwRegNextIOHndlr+IO1Port
   dex
   stx rwRegNextIOHndlr+IO1Port ;TR code will roll-over underflow
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'b'  ;b-i: step a service of the Multi IO set (MultiIOKeyRows) to its next setting that fits
   bcc +
   cmp #'i'+1
   bcs +
   cmp #'h'  ;reserved for TDrive: no row yet
   beq +
   tax
   lda MultiIOKeyRows-'b',x
StepMultiIORow
   sta wRegMultiIOToggle+IO1Port ;TR code skips settings that can't fit, and changes nothing while Special IO is Off
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings  

+  cmp #'q'  ;q: step the USB Keyboard Out row of the Multi IO set, as b-i do theirs
   bne +
   lda #mrowUSBKbdOut
   jmp StepMultiIORow

+  cmp #'r'  ;r: untested sets Hide / Allow, a row of the Multi IO set too
   bne +
   lda #mrowUntested
   jmp StepMultiIORow

+  cmp #'t'  ;RR/FC3-101% TR+ REU
   bne +
   lda rwRegPwrUpDefaults3+IO1Port
   eor #rpud3FreezerREUDisable
   sta rwRegPwrUpDefaults3+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings

+  cmp #'s'  ;REU Size Increment
   bne +
   jsr GetREUSizeIdx
   tax
   inx
   cpx #NumREUSizes
   bne UpdREUSize
   ldx #0
   jmp UpdREUSize

+  cmp #'S'  ;REU Size Decrement
   bne +
   jsr GetREUSizeIdx
   tax
   bne ++
   ldx #NumREUSizes
++ dex
UpdREUSize  ;X = index in TblMsgREUSize
   txa
   beq ++   ;Auto is stored as 0
   clc
   adc #rmio2RAMSizeMin-1
++ sta smcNewREUSize+1
   lda rwRegMultiIOCfg2+IO1Port
   and #rmio2RAMSizeMaskInv  ;preserve the other bits
smcNewREUSize
   ora #0
   sta rwRegMultiIOCfg2+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings

;+  cmp #'f'  ;Reboot TeensyROM
;   bne +
;   lda #139  ; 155 default minus bit 4
;   sta $d011   ;blank the display   
;   lda #rCtlRebootTeensyROM 
;   sta wRegControl+IO1Port
;   ;no need to wait, TR/C64 will be rebooting...
;   jmp WaitTRSettingsKey  
   
+  jsr CheckCommonKeys ;won't return if page changed or exit
   jmp WaitTRSettingsKey   
   
   
MultiIOKeyRows:  ;keys b-i in the order the page shows them, down the left column and then the right
   !byte mrowMIDI, mrowSwiftLink, mrowREU, mrowGeoRAM, mrowUSBMouse, mrowKernalReplace, mrowTDrive, mrowDebug

GetREUSizeIdx:  ;A = the REU size setting's index in TblMsgREUSize
   lda rwRegMultiIOCfg2+IO1Port
   and #rmio2RAMSizeMask
   cmp #rmio2RAMSizeMax+1
   bcs +
   sec
   sbc #rmio2RAMSizeMin-1
   beq +
   bcs ++
+  lda #0  ;stored 0 is Auto, and the unused values read as it
++ rts


MsgTRSettings:
   !tx EscC,EscSourcesColor, ChrRvsOn, " Config: TeensyROM General ", ChrReturn, ChrReturn
   
   !tx EscC,EscTimeColor,  " Emulation Selections:", ChrReturn
   ;rows 5-9: Special IO and the Multi IO set; settings printed at cols 14 and 34 from rsstMultiIO
   !tx EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "a", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "Special IO:", EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "f", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "USB Mouse In:", ChrReturn
   !tx EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "b", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "      MIDI:", ChrReturn
   !tx EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "c", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, " SwiftLink:", EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "g", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, " Kernal Repl:", ChrReturn
   !tx EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "d", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "       REU:", ChrReturn
   !tx EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "e", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "    GeoRAM:", EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "i", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "       Debug:", ChrReturn

   !tx EscC,EscSourcesColor,  "  Kernal replace file: ('K' to sel)", ChrReturn, ChrReturn
   !tx EscC,EscSourcesColor,  "  REU Pre-load/save file: ('R' to sel)", ChrReturn, ChrReturn
   ;                           1234567890123456789012345678901234567890

   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "q",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "    USB Keyboard Out:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "r",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "  Untested IO combos:", ChrReturn
   !tx EscC,EscArgSpaces+2, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "s/S", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "        TR+ REU Size:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "t",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "RR/FC3-101/SS TR+REU:", ChrReturn
   !tx 0


TblMsgREUSize: ;Auto, then rmio2RAMSizeMin to rmio2RAMSizeMax. Up to rmio2RAMSizeMaxRAM is in RAM
   !word MsgREUSizeAuto
   !word MsgREUSize128K
   !word MsgREUSize256K
   !word MsgREUSize512K
   !word MsgREUSize1M
   !word MsgREUSize2M
   !word MsgREUSize4M
   !word MsgREUSize8M
   !word MsgREUSize16M
NumREUSizes = (* - TblMsgREUSize)/2
MsgREUSizeAuto:
   !tx "Auto (RAM)", 0
MsgREUSize128K:
   !tx "128K (RAM)", 0
MsgREUSize256K:
   !tx "256K (RAM)", 0
MsgREUSize512K:
   !tx "512K (RAM)", 0
MsgREUSize1M:
   !tx "1MB (SD)  ", 0
MsgREUSize2M:
   !tx "2MB (SD)  ", 0
MsgREUSize4M:
   !tx "4MB (SD)  ", 0
MsgREUSize8M:
   !tx "8MB (SD)  ", 0
MsgREUSize16M:
   !tx "16MB (SD) ", 0
