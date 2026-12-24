// SPDX-License-Identifier: MIT
// GDOS64 itself is not in the repo, so these build small stand-ins with the bytes the tool looks for.
import test from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

import { addMouseDriver, iniFor, letGeoDeskSeeTheButtonGoUp, startProgram } from './lib/gdos-files.mjs';
import { ENTRY, GeosDisk, SECTOR_DATA, d81, paddedName } from './lib/geos-disk.mjs';
import { REU_SIZE, keepOnlyTheReuDisk, reuWithDisk } from './lib/reu-image.mjs';
import { readSetupArchive } from './lib/setup-archive.mjs';
import { startOnceInVice } from './lib/vice.mjs';
import { commandExists } from '../lib/toolchain.mjs';
import { Mos6502 } from '../lib/mos6502.mjs';

const here = import.meta.dirname;
const driver = fs.readFileSync(path.join(here, 'trmouse-gdos.bin'));
const KEY = 0xca;
const MARKER = 0xfe;
const CALL = 0x200;

function cvtOf(name, data) {
  const head = Buffer.alloc(SECTOR_DATA);
  head[0] = 0x82;
  paddedName(name).copy(head, ENTRY.name);
  head.write('PRG formatted GEOS file V1.0', 30);
  return Buffer.concat([head, Buffer.alloc(SECTOR_DATA, 0x11), data]);
}

function releaseDisk(cvts) {
  const list = Buffer.alloc(3 + 32 * cvts.length);
  list[0] = MARKER;
  const packed = [];
  cvts.forEach((cvt, i) => {
    const blocks = Math.ceil(cvt.length / SECTOR_DATA);
    list[3 + 32 * i + 1] = cvt.length - (blocks - 1) * SECTOR_DATA + 1;
    list.writeUInt16LE(blocks, 3 + 32 * i + 30);
    const whole = Buffer.concat([cvt], blocks * SECTOR_DATA);
    for (let at = 0; at < whole.length;) {
      let run = 1;
      while (run < 256 && whole[at + run] === whole[at]) run++;
      packed.push(...(run > 3 ? [MARKER, whole[at], run & 0xff] : [...whole.subarray(at, at + run)]));
      at += run;
    }
  });
  const entry = Buffer.alloc(30);
  entry.set([0x83]);
  entry[ENTRY.structure] = 1;
  paddedName('SetupGDOS64').copy(entry, ENTRY.name);
  const disk = GeosDisk.format(d81(), 'RELEASE');
  disk.add({ entry, info: Buffer.alloc(SECTOR_DATA), records: [Buffer.from('loader'), list, Buffer.from(packed.map((b) => b ^ KEY))] });
  return disk.image;
}

test('the setup archive gives each file at its own length', () => {
  const contents = { GD: Buffer.from('the first'), 'GD.BOOT': Buffer.concat([Buffer.alloc(700, 5), Buffer.from([1, 2, 3])]) };
  const files = readSetupArchive(releaseDisk(Object.entries(contents).map(([name, data]) => cvtOf(name, data))));
  assert.deepEqual([...files.keys()], Object.keys(contents));
  for (const [name, data] of Object.entries(contents)) assert.deepEqual(files.get(name).data, data);
});

test('a disk that is not a GDOS64 release is refused', () => {
  assert.throws(() => readSetupArchive(Buffer.alloc(1000)), /not a D81 image/);
  assert.throws(() => readSetupArchive(GeosDisk.format(d81(), 'OTHER').image), /no Setup program/);
});

test('a release that packs its files another way is refused', () => {
  assert.throws(() => readSetupArchive(releaseDisk([Buffer.alloc(3 * SECTOR_DATA, 1)])), /packs its files another way/);
});

