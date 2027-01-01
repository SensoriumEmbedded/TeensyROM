; SPDX-License-Identifier: Apache-2.0
;
; PETSKEY: the keyboard of a C64, or a C128 in 64 mode, as a USB keyboard. The
; program scans the keyboard matrix itself and types every key through the
; TeensyROM's "USB Keyboard Out" Special IO (docs/USB_Keyboard.md), so the TeensyROM
; is a USB keyboard for whatever its micro-USB port is plugged into. No host
; program or driver is needed on that side.
;
; This is the USB-only build of PETSKEY Remote's C64 program
; (https://github.com/wesbiggs/petskey-remote, release v0.2.0), which can also
; type over a SwiftLink modem to a Linux host. The
; network half, and the keymap and settings files, are left out here; the keyboard
; scan, the on-screen keyboard and the translator are the same code, except that
; RESTORE is held down for a moment (RESTORE_LIT) rather than let go at once, and
; SHIFT pressed three times switches C= between Alt and Command (shift_tap).
;
; While it runs it shows a hi-res picture of the keyboard (a C64 or a C128 one)
; with what each key does on the computer; pressed keys light up, and holding
; SHIFT shows the shifted legends. Three SHIFT presses in a row switch C= between
; Alt and Command (the GUI key: Command on a Mac, Windows on a PC).
;
; It reads no files: the keymaps (one C64, one C128) are built in, from source/gen/.
;
; Key codes, as the scan queues them for the translator (usb_feed):
;   $00-$5F key down, code below;  $80-$DF key up (code | $80)
;   $FE heartbeat, about twice a second;  $FC release everything
; Codes: 0-63 C64 matrix, column ($DC00 bit driven low) * 8 + row ($DC01 bit);
;   64-87 C128 extended keys, 64 + K line ($D02F bit) * 8 + row; 88 RESTORE
;   (press only: sent as down + up); 89 C128 CAPS LOCK lock state.
; usb_feed is a 6502 copy of netkbd_host.py's Translator: it writes HID usage
; presses and releases to the registers.
;
; RUN/STOP + RESTORE releases every key and returns to BASIC.

   !cpu 6510
   !src "source/gen/consts.inc"

; ---------------------------------------------------------------------------
; system
CHROUT     = $ffd2
GETIN      = $ffe4
STOP       = $ffe1
JIFFYLO    = $a2
PALFLAG    = $02a6
NMIVEC     = $0318
KERNALNMI  = $fe47

CIA1PRA    = $dc00
CIA1PRB    = $dc01
CIA1DDRA   = $dc02
CIA1DDRB   = $dc03
CIA1TALO   = $dc04
CIA1TAHI   = $dc05
CIA1ICR    = $dc0d
CIA1CRA    = $dc0e
CIA2PRA    = $dd00
CIA2DDRA   = $dd02
CIA2ICR    = $dd0d

VICCTRL1   = $d011
VICCTRL2   = $d016
VICMEM     = $d018
BORDER     = $d020
BGCOLOR    = $d021
VICKBD     = $d02f        ; C128 extended keyboard lines K0-K2
VICCLK     = $d030        ; C128 2 MHz register: $ff on a C64
VICKAWARI  = $d03f        ; VIC-II Kawari with its extra registers on: bit 7 reads 0.  VIC-IIe: $ff

; The TeensyROM's "USB Keyboard Out" Special IO. Its reads have no side effects (an
; indexed store reads the register before writing it).
USB_PRESS  = $df0b        ; write: press HID usage; read: status
USB_RELEASE = $df0c       ; write: release usage; read: the host's LEDs
USB_ALLUP  = $df0d        ; write: release every key; read: interface version
USB_HEART  = $df0e        ; write: heartbeat (keys held with 3 s of silence are released)
MIO_DESC   = $df38        ; read: the TeensyROM's Multi IO descriptor: "TR", then the running set in the layout of
MIO_MASK2  = $df3b        ;   EEPROM 4241-4244; Mask2 $04 is USB Keyboard Out (USB Keyboard Out alone answers it too)
MIO_KBDOUT = $04
USB_ST_HOST = %00000001   ; status: a USB host has set up the keyboard
USB_ST_FULL = %00000010   ; status: the event queue is full
HID_LSHIFT = $e1
BIND_DEFINED = $80        ; keymap binding flags (netkbd_host.py encode_map)
BIND_SETS_SHIFT = $01
BIND_SHIFT_ON = $02
DOWN       = $80          ; down_flags: the key is down; bits 0-1 are its binding's

P_BYE      = $fc
P_HEART    = $fe
CODE_RESTORE = 88
CODE_CAPS    = 89
CODE_CBM     = 61
LINUX_LALT   = 56
LINUX_LMETA  = 125

TICK_CYCLES = 8400        ; CIA1 timer A: ~117 Hz PAL, ~122 Hz NTSC
HEART_TICKS = 58          ; heartbeat ~twice a second (keys are released after 3 s of silence)
RESTORE_LIT = 15          ; ticks RESTORE is held down after its NMI (about 0.12 s): the
                          ;  key gives no release of its own, and a press let go at once
                          ;  can be missed on the computer. It stays lit on screen as long.
TAP_TICKS   = 60          ; SHIFT presses this close together (about 0.5 s) count as a row
KERNAL_TA_PAL  = $4025
KERNAL_TA_NTSC = $4295

; The two keyboard pictures: VIC bank 3 has the normal legends, bank 2 the
; shifted ones. The bitmaps sit under the BASIC and KERNAL ROMs: only written.
SCR_N      = $c000
BM_N       = $e000
SCR_S      = $8000
BM_S       = $a000
BANK_N     = 0            ; $DD00 bits for bank 3
BANK_S     = 1            ; bank 2

COL_PRESSED = 13          ; light green
COL_UNUSED  = 11          ; dark grey

