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

;value column is SetValColumn, shared with Pg_TRSettings.asm

UISettingsMenu:
   jsr CommonInit ;print banner and common keys/page#

   lda #<MsgUISettings
   ldy #>MsgUISettings
   jsr PrintString

ShowUISettings:
   lda TblEscC+EscNameColor
   sta $0286  ;set text color

   ldx #4 ;row Host Serial Control
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2HostSerCtlMask  ;already shifted to be 2x the value 0-2
   tax
   lda TblMsgHostSerCtl,x
   ldy TblMsgHostSerCtl+1,x
   jsr PrintString

   ldx #5 ; Alt button action
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2AltBtnActionMask
   lsr ; knowledge of value location in bitfield
   lsr
   ;lsr only two (3r+1l) to end up at 2x the value
   tax
   lda TblMsgAltBtnAction,x
   ldy TblMsgAltBtnAction+1,x
   jsr PrintString

   ldx #6  ;row Joy 2 Speed
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults+IO1Port
   ;and #rpudJoySpeedMask ;no need, upper 4 bits
   lsr
   lsr
   lsr
   lsr
   jsr PrintIntByte
   lda #' '  ;clear residual digits
   jsr SendChar

   ldx #7 ;row Show Extension
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults+IO1Port
   and #rpudShowExtension
   jsr PrintOnOff

   ldx #8 ;row Ext Reset Detect
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   lda rwRegPwrUpDefaults3+IO1Port
   and #rpud3ResetDetectDisable
   eor #rpud3ResetDetectDisable  ;invert to show enabled (not disabled)
   jsr PrintOnOff

   ldx #9 ;row USB Mouse Divider
   ldy #SetValColumn ;col
   clc
   jsr SetCursor
   jsr GetMouseDivider
   jsr PrintIntByte
   lda #' '  ;clear residual digits
   jsr SendChar

WaitUISettingsKey:
   jsr DisplayTime
   jsr GetIn
   beq WaitUISettingsKey

+  cmp #'a'  ;Choose Serial control device
   bne +
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2NFCEnabled
   beq ++ ;skip if not NFC
   ;disable Special IO if enabling NFC:
   ldx #IOH_None
   stx rwRegNextIOHndlr+IO1Port
   jsr WaitForTRWaitMsg
   ldx #rpud2TRContEnabled ;TRCont is next
   jmp Updrpud2
++ lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2TRContEnabled
   beq ++ ;skip if not TR Control interface
   ldx #0 ;none is next
   jmp Updrpud2
++ ;not NFC or TRCont, currently none
   ldx #rpud2NFCEnabled ;NFC is next
Updrpud2
   stx smcNewscd+1;x reg contains new serial control device
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2HostSerCtlMaskInv ;preserve the other bits
smcNewscd
   ora #0
   sta rwRegPwrUpDefaults2+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowUISettings

+  cmp #'b'  ;Choose Alt button action
   bne +
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2AltBtnActionMask
   lsr ; knowledge of value location in bitfield
   lsr
   lsr
   tax
   inx
   txa
   cmp #NumAltButtons
   bne ++
   lda #0
++ asl
   asl
   asl
   sta smcNewAltBtnActionVal+1
   ;update the reg val and write it back
   lda rwRegPwrUpDefaults2+IO1Port
   and #rpud2AltBtnActionMaskInv
smcNewAltBtnActionVal
   ora #0
   sta rwRegPwrUpDefaults2+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowUISettings

+  cmp #'c'  ;Joystick 2 Speed Increment
   bne +
   lda rwRegPwrUpDefaults+IO1Port
   clc
   adc #$10
   sta rwRegPwrUpDefaults+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowUISettings

+  cmp #'C'  ;Joystick 2 Speed Decrement
   bne +
   lda rwRegPwrUpDefaults+IO1Port
   sec       ;set to subtract without carry
   sbc #$10
   sta rwRegPwrUpDefaults+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowUISettings

+  cmp #'d'  ;Show File Extensions
   bne +
   lda rwRegPwrUpDefaults+IO1Port
   eor #rpudShowExtension
   sta rwRegPwrUpDefaults+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowUISettings

+  cmp #'e'  ;External Reset Detect
   bne +
   lda rwRegPwrUpDefaults3+IO1Port
   eor #rpud3ResetDetectDisable
   sta rwRegPwrUpDefaults3+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowUISettings

+  cmp #'f'  ;USB Mouse Divider Increment
   bne +
   jsr GetMouseDivider
   cmp #rpud3MouseDividerMask  ;the largest, wraps to 1
   bne ++
   lda #0
++ clc
   adc #1
   jmp UpdMouseDivider

+  cmp #'F'  ;USB Mouse Divider Decrement
   bne +
   jsr GetMouseDivider
   sec
   sbc #1
   bne UpdMouseDivider
   lda #rpud3MouseDividerMask  ;1 wraps to the largest
UpdMouseDivider
   sta smcNewMouseDivider+1
   lda rwRegPwrUpDefaults3+IO1Port
   and #rpud3MouseDividerMaskInv  ;preserve the other bits
smcNewMouseDivider
   ora #0
   sta rwRegPwrUpDefaults3+IO1Port
   jsr WaitForTRWaitMsg
   jmp ShowUISettings

+  jsr CheckCommonKeys ;won't return if page changed or exit
   jmp WaitUISettingsKey


GetMouseDivider:  ;A = the USB mouse divider setting, 1-31
   lda rwRegPwrUpDefaults3+IO1Port
   and #rpud3MouseDividerMask
   bne +
   lda #rpud3MouseDividerDefault  ;stored 0 means the default
+  rts


MsgUISettings:
   !tx EscC,EscSourcesColor, ChrRvsOn, " Config: User Interface/Other ", ChrReturn, ChrReturn

   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "a",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, " USB Host Serial Dev:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "b",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "  TR+ Alt Btn Action:", ChrReturn
   !tx EscC,EscArgSpaces+2, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "c/C", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "     Joystick2 Speed:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "d",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "Show File Extensions:", ChrReturn
   !tx EscC,EscArgSpaces+4, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "e",   ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "TR+ Ext Reset Detect:", ChrReturn
   !tx EscC,EscArgSpaces+2, EscC,EscOptionColor, ChrFillRight, ChrRvsOn, "f/F", ChrRvsOff, ChrFillLeft, EscC,EscSourcesColor, "   USB Mouse Divider:", ChrReturn
   !tx 0

TblMsgHostSerCtl: ;must match RegPowerUpDefaultMasks2 bits
   !word MsgHostSerCtlNone
   !word MsgHostSerCtlNFC
   !word MsgHostSerCtlController
MsgHostSerCtlNone:
   !tx "None  ", 0
MsgHostSerCtlNFC:
   !tx "NFC   ", 0
MsgHostSerCtlController:
   !tx "TRCont", 0

TblMsgAltBtnAction: ;must match rpud2AltBtnActionMask order and NumAltButtons qty
   !word MsgAltBtnActionAutoLaunch
   !word MsgAltBtnActionPause
   !word MsgAltBtnActionTRMenu
   !word MsgAltBtnActionRebootTR
   !word MsgAltBtnActionNone
MsgAltBtnActionAutoLaunch:
   !tx "AutoLaunch", 0
MsgAltBtnActionPause:
   !tx "Pause/Unp ", 0
MsgAltBtnActionTRMenu:
   !tx "TR Menu   ", 0
MsgAltBtnActionRebootTR:
   !tx "Reboot TR ", 0
MsgAltBtnActionNone:
   !tx "None      ", 0