test('a refused release leaves no temporary folder behind', () => {
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'gdos64-test-'));
  const driverOfAnotherVersion = cvtOf('MicroMysX0', Buffer.alloc(300));
  const release = path.join(temp, 'release.d81');
  fs.writeFileSync(release, releaseDisk([driverOfAnotherVersion]));
  const ran = spawnSync(process.execPath, [path.join(here, 'make-starter.mjs'), release, '--out', path.join(temp, 'out')],
    { encoding: 'utf8', env: { ...process.env, TMPDIR: temp, TEMP: temp, TMP: temp } });
  assert.equal(ran.status, 1);
  assert.match(ran.stderr, /MicroMysX0 is not as GDOS64 1\.03 has it/);
  assert.deepEqual(fs.readdirSync(temp), ['release.d81']);
  fs.rmSync(temp, { recursive: true, force: true });
});

test('a VICE that is missing, or that stops before its cycle limit, is an error', () => {
  assert.throws(() => startOnceInVice(path.join(here, 'no-such-x64sc'), 'a.d81', 'a.reu'), /could not run VICE/);
  assert.throws(() => startOnceInVice(process.execPath, 'a.d81', 'a.reu'), /VICE stopped early/);
});

function stockDriverFile() {
  const entry = Buffer.alloc(30);
  paddedName('MicroMysX0').copy(entry, ENTRY.name);
  const info = Buffer.alloc(SECTOR_DATA);
  info.writeUInt16LE(0xfe80, 0x45);
  return { entry, info, data: Buffer.alloc(300) };
}

test('the TR mouse driver is added beside the stock one', () => {
  const files = new Map([['MicroMysX0', stockDriverFile()]]);
  addMouseDriver(files, driver);
  const added = files.get('TR USB Mouse');
  assert.deepEqual(added.data, driver);
  assert.equal(added.info.readUInt16LE(0x47), 0xfe80 + driver.length);
  assert.deepEqual(files.get('MicroMysX0'), stockDriverFile());
  assert.throws(() => addMouseDriver(files, Buffer.alloc(0x17b)), /over the 378/);
  files.get('MicroMysX0').info.writeUInt16LE(0x4000, 0x45);
  assert.throws(() => addMouseDriver(files, driver), /MicroMysX0 is not as/);
});

const stockIni = () => {
  const data = Buffer.alloc(508);
  data.set([0x07, 0xc0]);
  data[299] = 0x2a;
  return { entry: Buffer.alloc(30), data };
};

test('GD.INI gets the drives, the TR mouse and its wheel', () => {
  const stock = stockIni();
  const { data } = iniFor(stock, [0xa4, 0, 0, 0]);
  assert.deepEqual([...data.subarray(7, 11)], [0xa4, 0, 0, 0]);
  assert.equal(data.subarray(184, 201).toString(), 'TR USB Mouse\0\0\0\0\0');
  assert.equal(data[299], 0xaa);
  assert.deepEqual(stock, stockIni(), 'the one GDOS64 made is left as it was');
});

test('a GD.INI of another version is refused', () => {
  for (const at of [0, 1, 184, 299]) {
    const stock = stockIni();
    stock.data[at] ^= 1;
    assert.throws(() => iniFor(stock, [0, 0, 0, 0]), /GD\.INI is not as/, `byte ${at}`);
  }
});

// "jmp start", the five setup bytes, and a start that keeps the device number it finds
function fbootFiles(setup) {
  const START = 0x0820, KEEP_DEVICE = [0xa5, 0xba, 0x8d, 0x00, 0x03, 0x60];
  const head = Buffer.concat([Buffer.from([0x01, 0x08]), Buffer.alloc(12), Buffer.from([0x4c, START & 0xff, START >> 8])]);
  return new Map([['GD.FBOOT', { data: Buffer.concat([head, Buffer.from(setup), Buffer.alloc(START - 0x0801 + 2 - 22), Buffer.from(KEEP_DEVICE)]) }]]);
}