; zero page
ptr        = $fb          ; general pointer, and $fc
ptr2       = $fd          ; and $fe
p1         = $57          ; and $58 (BASIC FP temporaries: free while we run)
p2         = $59          ; and $5a
q          = $5b          ; and $5c
leg        = $5d          ; and $5e: the legend being drawn
txt        = $5f          ; and $60: the text being drawn
fp         = $22          ; and $23: font pointer (a BASIC temporary)

; PETSCII
C_RETURN   = 13
C_LOWER    = 14
C_NOSWITCH = 8
C_CLEAR    = 147
C_DEL      = $14
C_WHITE    = 5
C_LTBLUE   = 154
C_LTGREEN  = 153
C_LTRED    = 150
C_GREY     = 155
C_YELLOW   = 158

!macro copy .src, .dst, .len {
   lda #<.src
   sta ptr
   lda #>.src
   sta ptr+1
   lda #<.dst
   sta ptr2
   lda #>.dst
   sta ptr2+1
   ldx #.len
   jsr memcpy
}

; ---------------------------------------------------------------------------
; BASIC stub: 2026 SYS start
   * = $0801
   !word BasicEnd
   !word 2026
   !byte $9e
   !byte (start/1000)+$30, ((start/100)%10)+$30, ((start/10)%10)+$30, (start%10)+$30
   !byte 0
BasicEnd
   !word 0

start:
   jsr init_once
   jsr detect_io
   bcc +
   lda #<msg_no_io
   ldy #>msg_no_io
   jmp print
+  jsr load_keys
   jsr prepare_display
   jsr run_keyboard
   lda #<KERNALNMI
   sta NMIVEC
   lda #>KERNALNMI
   sta NMIVEC+1
   lda #<msg_bye
   ldy #>msg_bye
   jmp print

; ---------------------------------------------------------------------------
init_once:
   lda #0
   sta is128
   lda VICCLK
   cmp #$ff
   beq +
   bit VICKAWARI  ; a C64's VIC-II Kawari with its extra registers on has a math result at $d030
   bpl +
   inc is128
+  lda #0
   sta BORDER
   sta BGCOLOR
   jsr print_title
   ; the layout for this keyboard
   lda is128
   beq +
   jmp layout_c128
+  +copy lay_c64_code, lay_code, LAY_C64_COUNT
   +copy lay_c64_x, lay_x, LAY_C64_COUNT
   +copy lay_c64_y, lay_y, LAY_C64_COUNT
   +copy lay_c64_w, lay_w, LAY_C64_COUNT
   +copy lay_c64_h, lay_h, LAY_C64_COUNT
   +copy lay_c64_cls, lay_cls, LAY_C64_COUNT
   +copy lay_c64_lbl, lay_lbl, LAY_C64_COUNT
   lda #LAY_C64_COUNT
   sta lay_count
   lda #<lay_c64_labels
   sta lay_labels
   lda #>lay_c64_labels
   sta lay_labels+1
   rts
layout_c128:
   +copy lay_c128_code, lay_code, LAY_C128_COUNT
   +copy lay_c128_x, lay_x, LAY_C128_COUNT
   +copy lay_c128_y, lay_y, LAY_C128_COUNT
   +copy lay_c128_w, lay_w, LAY_C128_COUNT
   +copy lay_c128_h, lay_h, LAY_C128_COUNT
   +copy lay_c128_cls, lay_cls, LAY_C128_COUNT
   +copy lay_c128_lbl, lay_lbl, LAY_C128_COUNT
   lda #LAY_C128_COUNT
   sta lay_count
   lda #<lay_c128_labels
   sta lay_labels
   lda #>lay_c128_labels
   sta lay_labels+1
   rts


; Are the USB Keyboard Out registers at $DF0B? Carry set if not: nothing is written
; there, since another cartridge may be answering. The descriptor at $DF38 says so:
; "TR" with USB Keyboard Out in its set.
detect_io:
   ldx #1
-  lda MIO_DESC,x
   cmp usb_magic,x
   bne di_none
   dex
   bpl -
   lda MIO_MASK2
   and #MIO_KBDOUT
   beq di_none
   lda #<msg_usb_found
   ldy #>msg_usb_found
   jsr print
   lda #<nmi_handler
   sta NMIVEC
   lda #>nmi_handler
   sta NMIVEC+1
   clc
   rts
di_none:
   sec
   rts

; copy X bytes (1-255) from (ptr) to (ptr2)
memcpy:
   ldy #0
-  lda (ptr),y
   sta (ptr2),y
   iny
   dex
   bne -
   rts

; NMI: RESTORE
nmi_handler:
   pha
   lda #1
   sta restore_flag
   pla
   rti

; ---------------------------------------------------------------------------
; The keymap for this machine, from the built-in ones
load_keys:
   lda is128
   bne +
   lda #<keys_c64
   ldx #>keys_c64
   jmp ++
+  lda #<keys_c128
   ldx #>keys_c128
++ sta ptr
   stx ptr+1
   lda #<keys_buf
   sta ptr2
   lda #>keys_buf
   sta ptr2+1
   ldx #<KEYS_DATA_SIZE      ; copy KEYS_DATA_SIZE bytes, page by page
   lda #>KEYS_DATA_SIZE
   sta tmp
-  lda tmp
   beq +
   ldy #0
--  lda (ptr),y
   sta (ptr2),y
   iny
   bne --
   inc ptr+1
   inc ptr2+1
   dec tmp
   jmp -
+  cpx #0
   beq +
   jsr memcpy
+  rts

print:
   sta ptr
   sty ptr+1
   ldy #0
-  lda (ptr),y
   beq +
   jsr CHROUT
   iny
   bne -
+  rts

; ---------------------------------------------------------------------------
; The live part: KERNAL interrupts off, keyboard scanned ~120 times a second,
; the keyboard picture on screen, until RUN/STOP+RESTORE.
run_keyboard:
   jsr usb_begin
   ldx #0
