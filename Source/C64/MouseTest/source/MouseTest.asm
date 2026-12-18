; SPDX-License-Identifier: MIT
;
; USB Mouse Test for the TeensyROM: a pointer driven by a USB mouse on the TR's USB host port, its three
;  buttons, its wheel, and step totals for checking the Settings menu's divider (USBMouse.c has the
;  registers, docs/TR_USB_Mouse.md how to find them). The TR menu's entry brings the USB Mouse In Special
;  IO with it; a copy loaded from a card also runs under GeoRAM or REU+USB Mouse/Disk.
;
; tools/c64/mousetest-run.test.mjs runs this code from its committed header and reads the
;  "name = $hex" lines below, so the API_ entry points and the variables stay where they are written.

!cpu 6502

; ------------------------------------------------------------------ memory
SCREEN      = $0400
COLORRAM    = $d800
SPRITES     = $3000

; ------------------------------------------------------------------ zero page (free to programs)
ptr         = $fb
scr         = $fd

; ------------------------------------------------------------------ variables, in the tape buffer
found       = $033c     ; 1 when TRM answers at $DF33
carrier     = $033d     ; 0 USB Mouse In, 1 GeoRAM, 2 REU+USB Mouse/Disk
features    = $033e     ; +7, read once at the start
buttons     = $033f     ; +2, read each frame
seen        = $0340     ; 1 once the mouse has moved, clicked or turned its wheel
lastDir     = $0341     ; 0 none yet, 1 away, 2 toward
keysNow     = $0342     ; bit 0 Q, bit 1 R
keysLast    = $0343
tmp         = $0344
numLo       = $0345
numHi       = $0346
delta       = $0347     ; this frame's +0, +1, +6
posLo       = $034a     ; pointer x, y
posHi       = $034c
totLo       = $034e     ; steps x, steps y, wheel notches: signed, held at the ends of 16 bits
totHi       = $0351
count       = $0354
color       = $0355
column      = $0356
rest        = $0357
DIGITS      = $0358     ; five screen codes
port1       = $035d     ; $DC01 with no column driven: 0 where port 1 holds a row low
VARS_END    = $035e

; ------------------------------------------------------------------ the TR's mouse registers (USBMouse.c)
MOUSE       = $df30
REG_X       = 0
REG_Y       = 1
REG_BUTTONS = 2
REG_ID      = 3
REG_WHEEL   = 6
REG_FEATURES = 7
NEW_REGS    = $80       ; in the buttons byte: always set
BLOCKID_GEORAM = $df10  ; the block device's TRB: beside GeoRAM it is at $DF10, beside the REU at $DE10
BLOCKID_REU = $de10

CARRIER_GEORAM = 1
CARRIER_REU = 2
DIR_AWAY    = 1
DIR_TOWARD  = 2

; ------------------------------------------------------------------ screen
VALUE_COL   = 12
FLAG_ROW    = 3
FEATURE_COL = 24
BOX_ROW     = 6
BOX_WIDTH   = 8
WHEEL_ROW   = 9
POINTER_ROW = 11
STEPS_ROW   = 13

BLACK       = 0
WHITE       = 1
YELLOW      = 7
LTRED       = 10
DKGREY      = 11
LTGREY      = 15

; ------------------------------------------------------------------ entry
API_START   = $0810
API_INIT    = $0813
API_FRAME   = $0816

        * = $0801
        !word .basicEnd, 2026
        !byte $9e
        !raw "2064"
        !byte 0
.basicEnd
        !word 0
        !fill API_START - *, 0

        jmp Start
        jmp Init
        jmp Frame
!if * != API_FRAME + 3 { !error "the API table moved" }

Start
        jsr Init
-       jsr WaitFrame
        jsr Frame
        jmp -

!zone Init
Init
        lda #0
        sta $d015
        lda #BLACK
        sta $d020
        lda #DKGREY
        sta $d021
        lda #$1b
        sta $d011
        lda #$c8
        sta $d016
        lda #$17                ; screen $0400, upper and lower case
        sta $d018
        ldx #0
-       lda #' '
        sta SCREEN,x
        sta SCREEN+$100,x
        sta SCREEN+$200,x
        sta SCREEN+$2e8,x
        lda #LTGREY
        sta COLORRAM,x
        sta COLORRAM+$100,x
        sta COLORRAM+$200,x
        sta COLORRAM+$2e8,x
        inx
        bne -
        sei
        lda #<Irq
        sta $0314
        lda #>Irq
        sta $0315
        cli
        lda #0
        ldx #VARS_END - found - 1
