; SPDX-License-Identifier: MIT
;
; GDOS64 input driver for a USB mouse on a TeensyROM.
; GeoDesk reads the buttons from control port 1 itself, so the driver also pulls that port's lines
; low through the CIA, as a MicroMys in the port would.

!cpu 6502

CPU_DATA      = $01
mouseOn       = $30     ; bit 7: the pointer is on
pressFlag     = $39
mouseXPos     = $3a     ; 16 bits
mouseYPos     = $3c
mouseData     = $8505   ; bit 7: button up
inputData     = $8506   ; a joystick direction, or $ff; +1 is the button, as GDOS64's drivers give it
PORT          = $dc01
PORT_DDR      = $dc03
COLUMNS_DDR   = $dc02

IO_IN         = $35
MOUSE_BIT     = $20     ; in pressFlag: mouseData changed
BUTTON_UP     = $80
NO_DIRECTION  = $ff
OFF_TOP       = 228     ; the kernal reads a mouseYPos this high as above the top

; docs/TR_USB_Mouse.md
TR_MOUSE      = $df30
regX          = TR_MOUSE+0
regY          = TR_MOUSE+1
regButtons    = TR_MOUSE+2
regID         = TR_MOUSE+3
regWheel      = TR_MOUSE+6
BUTTONS       = $07     ; left, right, middle

; GeoDesk acts once per pulse: its own delay, 4 frames unless changed, outlasts the 3 a line is held
WHEEL_HOLD    = 3
WHEEL_RELEASE = 2
MAX_NOTCHES   = 4
LINE_UP       = $04
LINE_DOWN     = $08

        * = $fe80

        jmp MouseInit
        jmp SlowMouse
        jmp UpdateMouse
        jmp SetMouse

deltaX      !word 0
deltaY      !byte 0
wheelTimer  !byte 0
notches     !byte 0
wheelLine   !byte 0

MouseInit
        lda #0
        sta mouseXPos+1
        lda #8
        sta mouseXPos
        sta mouseYPos
SlowMouse
SetMouse
        rts

trID    !text "TRM"

UpdateMouse
        php
        sei
        lda CPU_DATA
        pha
        lda #IO_IN
        sta CPU_DATA
        jsr Update
        pla
        sta CPU_DATA
        plp
        rts

Update
        ldy #2
-       lda regID,y
        cmp trID,y
        bne noMouse
        dey
        bpl -
        lda regX
        sta deltaX
        lda regY
        sta deltaY
        jsr Wheel
        lda regButtons
        and #BUTTONS
        tax
        lda #$ff
        sta COLUMNS_DDR
        lda #0
        sta PORT                ; a line made an output reads low
        lda portLines,x
        ldy wheelTimer
        cpy #WHEEL_RELEASE+1
        bcc +
        ora wheelLine
+       sta PORT_DDR
        bit mouseOn
        bmi pointerOn
noMouse rts                     ; movement while the pointer is off is dropped

pointerOn
        ldy #0                  ; mouseData: pressed
        lda buttonFlag,x
        bne +
        ldy #BUTTON_UP
+       sta inputData+1
        tya
        eor mouseData
        bpl +
        sty mouseData
        lda pressFlag
        ora #MOUSE_BIT
        sta pressFlag
+
        ldx #0
        lda deltaX
        bpl +
        dex
+       stx deltaX+1
        clc
        adc mouseXPos
        sta mouseXPos
        lda mouseXPos+1
        adc deltaX+1
        sta mouseXPos+1         ; the kernal clamps it to the screen

        lda deltaY
        clc
        adc mouseYPos
        bit deltaY
        bmi up
        bcs bottom
        cmp #OFF_TOP
        bcc storeY
bottom  lda #OFF_TOP-1          ; below the bottom, for the kernal to clamp
        bne storeY
up      bcs storeY
        lda #$ff                ; above the top
storeY  sta mouseYPos

        ldx #1                  ; column: 0 left, 1 none, 2 right
        lda deltaX+1
        bmi +
        ora deltaX
        beq ++
        inx
        bne ++
+       dex
++      lda deltaY              ; row: 0 up, 1 none, 2 down
        beq +
        bmi up1
        inx
        inx
        inx
+       inx
        inx
        inx
up1     lda directions,x
        sta inputData
        rts

; the TR adds up the notches that come during a pulse
Wheel
        lda wheelTimer
        beq +
        dec wheelTimer
        bne wheelDone
+       lda notches
        bne nextPulse
        lda regWheel
        beq wheelDone
        ldx #LINE_UP
        tay
        bpl +
        ldx #LINE_DOWN
        eor #$ff
        clc
        adc #1
+       stx wheelLine
        cmp #MAX_NOTCHES
        bcc +
        lda #MAX_NOTCHES
+       sta notches
nextPulse
        dec notches
        lda #WHEEL_HOLD+WHEEL_RELEASE
        sta wheelTimer
wheelDone
        rts

directions
        !byte 3, 2, 1           ; up
        !byte 4, NO_DIRECTION, 0
        !byte 5, 6, 7           ; down

; by middle, right, left pressed
portLines
        !byte $00, $10, $01, $11, $02, $12, $03, $13
buttonFlag
        !byte $00, $80, $40, $80, $20, $80, $40, $80
