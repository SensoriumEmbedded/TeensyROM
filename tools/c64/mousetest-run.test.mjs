// SPDX-License-Identifier: MIT
// Runs the menu's USB Mouse Test from its committed header (build-c64.test.mjs keeps that header in step
// with the source) against the TR's mouse registers as USBMouse.c serves them.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Mos6502 } from '../lib/mos6502.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');

const header = fs.readFileSync(path.join(root, 'Source/Teensy/TRMenuFiles/ROMs/MouseTest.prg.h'), 'utf8');
const prg = [...header.slice(header.indexOf('{')).matchAll(/0x([0-9a-f]{2})/gi)].map((m) => parseInt(m[1], 16));
const LOAD = prg[0] | (prg[1] << 8);

// The source's "name = $hex" lines: its entry points and variables
const S = Object.fromEntries(
  [...fs.readFileSync(path.join(root, 'Source/C64/MouseTest/source/MouseTest.asm'), 'utf8').matchAll(/^(\w+)\s*=\s*\$([0-9a-f]+)/gim)]
    .map((m) => [m[1], parseInt(m[2], 16)]),
);
const CALLER = 0x0200;
const OPEN_BUS = 0x5a;  // what a read nothing answers returns here; the real bus holds the VIC's last fetch
const id = (text) => [...text].map((c) => c.charCodeAt(0));
const KEY = { Q: '7,6', R: '2,1' };
const BOX = { left: 1, right: 2, middle: 4 };

// The registers at one base: X, Y and the wheel count up between reads, and a read takes at most 127
class Mouse {
  constructor(features = 0) {
    Object.assign(this, { dx: 0, dy: 0, wheel: 0, buttons: 0, features });
  }

  take(axis) {
    const step = Math.max(-127, Math.min(127, this[axis]));
    this[axis] -= step;
    return step & 0xff;
  }

  read(offset) {
    if (offset === 0) return this.take('dx');
    if (offset === 1) return this.take('dy');
    if (offset === 2) return this.buttons | 0x80;
    if (offset >= 3 && offset < 6) return id('TRM')[offset - 3];
    if (offset === 6) return this.take('wheel');
    return this.features;
  }
}

const trb = (offset) => id('TRB')[offset - 0x10];
const inRange = (offset, start, length) => offset >= start && offset < start + length;

// The IO pages each Special IO answers, as the handlers in USBMouse.c, TRBlockIO.c and IOH_REU.c do
const CARRIERS = {
  'USB Mouse In': (m) => ({
    0xde: (o) => (o < 8 ? m.read(o) : OPEN_BUS),
    0xdf: (o) => (inRange(o, 0x30, 8) ? m.read(o - 0x30) : OPEN_BUS),
  }),
  GeoRAM: (m) => ({
    0xde: () => 0,  // the GeoRAM window
    0xdf: (o) => (o < 8 ? m.read(o) : inRange(o, 0x10, 3) ? trb(o) : inRange(o, 0x30, 8) ? m.read(o - 0x30) : OPEN_BUS),
  }),
  'REU+USB Mouse/Disk': (m) => ({
    0xde: (o) => (o < 8 ? m.read(o) : inRange(o, 0x10, 3) ? trb(o) : OPEN_BUS),
    0xdf: (o) => ((o & 0x1f) < 0x0b ? 0x10 : inRange(o, 0x30, 8) ? m.read(o - 0x30) : 0xff),
  }),
};

class Machine {
  constructor({ carrier = 'USB Mouse In', pages, mouse = new Mouse(), keys = [] } = {}) {
    this.ram = new Uint8Array(0x10000);
    this.ram.set(prg.slice(2), LOAD);
    this.mouse = mouse;
    this.pages = pages ?? CARRIERS[carrier](mouse);
    this.keys = new Set(keys);  // [column, row] of the C64 keyboard matrix, as "c,r"
    this.port1 = 0;             // rows port 1 holds low on $DC01 whatever the column: 0x02 is a joystick pushed down
    this.ioReads = [];
    this.cpu = new Mos6502({
      read: (a) => {
        if (a === 0xdc01) return this.portB();
        const page = a >> 8;
        if (page === 0xde || page === 0xdf) {
          this.ioReads.push(a);
          return this.pages[page] ? this.pages[page](a & 0xff) : OPEN_BUS;
        }
        return this.ram[a];
      },
      write: (a, v) => { this.ram[a] = v; },
    });
    this.call(S.API_INIT);
  }

  // CIA 1's port B: a held key pulls its row low while $DC00 drives its column low; port 1 pulls rows regardless
  portB() {
    const columns = this.ram[0xdc00];
    let rows = 0xff;
    for (const key of this.keys) {
      const [c, r] = key.split(',').map(Number);
      if (!(columns & (1 << c))) rows &= ~(1 << r);
    }
    return rows & ~this.port1;
  }

  call(address) {
    this.ram.set([0x20, address & 0xff, address >> 8], CALLER);
    this.cpu.pc = CALLER;
    this.cpu.s = 0xff;
    this.cpu.run((c) => c.pc === CALLER + 3, 1_000_000);
  }

