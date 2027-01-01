// SPDX-License-Identifier: MIT
// Runs the menu's PETSKEY from its committed header (build-c64.test.mjs keeps that header in step
// with the source) on a model of the USB Keyboard Out Special IO (docs/USB_Keyboard.md): from its SYS
// line to the main loop, a key typed on the C64's matrix, RESTORE (an NMI, with no release of its
// own) typed as a held TAB, and RUN/STOP + RESTORE back to BASIC.
// The KERNAL is stubbed: only CHROUT (which does nothing) and the NMI entry; the program calls no other.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Mos6502 } from '../lib/mos6502.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');

const header = fs.readFileSync(path.join(root, 'Source/Teensy/TRMenuFiles/ROMs/PETSKEY.prg.h'), 'utf8');
const prg = [...header.slice(header.indexOf('{')).matchAll(/0x([0-9a-f]{2})/gi)].map((m) => parseInt(m[1], 16));
const LOAD = prg[0] | (prg[1] << 8);
const CALLER = 0x02a7;
const KERNAL_NMI = 0xfe47;
const IO = 0xde00;                            // IO1 and IO2
const KBD = 0xdf0b;                           // USB Keyboard Out's registers
const DESC = 0xdf38;                          // Multi IO's descriptor
// HID usages
const ESCAPE = 0x29;
const A = 0x04;
const TAB = 0x2b;                             // RESTORE in both built-in keymaps
// C64 matrix codes: column * 8 + row
const KEY_A = 1 * 8 + 2;
const RUN_STOP = 7 * 8 + 7;

// The registers at $DF0B: status (a host has set up the keyboard), LEDs, version, 0; the descriptor at $DF38: "TR", Mask1, Mask2
// (USB Keyboard Out is $04), Cfg1, Cfg2; nothing else answers
const ioWith = (desc) => (a) => (a >= KBD && a < KBD + 4 ? [1, 0, 2, 0][a - KBD] : a >= DESC && a < DESC + 6 ? desc[a - DESC] : 0xff);
const usbRegisters = ioWith([0x54, 0x52, 0, 0x04, 0, 0]);
const openBus = () => 0xff;

class C64 {
  constructor({ io = usbRegisters, c128 = false, kawari = false } = {}) {
    this.ram = new Uint8Array(0x10000);
    this.rom = new Uint8Array(0x10000);       // read at $E000-$FFFF; the program's bitmap there is only written
    this.ram.set(prg.slice(2), LOAD);
    this.rom[0xffd2] = 0x60;                                               // CHROUT: RTS
    this.rom.set([0x6c, 0x18, 0x03], 0xfe43);                              // NMI: JMP ($0318)
    this.rom.set([0x43, 0xfe], 0xfffa);
    this.ram[0x2a6] = 1;                      // PAL
    this.c128 = c128;
    this.keys = new Set();
    this.ticks = 0;
    this.usb = [];                            // [register, value] written to IO: register = address - $DF0B
    this.vicKbdWrites = 0;
    this.cpu = new Mos6502({
      read: (a) => {
        if (a >= IO && a < IO + 0x200) return io(a);
        // C128 2 MHz register; $FF on a C64; a math result on a VIC-II Kawari with its extra registers on
        if (a === 0xd030) return this.c128 ? 0xfc : kawari ? 0x00 : 0xff;
        if (a === 0xd03f) return kawari ? 0x00 : 0xff;     // the Kawari's flags, bit 7 always 0; $FF otherwise
        if (a === 0xdc0d) { this.ticks++; return 1; }      // CIA 1: timer A has run out (a tick)
        if (a === 0xdc01) return this.portB();
        return a >= 0xe000 ? this.rom[a] : this.ram[a];
      },
      write: (a, v) => {
        if (a >= IO && a < IO + 0x200) this.usb.push([a - KBD, v]);
        else if (a === 0xd02f) this.vicKbdWrites++;
        else this.ram[a] = v;
      },
    });
    // the BASIC line's SYS address
    const sys = Number(String.fromCharCode(...this.ram.slice(LOAD + 5, LOAD + 9)));
    this.ram.set([0x20, sys & 0xff, sys >> 8], CALLER);
    this.cpu.pc = CALLER;
    this.cpu.s = 0xff;
  }

  // CIA 1's port B: a held key pulls its row low while $DC00 drives its column low
  portB() {
    const columns = this.ram[0xdc00];
    let rows = 0xff;
    for (const code of this.keys) if (!(columns & (1 << (code >> 3)))) rows &= ~(1 << (code & 7));
    return rows;
  }

  get returned() { return this.cpu.pc === CALLER + 3; }

  // Run until `ticks` more keyboard ticks have gone by, or the program returns
  runTicks(ticks) {
    const until = this.ticks + ticks;
    this.cpu.run(() => this.ticks >= until || this.returned, 20_000_000);
  }

  finish() { this.cpu.run(() => this.returned, 20_000_000); }

  typed() { return this.usb.filter(([reg]) => reg !== 3); }   // without the heartbeats
}

