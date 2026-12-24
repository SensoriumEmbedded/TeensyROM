// SPDX-License-Identifier: MIT
// The code the TR puts into CONFIGURE, run on a 6502 with the routines around it answered here.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { Mos6502, FLAG } from '../lib/mos6502.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const HEADER = fs.readFileSync(path.join(root, 'Source/Teensy/GEOS/TRConfigure.h'), 'utf8');
const LOAD_ADDRESS = 0x0406;
const CALLER = 0x0200;
const RTS = 0x60;

const r0 = 0x02;
const r2 = 0x06;
const r7 = 0x10;
const DRIVE_TYPE = 0x8486;
const CUR_DRIVE = 0x8489;
const RAM_EXP_SIZE = 0x88c3;
const EXIT_TURBO = 0x9004;
const PURGE_TURBO = 0x9006;
const POINT_RECORD = 0xc280;
const READ_RECORD = 0xc28c;
const STOCK_1541 = 0x3c80;
const STOCK_1581 = 0x5780;
const TR_1581 = 0x7280;
const DRIVER_SIZE = 0x0d80;
const DEVICE_NOT_PRESENT = 13;
const NO_DRIVE = 0;
const UNKNOWN = 0xff;

const VERSIONS = [
  { name: 'GEOS 64', prefix: 'Geos64', startScan: 0x0cc4, nextRomByte: 0x0cd4 },
  { name: 'GEOS 128', prefix: 'Geos128', startScan: 0x0c10, nextRomByte: 0x0c20 },
];

const array = (name) => [...HEADER.match(new RegExp(`${name}\\[\\d+\\] PROGMEM = \\{([^}]*)\\}`))[1].matchAll(/0x[0-9a-f]+/g)].map((m) => parseInt(m[0], 16));
const offset = (name) => parseInt(HEADER.match(new RegExp(`\\{ (0x[0-9a-f]+), sizeof ${name},`))[1], 16);

const COMMODORE_ROMS = {
  1541: [0xe580, '\xaa\xaaCBM DOS V2.6 154\xb1'],
  1571: [0xe580, '\xaa\xaaCBM DOS V3.0 157\xb1'],
  1581: [0xa6c0, 'COPYRIGHT CBM DOS V10 158\xb1'],
};

// drives: the ROM text each bus address answers with, as [address, text]; one that is missing does not answer
function machine({ prefix, startScan, nextRomByte }, drives = {}) {
  const ram = new Uint8Array(0x10000);
  const at = {};
  for (const run of ['Detect', 'Capture', 'Read', 'Chosen']) {
    at[run] = LOAD_ADDRESS + offset(prefix + run);
    ram.set(array(`${prefix}${run}Stock`), at[run]);
    ram.set(array(prefix + run), at[run]);
  }
  for (const stub of [startScan, nextRomByte, POINT_RECORD, READ_RECORD]) ram[stub] = RTS;
  const cpu = new Mos6502({ read: (a) => ram[a], write: (a, v) => { ram[a] = v; } });
  const loads = [];
  const asked = new Set();
  let scan = 0, record = 'current', readError = 0;
  const word = (a) => ram[a] | (ram[a + 1] << 8);
  const setZ = (value) => { cpu.p = value === 0 ? cpu.p | FLAG.Z : cpu.p & ~FLAG.Z; };
  const answer = {
    [startScan]: () => { scan = word(r0); },
    [nextRomByte]: () => {
      const rom = drives[ram[CUR_DRIVE]];
      asked.add(ram[CUR_DRIVE]);
      cpu.x = rom ? 0 : DEVICE_NOT_PRESENT;
      cpu.a = rom?.[1].charCodeAt(scan - rom[0]) || 0;
      cpu.y = 0xee;
      scan++;
    },
    [POINT_RECORD]: () => { record = cpu.a; },
    [READ_RECORD]: () => { loads.push({ record, to: word(r7), size: word(r2) }); cpu.x = readError; },
  };
  const call = (address, { a = 0, y = 0 } = {}) => {
    ram.set([0x20, address & 0xff, address >> 8], CALLER);
    Object.assign(cpu, { a, y, pc: CALLER });
    cpu.run((c) => {
      answer[c.pc]?.();
      return c.pc === CALLER + 3;
    });
    setZ(cpu.a);
    return cpu.a;
  };
  return {
    ram, at, loads, asked,
    failReads: (error) => { readError = error; },
    x: () => cpu.x,
    detect(drive) { ram[CUR_DRIVE] = drive; return call(at.Detect); },
    // The driver CONFIGURE installs for a drive, given the one its table names
    choose(drive, table = STOCK_1581) {
      ram.set([table & 0xff, table >> 8], r0);
      call(at.Chosen, { y: drive });
      return word(r0);
    },
    noteDriver(drive, type, isTR) {
      ram[CUR_DRIVE] = drive;
      ram[DRIVE_TYPE + drive] = type;
      ram.set([0x40, 0x91, isTR ? 0x40 : 0x80, 0x91], EXIT_TURBO);
      call(at.Capture);
    },
    call,
  };
}

