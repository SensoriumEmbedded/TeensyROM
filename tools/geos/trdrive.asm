; SPDX-License-Identifier: MIT
; The transport of a GEOS disk driver served by the TR block device (docs/TR_Block_Device.md). The firmware
; puts this over the stock driver's turbo code and points the driver's vectors here; build with acme.
; With -DWHEELS=1 it follows Wheels' own 1581 driver where that differs from GEOS's: callers test the Z flag on
; return, and the header sector is kept the 1541's way only in the buffer at $8200.

!ifndef ORG { ORG = $9000 }

r1L = $04
r1H = $05
r4  = $0a
curDevice = $ba
curDrive  = $8489
driveType = $904e

TYPE_1581   = 3
DIR_1581_TRACK = 40
HEADER_SWAP = $8c
HEADER_FIRST = 4
!ifdef WHEELS {
HEADER_END = $1e
HEADER_BUFFER = $82
SetDevice = $c2b0
} else {
HEADER_END = $1d
}

; offsets from the registers' page
REG_CMD = $08
REG_ADDR0 = $09
REG_ADDR1 = $0a
REG_PAGE = $0b
REG_TOKEN = $0c
REG_STATUS = $0d
REG_ECHO = $0e
WINDOW = $40
WINDOW_PAGES = 4
WINDOW_SIZE = 64

CMD_READ = 1
CMD_WRITE = 2
STATUS_BUSY = $80
STATUS_DONE = $5a
STATUS_BAD_ADDRESS = $e2

ERR_INV_TRACK = 2
ERR_DEV_NOT_FOUND = 13

VIC_IRQ_FLAGS = $d019
VIC_IRQ_ENABLE = $d01a
CIA1_ICR = $dc0d
CIA2_ICR = $dd0d
MASK_ALL = $7f

CPU_PORT = $01
IO_IN_64 = $36
MMU_CR = $ff00
IO_IN_BANK_1 = $7e
VIC_CLOCK = $d030
CLOCK_1MHZ = 0

; beside GeoRAM, and beside the REU, whose unused registers read $FF across $DF0B-$DF1F
PAGE_BESIDE_GEORAM = $df
PAGE_BESIDE_REU = $de
REG_ID = $10

; returns the error in X, which Wheels' callers also expect in the Z flag
!macro returnError {
        ldy #0
!ifdef WHEELS {
        txa
}
        rts
}

* = ORG

InitForIO
        php
        pla
        sta savedP
        sei
!ifdef C128 {
        lda MMU_CR
        sta savedMemory
        lda #IO_IN_BANK_1
        sta MMU_CR
        lda VIC_CLOCK
        sta savedClock
        lda #CLOCK_1MHZ
        sta VIC_CLOCK
} else {
        lda CPU_PORT
        sta savedMemory
        lda #IO_IN_64
        sta CPU_PORT
}
        lda VIC_IRQ_ENABLE
        sta savedIrqEnable
        lda #0
        sta VIC_IRQ_ENABLE
        lda #MASK_ALL
        sta VIC_IRQ_FLAGS
        sta CIA1_ICR
        sta CIA2_ICR
        rts

DoneWithIO
        sei
        lda CIA1_ICR
        lda CIA2_ICR
        lda savedIrqEnable
        sta VIC_IRQ_ENABLE
!ifdef C128 {
        lda savedClock
        sta VIC_CLOCK
        lda savedMemory
        sta MMU_CR
} else {
        lda savedMemory
        sta CPU_PORT
}
        lda savedP
        pha
        plp
        rts

EnterTurbo
!ifdef WHEELS {
        lda curDrive
        jsr SetDevice
}
        ldx #0
        txa
ExitTurbo
PurgeTurbo
        rts

NewDisk
VerWriteBlock
SendTSBytes
GetDOSError
        ldx #0
        ldy #0
        rts

ChangeDiskDevice
        sta curDrive
        sta curDevice
        ldx #0
        rts

ReadBlock
        jsr readSector
        cpx #0
        bne finished
        jsr swapHeader
finished
        +returnError

WriteBlock
        jsr swapHeader
        jsr writeSector
        txa
        pha
        jsr swapHeader
        pla
        tax
        +returnError

ReadLink
        jsr findDevice
        bcs missing
        lda #CMD_READ
        jsr runCommand
        cpx #0
        bne finished
        lda #0
        ldx #REG_PAGE
        jsr putReg
        ldx #WINDOW
        jsr getStable
        ldy #0
        sta (r4),y
        ldx #WINDOW + 1
        jsr getStable
        iny
        sta (r4),y
        ldx #0
        ldy #0
        rts

missing
        ldx #ERR_DEV_NOT_FOUND
        +returnError

readSector
        jsr findDevice
        bcs missing
        lda #CMD_READ
        jsr runCommand
        cpx #0
        bne readDone
        ldy #0
        lda #0
        sta page
readPage
        lda page
        ldx #REG_PAGE
        jsr putReg
        ldx #0