test('the start program looks in the REU, and starts with drive 8 whatever was used last', () => {
  const prg = startProgram(fbootFiles([0, 0, 0, 0, 0]));
  assert.deepEqual([...prg.subarray(17, 22)], [8, 0x40, 0x40, 0, 0]);
  const ram = new Uint8Array(0x10000);
  ram.set(prg.subarray(2), 0x0801);
  ram.set([0x20, 0x0d, 0x08], CALL);
  ram[0xba] = 1;
  const cpu = new Mos6502({ read: (a) => ram[a], write: (a, v) => (ram[a] = v) });
  cpu.pc = CALL;
  cpu.run((c) => c.pc === CALL + 3);
  assert.equal(ram[0x300], 8);
});

test('a start program that is not GDOS64 1.03\'s is refused', () => {
  assert.throws(() => startProgram(fbootFiles([0, 1, 0, 0, 0])), /GD\.FBOOT is not as/);
});

test('the REU disk becomes drive A, and the 1581 is gone', () => {
  const reu = reuWithDisk(Buffer.from('disk'));
  assert.equal(reu.length, REU_SIZE);
  assert.equal(reu.subarray(4 * 1024 * 1024).subarray(0, 4).toString(), 'disk');
  reu.fill(1, 0x8300, 0x9080).fill(2, 0x9080, 0x9e00);
  reu.set([3, 0xa4, 0, 0], 0x798e);
  reu.set([0, 64, 0, 0], 0x7dc7);
  assert.throws(() => keepOnlyTheReuDisk(Buffer.from(reu)), /did not load the TR mouse driver/);
  reu.write('TR USB Mouse\0', 0x100);
  keepOnlyTheReuDisk(reu);
  assert.ok(reu.subarray(0x8300, 0x9080).every((b) => b === 2));
  assert.deepEqual([...reu.subarray(0x798e, 0x7992)], [0xa4, 0, 0, 0]);
  assert.deepEqual([...reu.subarray(0x7dc7, 0x7dcb)], [64, 0, 0, 0]);
  assert.throws(() => keepOnlyTheReuDisk(reu), /did not find its disk/);
});

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const acme = process.env.ACME ?? 'acme';
const skip = !commandExists('acme') && !process.env.ACME && !inCi && 'acme is not on PATH';

test('the committed mouse driver matches its source', { skip }, () => {
  const built = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'trmouse-gdos-')), 'trmouse.bin');
  const ran = spawnSync(acme, ['-f', 'plain', '-o', built, path.join(here, 'trmouse-gdos.asm')], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  assert.deepEqual(fs.readFileSync(built), driver, 'rerun acme -f plain -o tools/gdos64/trmouse-gdos.bin tools/gdos64/trmouse-gdos.asm');
});

const PORT_DDR = 0xdc03;
const LINES = { up: 0x04, down: 0x08, left: 0x10, right: 0x01, middle: 0x02 };
const TR_MOUSE = 0xdf30;
const REG = { x: 0, y: 1, buttons: 2, wheel: 6 };
const BUTTONS_ALWAYS = 0x80;

function runFrames(machine, count) {
  return Array.from({ length: count }, () => {
    machine.cpu.pc = CALL;
    machine.cpu.run((cpu) => cpu.pc === CALL + 3);
    return machine.ddr;
  });
}

// GDOS64 with the driver loaded, and the TR's mouse registers among the REU's unused ones
function mouseMachine() {
  const ram = new Uint8Array(0x10000);
  const page = new Uint8Array(8);
  const machine = { ram, page, ddr: 0 };
  page.set([0, 0, BUTTONS_ALWAYS, ...Buffer.from('TRM')]);
  ram.set(driver, 0xfe80);
  ram.set([0x20, 0x86, 0xfe], CALL);
  ram[0x30] = 0x80;
  ram[0x3a] = ram[0x3c] = 100;
  machine.cpu = new Mos6502({
    read(address) {
      if (address >> 8 !== TR_MOUSE >> 8) return ram[address];
      const register = address - TR_MOUSE;
      const value = page[register] ?? 0xff;
      if ([REG.x, REG.y, REG.wheel].includes(register)) page[register] = 0;
      return value;
    },
    write(address, value) {
      if (address === PORT_DDR) machine.ddr = value;
      else if (address >> 8 === TR_MOUSE >> 8) throw new Error('the driver wrote to the REU\'s registers');
      else ram[address] = value;
    },
  });
  runFrames(machine, 2);
  return machine;
}

