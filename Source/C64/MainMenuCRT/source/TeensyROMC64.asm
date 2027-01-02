; MIT License
; 
; Copyright (c) 2023 Travis Smith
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


; ********************************   Symbols   ********************************   
   !convtab pet   ;key in and text out conv to PetSCII throughout
   !src "source/c64defs.i"  ;C64 colors, mem locations, etc.
   !src "source/CommonDefs.i" ;Common between crt loader and main code in RAM
   !src "source/Menu_Regs.i"  ;IO space registers matching Teensy code

;********************************   Cartridge begin   ********************************   

; 8k Cartridge/ROM   ROML $8000-$9FFF
;16k Cartridge/ROM   ROML $8000-$BFFF (Replaces BASIC ROM)
;* = $9fff      ; set a byte to cause fill up to -$9fff (or $bfff if 16K)
;   !byte 0     ; only have to fill it when converting to CRT for emulation
   
* = $8000  ;Cart Start
;  jump vectors and autostart key     
   !word Coldstart    ; Cartridge cold-start vector   ;!byte $09, $80 = !word $8009
   !word Warmstart    ; Cartridge warm-start vector
   !byte $c3, $c2, $cd, $38, $30    ; CBM8O - Autostart key
;  KERNAL RESET ROUTINE
Coldstart:
   sei
   ldx #$ff             ; The Kernal's reset sets the stack pointer before it comes here, but a C64 Ultimate
   txs                  ;  whose reset lands in an RTS or PLA starts that code one byte late and skips its TXS
   ldx #$08
   stx $d016            ; Turn on VIC for PAL / NTSC check
   jsr $fda3            ; IOINIT - Init CIA chips

   ; Initialize SID registers (not done by Kernal reset routine):
   lda     #$00
   ldx     #$18
-  sta     $d400,x
   dex
   bpl     -

   ; RAMTAS (JSR $FF87/$FD50) - Initialize System Constants
   ; $FF87 is not actually called because it would do
   ; a RAM-test which lasts a few seconds.
   ; The following code does the same as RAMTAS ($FD50) but
   ; without the RAM-test:
   ;lda     #$00 ; accumulator already zero from above
   tay
-  sta     $0002,y
   sta     $0200,y
   sta     $0300,y
   iny
   bne     -

   ; Set pointer to datasette buffer
   ldx     #$3c
   ldy     #$03
   stx     $b2
   sty     $b3

   ; Set the top of memory
   ldx     #$00
   ldy     #$a0
   jsr     $fd8c

   ; RAMTAS ends
   ;jsr $fd50            ; RANTAM - Clear/test system RAM

   jsr $fd15            ; RESTOR - Init KERNAL RAM vectors
   jsr $ff5b            ; CINT   - Init VIC and screen editor
   jsr ScanKey          ; SCNKEY, must stay after CINT (it jumps through the $028f vector CINT sets):
   lda #$00             ;  scan once with IRQs off, so a key still held from before the reset becomes
   sta $c6              ;  "last key" ($c5) and the IRQ scan won't queue it again; NDX=0 drops the
                        ;  copy this scan queued, so the key counts on its next press
   cli                  ; Re-enable IRQ interrupts
;  BASIC RESET  Routine
Warmstart:
   jsr $e453            ; Init BASIC RAM vectors
   jsr $e3bf            ; Main BASIC RAM Init routine
   ;jsr $e422            ; Power-up message / NEW command (requires BASIC ROM)
   ldx #$fb
   txs                  ; Reduce stack pointer for BASIC
   
;******************************* Main Code Start ************************************   
   ;screen setup:     
   lda #PokeDrkGrey  ;EscBorderColor Set after TR launched
   sta BorderColorReg
   lda #PokeBlack    ;EscBackgndColor Set after TR launched
   sta BackgndColorReg

   lda #<MsgCartBanner
   ldy #>MsgCartBanner
   jsr $ab1e   ;can use basic since this is an 8k cart

!ifdef DbgVerbose {
;check for HW:
   lda #<MsgIO1Read
   ldy #>MsgIO1Read
   jsr $ab1e  

   lda rRegPresence1+IO1Port
   cmp #$55
   bne NoHW
   lda rRegPresence2+IO1Port
   cmp #$AA
   beq +
NoHW
   lda #<MsgFail
   ldy #>MsgFail
   jsr $ab1e  
-  jmp -  ;stop here

+  lda #<MsgOK
   ldy #>MsgOK
   jsr $ab1e  
}
      
; Copy Main Code To RAM and execute
   lda #>MainCode
   ldy #<MainCode   
   sta PtrAddrHi
   sty PtrAddrLo 
   ldx #>EndMainCode
   
   lda #>MainCodeRAMStart
   ldy #<MainCodeRAMStart   
   sta Ptr2AddrHi
   sty Ptr2AddrLo 

   ; Copy from (PtrAddrLo/Hi) to (Ptr2AddrLo/Hi), x reg is last page to copy
   inx ;last page+1, will copy ((EndCode-StartCode) | 0xFF) bytes
   ldy #0 ;initialize
-  lda (PtrAddrLo), y 
   sta (Ptr2AddrLo),y
   iny
   bne -   
   inc PtrAddrHi
   inc Ptr2AddrHi
   cpx PtrAddrHi
   bne -

   jmp MainCodeRAMStart

MsgCartBanner:    
   !tx ChrClear, ChrToLower, ChrDrkGrey, ChrRvsOn
   ;    1234567890123456789012345678901234567890
   !tx "         Sensorium Embedded 2026        "
   !tx ChrReturn, ChrReturn, 0

!ifdef DbgVerbose {
MsgIO1Read:
   !tx "IO1R ", 0
MsgOK:
   !tx "OK", ChrReturn, 0
MsgFail:
   !tx "Fail!", 0
}
      
MainCode = *
   !binary "build/MainMenu.bin"
EndMainCode = *
   
EndOfAllCartCode = *
   !byte 0