-  lda msg_usb_ascii,x
   sta status_buf,x
   beq +
   inx
   bne -
+  lda #$ff                  ; draw the USB host line on the first tick
   sta usb_shown
   lda #1
   jsr draw_status_buf
   lda #0
   sta status_buf
   lda #2
   jsr draw_status_buf
   jsr recolor_all

   lda #0
   sta qhead
   sta qtail
   sta restore_flag
   sta restore_timer
   sta heart
   sta shown_shift

   sei
   lda #$7f
   sta CIA1ICR
   sta CIA2ICR
   lda CIA1ICR
   lda CIA2ICR
   lda #<nmi_handler
   sta NMIVEC
   lda #>nmi_handler
   sta NMIVEC+1
   lda #$ff
   sta CIA1DDRA
   lda #0
   sta CIA1DDRB
   lda #<TICK_CYCLES
   sta CIA1TALO
   lda #>TICK_CYCLES
   sta CIA1TAHI
   lda #%00010001
   sta CIA1CRA
   jsr display_on

   lda #8
   ldx is128
   beq +
   lda #11
+  sta numlines
   ; keys already down are the baseline: they send nothing until pressed again
   jsr scan
   ldx #10
-  lda raw,x
   sta last,x
   sta stable,x
   dex
   bpl -
   jsr read_caps
   sta caps_prev

main_loop:
   jsr wait_tick
   jsr scan
   jsr debounce_and_send
   jsr check_caps
   lda restore_flag
   beq ml_held
   lda #0
   sta restore_flag
   lda stable+7              ; RUN/STOP held too: quit
   bpl ml_restore
   jmp kb_quit
ml_restore:
   lda restore_timer         ; still down from the last press: let it go first,
   beq +                     ;  so this press is one of its own
   lda #CODE_RESTORE|$80
   jsr enqueue
+  lda #CODE_RESTORE
   jsr enqueue
   jsr show_key
   lda #RESTORE_LIT
   sta restore_timer
ml_held:                     ; RESTORE goes up RESTORE_LIT ticks after its press
   lda restore_timer
   beq +
   dec restore_timer
   bne +
   lda #CODE_RESTORE|$80
   jsr enqueue
   jsr show_key
+  inc heart
   lda heart
   cmp #HEART_TICKS
   bcc +
   lda #0
   sta heart
   lda #P_HEART
   jsr enqueue
+  ; SHIFT (or SHIFT LOCK) held: show the shifted legends
   lda stable+1
   and #$80
   sta tmp
   lda stable+6
   and #$10
   ora tmp
   beq +
   lda #1
+  cmp shown_shift
   beq +
   sta shown_shift
   jsr set_bank
+  jsr usb_show_host
   jsr tick_cbm
   jmp main_loop

kb_quit:
   lda #P_BYE
   jsr enqueue
-  jsr service
   lda qhead
   cmp qtail
   bne -
   jmp restore_system

restore_system:
   lda #$ff
   sta CIA1PRA
   lda is128
   beq +
   lda #$ff
   sta VICKBD
+  lda #<KERNAL_TA_NTSC
   ldx #>KERNAL_TA_NTSC
   ldy PALFLAG
   beq +
   lda #<KERNAL_TA_PAL
   ldx #>KERNAL_TA_PAL
+  sta CIA1TALO
   stx CIA1TAHI
   lda #%00010001
   sta CIA1CRA
   jsr display_off
   lda #$81
   sta CIA1ICR
   cli
print_title:
   lda #<msg_title
   ldy #>msg_title
   jsr print
   lda #<version_pet
   ldy #>version_pet
   jsr print
   lda #<msg_title2
   ldy #>msg_title2
   jmp print

wait_tick:
-  jsr service
   lda CIA1ICR
   and #1
   beq -
   rts

; Hand the next queued byte to the translator: the C64 is its own host.
service:
   ldx qtail
   cpx qhead
   beq +
   lda queue,x
   inc qtail
   jmp usb_feed
+  rts

; Queue A for the translator. Keeps A, X and Y. Drops the byte if the queue is full.
enqueue:
   stx eq_x
   ldx qhead
   sta queue,x
   inx
   cpx qtail
   beq +
   stx qhead
+  ldx eq_x
   rts

; ---------------------------------------------------------------------------
; Keyboard

scan:
   lda #$ff
   sta CIA1PRA
   lda CIA1PRB               ; low with no column selected: joystick 1, mask it
   sta joy_ok
   ldx #0
   lda #%11111110
   sta colsel
-  lda colsel
   sta CIA1PRA
   lda CIA1PRB
   eor #$ff
   and joy_ok
   sta raw,x
   sec
   rol colsel
   inx
   cpx #8
   bne -
   lda #$ff
   sta CIA1PRA
   lda is128
   beq ++
   lda #%11111110
   sta colsel
-  lda colsel
   sta VICKBD
   lda CIA1PRB
   eor #$ff
   and joy_ok
   sta raw,x
   sec
   rol colsel
   inx
   cpx #11
   bne -
   lda #$ff
   sta VICKBD
++ rts

; A change counts once two scans in a row agree. Each one is queued and shown.
debounce_and_send:
   ldx numlines
   dex
db_line:
   lda raw,x
   eor last,x
   eor #$ff
   sta agree
   lda raw,x
   sta last,x
   and agree
   sta tmp
   lda agree
   eor #$ff
   and stable,x
   ora tmp
   tay
   eor stable,x
   beq db_next
   sta changed
   tya
   sta stable,x
   txa
   asl
   asl
   asl
   sta codebase
   ldy #0
   lda #1
   sta bitmask