-       sta found,x
        dex
        bpl -
        jsr ScanKeys
        sta keysLast            ; a key held at launch is not a press
        lda #<Texts
        ldy #>Texts
        jsr PrintList
        jsr FindMouse
        lda found
        bne .found
        lda #<NoMouseTexts
        ldy #>NoMouseTexts
        jmp PrintList
.found  lda #<MouseTexts
        ldy #>MouseTexts
        jsr PrintList
        ldx carrier
        lda CarrierLo,x
        ldy CarrierHi,x
        jsr PrintList
        lda MOUSE+REG_FEATURES
        sta features
        lsr
        lsr
        lsr
        lsr
        tax
        lda HexDigits,x
        sta SCREEN+FLAG_ROW*40+FEATURE_COL
        lda features
        and #$0f
        tax
        lda HexDigits,x
        sta SCREEN+FLAG_ROW*40+FEATURE_COL+1
        lda MOUSE+REG_BUTTONS
        sta buttons
        lda #160
        sta posLo
        lda #100
        sta posLo+1
        jsr SetupSprites
        jsr DrawStatus
        jmp PlacePointer

; The kernal's IRQ without its key scan, which would queue the keys pressed here for BASIC.
Irq
        jsr $ffea               ; UDTIM: the jiffy clock, and RUN/STOP for the kernal's NMI
        lda $dc0d
        jmp $ea81

!zone Frame
Frame
        jsr ReadKeys
        lda found
        beq .out
        jsr ReadMouse
        jsr DrawStatus
        jmp PlacePointer
.out    rts

; ------------------------------------------------------------------ the mouse
!zone FindMouse
; TRM at $DF33 finds the registers whichever Special IO carries them, without reading any other
;  device's registers; the block device's ID then tells GeoRAM from the REU.
FindMouse
        ldx #2
-       lda MOUSE+REG_ID,x
        cmp TrmId,x
        bne .out
        dex
        bpl -
        inc found
        ldx #2
-       lda BLOCKID_GEORAM,x
        cmp TrbId,x
        bne .notGeoRAM
        dex
        bpl -
        lda #CARRIER_GEORAM
        sta carrier
        rts
.notGeoRAM
        ldx #2
-       lda BLOCKID_REU,x
        cmp TrbId,x
        bne .out
        dex
        bpl -
        lda #CARRIER_REU
        sta carrier
.out    rts

TrmId   !raw "TRM"
TrbId   !raw "TRB"

!zone ReadMouse
; Each read of +0, +1 or +6 takes what has built up since the last, so each is read once a frame.
ReadMouse
        lda MOUSE+REG_X
        sta delta
        lda MOUSE+REG_Y
        sta delta+1
        lda MOUSE+REG_WHEEL
        sta delta+2
        lda MOUSE+REG_BUTTONS
        sta buttons
        and #$ff - NEW_REGS
        ora delta
        ora delta+1
        ora delta+2
        beq +
        lda #1
        sta seen
+       ldx #2
-       lda delta,x
        jsr AddTotal
        dex
        bpl -
        lda delta+2
        beq +
        ldx #DIR_AWAY
        asl
        bcc ++
        ldx #DIR_TOWARD
++      stx lastDir
+       ldx #1
-       lda delta,x
        jsr MoveAxis
        dex
        bpl -
        rts

!zone AddTotal
; A = signed change, X = 0 steps x, 1 steps y, 2 wheel. A total stops at the end of 16 bits.
AddTotal
        sta tmp
        ldy #0
        cmp #$80
        bcc +
        dey
+       clc
        adc totLo,x
        sta totLo,x
        tya
        adc totHi,x
        bvc .keep
        lda #$ff
        ldy tmp
        bpl +
        lda #0
+       sta totLo,x
        eor #$80                ; $7FFF going up, $8000 going down
.keep   sta totHi,x
        rts

!zone MoveAxis
; A = signed movement, X = 0 for x, 1 for y; the pointer stays on the screen
MoveAxis
        ldy #0
        cmp #$80
        bcc +
        dey
+       clc
        adc posLo,x
        sta posLo,x
        tya
        adc posHi,x
        sta posHi,x
        bmi .zero
        lda posLo,x
        cmp MaxLo,x
        lda posHi,x
        sbc MaxHi,x
        bcc .out
        lda MaxLo,x
        sta posLo,x
        lda MaxHi,x
        sta posHi,x