for (const version of VERSIONS) {
  const { name } = version;

  test(`${name}: the TR's drive is a 1581 without asking the bus, and every other drive is asked`, () => {
    const m = machine(version, { 8: COMMODORE_ROMS[1541], 9: COMMODORE_ROMS[1581], 10: COMMODORE_ROMS[1571], 11: COMMODORE_ROMS[1541] });
    assert.equal(m.detect(8), 3);
    assert.equal(m.asked.size, 0);
    assert.equal(m.detect(9), 3);
    assert.equal(m.detect(10), 2);
    assert.equal(m.detect(11), 1);
  });

  test(`${name}: a drive that is absent or is no 1541, 1571 or 1581 is told apart`, () => {
    const m = machine(version, {
      9: [0xe580, 'SD DRIVE'],
      10: [0xe580, '1551 1561 151 15 1521'],
      11: [0xe580, 'JUMP 1571 '],
    });
    assert.equal(m.detect(9), UNKNOWN);
    assert.equal(m.detect(10), UNKNOWN);
    assert.equal(m.detect(11), 2, 'a ROM that does not mark its last character');
    assert.equal(machine(version).detect(9), NO_DRIVE);
  });

  test(`${name}: the TR's driver is loaded after the one CONFIGURE asked for, unless that failed`, () => {
    const m = machine(version);
    m.ram.set([DRIVER_SIZE & 0xff, DRIVER_SIZE >> 8], r2);
    m.ram.set([STOCK_1541 & 0xff, STOCK_1541 >> 8], r7);
    m.call(m.at.Read);
    assert.deepEqual(m.loads, [
      { record: 'current', to: STOCK_1541, size: DRIVER_SIZE },
      { record: 6, to: TR_1581, size: DRIVER_SIZE },
    ]);
    m.loads.length = 0;
    m.failReads(33);
    m.call(m.at.Read);
    assert.equal(m.loads.length, 1);
    assert.equal(m.x(), 33);
  });

  test(`${name}: only the TR's drive gets the TR's driver`, () => {
    const m = machine(version);
    m.ram[RAM_EXP_SIZE] = 8;
    assert.equal(m.choose(8), TR_1581);
    for (const drive of [9, 10, 11]) assert.equal(m.choose(drive), STOCK_1581, `drive ${drive}`);
    assert.equal(m.choose(8, STOCK_1541), STOCK_1541);
  });

  test(`${name}: without an REU the drive in use decides, whichever drive's place is filled`, () => {
    const m = machine(version);
    m.ram[CUR_DRIVE] = 8;
    assert.equal(m.choose(9), TR_1581);
    m.ram[CUR_DRIVE] = 9;
    assert.equal(m.choose(8), STOCK_1581);
  });

  test(`${name}: without an REU a drive parked while CONFIGURE waits for a new one keeps its driver`, () => {
    const m = machine(version);
    m.ram[CUR_DRIVE] = 10;
    assert.equal(m.choose(9), TR_1581, 'drive 8, parked at 10');
    m.ram[CUR_DRIVE] = 11;
    assert.equal(m.choose(8), STOCK_1581, 'drive 9, parked at 11');
  });

  test(`${name}: a TR drive swapped with a RAM drive C is followed`, () => {
    const m = machine(version);
    m.ram[RAM_EXP_SIZE] = 8;
    m.noteDriver(9, 0x81, true);
    assert.equal(m.choose(8), TR_1581, 'a RAM drive B says nothing about drive A');
    m.noteDriver(8, 0x81, true);
    assert.equal(m.choose(10), TR_1581);
    assert.equal(m.choose(8), STOCK_1581);
  });

  test(`${name}: a TR drive that CONFIGURE moved to another letter is followed`, () => {
    const m = machine(version);
    m.ram[RAM_EXP_SIZE] = 8;
    m.noteDriver(9, 3, false);
    m.noteDriver(10, 0x81, true);
    assert.equal(m.choose(8), TR_1581, 'neither a stock 1581 nor a RAM drive moves it');
    m.noteDriver(9, 3, true);
    assert.equal(m.choose(9), TR_1581);
    m.noteDriver(8, 3, false);
    assert.equal(m.choose(8), STOCK_1581);
    assert.equal(m.detect(9), 3);
  });
}