db_bit:
   lda changed
   and bitmask
   beq db_nextbit
   tya
   ora codebase
   sta tmp
   lda stable,x
   and bitmask
   bne +
   lda tmp
   ora #$80
   jmp ++
+  lda tmp
++ jsr enqueue
   jsr show_key
db_nextbit:
   asl bitmask
   iny
   cpy #8
   bne db_bit
db_next:
   dex
   bpl db_line
   rts

read_caps:                   ; C128 CAPS LOCK: bit 6 of $01, low when locked
   lda is128
   beq +
   lda $01
   and #$40
   eor #$40
   beq +
   lda #1
+  rts

check_caps:
   jsr read_caps
   cmp caps_prev
   beq ++
   sta caps_prev
   tax
   beq +
   lda #CODE_CAPS
   jsr enqueue
   jmp show_key
+  lda #CODE_CAPS|$80
   jsr enqueue
   jmp show_key
++ rts

; ---------------------------------------------------------------------------
; USB: netkbd_host.py's Translator, writing HID usages to the registers. The
; TeensyROM counts presses per usage, so two C64 keys on one PC key need no
; counting here.

; A new session: nothing held on either side.
usb_begin:
usb_release_all:
   lda #0
   sta USB_ALLUP
   sta n_over
   sta sent_shift
   sta phys_shift
   ldx #NUM_CODES-1
-  sta down_flags,x
   dex
   bpl -
   rts

; One byte of the protocol stream (the codes run_keyboard queues).
usb_feed:
   cmp #P_HEART
   bne +
   sta USB_HEART
   rts
+  cmp #P_BYE
   beq usb_release_all
   cmp #$80
   bcs +
   cmp #NUM_CODES
   bcs uf_done
   jmp key_down
+  and #$7f
   cmp #NUM_CODES
   bcs uf_done
   jmp key_up
uf_done:
   rts

; Linux key A pressed / released: its HID usage, if it has one
press_key:
   ldx #0
   beq +
release_key:
   ldx #1
+  tay
   lda hid_table,y
   beq +
   jmp usb_write
+  rts

; Write A to register $DF0B+X. The TeensyROM's queue empties within a millisecond
; or two; a write while it stays full for longer is dropped.
usb_write:
   sta uw_val
   ldy #0
-  lda USB_PRESS
   and #USB_ST_FULL
   beq +
   dey
   bne -
+  lda uw_val
   sta USB_PRESS,x
   rts

; Binding of key A, plain (bind_plain) or with SHIFT held (bind_shift): flags in
; A (bit 7 clear: not defined), the Linux key in bkey.
bind_shift:
   ldy #2
   bne +
bind_plain:
   ldy #0
+  sty tmp2
   ldy #0
   sty ptr2+1
   asl
   rol ptr2+1
   asl
   rol ptr2+1                ; code * 4
   ora tmp2
   clc
   adc #<(keys_buf+4)
   sta ptr2
   lda ptr2+1
   adc #>(keys_buf+4)
   sta ptr2+1
   iny
   lda (ptr2),y
   sta bkey
   dey
   lda (ptr2),y
   rts

; Carry set if key A acts as SHIFT: bound to a Linux shift key without forcing
; the shift state on. It sets the state the SHIFT bindings look at, and is sent
; as the one virtual left shift.
is_shift_code:
   jsr bind_plain
   bpl +
   and #BIND_SETS_SHIFT|BIND_SHIFT_ON
   cmp #BIND_SETS_SHIFT|BIND_SHIFT_ON
   beq +
   lda bkey
   cmp #LINUX_LSHIFT
   beq ++
   cmp #LINUX_RSHIFT
   beq ++
+  clc
   rts
++ sec
   rts

; The shift state the host should see: the newest held key that sets it, else
; whether a SHIFT key is down.
sync_shift:
   ldx n_over
   beq +
   ldy overrides-1,x
   lda down_flags,y
   and #BIND_SHIFT_ON
   jmp ++
+  lda phys_shift
++ beq +
   lda #1
+  cmp sent_shift
   beq +++
   sta sent_shift
   tay
   lda #HID_LSHIFT
   ldx #0
   cpy #0
   bne +
   inx
+  jmp usb_write
+++
   rts

key_down:
   sta kcode
   cmp #CODE_CAPS
   beq tap_key
   tax
   lda down_flags,x
   bne kd_done
   lda kcode
   jsr is_shift_code
   bcc kd_other
   ldx kcode
   lda #DOWN
   sta down_flags,x
   lda #0
   sta down_key,x
   inc phys_shift
   jsr shift_tap
   jmp sync_shift
kd_other:
   lda #0                    ; any other key breaks a row of SHIFT presses
   sta taps
   lda phys_shift
   beq +
   lda kcode
   jsr bind_shift
   bmi ++
+  lda kcode
   jsr bind_plain
   bmi ++
   lda #0
   sta bkey
++ and #BIND_SETS_SHIFT|BIND_SHIFT_ON
   ora #DOWN
   ldx kcode
   sta down_flags,x
   lda bkey
   sta down_key,x
   beq kd_done
   lda down_flags,x
   and #BIND_SETS_SHIFT
   beq +
   txa
   ldx n_over
   sta overrides,x
   inc n_over
+  jsr sync_shift
   ldx kcode
   lda down_key,x
   jmp press_key
kd_done:
   rts

; C128 CAPS LOCK locks: each change of state is one tap of its plain binding
tap_key:
   jsr bind_plain
   bpl +
   lda bkey
   beq +
   jsr press_key
   lda bkey
   jmp release_key
+  rts

key_up:
   sta kcode
   cmp #CODE_CAPS
   beq tap_key
   tax
   lda down_flags,x
   beq kd_done               ; held before scanning started, or after a release-all
   lda #0
   sta down_flags,x
   lda kcode
   jsr is_shift_code
   bcc +
   dec phys_shift
   jmp sync_shift