  frame() { this.call(S.API_FRAME); }

  press(key) {
    this.keys.add(key);
    this.frame();
    this.keys.delete(key);
    this.frame();
  }

  // The mixed-case character set's screen codes, reverse video read as plain
  row(r) {
    return [...this.ram.slice(0x0400 + r * 40, 0x0400 + r * 40 + 40)].map((code) => {
      const c = code & 0x7f;
      if (c >= 1 && c <= 26) return String.fromCharCode(0x60 + c);
      return c === 0 ? '@' : String.fromCharCode(c);
    }).join('');
  }

  reversed(r, text) {
    const at = this.row(r).indexOf(text);
    assert.ok(at >= 0, `"${text}" is not on row ${r}`);
    return [...this.ram.slice(0x0400 + r * 40 + at, 0x0400 + r * 40 + at + text.length)].every((code) => code & 0x80);
  }

  get pos() { return [0, 1].map((i) => this.ram[S.posLo + i] | (this.ram[S.posHi + i] << 8)); }
  get sprite() { return { x: this.ram[0xd000] | (this.ram[0xd010] & 1 ? 0x100 : 0), y: this.ram[0xd001] }; }
}

test('the registers are found at $DF30 under each Special IO that carries them, which the screen names', () => {
  for (const carrier of Object.keys(CARRIERS)) {
    const m = new Machine({ carrier });
    assert.equal(m.ram[S.found], 1, carrier);
    assert.match(m.row(2), new RegExp(` Registers  \\$DF30  ${carrier.replace('+', '\\+')} `));
    assert.equal(m.ram[0xd015], 3, `${carrier}: the pointer is off`);
  }
});

test('with no TRM at $DF33 the screen says so, the pointer stays off, and the old bases are not tried', () => {
  const oldFirmware = { 0xde: (o) => (inRange(o, 3, 3) ? id('TRM')[o - 3] : 0), 0xdf: () => OPEN_BUS };
  for (const pages of [oldFirmware, {}]) {
    const m = new Machine({ pages });
    m.frame();
    assert.equal(m.ram[S.found], 0);
    assert.match(m.row(2), / No TeensyROM mouse at \$DF30\./);
    assert.equal(m.ram[0xd015], 0);
    assert.deepEqual(m.ioReads.filter((a) => a < 0xdf33 || a > 0xdf35), []);
  }
});

test('each frame reads X, Y, the buttons and the wheel once, at $DF30, and nothing else but the IDs at the start', () => {
  for (const carrier of Object.keys(CARRIERS)) {
    const m = new Machine({ carrier });
    const atStart = new Set(m.ioReads);
    for (const a of atStart) {
      assert.ok(inRange(a, 0xdf30, 8) || inRange(a, 0xdf10, 3) || inRange(a, 0xde10, 3), `${carrier}: read $${a.toString(16)} at the start`);
    }
    m.ioReads = [];
    m.frame();
    assert.deepEqual([...m.ioReads].sort((a, b) => a - b), [0xdf30, 0xdf31, 0xdf32, 0xdf36], carrier);
  }
});

test('the pointer moves by signed steps, stays on the screen, and carries X bit 8 into $D010 for both sprites', () => {
  const m = new Machine();
  assert.deepEqual(m.pos, [160, 100]);
  m.mouse.dx = 100;
  m.mouse.dy = -50;
  m.frame();
  assert.deepEqual(m.pos, [260, 50]);
  assert.deepEqual(m.sprite, { x: 260 + 24, y: 50 + 50 });
  assert.equal(m.ram[0xd002], m.ram[0xd000]);
  assert.equal(m.ram[0xd003], m.ram[0xd001]);
  assert.equal(m.ram[0xd010], 3);
  for (const [x, msb] of [[231, 0], [232, 3]]) {
    m.mouse.dx = x - m.pos[0];
    m.frame();
    assert.equal(m.ram[0xd010], msb, `x ${x}`);
    assert.equal(m.sprite.x, x + 24);
  }
  m.mouse.dx = 1000;
  m.mouse.dy = 1000;
  while (m.mouse.dx || m.mouse.dy) m.frame();
  assert.deepEqual(m.pos, [319, 199]);
  assert.match(m.row(11), / Pointer    x 319  y 199 /);
  m.mouse.dx = -1000;
  m.mouse.dy = -1000;
  while (m.mouse.dx || m.mouse.dy) m.frame();
  assert.deepEqual(m.pos, [0, 0]);
  assert.match(m.row(11), / Pointer    x 000  y 000 /);
});

