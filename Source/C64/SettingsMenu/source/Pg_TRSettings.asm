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
   ldx #8 ;row
   ldy #2 ;col
   jsr PrintFileName
   
;print REU file name:
   lda #rCtlMakeREUStrWAIT
   ldx #11 ;row
   ldy #2 ;col
   jsr PrintFileName


ShowTRSettings:
   lda TblEscC+EscNameColor
   sta $0286  ;set text color

   ldx #5  ;row Special IO
   ldy #19 ;col
   clc
   jsr SetCursor
   lda #rsstNextIOHndlrName
   jsr PrintSerialString

   ldx #13 ;row REU Size
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   jsr GetREUSizeIdx
   asl
   tax
   lda TblMsgREUSize,x
   ldy TblMsgREUSize+1,x
   jsr PrintString

   ldx #14 ;row RR/FC3-101% TR+ REU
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

+  cmp #'a'  ;Special IO Increment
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

+  cmp #'c'  ;RR/FC3-101% TR+ REU
   bne +
   lda rwRegPwrUpDefaults3+IO1Port
   eor #rpud3FreezerREUDisable
   sta rwRegPwrUpDefaults3+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowTRSettings

+  cmp #'b'  ;REU Size Increment
   bne +
   jsr GetREUSizeIdx
   tax
   inx
   cpx #NumREUSizes
   bne UpdREUSize
   ldx #0
   jmp UpdREUSize

+  cmp #'B'  ;REU Size Decrement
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
   !tx EscC,EscArgSpaces+2, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "a/A", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "Special IO:", ChrReturn, ChrReturn

   !tx EscC,EscSourcesColor,  "  Kernal replace file: ('K' to sel)", ChrReturn, ChrReturn, ChrReturn
   !tx EscC,EscSourcesColor,  "  REU Pre-load/save file: ('R' to sel)", ChrReturn, ChrReturn, ChrReturn
   !tx EscC,EscArgSpaces+2, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "b/B", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "        TR+ REU Size:", ChrReturn
   ;                           1234567890123456789012345678901234567890
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "c",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "RR/FC3-101/SS TR+REU:", ChrReturn
   ;!tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "f",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "Reboot TeensyROM" , ChrReturn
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