+  ldx kcode
   lda down_key,x
   beq ku_sync
   jsr release_key
   ldx #0
-  cpx n_over
   beq ku_sync
   lda overrides,x
   cmp kcode
   beq +
   inx
   bne -
ku_drop:                     ; drop it, keeping the press order
+  lda overrides+1,x
   sta overrides,x
   inx
   cpx n_over
   bne ku_drop
   dec n_over
ku_sync:
   jmp sync_shift

; A SHIFT key went down: the third in a row, each within TAP_TICKS of the one
; before, switches C= between Alt and Command.
shift_tap:
   lda tap_timer
   bne +
   sta taps
+  lda #TAP_TICKS
   sta tap_timer
   inc taps
   lda taps
   cmp #3
   bne +
   lda #0
   sta taps
   jmp toggle_cbm
+  rts

; C='s binding in the keymap, Alt <-> Command, and its legend. A press already
; down keeps the key it pressed (down_key), so its release still matches.
toggle_cbm:
   lda CBM_BIND+1
   ldx #LINUX_LMETA
   ldy #0
   cmp #LINUX_LALT
   beq +
   cmp #LINUX_LMETA
   bne ++
   ldx #LINUX_LALT
   ldy #legend_alt-legend_cmd
+  stx CBM_BIND+1
   ldx #0
-  lda legend_cmd,y
   sta CBM_LEGEND,x
   sta CBM_LEGEND+LEGEND_CHARS,x
   iny
   inx
   cpx #LEGEND_CHARS
   bne -
   lda #1
   sta cbm_redraw
++ rts

; Every tick: the SHIFT row's timer, and C= drawn again once it has switched.
; The drawing is done here rather than in the translator, which runs while the
; queue is being emptied.
tick_cbm:
   lda tap_timer
   beq +
   dec tap_timer
+  lda cbm_redraw
   beq +++
   lda #0
   sta cbm_redraw
   ldx #0
-  lda lay_code,x
   cmp #CODE_CBM
   bne +
   stx cur_key
   jsr draw_key_both
   ldx cur_key
+  inx
   cpx lay_count
   bne -
   lda down_flags+CODE_CBM   ; drawn unlit: light it again if it is down
   beq +++
   lda #CODE_CBM
   jmp show_key
+++
   rts

; Status line 2: whether a computer has set up the USB keyboard
usb_show_host:
   lda USB_PRESS
   and #USB_ST_HOST
   cmp usb_shown
   beq +++
   sta usb_shown
   ldx #0
   tay
   bne +
   ldx #msg_nohost_ascii-msg_host_ascii
+  ldy #0
-  lda msg_host_ascii,x
   sta status_buf,y
   beq +
   inx
   iny
   bne -
+  lda #2
   jsr draw_status_buf
   lda #0
   sta status_buf
+++
   rts

; ---------------------------------------------------------------------------
; Display

display_on:
   lda CIA2DDRA
   ora #3
   sta CIA2DDRA
   lda #0
   jsr set_bank
   lda #%00001000            ; screen at bank offset 0, bitmap at $2000
   sta VICMEM
   lda #$3b                  ; bitmap mode
   sta VICCTRL1
   lda #$08
   sta VICCTRL2
   rts

display_off:
   lda CIA2PRA
   ora #3                    ; bank 0
   sta CIA2PRA
   lda #$17                  ; text at $0400, lower-case characters
   sta VICMEM
   lda #$1b
   sta VICCTRL1
   lda #$08
   sta VICCTRL2
   rts

; A = 0: normal legends, 1: shifted
set_bank:
   tax
   lda CIA2PRA
   and #$fc
   ora bank_bits,x
   sta CIA2PRA
   rts
bank_bits: !byte BANK_N, BANK_S

; Light (down) or unlight (up) every key drawn for the event in A. Keeps A, X, Y.
show_key:
   sta sk_ev
   stx sk_x
   sty sk_y
   and #$7f
   sta sk_code
   ldx #0
sk_loop:
   lda lay_code,x
   cmp sk_code
   bne sk_next
   stx sk_i
   lda normcol,x
   bit sk_ev
   bmi +
   lda #COL_PRESSED
+  jsr color_key
   ldx sk_i
sk_next:
   inx
   cpx lay_count
   bne sk_loop
   lda sk_ev
   ldx sk_x
   ldy sk_y
   rts

recolor_all:
   ldx #0
-  stx sk_i
   lda normcol,x
   jsr color_key
   ldx sk_i
   inx
   cpx lay_count
   bne -
   rts

; Colour (A, 0-15) the cells of key X in both screens
color_key:
   asl
   asl
   asl
   asl
   sta ck_val
   lda lay_x,x
   sta ck_x
   lda lay_w,x
   sta ck_w
   lda lay_h,x
   sta ck_h
   lda lay_y,x
   sta ck_row
ck_row_loop:
   ldx ck_row
   lda row40_lo,x
   clc
   adc ck_x
   sta p1
   sta p2
   lda row40_hi,x
   adc #0
   tax
   clc
   adc #>SCR_N
   sta p1+1
   txa
   clc
   adc #>SCR_S
   sta p2+1
   ldy ck_w
   dey
   lda ck_val
-  sta (p1),y
   sta (p2),y
   dey
   bpl -
   inc ck_row
   dec ck_h
   bne ck_row_loop
   rts

; Clear both pictures, draw every key twice (normal and shifted legends), and the
; fixed status lines. Takes about a second.
prepare_display:
   lda #<msg_drawing
   ldy #>msg_drawing
   jsr print
   lda #>BM_N
   ldx #32
   jsr clear_pages
   lda #>BM_S
   ldx #32
   jsr clear_pages
   lda #>SCR_N
   ldx #4
   jsr clear_pages
   lda #>SCR_S
   ldx #4
   jsr clear_pages
   ldx #0