for (const c128 of [false, true]) {
  test(`PETSKEY on a ${c128 ? 'C128' : 'C64'}: types a key and RESTORE over USB, RUN/STOP+RESTORE quits`, () => {
    const m = new C64({ c128 });
    m.runTicks(20);
    assert.equal(m.returned, false, 'still running: it found the registers');
    assert.deepEqual(m.typed(), [[2, 0]], 'starts by releasing everything');
    assert.notEqual(m.ram[0x0318] | (m.ram[0x0319] << 8), KERNAL_NMI, 'RESTORE goes to the program');

    m.keys.add(KEY_A);
    m.runTicks(20);
    assert.deepEqual(m.typed().slice(1), [[0, A]], 'A pressed');
    m.keys.delete(KEY_A);
    m.runTicks(20);
    assert.deepEqual(m.typed().slice(1), [[0, A], [1, A]], 'A released');
    assert.ok(m.usb.some(([reg]) => reg === 3), 'a heartbeat within 60 ticks');

    m.cpu.nmi();                                             // RESTORE alone
    m.runTicks(10);
    assert.deepEqual(m.typed().slice(3), [[0, TAB]], 'RESTORE pressed, and still down 10 ticks on');
    m.runTicks(10);
    assert.deepEqual(m.typed().slice(3), [[0, TAB], [1, TAB]], 'RESTORE released by itself');

    m.keys.add(RUN_STOP);
    m.runTicks(10);
    m.cpu.nmi();                                             // RESTORE
    m.finish();
    assert.deepEqual(m.typed().slice(5), [[0, ESCAPE], [2, 0]], 'RUN/STOP typed, then everything released');
    assert.equal(m.ram[0x0318] | (m.ram[0x0319] << 8), KERNAL_NMI, "the KERNAL's NMI is back");
  });
}

const LSHIFT = 0xe1;
const LALT = 0xe2;
const LGUI = 0xe3;
const KEY_LSHIFT = 1 * 8 + 7;
const KEY_CBM = 7 * 8 + 5;

for (const c128 of [false, true]) {
  test(`PETSKEY on a ${c128 ? 'C128' : 'C64'}: SHIFT three times switches C= between Alt and Command`, () => {
    const m = new C64({ c128 });
    m.runTicks(20);
    const tap = (code, ticks = 5) => {
      m.keys.add(code);
      m.runTicks(ticks);
      m.keys.delete(code);
      m.runTicks(ticks);
    };
    const cbmSends = () => {
      const from = m.typed().length;
      tap(KEY_CBM);
      return m.typed().slice(from);
    };
    // the built-in keymaps: C= is Alt on a C64 and Command (Super) on a C128
    const [first, second] = c128 ? [LGUI, LALT] : [LALT, LGUI];
    assert.deepEqual(cbmSends(), [[0, first], [1, first]], 'C= as the keymap has it');

    tap(KEY_LSHIFT);
    tap(KEY_LSHIFT);
    assert.deepEqual(cbmSends(), [[0, first], [1, first]], 'two SHIFT presses change nothing');

    tap(KEY_LSHIFT);
    tap(KEY_LSHIFT);
    tap(KEY_LSHIFT);
    assert.deepEqual(cbmSends(), [[0, second], [1, second]], 'switched by three');

    tap(KEY_LSHIFT);
    tap(KEY_LSHIFT);
    tap(KEY_A);
    tap(KEY_LSHIFT);
    assert.deepEqual(cbmSends(), [[0, second], [1, second]], 'another key breaks the row');

    tap(KEY_LSHIFT, 40);
    tap(KEY_LSHIFT, 40);
    tap(KEY_LSHIFT, 40);
    assert.deepEqual(cbmSends(), [[0, second], [1, second]], 'presses about 0.7 s apart are not a row');

    const from = m.typed().length;
    m.keys.add(KEY_CBM);
    m.runTicks(5);
    tap(KEY_LSHIFT);
    tap(KEY_LSHIFT);
    tap(KEY_LSHIFT);
    m.keys.delete(KEY_CBM);
    m.runTicks(5);
    assert.deepEqual(m.typed().slice(from).filter(([, v]) => v !== LSHIFT), [[0, second], [1, second]],
      'C= held through the switch releases what it pressed');
    assert.deepEqual(cbmSends(), [[0, first], [1, first]], 'and the next press is switched back');
  });
}

test('PETSKEY on a C64 with an unlocked VIC-II Kawari uses the C64 layout and leaves $D02F alone', () => {
  const m = new C64({ kawari: true });
  m.runTicks(20);
  m.keys.add(KEY_CBM);
  m.runTicks(5);
  m.keys.delete(KEY_CBM);
  m.runTicks(5);
  assert.deepEqual(m.typed().slice(1), [[0, LALT], [1, LALT]], "C= is Alt, as in the C64's keymap");
  assert.equal(m.vicKbdWrites, 0, "no C128 keyboard lines written");
});

test('PETSKEY on a C128 drives the extended keyboard lines at $D02F', () => {
  const m = new C64({ c128: true });
  m.runTicks(5);
  assert.ok(m.vicKbdWrites > 0);
});

test('PETSKEY with no USB Keyboard Out writes nothing to IO and returns', () => {
  // no TeensyROM; its Multi IO without the keyboard (SwiftLink + REU, even with the old "TRK" place answering); a wrong ID
  for (const io of [openBus, ioWith([0x54, 0x52, 0x06, 0, 0, 0]), ioWith([0x54, 0x51, 0, 0x04, 0, 0])]) {
    const m = new C64({ io });
    m.finish();
    assert.deepEqual(m.usb, []);
    assert.equal(m.ticks, 0, 'never started the keyboard');
  }
});
