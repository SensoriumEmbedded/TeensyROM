// SPDX-License-Identifier: MIT
// Runs the Settings menu (SettingsMenu.prg, from its committed header) on the host 6502 with a stand-in for the KERNAL's
// screen editor (CHROUT, PLOT, GETIN) and a mocked TeensyROM in IO1. The Multi IO set comes from the real IOServices.h
// through io_services_harness.cpp, built for the TR or the TR+. Used by settings-menu-run.test.mjs, and from a shell:
//   node tools/c64/settings-sim.mjs [tr|tr-plus] [keys...]    e.g. node tools/c64/settings-sim.mjs tr-plus 2 a j m
// prints the screen after the menu starts and after each key (keys are PETSCII characters, or names like crsr-right).
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { Mos6502 } from '../lib/mos6502.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
// Menu_Regs.i's NAME = value lines (decimal, 0x hex or 0b binary), as the C64 code sees them
export const R = Object.fromEntries([...fs.readFileSync(path.join(root, 'Source/C64/MainMenuCRT/source/Menu_Regs.i'), 'utf8')
  .matchAll(/^\s*(\w+)\s*=\s*(0x[0-9a-f]+|0b[01]+|\d+)\b/gim)].map((m) => [m[1], Number(m[2])]));

export function loadPrg(file = path.join(root, 'Source/Teensy/TRMenuFiles/ROMs/SettingsMenu.prg.h')) {
  const text = fs.readFileSync(file, 'utf8');
  return [...text.slice(text.indexOf('{')).matchAll(/0x([0-9a-f]{2})/gi)].map((m) => parseInt(m[1], 16));
}

const harnesses = {};
function harness(board) {
  if (harnesses[board]) return harnesses[board];
  const out = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'settings-sim-')), 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', ...(board === 'tr-plus' ? ['-DTRPLUS'] : []), '-o', out,
    path.join(root, 'Source/Teensy/tests/io_services_harness.cpp')], { encoding: 'utf8' });
  if (built.status !== 0) throw new Error(built.stderr);
  return (harnesses[board] = out);
}
function ios(board, line) {
  const ran = spawnSync(harness(board), { input: line + '\n', encoding: 'utf8' });
  if (ran.status !== 0) throw new Error(ran.stderr);
  return ran.stdout.trim();
}

// The firmware's ToPETSCII: ASCII letters to the C64's unshifted/shifted set
const toPetscii = (c) => (c >= 0x61 && c <= 0x7a ? c - 0x20 : c >= 0x41 && c <= 0x5a ? c + 0x80 : c);
const KEYS = { 'crsr-right': 29, 'crsr-left': 157, 'crsr-down': 17, 'crsr-up': 145, return: 13, f1: 133, f7: 136, stop: 3 };
export const key = (k) => (KEYS[k] ?? (k.length === 1 ? toPetscii(k.charCodeAt(0)) : Number(k)));

// IOH_MultiIO in each board's enumIOHandlers (Menu_Regs.h); the a/A list is IOH_None (Special IO Off) and this (On)
const IOH_MULTIIO = { tr: 11, 'tr-plus': 15 };

const COLOR_CODES = { 144: 0, 5: 1, 28: 2, 159: 3, 156: 4, 30: 5, 31: 6, 158: 7, 129: 8, 149: 9, 150: 10, 151: 11, 152: 12, 153: 13, 154: 14, 155: 15 };

export class SettingsSim {
  constructor({ board = 'tr-plus', mask = 0, cfg = 0, on = false, prg = loadPrg() } = {}) {
    this.board = board;
    this.mask = mask;
    this.cfg = cfg;
    this.ram = new Uint8Array(0x10000);
    this.load = prg[0] | (prg[1] << 8);
    this.ram.fill(0x20, 0x0400, 0x07e8);
    this.ram.set(prg.slice(2), this.load);
    this.end = this.load + prg.length - 2;
    this.io1 = new Uint8Array(256);
    this.io1[R.rwRegStatus] = R.rsReady;
    for (let i = 0; i < R.NumColorRefs; i++) this.io1[R.rwRegColorRefStart + i] = [6, 14, 1, 7, 3, 13, 5][i] ?? 1;
    this.io1[R.rwRegNextIOHndlr] = on ? IOH_MULTIIO[board] : 0;
    this.serial = []; this.serialAt = 0;
    this.row = 0; this.col = 0; this.rvs = false;
    this.keys = [];
    this.idleGets = 0;
    this.log = [];
    this.tod = 0;
    this.cpu = new Mos6502({ read: (a) => this.read(a), write: (a, v) => this.write(a, v) });
  }