-  stx cur_key
   jsr draw_key_both
   ldx cur_key
   inx
   cpx lay_count
   bne -
   ; status line colours
   lda #$70                  ; yellow title
   ldx #0
   jsr color_row
   lda #$e0                  ; light blue connection line
   ldx #1
   jsr color_row
   lda #$f0                  ; light grey host messages
   ldx #2
   jsr color_row
   lda #$c0                  ; grey help line
   ldx #24
   jsr color_row
   ldx #0
   lda is128
   beq +
   ldx #title128-title64
+  ldy #0
-  lda title64,x
   sta status_buf,y
   beq +
   inx
   iny
   bne -
+  lda #' '
   sta status_buf,y
   iny
   ldx #0
-  lda version_ascii,x
   sta status_buf,y
   beq +
   inx
   iny
   bne -
+  lda #0
   jsr draw_status_buf
   ldx #0
-  lda help_ascii,x
   sta status_buf,x
   beq +
   inx
   bne -
+  lda #24
   jmp draw_status_buf

; A = first page, X = number of pages
clear_pages:
   sta ptr+1
   lda #0
   sta ptr
   tay
-  sta (ptr),y
   iny
   bne -
   inc ptr+1
   dex
   bne -
   rts

; Colour a whole status row X with screen byte A
color_row:
   sta tmp
   lda row40_lo,x
   sta p1
   sta p2
   lda row40_hi,x
   pha
   clc
   adc #>SCR_N
   sta p1+1
   pla
   clc
   adc #>SCR_S
   sta p2+1
   ldy #39
   lda tmp
-  sta (p1),y
   sta (p2),y
   dey
   bpl -
   rts

draw_key_both:
   lda lay_x,x
   sta k_x
   lda lay_y,x
   sta k_y
   lda lay_w,x
   sta k_w
   lda lay_h,x
   sta k_h
   ; its normal colour: dark grey if it does nothing
   lda lay_code,x
   cmp #NO_CODE
   beq dk_unused
   ldy #0                    ; code * 4, 16 bits
   sty tmp2
   asl
   rol tmp2
   asl
   rol tmp2
   clc
   adc #<(keys_buf+4)
   sta ptr
   lda tmp2
   adc #>(keys_buf+4)
   sta ptr+1
   ldy #0
   lda (ptr),y               ; flags of the plain binding
   bpl dk_unused             ; not defined
   iny
   lda (ptr),y               ; Linux key
   beq dk_unused             ; NONE
   tay
   lda hid_table,y
   beq dk_unused             ; nothing over USB
   ldy lay_cls,x
   lda class_colors,y
   jmp +
dk_unused:
   lda #COL_UNUSED
+  sta normcol,x
   lda #0
   jsr get_legend
   lda #>BM_N
   jsr draw_key
   ldx cur_key
   lda #1
   jsr get_legend
   lda #>BM_S
   jsr draw_key
   ldx cur_key
   lda normcol,x
   jmp color_key

class_colors: !byte 15, 12, 14, 15   ; normal, modifier, function, keypad

; Legend of key X, A = 0 normal / 1 shifted, into (leg) (LEGEND_CHARS bytes)
get_legend:
   sta tmp
   lda lay_lbl,x
   cmp #$ff
   beq gl_keymap
   jsr times7                ; fixed label from the layout (both states)
   clc
   adc lay_labels
   sta leg
   lda tmp2
   adc lay_labels+1
   sta leg+1
   rts
gl_keymap:
   lda lay_code,x
   cmp #NO_CODE
   bne +
   lda #<empty_legend
   sta leg
   lda #>empty_legend
   sta leg+1
   rts
+  asl                       ; (code * 2 + state) * 7
   ora tmp
   jsr times7
   clc
   adc #<(keys_buf+4+MAP_BYTES)
   sta leg
   lda tmp2
   adc #>(keys_buf+4+MAP_BYTES)
   sta leg+1
   rts

; A * 7 -> A (low), tmp2 (high)
times7:
   sta t7
   lda #0
   sta tmp2
   lda t7
   asl
   rol tmp2
   asl
   rol tmp2
   asl
   rol tmp2                  ; *8
   sec
   sbc t7
   bcs +
   dec tmp2
+  rts

; Draw key (k_x, k_y, k_w, k_h) with legend (leg) into the bitmap whose high
; byte is A: a light key face with the legend cut out of it.
draw_key:
   sta dk_base
   lda k_w
   asl
   asl
   asl
   sta cb_bw
   lda #0
   sta cb_bw+1
   jsr set_band_offsets
   ; face
   lda #<canvas
   sta q
   lda #>canvas
   sta q+1
   lda #0
   sta fb
fk_band:
   lda #0
   sta fc
fk_cell:
   ldx fc
   inx
   lda #$ff
   cpx k_w
   bne +
   lda #$fe                  ; gap on the right
+  sta fv
   lda #$ff                  ; rounded corners
   ldx fc
   bne +
   lda #$7f
+  inx
   cpx k_w
   bne +
   and #$fd
+  sta cm
   ldy #7
fk_row:
   lda fv
   cpy #0
   bne +
   ldx fb
   bne +
   and cm                    ; top row
+  ldx fb
   inx
   cpx k_h
   bne fk_store
   cpy #7
   bne +
   lda #0                    ; gap at the bottom
   beq fk_store
+  cpy #6
   bne fk_store
   and cm
fk_store:
   sta (q),y
   dey
   bpl fk_row
   lda q
   clc
   adc #8
   sta q
   bcc +
   inc q+1
+  inc fc
   lda fc
   cmp k_w
   bne fk_cell
   inc fb
   lda fb
   cmp k_h
   bne fk_band
   ; legend, centred
   ldy #0
-  lda (leg),y
   beq +
   iny
   cpy #LEGEND_CHARS
   bne -