test('each button lights only its own box, and $80 alone lights none', () => {
  const m = new Machine();
  const lit = () => Object.fromEntries(['Left', 'Middle', 'Right'].map((b) => [b.toLowerCase(), m.reversed(6, b)]));
  m.frame();
  assert.deepEqual(lit(), { left: false, middle: false, right: false });
  assert.match(m.row(3), / \+2 bit 7   1 /);
  for (const [name, bit] of Object.entries(BOX)) {
    m.mouse.buttons = bit;
    m.frame();
    assert.deepEqual(lit(), { left: false, middle: false, right: false, [name]: true }, name);
  }
  m.mouse.buttons = BOX.left | BOX.right;
  m.frame();
  assert.deepEqual(lit(), { left: true, middle: false, right: true });
});

test('the feature byte is shown as read at the start', () => {
  assert.match(new Machine().row(3), / \+7  \$00 /);
  assert.match(new Machine({ mouse: new Mouse(0x5c) }).row(3), / \+7  \$5C /);
});

test('the wheel counts notches, away from the user positive, shows the last direction, and R zeroes it', () => {
  const m = new Machine();
  assert.match(m.row(9), / Wheel      \+00000   last -      /);
  m.mouse.wheel = 3;
  m.frame();
  assert.match(m.row(9), / Wheel      \+00003   last away   /);
  m.mouse.wheel = -1;
  m.frame();
  assert.match(m.row(9), / Wheel      \+00002   last toward /);
  m.frame();
  assert.match(m.row(9), /last toward/, 'a frame without notches changed the direction');
  m.press(KEY.R);
  assert.match(m.row(9), / Wheel      \+00000   last -      /);
});

test('the step totals add every step, keep counting at a screen edge, stop at the ends of 16 bits, and R zeroes them', () => {
  const m = new Machine();
  m.mouse.dx = 500;
  m.mouse.dy = -3;
  while (m.mouse.dx || m.mouse.dy) m.frame();
  assert.equal(m.pos[0], 319);
  assert.match(m.row(13), / Steps      x \+00500  y -00003 /);
  const set = (axis, value) => { m.ram[S.totLo + axis] = value & 0xff; m.ram[S.totHi + axis] = (value >> 8) & 0xff; };
  set(0, 32700);
  set(1, -32700);
  m.mouse.dx = 127;
  m.mouse.dy = -127;
  m.frame();
  assert.match(m.row(13), / Steps      x \+32767  y -32768 /);
  m.mouse.dx = -1;
  m.mouse.dy = 1;
  m.frame();
  assert.match(m.row(13), / Steps      x \+32766  y -32767 /);
  m.press(KEY.R);
  assert.match(m.row(13), / Steps      x \+00000  y \+00000 /);
});

test('"seen" stays no until the mouse moves, clicks or turns its wheel', () => {
  for (const change of [{ dx: 1 }, { dy: -1 }, { wheel: 1 }, { buttons: BOX.middle }, { buttons: 0x08 }]) {
    const m = new Machine();
    m.frame();
    assert.match(m.row(4), / Mouse seen no, move or click it/);
    Object.assign(m.mouse, change);
    m.frame();
    assert.match(m.row(4), / Mouse seen yes {18}/, JSON.stringify(change));
  }
});

test('a key held at launch is not a press, and $DC00 is left on column 7 for the kernal\'s RUN/STOP check', () => {
  const m = new Machine({ keys: [KEY.Q] });
  m.mouse.wheel = 1;
  m.frame();
  assert.equal(m.ram[0xd015], 3, 'a Q held at launch quit');
  assert.equal(m.ram[0xdc00], 0x7f);
  m.keys = new Set([KEY.R]);
  m.frame();
  m.frame();
  assert.match(m.row(9), /\+00000/);
});

test('a joystick in port 1 is not read as R', () => {
  const m = new Machine();
  m.mouse.wheel = 2;
  m.frame();
  m.port1 = 0x02;
  m.frame();
  m.port1 = 0;
  m.frame();
  assert.match(m.row(9), /\+00002/, 'a joystick pushed down zeroed the counts');
  m.press(KEY.R);
  assert.match(m.row(9), /\+00000/);
});

test('Q turns the pointer off, waits for Q up, restores the kernal and the screen, and cold-starts BASIC', () => {
  const m = new Machine();
  const COLD = 0x0300;
  const calls = [];
  for (const kernal of [0xff8a, 0xff81]) m.ram[kernal] = 0x60;  // RTS, recorded below
  m.ram.set([COLD & 0xff, COLD >> 8], 0xa000);
  m.keys.add(KEY.Q);
  m.ram.set([0x20, S.API_FRAME & 0xff, S.API_FRAME >> 8], CALLER);
  m.cpu.pc = CALLER;
  m.cpu.s = 0xff;
  const track = (c) => { if (c.pc === 0xff8a || c.pc === 0xff81) calls.push(c.pc); };
  let steps = 0;
  m.cpu.run((c) => { track(c); return c.pc === COLD || ++steps === 10_000; }, 1_000_000);
  assert.deepEqual(calls, [], 'BASIC started while Q was still held');
  assert.equal(m.ram[0xd015], 0);
  m.keys.delete(KEY.Q);
  m.cpu.run((c) => { track(c); return c.pc === COLD; }, 1_000_000);
  assert.deepEqual(calls, [0xff8a, 0xff81]);
});