  get on() { return this.io1[R.rwRegNextIOHndlr] === IOH_MULTIIO[this.board]; }

  read(a) {
    if (a >= 0xde00 && a <= 0xdeff) return this.io1Read(a & 0xff);
    if (a === 0xdc09) return (this.tod++ >> 12) & 0x59;
    if (a === 0xd011) return (this.cpu.steps & 0x100) ? 0x80 : 0x00;
    if (a === 0xd012) return this.cpu.steps & 0xff;
    return this.ram[a];
  }

  write(a, v) {
    if (a >= 0xde00 && a <= 0xdeff) return this.io1Write(a & 0xff, v);
    if (a >= 0xa000 && a < 0xc000) return;   // BASIC ROM
    if (a >= 0xe000) return;                 // KERNAL ROM
    this.ram[a] = v;
  }

  io1Read(r) {
    if (r === R.rwRegSerialString) {
      const c = this.serialAt < this.serial.length ? this.serial[this.serialAt] : 0;
      this.serialAt++;
      return toPetscii(c);
    }
    return this.io1[r];
  }

  select(text) { this.serial = [...Buffer.from(text, 'latin1')]; this.serialAt = 0; }

  io1Write(r, v) {
    switch (r) {
      case R.rwRegSerialString:
        if (v === R.rsstMultiIO) {
          const fields = [...ios(this.board, `describe ${this.on ? 1 : 0} ${this.mask} ${this.cfg}`).matchAll(/"([^"]*)"/g)]
            .map((m) => m[1]);
          this.select(fields.join('\0') + '\0');
        } else if (v === R.rsstNextIOHndlrName) this.select(this.on ? 'Multi IO' : 'None');
        else if (v >= R.rsstBannerMenu && v <= R.rsstBannerTest) {   // MakeBannerRow: centered in 40 columns
          const t = `TeensyROM 0.9.1${['', ' Settings', ' Help', ' Test'][v - R.rsstBannerMenu]}`;
          this.select(t.padStart(20 + (t.length >> 1)).padEnd(40));
        } else this.select(`<string ${v}>`);
        return;
      case R.wRegControl:
        this.select(`<control ${v}>`);
        this.io1[R.rwRegStatus] = R.rsReady;
        return;
      case R.wRegMultiIOToggle:   // step a row; nothing while Special IO is Off
        this.log.push(`row ${v}`);
        if (this.on) [this.mask, this.cfg] = ios(this.board, `steprow ${this.mask} ${this.cfg} ${v}`).split(' ').map(Number);
        this.io1[R.rwRegStatus] = R.rsReady;
        return;
      case R.rwRegNextIOHndlr:    // a/A step the list, which is Off and On, so either switches it
        this.io1[r] = this.on ? 0 : IOH_MULTIIO[this.board];
        this.io1[R.rwRegStatus] = R.rsReady;
        return;
      case R.rwRegStatus:
        this.io1[r] = R.rsReady;   // the main loop works whatever was asked at once
        return;
      default:
        this.io1[r] = v;
        if (r === R.rwRegColorRefStart) this.io1[R.rwRegStatus] = R.rsReady;
    }
  }

  // ---- the KERNAL's screen editor, as far as the menu uses it
  scroll() {
    this.ram.copyWithin(0x0400, 0x0428, 0x07e8); this.ram.fill(0x20, 0x07c0, 0x07e8);
    this.ram.copyWithin(0xd800, 0xd828, 0xdbe8);
    this.row = 24; this.log.push('screen scrolled');
  }
  chrout(c) {
    if (c === 13 || c === 141) { this.col = 0; this.row++; this.rvs = false; if (this.row > 24) this.scroll(); return; }
    if (c === 147) { this.ram.fill(0x20, 0x0400, 0x07e8); this.row = this.col = 0; return; }
    if (c === 19) { this.row = this.col = 0; return; }
    if (c === 17) { if (++this.row > 24) this.scroll(); return; }
    if (c === 145) { if (this.row) this.row--; return; }
    if (c === 29) { if (++this.col === 40) { this.col = 0; if (++this.row > 24) this.scroll(); } return; }
    if (c === 157) { if (this.col) this.col--; else if (this.row) { this.row--; this.col = 39; } return; }
    if (c === 18) { this.rvs = true; return; }
    if (c === 146) { this.rvs = false; return; }
    if (c in COLOR_CODES) { this.ram[0x0286] = COLOR_CODES[c]; return; }
    if (c < 0x20 || (c >= 0x80 && c < 0xa0)) return;
    let s = c < 0x40 ? c : c < 0x60 ? c - 0x40 : c < 0x80 ? c - 0x20 : c < 0xc0 ? c - 0x40 : c < 0xff ? c - 0x80 : 0x5e;
    if (this.rvs) s |= 0x80;
    this.ram[0x0400 + this.row * 40 + this.col] = s;
    this.ram[0xd800 + this.row * 40 + this.col] = this.ram[0x0286];
    if (++this.col === 40) { this.col = 0; if (++this.row > 24) this.scroll(); }
  }