+  tya
   beq dk_copy
   asl
   asl
   sta tmp                   ; n*4 = text width + 1
   lda cb_bw
   sec
   sbc tmp                   ; bw - 1 - (n*4 - 1)
   lsr
   sta gx
   lda #0
   sta gx+1
   lda k_h
   asl
   asl
   asl
   sec
   sbc #6
   lsr
   sta gy
   lda #0                    ; clear pixels
   sta draw_mode
   sty dk_n
   lda leg
   sta txt
   lda leg+1
   sta txt+1
   jsr draw_text_n
dk_copy:
   ; band by band into the bitmap at (k_x, k_y)
   lda #<canvas
   sta q
   lda #>canvas
   sta q+1
   lda #0
   sta fb
-  lda k_y
   clc
   adc fb
   tax
   lda k_x
   asl
   asl
   asl
   sta p1
   lda #0
   rol
   sta p1+1
   lda p1
   clc
   adc row320_lo,x
   sta p1
   lda p1+1
   adc row320_hi,x
   clc
   adc dk_base
   sta p1+1
   ldy cb_bw
   dey
--  lda (q),y
   sta (p1),y
   dey
   cpy #$ff
   bne --
   lda q
   clc
   adc cb_bw
   sta q
   bcc +
   inc q+1
+  inc fb
   lda fb
   cmp k_h
   bne -
   rts

; band_off[b] = b * cb_bw, for b = 0..3
set_band_offsets:
   lda #0
   sta band_off
   sta band_off+1
   ldx #0
-  lda band_off,x
   clc
   adc cb_bw
   sta band_off+2,x
   lda band_off+1,x
   adc cb_bw+1
   sta band_off+3,x
   inx
   inx
   cpx #6
   bne -
   rts

; Draw dk_n characters from (txt) at gx/gy in the canvas
draw_text_n:
   lda #0
   sta ti
-  ldy ti
   cpy dk_n
   beq +
   lda (txt),y
   jsr glyph
   lda gx
   clc
   adc #4
   sta gx
   bcc ++
   inc gx+1
++ inc ti
   jmp -
+  rts

; One 3x5 character A at gx/gy
glyph:
   and #$7f
   sta tmp
   lda #0
   sta fp+1
   lda tmp
   asl
   rol fp+1
   asl
   rol fp+1                  ; *4
   clc
   adc tmp
   sta fp
   lda fp+1
   adc #0
   sta fp+1                  ; *5
   lda fp
   clc
   adc #<font
   sta fp
   lda fp+1
   adc #>font
   sta fp+1
   lda #0
   sta grow
gl_row:
   ldy grow
   lda (fp),y
   sta gbits
   lda gx
   sta pxl
   lda gx+1
   sta pxh
   lda gy
   clc
   adc grow
   sta py
-  asl gbits
   bcc +
   jsr plot
+  lda gbits
   beq +
   inc pxl
   bne -
   inc pxh
   jmp -
+  inc grow
   lda grow
   cmp #5
   bne gl_row
   rts

; Set or clear (draw_mode $80 / 0) the canvas pixel pxh:pxl, py
plot:
   lda py
   lsr
   lsr
   lsr
   asl
   tax
   lda pxl
   and #$f8
   clc
   adc band_off,x
   sta q
   lda pxh
   adc band_off+1,x
   sta q+1
   lda py
   and #7
   clc
   adc q
   sta q
   lda q+1
   adc #0
   sta q+1
   lda q
   clc
   adc #<canvas
   sta q
   lda q+1
   adc #>canvas
   sta q+1
   lda pxl
   and #7
   tax
   lda bit_tab,x
   ldy #0
   bit draw_mode
   bmi +
   eor #$ff
   and (q),y
   sta (q),y
   rts
+  ora (q),y
   sta (q),y
   rts
bit_tab: !byte $80, $40, $20, $10, $08, $04, $02, $01

; Draw status_buf (zero-terminated ASCII) as status row A, in both pictures
draw_status_buf:
   sta st_row
   lda #<320
   sta cb_bw
   lda #>320
   sta cb_bw+1
   jsr set_band_offsets
   lda #<canvas
   sta ptr
   lda #>canvas
   sta ptr+1
   lda #0
   ldx #2
   tay
-  sta (ptr),y               ; clear 512 bytes (320 needed)
   iny
   bne -
   inc ptr+1
   dex
   bne -
   ldy #0
-  lda status_buf,y
   beq +
   iny
   cpy #80
   bne -
+  sty dk_n
   lda #4
   sta gx
   lda #0
   sta gx+1
   lda #1
   sta gy
   lda #$80
   sta draw_mode
   lda #<status_buf
   sta txt
   lda #>status_buf
   sta txt+1
   jsr draw_text_n
   ; copy 320 bytes to both bitmaps
   ldx st_row
   lda row320_lo,x
   sta p1
   sta p2
   lda row320_hi,x
   pha
   clc
   adc #>BM_N
   sta p1+1
   pla
   clc
   adc #>BM_S
   sta p2+1
   lda #<canvas
   sta q
   lda #>canvas
   sta q+1
   ldy #0
-  lda (q),y
   sta (p1),y
   sta (p2),y
   iny
   bne -
   inc q+1
   inc p1+1
   inc p2+1
-  lda (q),y
   sta (p1),y
   sta (p2),y
   iny
   cpy #320-256
   bne -
   rts

; ---------------------------------------------------------------------------
; Text

msg_title:
   !byte C_CLEAR, C_LOWER, C_NOSWITCH, C_YELLOW
   !pet "PETSKEY ", 0
msg_title2:
   !byte C_GREY
   !pet " - C64 keyboard over USB", C_RETURN, C_RETURN, C_WHITE, 0
msg_drawing:
   !byte C_GREY
   !pet "Drawing the keyboard...", C_RETURN, C_WHITE, 0
msg_bye:
   !byte C_GREY
   !pet "Bye.", C_RETURN, 0