const pulses = (frames, line) => frames.filter((ddr, i) => ddr & line && !(frames[i - 1] & line)).length;

test('each wheel notch pulls the port\'s line once, and lets it go', () => {
  for (const [notches, line, other] of [[1, LINES.up, LINES.down], [3, LINES.up, LINES.down], [-2, LINES.down, LINES.up]]) {
    const machine = mouseMachine();
    machine.page[REG.wheel] = notches & 0xff;
    const frames = runFrames(machine, 30);
    assert.equal(pulses(frames, line), Math.abs(notches), `${notches} notches`);
    assert.equal(pulses(frames, other), 0);
    assert.equal(frames.at(-1), 0);
  }
});

test('a fast roll stops soon after the wheel does', () => {
  for (const [notches, line] of [[127, LINES.up], [-128, LINES.down]]) {
    const machine = mouseMachine();
    machine.page[REG.wheel] = notches & 0xff;
    assert.equal(pulses(runFrames(machine, 60), line), 4);
  }
});

test('with no TR mouse the driver changes nothing', () => {
  const machine = mouseMachine();
  machine.page.fill(0xff);
  const before = Buffer.from(machine.ram);
  assert.deepEqual(runFrames(machine, 3), [0, 0, 0]);
  const STACK = 1;
  assert.deepEqual([...before.keys()].filter((a) => before[a] !== machine.ram[a] && a >> 8 !== STACK), []);
});

test('a button changes mouseData once when it goes down and once when it comes up', () => {
  const MOUSE_DATA = 0x8505, PRESS_FLAG = 0x39, MOUSE_BIT = 0x20;
  const machine = mouseMachine();
  for (const [buttons, up] of [[1, false], [0, true]]) {
    machine.ram[PRESS_FLAG] = 0;
    machine.page[REG.buttons] = BUTTONS_ALWAYS | buttons;
    runFrames(machine, 1);
    assert.equal(Boolean(machine.ram[MOUSE_DATA] & 0x80), up);
    assert.equal(machine.ram[PRESS_FLAG] & MOUSE_BIT, MOUSE_BIT);
    machine.ram[PRESS_FLAG] = 0;
    runFrames(machine, 1);
    assert.equal(machine.ram[PRESS_FLAG] & MOUSE_BIT, 0, 'no change, no flag');
  }
});

test('the pointer moves by the registers\' count', () => {
  const machine = mouseMachine();
  machine.page[REG.x] = 12;
  machine.page[REG.y] = -8 & 0xff;
  const [x, y] = [machine.ram[0x3a], machine.ram[0x3c]];
  runFrames(machine, 2);
  assert.deepEqual([machine.ram[0x3a] - x, machine.ram[0x3c] - y], [12, -8]);
});

const POINTER = { on: 0x30, x: 0x3a, y: 0x3c };
const INPUT_DATA = 0x8506;
const at16 = (ram, address) => ram[address] | ram[address + 1] << 8;

test('movement past an edge stays past it, for the kernal to clamp', () => {
  for (const [y, move, expected] of [[200, 60, 227], [200, 127, 227], [100, 127, 227], [5, -20, 255], [5, -5, 0]]) {
    const machine = mouseMachine();
    machine.ram[POINTER.y] = y;
    machine.page[REG.y] = move & 0xff;
    runFrames(machine, 1);
    assert.equal(machine.ram[POINTER.y], expected, `${y} and ${move}`);
  }
  for (const [x, move, expected] of [[250, 10, 260], [260, -10, 250], [5, -10, 0xfffb]]) {
    const machine = mouseMachine();
    machine.ram.set([x & 0xff, x >> 8], POINTER.x);
    machine.page[REG.x] = move & 0xff;
    runFrames(machine, 1);
    assert.equal(at16(machine.ram, POINTER.x), expected, `${x} and ${move}`);
  }
});