.out    rts
.zero   lda #0
        sta posLo,x
        sta posHi,x
        rts

MaxLo   !byte <319, <199
MaxHi   !byte >319, >199

PlacePointer
        lda posLo
        clc
        adc #24
        sta $d000
        sta $d002
        lda posHi
        adc #0
        beq +
        lda #3
+       sta $d010
        lda posLo+1
        clc
        adc #50
        sta $d001
        sta $d003
        rts

; ------------------------------------------------------------------ keys
!zone ReadKeys
; Acts on a key going down: Q quits, R zeroes the wheel and step totals.
ReadKeys
        jsr ScanKeys
        lda keysLast
        eor #$ff
        and keysNow
        ldx keysNow
        stx keysLast
        lsr
        bcs Quit
        lsr
        bcc .out
        lda #0
        sta lastDir
        ldx #2
-       sta totLo,x
        sta totHi,x
        dex
        bpl -
.out    rts

; A and keysNow = held: bit 0 Q, bit 1 R. A row port 1 holds low is not a key: a joystick there pulls
;  R's row whichever column is driven.
ScanKeys
        lda #$ff
        sta $dc00
        lda $dc01
        sta port1
        ldx #0
        lda #$7f                ; Q: column 7, row 6
        sta $dc00
        lda $dc01
        eor #$ff
        and port1
        and #$40
        beq +
        ldx #1
+       lda #$fb                ; R: column 2, row 1
        sta $dc00
        lda $dc01
        eor #$ff
        and port1
        and #$02
        beq +
        inx
        inx
+       lda #$7f                ; UDTIM reads RUN/STOP with column 7 selected
        sta $dc00
        stx keysNow
        txa
        rts

; To BASIC as from power-up. Q is waited up first: the kernal's key scan would type a key still held,
;  as LSTX ($C5) is stale.
Quit
        lda #0
        sta $d015
-       lda $dc01
        and #$40
        beq -
        sei
        jsr $ff8a               ; RESTOR: the kernal's IRQ back in $0314
        jsr $ff81               ; CINT: the VIC and the screen editor as at power-up
        cli
        jmp ($a000)

; ------------------------------------------------------------------ drawing
!zone DrawStatus
DrawStatus
        ldx #2
.box    lda #LTGREY
        sta color
        lda #0
        sta tmp
        lda buttons
        and BoxMask,x
        beq +
        lda #WHITE
        sta color
        lda #$80
        sta tmp
+       ldy BoxCol,x
        lda #BOX_WIDTH
        sta count
-       lda SCREEN+BOX_ROW*40,y
        and #$7f
        ora tmp
        sta SCREEN+BOX_ROW*40,y
        lda color
        sta COLORRAM+BOX_ROW*40,y
        iny
        dec count
        bne -
        dex
        bpl .box
        lda buttons
        asl
        lda #'0'
        adc #0
        sta SCREEN+FLAG_ROW*40+VALUE_COL
        ldx seen
        lda SeenLo,x
        ldy SeenHi,x
        jsr PrintList
        ldx lastDir
        lda DirLo,x
        ldy DirHi,x
        jsr PrintList
        ldx #2
        lda #<(SCREEN+WHEEL_ROW*40+VALUE_COL)
        ldy #>(SCREEN+WHEEL_ROW*40+VALUE_COL)
        jsr PrintSigned
        ldx #0
        lda #<(SCREEN+POINTER_ROW*40+14)
        ldy #>(SCREEN+POINTER_ROW*40+14)
        jsr PrintPos
        ldx #1
        lda #<(SCREEN+POINTER_ROW*40+21)
        ldy #>(SCREEN+POINTER_ROW*40+21)
        jsr PrintPos
        ldx #0
        lda #<(SCREEN+STEPS_ROW*40+14)
        ldy #>(SCREEN+STEPS_ROW*40+14)
        jsr PrintSigned
        ldx #1
        lda #<(SCREEN+STEPS_ROW*40+24)
        ldy #>(SCREEN+STEPS_ROW*40+24)
        ; falls into PrintSigned

!zone PrintSigned
; X = a total, A/Y = where: its sign and five digits
PrintSigned
        sta scr
        sty scr+1
        lda totLo,x
        sta numLo
        ldy #'+'
        lda totHi,x
        sta numHi
        bpl +
        lda #0
        sec
        sbc numLo
        sta numLo
        lda #0
        sbc numHi
        sta numHi
        ldy #'-'