msg_usb_found:
   !byte C_GREY
   !pet "USB Keyboard Out Special IO found.", C_RETURN, C_WHITE, 0
msg_no_io:
   !byte C_LTRED
   !pet "No USB Keyboard Out at $DF0B.", C_RETURN, C_WHITE
   !pet "Start PETSKEY from the TeensyROM menu,", C_RETURN
   !pet "or turn Special IO and USB Keyboard", C_RETURN
   !pet "Out on in Settings, and load it again.", C_RETURN, 0

; on-screen (the font is ASCII)
title64:     !text "PETSKEY - C64 KEYBOARD", 0
title128:    !text "PETSKEY - C128 KEYBOARD", 0
help_ascii:  !text "RUN/STOP+RESTORE: QUIT   HOLD SHIFT: SHIFTED KEYS   SHIFT X3: C= ALT/CMD", 0
legend_cmd:  !text "Cmd"
   !fill LEGEND_CHARS-3, 0
legend_alt:  !text "Alt"
   !fill LEGEND_CHARS-3, 0
msg_usb_ascii: !text "USB KEYBOARD (TEENSYROM SPECIAL IO)", 0
msg_host_ascii: !text "A COMPUTER IS CONNECTED TO THE USB PORT", 0
msg_nohost_ascii: !text "NO COMPUTER ON THE USB PORT YET", 0
empty_legend: !fill LEGEND_CHARS, 0

; the start of the Multi IO descriptor at $DF38 (unshifted PETSCII is ASCII capitals)
usb_magic:   !text "TR"

; ---------------------------------------------------------------------------
; Tables and generated data

row40_lo:  !for r, 0, 24 { !byte <(r*40) }
row40_hi:  !for r, 0, 24 { !byte >(r*40) }
row320_lo: !for r, 0, 24 { !byte <(r*320) }
row320_hi: !for r, 0, 24 { !byte >(r*320) }

   !src "source/gen/layout.inc"
   !src "source/gen/font.inc"
   !src "source/gen/version.inc"
   !src "source/gen/hidtable.inc"

keys_c64:  !binary "source/gen/PETSKEY.K64", , 2
keys_c128: !binary "source/gen/PETSKEY.K128", , 2

; ---------------------------------------------------------------------------
; Variables

is128:        !byte 0
usb_shown:    !byte 0
uw_val:       !byte 0
bkey:         !byte 0
kcode:        !byte 0
n_over:       !byte 0      ; translator: entries in overrides
sent_shift:   !byte 0      ;   the shift state the host has
phys_shift:   !byte 0      ;   SHIFT keys down
tmp:          !byte 0
tmp2:         !byte 0
t7:           !byte 0
cnt:          !word 0
numlines:     !byte 8
restore_flag: !byte 0
restore_timer: !byte 0
heart:        !byte 0
caps_prev:    !byte 0
joy_ok:       !byte 0
colsel:       !byte 0
agree:        !byte 0
changed:      !byte 0
codebase:     !byte 0
bitmask:      !byte 0
eq_x:         !byte 0
qhead:        !byte 0
qtail:        !byte 0
shown_shift:  !byte 0
taps:         !byte 0      ; SHIFT presses in a row
tap_timer:    !byte 0      ; ticks left for the next one to count
cbm_redraw:   !byte 0      ; C= switched and not drawn yet
sk_ev:        !byte 0
sk_x:         !byte 0
sk_y:         !byte 0
sk_code:      !byte 0
sk_i:         !byte 0
ck_val:       !byte 0
ck_x:         !byte 0
ck_w:         !byte 0
ck_h:         !byte 0
ck_row:       !byte 0
cur_key:      !byte 0
k_x:          !byte 0
k_y:          !byte 0
k_w:          !byte 0
k_h:          !byte 0
dk_base:      !byte 0
dk_n:         !byte 0
fb:           !byte 0
fc:           !byte 0
fv:           !byte 0
cm:           !byte 0
cb_bw:        !word 0
band_off:     !fill 8, 0
gx:           !word 0
gy:           !byte 0
ti:           !byte 0
grow:         !byte 0
gbits:        !byte 0
pxl:          !byte 0
pxh:          !byte 0
py:           !byte 0
draw_mode:    !byte 0
st_row:       !byte 0
raw:          !fill 11, 0
last:         !fill 11, 0
stable:       !fill 11, 0
lay_count:    !byte 0
lay_labels:   !word 0
lay_code:     !fill LAYOUT_MAX, 0
lay_x:        !fill LAYOUT_MAX, 0
lay_y:        !fill LAYOUT_MAX, 0
lay_w:        !fill LAYOUT_MAX, 0
lay_h:        !fill LAYOUT_MAX, 0
lay_cls:      !fill LAYOUT_MAX, 0
lay_lbl:      !fill LAYOUT_MAX, 0
normcol:      !fill LAYOUT_MAX, 0
status_buf:   !fill 81, 0

end_of_file:
; buffers after the end of the file (not saved in the .prg)
queue      = (end_of_file + 255) & $ff00
canvas     = queue + 256
keys_buf   = canvas + 512
down_flags = keys_buf + KEYS_DATA_SIZE   ; per key code: DOWN | its binding's shift bits
down_key   = down_flags + NUM_CODES      ; per key code: the Linux key it pressed, 0 for none
overrides  = down_key + NUM_CODES        ; held codes whose binding sets the shift state, in press order
end_of_program = overrides + NUM_CODES + 1
CBM_BIND   = keys_buf + 4 + CODE_CBM * 4                              ; C='s plain binding: flags, Linux key
CBM_LEGEND = keys_buf + 4 + MAP_BYTES + CODE_CBM * 2 * LEGEND_CHARS   ; its two legends
   !if end_of_program > SCR_S { !error "program overlaps the screens at $8000" }