  kernal(pc) {
    const c = this.cpu;
    if (pc === 0xffd2) this.chrout(c.a);
    else if (pc === 0xfff0) {
      if (c.p & 1) { c.x = this.row; c.y = this.col; }
      else { this.row = c.x; this.col = c.y; if (this.row > 24 || this.col > 39) this.log.push(`PLOT to ${this.row},${this.col}`); }
    } else if (pc === 0xffe4) {
      if (this.keys.length) { c.a = this.keys.shift(); this.idleGets = 0; } else { c.a = 0; this.idleGets++; }
      c.p = (c.p & ~0x82) | (c.a === 0 ? 2 : 0) | (c.a & 0x80);
    } else if (pc === 0xff9f) { /* SCNKEY */ }
    else return false;
    this.ram[0xd3] = this.col; this.ram[0xd6] = this.row;
    // RTS
    const lo = this.ram[0x100 + ((c.s + 1) & 0xff)], hi = this.ram[0x100 + ((c.s + 2) & 0xff)];
    c.s = (c.s + 2) & 0xff;
    c.pc = ((lo | (hi << 8)) + 1) & 0xffff;
    return true;
  }

  // Run until the menu has asked for a key 50 times with none waiting (it is idle at a page), or it goes wrong
  run(limit = 5_000_000) {
    const c = this.cpu;
    const start = c.steps;
    while (c.steps - start < limit) {
      if (this.kernal(c.pc)) { if (this.idleGets >= 50) return 'idle'; continue; }
      if (c.pc >= 0xa000 && c.pc < 0xc000 || c.pc >= 0xe000) return `jumped to ROM at $${c.pc.toString(16)}`;
      if (c.pc < 0x0801 && c.pc >= 0x0100) return `running at $${c.pc.toString(16)}, outside the program`;
      if (c.pc >= this.end && c.pc < 0xa000) return `running at $${c.pc.toString(16)}, past the program's end $${this.end.toString(16)}`;
      try { c.step(); } catch (e) { return e.message; }
    }
    return `still busy after ${limit} steps, at $${c.pc.toString(16)}`;
  }

  start() {
    this.cpu.pc = this.sysAddress();
    this.cpu.s = 0xf6;
    return this.run();
  }
  sysAddress() {   // the SYS line's four digits
    const d = [...this.ram.slice(this.load + 5, this.load + 9)].map((x) => x - 0x30);
    return d[0] * 1000 + d[1] * 100 + d[2] * 10 + d[3];
  }
  press(k) { this.idleGets = 0; this.keys.push(typeof k === 'number' ? k : key(k)); return this.run(); }

  color(row, col) { return this.ram[0xd800 + row * 40 + col] & 15; }

  screen() {
    const rows = [];
    for (let r = 0; r < 25; r++) {
      let line = '';
      for (let col = 0; col < 40; col++) {
        const s = this.ram[0x0400 + r * 40 + col] & 0x7f;
        line += s === 0 ? '@' : s === 0x40 ? '-' : s < 27 ? String.fromCharCode(s + 0x60) : s < 0x20 ? '?' : s < 0x40 ? String.fromCharCode(s) : s < 0x5b ? String.fromCharCode(s) : s === 0x40 ? '-' : '.';
      }
      rows.push(line.replace(/\s+$/, ''));
    }
    return rows;
  }
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const [board = 'tr-plus', ...keys] = process.argv.slice(2);
  const sim = new SettingsSim({ board });
  const show = (what, result) => {
    console.log(`--- ${what}: ${result}${sim.log.length ? ` [${sim.log.join('; ')}]` : ''}`);
    sim.log = [];
    for (const [i, l] of sim.screen().entries()) console.log(String(i).padStart(2) + '|' + l);
  };
  show('start', sim.start());
  for (const k of keys) show(`key ${k}`, sim.press(k));
}