+       tya
        ldy #0
        sta (scr),y
        lda #5
        iny
        jmp PutDigits

; X = 0 for x, 1 for y; A/Y = where: three digits
PrintPos
        sta scr
        sty scr+1
        lda posLo,x
        sta numLo
        lda posHi,x
        sta numHi
        lda #3
        ldy #0
        ; falls into PutDigits

!zone PutDigits
; numHi/numLo in decimal: its last A digits at (scr),Y onward
PutDigits
        sta count
        sty column
        jsr ToDigits
        lda #5
        sec
        sbc count
        tax
        ldy column
-       lda DIGITS,x
        sta (scr),y
        iny
        inx
        cpx #5
        bcc -
        rts

!zone ToDigits
ToDigits
        ldx #0
.digit  lda #'0'
        sta DIGITS,x
-       lda numLo
        sec
        sbc PowLo,x
        sta rest
        lda numHi
        sbc PowHi,x
        bcc +
        sta numHi
        lda rest
        sta numLo
        inc DIGITS,x
        bne -
+       inx
        cpx #5
        bcc .digit
        rts

PowLo   !byte <10000, <1000, <100, <10, 1
PowHi   !byte >10000, >1000, >100, >10, 0

!zone PrintList
; A/Y = records of row, column, color, screen codes, 0; $FF ends the list
PrintList
        sta ptr
        sty ptr+1
.record ldy #0
        lda (ptr),y
        cmp #$ff
        beq .out
        tax
        iny
        lda (ptr),y
        clc
        adc ScrRowLo,x
        sta scr
        lda ScrRowHi,x
        adc #0
        sta scr+1
        iny
        lda (ptr),y
        sta color
        lda ptr
        clc
        adc #3
        sta ptr
        bcc +
        inc ptr+1
+       ldy #0
-       lda (ptr),y
        beq .end
        sta (scr),y
        iny
        bne -
.end    sty count
        lda scr+1
        clc
        adc #>(COLORRAM-SCREEN)
        sta scr+1
        lda color
-       dey
        sta (scr),y
        bne -
        lda count
        sec
        adc ptr
        sta ptr
        bcc .record
        inc ptr+1
        bcs .record
.out    rts

; ------------------------------------------------------------------ setup
SetupSprites
        ldx #63
-       lda PointerOutline,x
        sta SPRITES,x
        lda PointerFill,x
        sta SPRITES+64,x
        dex
        bpl -
        lda #SPRITES/64
        sta SCREEN+$3f8
        lda #SPRITES/64+1
        sta SCREEN+$3f9
        lda #BLACK
        sta $d027
        lda #WHITE
        sta $d028
        lda #0
        sta $d01d
        sta $d017
        sta $d01c
        sta $d01b
        lda #3
        sta $d015
        rts

; Waits for the raster to reach the lower border.
WaitFrame
-       lda $d011
        bmi -
        lda $d012
        cmp #250
        bcs -
-       lda $d011
        bmi +
        lda $d012
        cmp #250
        bcc -
+       rts

; ------------------------------------------------------------------ data
ScrRowLo
!for r, 0, 24 {
        !byte <(SCREEN + r * 40)
}
ScrRowHi
!for r, 0, 24 {
        !byte >(SCREEN + r * 40)
}

BoxCol  !byte 4, 28, 16         ; left, right, middle: the buttons' bit order
BoxMask !byte 1, 2, 4

HexDigits
        !scr "0123456789ABCDEF"

Texts
        !byte 0, 1, YELLOW
        !scr "TeensyROM USB Mouse Test", 0
        !byte 24, 1, LTGREY
        !scr "Q quit", 0
        !byte $ff

NoMouseTexts
        !byte 2, 1, LTRED
        !scr "No TeensyROM mouse at $DF30.", 0
        !byte 3, 1, LTGREY
        !scr "Special IO: USB Mouse In, GeoRAM or", 0
        !byte 4, 1, LTGREY
        !scr "REU+USB Mouse/Disk, on firmware", 0
        !byte 5, 1, LTGREY
        !scr "with the $DF30 registers.", 0
        !byte $ff

