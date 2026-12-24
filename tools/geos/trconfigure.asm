; SPDX-License-Identifier: MIT
; What the TR puts into GEOS's stock CONFIGURE so its driver serves only its own drive: the stock drive detection,
; made smaller, answers for the TR's drive without asking the serial bus, and the room that leaves holds the choice
; between the stock 1581 driver (record 4) and the TR's (TR_RECORD). Everything in CONFIGURE keeps its address.
; Assembled by tools/geos/trconfigure.mjs, once for each GEOS version.

!ifdef C128 {
DETECT = $0b7f
DETECT_END = $0c10
CAPTURE = $057d
CAPTURE_END = $05b1
READ_CALL = $060e
CHOSEN = $096b
START_SCAN = $0c10
NEXT_ROM_BYTE = $0c20
} else {
DETECT = $0c33
DETECT_END = $0cc4
CAPTURE = $0616
CAPTURE_END = $064a
READ_CALL = $06a7
CHOSEN = $0a1f
START_SCAN = $0cc4
NEXT_ROM_BYTE = $0cd4
}

r0L = $02
r0H = $03
r1L = $04
r2L = $06
r2H = $07
r3L = $08
r7L = $10
r7H = $11
curDrive = $8489
driveType = $8486
ramExpSize = $88c3
PointRecord = $c280
ReadRecord = $c28c

TYPE_1581 = 3
TYPE_UNKNOWN = $ff
NO_DRIVE = 0
DRIVE_A = 8
DRIVE_C = 10
PARKED = 2

ExitTurbo = $9004
PurgeTurbo = $9006
DRIVER_SIZE = $0d80
STOCK_1581 = $5780
TR_1581 = $7280
TR_RECORD = 6

ROM_1541 = $e580
ROM_1581 = $a6c0

        * = DETECT
; A = the type of the drive at curDrive: 1 to 3, 0 for none, $ff for one GEOS has no driver for
detect
        lda curDrive
trDrive = * + 1
        cmp #DRIVE_A
        bne onTheBus
        lda #TYPE_1581
        rts
onTheBus
        lda #>ROM_1541
        ldy #<ROM_1541
        jsr scan
        bcs detected
        lda #>ROM_1581
        ldy #<ROM_1581
        jsr scan
        bcs detected
        lda #TYPE_UNKNOWN
detected
        rts

; Looks in the drive's ROM from A:Y for "1541", "1571" or "1581"; C set when that settles the type in A
scan
        sta r0H
        sty r0L
        jsr START_SCAN
        lda #0
        sta r2L
next
        jsr NEXT_ROM_BYTE
        cpx #0
        bne noDrive
        cmp #'1'
        bne miss
        jsr NEXT_ROM_BYTE
        cmp #'5'
        bne miss
        jsr NEXT_ROM_BYTE
        ldx #TYPE_1581
-       cmp models - 1,x
        beq model
        dex
        bne -
miss
        dec r2L
        bne next
        clc
        rts
model
        stx r1L
        jsr NEXT_ROM_BYTE
        and #$7f    ; Commodore's ROMs set bit 7 in a message's last character
        cmp #'1'
        bne miss
        lda r1L
        sec
        rts
noDrive
        lda #NO_DRIVE
        sec
        rts
models  !text "478"

; ReadRecord, then the TR's driver as well, so it is there before the disk it comes from is let go
readDrivers
        jsr ReadRecord
        txa
        bne +
        lda #TR_RECORD
        jsr PointRecord
        lda #>TR_1581
        sta r7H
        lda #>DRIVER_SIZE
        sta r2H
        !if <TR_1581 != <DRIVER_SIZE { !error "one load no longer serves both low bytes" }
        lda #<DRIVER_SIZE
        sta r2L
        sta r7L
        jmp ReadRecord
+       rts

; Z set: the drive in Y is the TR's. Clear: it is not, and if it was, the TR's was moved out of the way to drive C.
noteDrive
        beq isTR
        cpy trDrive
        bne +
        ldy #DRIVE_C
isTR
        sty trDrive
+       rts
        !if * > DETECT_END { !error "the detection code is too long by ", * - DETECT_END }
        !fill DETECT_END - *, $ea

        * = CAPTURE
; Took the driver in use as the one for its type, sparing a read from disk. Now every driver is read, and this
; notes which drive is the TR's. Its driver has one routine for both vectors, as a RAM drive's also does, but a RAM
; drive's type is negative.
findTRDrive
        ldy curDrive
        lda driveType,y
        beq done
        bmi +
        lda ExitTurbo
        eor PurgeTurbo
+       jmp noteDrive

; Ends the routine that points r0 at the driver for a drive in Y. Without an REU that is the drive in use, whatever
; Y says, since only the driver in place is loaded. CONFIGURE parks drive A or B at 10 or 11 while it waits for a new
; drive, and without an REU no other drive has those numbers.
chooseDriver
        sta r3L
        ldx ramExpSize
        bne +
        lda curDrive
        and #!PARKED
        tay
+       cpy trDrive
        bne done
        lda r0H
        cmp #>STOCK_1581
        bne done
        lda #>TR_1581
        sta r0H
done
        rts
        !if * > CAPTURE_END { !error "the driver code is too long by ", * - CAPTURE_END }
        !fill CAPTURE_END - *, $ea

        * = READ_CALL
        jsr readDrivers

        * = CHOSEN
        jmp chooseDriver