test('inputData gives the direction as a joystick would', () => {
  const directions = [[1, 0, 0], [1, -1, 1], [0, -1, 2], [-1, -1, 3], [-1, 0, 4], [-1, 1, 5], [0, 1, 6], [1, 1, 7], [0, 0, 0xff]];
  for (const [x, y, direction] of directions) {
    const machine = mouseMachine();
    machine.page[REG.x] = x & 0xff;
    machine.page[REG.y] = y & 0xff;
    runFrames(machine, 1);
    assert.equal(machine.ram[INPUT_DATA], direction, `${x},${y}`);
  }
});

test('each button pulls its own port line and gives inputData its own flag', () => {
  const BUTTONS = [[0, 0, 0], [1, LINES.left, 0x80], [2, LINES.right, 0x40], [4, LINES.middle, 0x20], [3, LINES.left | LINES.right, 0x80]];
  for (const [buttons, lines, flag] of BUTTONS) {
    const machine = mouseMachine();
    machine.page[REG.buttons] = BUTTONS_ALWAYS | buttons;
    assert.deepEqual(runFrames(machine, 1), [lines]);
    assert.equal(machine.ram[INPUT_DATA + 1], flag);
  }
});

test('with the pointer off, movement is dropped and the buttons still reach the port', () => {
  const machine = mouseMachine();
  machine.ram[POINTER.on] = 0;
  machine.page.set([12, 12, BUTTONS_ALWAYS | 1]);
  assert.deepEqual(runFrames(machine, 1), [LINES.left]);
  machine.ram[POINTER.on] = 0x80;
  runFrames(machine, 1);
  assert.deepEqual([machine.ram[POINTER.x], machine.ram[POINTER.y]], [100, 100]);
});

// GeoDesk's own long-press test, entered with the button down
test('GeoDesk\'s long press: carry set when held, clear when the button comes up in time', () => {
  const stock = Buffer.from(
    '0878a50148a9358501a9ff8d02dca0008c03dc8d00dca00f2c11d010fb2c11d030fbad01dc2910d00688d0eca0ff2ca0006885012898f00238601860', 'hex');
  const files = new Map([['GEODESK', { records: [Buffer.from('other'), Buffer.concat([Buffer.from([1, 2]), stock, Buffer.from([3])]), undefined] }]]);
  letGeoDeskSeeTheButtonGoUp(files);
  const patched = files.get('GEODESK').records[1];
  assert.equal(patched.length, stock.length + 3);
  assert.deepEqual([patched[0], patched[1], patched.at(-1)], [1, 2, 3]);

  const MOUSE_DATA = 0x8505, TIMER = 0x8515, KEPT = 77;
  for (const [releasedAfter, held] of [[Infinity, true], [5, false]]) {
    const ram = new Uint8Array(0x10000);
    ram.set(patched.subarray(2), 0x1000);
    ram.set([0x20, 0x00, 0x10], CALL);
    ram[TIMER] = KEPT;
    let frames = 0, steps = 0;
    const cpu = new Mos6502({ read: (a) => ram[a], write: (a, v) => (ram[a] = v) });
    cpu.pc = CALL;
    cpu.run((c) => {
      if (++steps % 100 === 0 && ram[TIMER]) {
        ram[TIMER]--;
        if (++frames >= releasedAfter) ram[MOUSE_DATA] = 0x80;
      }
      return c.pc === CALL + 3;
    });
    assert.equal(Boolean(cpu.p & 1), held);
    assert.equal(ram[TIMER], KEPT, 'the timer it borrows is put back');
  }
  assert.throws(() => letGeoDeskSeeTheButtonGoUp(files), /GEODESK is not as/);
});