windowRead
windowLoad
        lda PAGE_BESIDE_GEORAM * 256 + WINDOW,x
windowCheck
        cmp PAGE_BESIDE_GEORAM * 256 + WINDOW,x
        bne windowRead
        sta (r4),y
        iny
        inx
        cpx #WINDOW_SIZE
        bne windowRead
        inc page
        lda page
        cmp #WINDOW_PAGES
        bne readPage
        ldx #0
readDone
        rts

writeSector
        jsr findDevice
        bcs missing
        ldy #0
        lda #0
        sta page
writePage
        lda page
        ldx #REG_PAGE
        jsr putReg
        ldx #0
windowWrite
        lda (r4),y
windowStore
        sta PAGE_BESIDE_GEORAM * 256 + WINDOW,x
windowVerify
        cmp PAGE_BESIDE_GEORAM * 256 + WINDOW,x
        beq windowStored
windowRetry
        cmp PAGE_BESIDE_GEORAM * 256 + WINDOW,x
        bne windowFault
windowStored
        iny
        inx
        cpx #WINDOW_SIZE
        bne windowWrite
        inc page
        lda page
        cmp #WINDOW_PAGES
        bne writePage
        lda #CMD_WRITE
        jmp runCommand
windowFault
        ldx #ERR_DEV_NOT_FOUND
        rts

; A = command; returns the GEOS error in X
runCommand
        sta command
        inc token
        bne tokenReady
        inc token
tokenReady
        lda token
        ldx #REG_TOKEN
        jsr putReg
        lda r1L
        ldx #REG_ADDR0
        jsr putReg
        lda r1H
        ldx #REG_ADDR1
        jsr putReg
        lda command
        ldx #REG_CMD
        jsr putReg
        lda #0
        sta patience
        sta patience + 1
poll
        ldx #REG_STATUS
        jsr getReg
        sta seen
        jsr getReg
        cmp seen
        bne again
        cmp #STATUS_BUSY
        bne decided
again
        inc patience
        bne poll
        inc patience + 1
        bne poll
        ldx #ERR_DEV_NOT_FOUND
        rts
decided
        pha
        ldx #REG_ECHO
        jsr getReg
        cmp token
        beq ours
        pla
        jmp again
ours
        pla
        cmp #STATUS_DONE
        beq succeeded
        cmp #STATUS_BAD_ADDRESS
        beq badTrack
        ldx #ERR_DEV_NOT_FOUND
        rts
succeeded
        ldx #0
        rts
badTrack
        ldx #ERR_INV_TRACK
        rts

; the 1581 header sector keeps its fields where the 1541's are
swapHeader
!ifdef WHEELS {
        lda r4 + 1
        cmp #HEADER_BUFFER
        bne swapped
} else {
        lda driveType
        cmp #TYPE_1581
        bne swapped
        lda r1L
        cmp #DIR_1581_TRACK
        bne swapped
        lda r1H
        bne swapped
}
        ldy #HEADER_FIRST
swapField
        lda (r4),y
        sta scratch
        tya
        clc
        adc #HEADER_SWAP
        tay
        lda (r4),y
        pha
        lda scratch
        sta (r4),y
        tya
        sec
        sbc #HEADER_SWAP
        tay
        pla
        sta (r4),y
        iny
        cpy #HEADER_END
        bne swapField
swapped
        rts

; carry clear when the TRB id answers on either page, with every register access pointed at that page
findDevice
        ldx #PAGE_BESIDE_GEORAM
        jsr hasId
        bcc usePage
        ldx #PAGE_BESIDE_REU
        jsr hasId
        bcs absent
usePage
        stx getReg + 2
        stx putReg + 2
        stx windowLoad + 2
        stx windowCheck + 2
        stx windowStore + 2
        stx windowVerify + 2
        stx windowRetry + 2
absent
        rts

; X = page; carry clear when the TRB id reads there
hasId
        stx idLoad + 2
        stx idCheck + 2
        ldy #2
probe
idLoad
        lda PAGE_BESIDE_GEORAM * 256 + REG_ID,y
idCheck
        cmp PAGE_BESIDE_GEORAM * 256 + REG_ID,y
        bne probe
        cmp trbId,y
        bne notHere
        dey
        bpl probe
        clc
        rts
notHere
        sec
        rts

getReg
        lda PAGE_BESIDE_GEORAM * 256,x
        rts

; a read that comes back the same twice; on some machines the TR's byte arrives with the last one's bits ORed in
getStable
        jsr getReg
        sta seen
        jsr getReg
        cmp seen
        bne getStable
        rts

putReg
        sta PAGE_BESIDE_GEORAM * 256,x
        rts

trbId   !byte $54, $52, $42
savedP  !byte 0
savedMemory !byte 0
!ifdef C128 {
savedClock !byte 0
}
scratch !byte 0
command !byte 0
seen    !byte 0
page    !byte 0
token   !byte 0
patience !word 0
savedIrqEnable !byte 0