MouseTexts
        !byte 2, 1, LTGREY
        !scr "Registers", 0
        !byte 2, VALUE_COL, WHITE
        !scr "$DF30", 0
        !byte FLAG_ROW, 1, LTGREY
        !scr "+2 bit 7", 0
        !byte FLAG_ROW, VALUE_COL, WHITE
        !scr "0", 0
        !byte FLAG_ROW, 19, LTGREY
        !scr "+7", 0
        !byte FLAG_ROW, FEATURE_COL-1, WHITE
        !scr "$00", 0
        !byte 4, 1, LTGREY
        !scr "Mouse seen", 0
        !byte BOX_ROW, 4, LTGREY
        !scr "  Left  ", 0
        !byte BOX_ROW, 16, LTGREY
        !scr " Middle ", 0
        !byte BOX_ROW, 28, LTGREY
        !scr " Right  ", 0
        !byte WHEEL_ROW, 1, LTGREY
        !scr "Wheel", 0
        !byte WHEEL_ROW, VALUE_COL, WHITE
        !scr "+00000", 0
        !byte WHEEL_ROW, 21, LTGREY
        !scr "last", 0
        !byte POINTER_ROW, 1, LTGREY
        !scr "Pointer", 0
        !byte POINTER_ROW, VALUE_COL, LTGREY
        !scr "x", 0
        !byte POINTER_ROW, 14, WHITE
        !scr "000", 0
        !byte POINTER_ROW, 19, LTGREY
        !scr "y", 0
        !byte POINTER_ROW, 21, WHITE
        !scr "000", 0
        !byte STEPS_ROW, 1, LTGREY
        !scr "Steps", 0
        !byte STEPS_ROW, VALUE_COL, LTGREY
        !scr "x", 0
        !byte STEPS_ROW, 14, WHITE
        !scr "+00000", 0
        !byte STEPS_ROW, 22, LTGREY
        !scr "y", 0
        !byte STEPS_ROW, 24, WHITE
        !scr "+00000", 0
        !byte STEPS_ROW+1, 1, LTGREY
        !scr "Steps per inch = mouse CPI / divider", 0
        !byte STEPS_ROW+2, 1, LTGREY
        !scr "Divider: Settings, TR General, h/H", 0
        !byte 24, 10, LTGREY
        !scr "R zero wheel and steps", 0
        !byte $ff

CarrierUsb
        !byte 2, 19, WHITE
        !scr "USB Mouse In", 0
        !byte $ff
CarrierGeoRAM
        !byte 2, 19, WHITE
        !scr "GeoRAM", 0
        !byte $ff
CarrierReu
        !byte 2, 19, WHITE
        !scr "REU+USB Mouse/Disk", 0
        !byte $ff
CarrierLo !byte <CarrierUsb, <CarrierGeoRAM, <CarrierReu
CarrierHi !byte >CarrierUsb, >CarrierGeoRAM, >CarrierReu

SeenNo
        !byte 4, VALUE_COL, WHITE
        !scr "no, move or click it", 0
        !byte $ff
SeenYes
        !byte 4, VALUE_COL, WHITE
        !scr "yes                 ", 0
        !byte $ff
SeenLo  !byte <SeenNo, <SeenYes
SeenHi  !byte >SeenNo, >SeenYes

DirNone
        !byte WHEEL_ROW, 26, WHITE
        !scr "-     ", 0
        !byte $ff
DirAway
        !byte WHEEL_ROW, 26, WHITE
        !scr "away  ", 0
        !byte $ff
DirToward
        !byte WHEEL_ROW, 26, WHITE
        !scr "toward", 0
        !byte $ff
DirLo   !byte <DirNone, <DirAway, <DirToward
DirHi   !byte >DirNone, >DirAway, >DirToward

PointerOutline
        !byte $80,0,0, $c0,0,0, $a0,0,0, $90,0,0, $88,0,0, $84,0,0, $82,0,0, $81,0,0
        !byte $87,$80,0, $a4,0,0, $d2,0,0, $89,0,0, $09,0,0, $06,0,0
        !fill 64 - 14*3, 0
PointerFill
        !byte 0,0,0, 0,0,0, $40,0,0, $60,0,0, $70,0,0, $78,0,0, $7c,0,0, $7e,0,0
        !byte $78,0,0, $58,0,0, $0c,0,0, $06,0,0, $06,0,0, 0,0,0
        !fill 64 - 14*3, 0

!if * > SPRITES { !error "the program runs into the sprites at $3000" }
