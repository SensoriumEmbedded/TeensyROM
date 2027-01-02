// SPDX-License-Identifier: MIT
// The firmware's GEOS 64 boot PRG and CONFIGURE handling, run on synthetic D81 boot disks.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { Mos6502 } from '../../../tools/lib/mos6502.mjs';
import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const HARNESS_SOURCE = path.join(FIRMWARE_ROOT, 'tests/geos_boot_harness.c');
const DRIVER_HEADER = path.join(FIRMWARE_ROOT, 'GEOS/TRDriver.h');
const DRIVER128_HEADER = path.join(FIRMWARE_ROOT, 'GEOS/TRDriver128.h');
const BOOT_ROM_HEADER = path.join(FIRMWARE_ROOT, 'GEOS/Geos128Boot.h');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const missingTool = ['cc', 'c++'].find((tool) => !commandExists(tool));
const skip = missingTool && !inCi && `${missingTool} is not on PATH`;

const SECTOR = 256;
const SECTORS_PER_TRACK = 40;
const TRACKS = 80;
const DIR_TRACK = 40;
const FIRST_DIR_SECTOR = 3;
const FIRST_FILE_TRACK = 1;
const DIR_SLOT = 32;
const SLOT_TYPE = 2;
const SLOT_FIRST = 3;
const SLOT_NAME = 5;
const SLOT_STRUCTURE = 23;
const VLIR = 1;
const SLOT_GEOS_TYPE = 24;
const PAD = 0xa0;
const USR_CLOSED = 0x83;
const POWER_CUT = 3;
const AUTO_EXEC = 14;
const SYSTEM_FILE = 4;

const DRIVER_AREA = 0x9000;
const DRIVER_SIZE = 0xd80;
const TURBO_START = 0x9100;
const READ_BLOCK = 0x9400;
const TYPE_BYTE = 0x4e;
const JUMP_SLOTS = 0x30;
const JUMP_COUNT = 10;
const LOAD_ADDRESS = 0x2c98;
const DRIVER_AT_IN_BODY = 0x4400;
const BODY_SIZE = 0x6000;
const BASIC_START = 0x0801;

const arrayIn = (file) => (name) => [...fs.readFileSync(file, 'utf8').match(new RegExp(`${name}\\[\\d+\\] PROGMEM = \\{([^}]*)\\}`))[1].matchAll(/0x[0-9a-f]+/g)].map((m) => parseInt(m[0], 16));
const arrayOf = arrayIn(DRIVER_HEADER);
const CODE = arrayOf('TRDriverCode');
const RELOCATIONS = arrayOf('TRDriverRelocations');
const ENTRIES = arrayOf('TRDriverEntries');
const ENTRIES_128 = arrayIn(DRIVER128_HEADER)('TRDriver128Entries');
const BOOT_ROML = arrayIn(BOOT_ROM_HEADER)('Geos128BootRoml');
const BOOT_VECTORS = arrayIn(BOOT_ROM_HEADER)('Geos128BootVectors');
const BOOT_PAGE_AT = arrayIn(BOOT_ROM_HEADER)('Geos128BootPageAt');
const REGS_BESIDE_GEORAM = 0xdf;
const REGS_BESIDE_REU = 0xde;
const BOOT_CHIP = 0x2000;
const BOOT_PARAMS = 0x21;

const offsetOf = (track, sector) => ((track - 1) * SECTORS_PER_TRACK + sector) * SECTOR;

function stockDriver() {
  const driver = Buffer.alloc(DRIVER_SIZE, 0xea);
  const vectors = [TURBO_START, 0x9140, 0x9180, 0x91c0, 0x9200, 0x9240, 0x9280, READ_BLOCK, 0x9500, 0x9540];
  for (let i = 0; i < 24; i++) driver.writeUInt16LE(vectors[i] ?? 0x9600 + i, 2 * i);
  for (let i = 0; i < JUMP_COUNT; i++) {
    driver[JUMP_SLOTS + 3 * i] = 0x4c;
    driver.writeUInt16LE(0x9700 + i, JUMP_SLOTS + 3 * i + 1);
  }
  driver[TYPE_BYTE] = 3;
  return driver;
}

// GEOS 128's 1581 driver keeps NewDisk after ReadBlock, outside the run the TR driver takes
const NEW_DISK_128 = 0x9480;
function stockDriver128() {
  const driver = stockDriver();
  driver.writeUInt16LE(NEW_DISK_128, 2 * 6);
  return driver;
}

const START_AT_IN_BODY = 0x1000;
const START_DATE = [0xa9, 0x17, 0x8d, 0x18, 0x85, 0xa9, 0x03, 0x8d, 0x17, 0x85, 0xa9, 0x5c, 0x8d, 0x16, 0x85];
const START_CLOCK = [0xad, 0x0f, 0xdc, 0x29, 0x7f, 0x8d, 0x0f, 0xdc, 0xa9, 0x81, 0x8d, 0x0b, 0xdc, 0xa9, 0x00, 0x8d, 0x0a, 0xdc, 0x8d, 0x09, 0xdc, 0x8d, 0x08, 0xdc];
const START_UP = [...START_DATE, ...START_CLOCK];
const CLOCK_AT = START_DATE.length;

const CRB = 0xdc0f;
const ALARM_SELECT = 0x80;
const TOD_TENTHS = 0xdc08;
const TOD_HOURS = 0xdc0b;
const PM = 0x80;
const UNKNOWN_INDEX = 0x5a;

// Runs the start-up clock code the way a 6526 takes it: writes go to the alarm while CRB selects it, and writing
// hour 12 flips AM/PM. Returns the TOD registers it sets, tenths first; CRB and other stores land in memory.
function runClock(code, memory = {}, crb = ALARM_SELECT) {
  let a = 0;
  let x = UNKNOWN_INDEX;
  let y = UNKNOWN_INDEX;
  const tod = [];
  const write = (address, value) => {
    if (address === CRB) memory[CRB] = crb = value;
    else if (address < TOD_TENTHS || address > TOD_HOURS) memory[address] = value;
    else if (crb & ALARM_SELECT) assert.fail(`$${address.toString(16)} written while CRB selects the alarm`);
    else if (address === TOD_TENTHS) tod[0] = value & 0x0f;
    else tod[address - TOD_TENTHS] = address === TOD_HOURS && (value & 0x1f) === 0x12 ? value ^ PM : value;
  };
  for (let pc = 0; pc < code.length; ) {
    const op = code[pc];
    const word = code[pc + 1] | (code[pc + 2] << 8);
    if (op === 0xa9) (a = code[pc + 1]), (pc += 2);
    else if (op === 0x29) (a &= code[pc + 1]), (pc += 2);
    else if (op === 0xad && word === CRB) (a = crb), (pc += 3);
    else if (op === 0x8d) write(word, a), (pc += 3);
    else if (op === 0xea) pc += 1;
    else if (op === 0xa2) (x = code[pc + 1]), (pc += 2);
    else if (op === 0xa0) (y = code[pc + 1]), (pc += 2);
    else if (op === 0x84) write(code[pc + 1], y), (pc += 2);
    else if (op === 0x85) write(code[pc + 1], a), (pc += 2);
    else if (op === 0x9d) write(word + x, a), (pc += 3);
    else if (op === 0xca) (x = (x - 1) & 0xff), (pc += 1);
    else if (op === 0x10) pc += 2 + (x & 0x80 ? 0 : code.readInt8(pc + 1));
    else assert.fail(`unexpected opcode $${op.toString(16)}`);
  }
  return tod;
}

const GEOS64 = { load: LOAD_ADDRESS, driverAt: DRIVER_AT_IN_BODY, startUpAt: START_AT_IN_BODY };

function bootFile(driver = stockDriver(), startUp = [], layout = GEOS64) {
  const size = layout.size ?? BODY_SIZE;
  const body = Buffer.alloc(size);
  for (let i = 0; i < size; i++) body[i] = (i * 31 + 7) & 0xff;
  driver.copy(body, layout.driverAt);
  Buffer.from(startUp).copy(body, layout.startUpAt);
  if (layout.resetKey) Buffer.from(layout.resetKey.bytes).copy(body, layout.resetKey.at);
  const file = Buffer.alloc(2 + size);
  file.writeUInt16LE(layout.load, 0);
  body.copy(file, 2);
  return { file, body };
}

const BAM_ENTRY = 6;
const TRACKS_PER_SIDE = TRACKS / 2;
const bamEntry = (track) => offsetOf(DIR_TRACK, 1 + Math.floor((track - 1) / TRACKS_PER_SIDE)) + 0x10 + BAM_ENTRY * ((track - 1) % TRACKS_PER_SIDE);

class Disk {
  constructor() {
    this.image = Buffer.alloc(TRACKS * SECTORS_PER_TRACK * SECTOR);
    this.nextSector = 0;
    this.slots = [];
    const header = offsetOf(DIR_TRACK, 0);
    this.image[header] = DIR_TRACK;
    this.image[header + 1] = FIRST_DIR_SECTOR;
    this.slotsPerSector = SECTOR / DIR_SLOT;
    this.image[offsetOf(DIR_TRACK, FIRST_DIR_SECTOR) + 1] = 0xff;
    for (let track = 1; track <= TRACKS; track++) {
      if (track !== DIR_TRACK) this.image.fill(0xff, bamEntry(track), bamEntry(track) + BAM_ENTRY).writeUInt8(SECTORS_PER_TRACK, bamEntry(track));
    }
  }

  allocate(track, sector) {
    this.image[bamEntry(track)]--;
    this.image[bamEntry(track) + 1 + (sector >> 3)] &= ~(1 << (sector & 7));
  }

  addFile(name, data, geosType = 0) {
    return this.addSlot(name, this.writeChain(data), geosType);
  }

  // A VLIR file: an index block naming each record's chain
  addVlir(name, records, geosType = 0) {
    const index = Buffer.alloc(SECTOR - 2);
    records.forEach((data, i) => {
      const first = this.writeChain(data);
      index[2 * i] = first.track;
      index[2 * i + 1] = first.sector;
    });
    const slot = this.addSlot(name, this.writeChain(index), geosType);
    this.image[slot + SLOT_STRUCTURE] = VLIR;
    return slot;
  }

  // The image offsets of a record's sectors, along its chain from the index block
  recordSectors(slot, i, image = this.image) {
    const index = offsetOf(image[slot + SLOT_FIRST], image[slot + SLOT_FIRST + 1]);
    const sectors = [offsetOf(image[index + 2 + 2 * i], image[index + 3 + 2 * i])];
    for (let at = sectors[0]; image[at]; sectors.push(at)) at = offsetOf(image[at], image[at + 1]);
    return sectors;
  }

  record(slot, i, image = this.image) {
    return Buffer.concat(this.recordSectors(slot, i, image).map((at) => image.subarray(at + 2, image[at] ? at + SECTOR : at + image[at + 1] + 1)));
  }

  writeChain(data) {
    const sectors = [];
    for (let at = 0; at < data.length || !sectors.length; at += SECTOR - 2) sectors.push(this.nextSector++);
    sectors.forEach((n, i) => {
      const track = FIRST_FILE_TRACK + Math.floor(n / SECTORS_PER_TRACK);
      const o = offsetOf(track, n % SECTORS_PER_TRACK);
      const chunk = data.subarray(i * (SECTOR - 2), (i + 1) * (SECTOR - 2));
      const last = i === sectors.length - 1;
      const next = sectors[i + 1];
      this.image[o] = last ? 0 : FIRST_FILE_TRACK + Math.floor(next / SECTORS_PER_TRACK);
      this.image[o + 1] = last ? chunk.length + 1 : next % SECTORS_PER_TRACK;
      chunk.copy(this.image, o + 2);
      this.allocate(track, n % SECTORS_PER_TRACK);
    });
    return { track: FIRST_FILE_TRACK + Math.floor(sectors[0] / SECTORS_PER_TRACK), sector: sectors[0] % SECTORS_PER_TRACK };
  }

  addSlot(name, first, geosType) {
    assert.ok(this.slots.length < this.slotsPerSector, 'the directory has one sector');
    const slot = offsetOf(DIR_TRACK, FIRST_DIR_SECTOR) + this.slots.length * DIR_SLOT;
    this.image[slot + SLOT_TYPE] = USR_CLOSED;
    this.image[slot + SLOT_FIRST] = first.track;
    this.image[slot + SLOT_FIRST + 1] = first.sector;
    this.image.fill(PAD, slot + SLOT_NAME, slot + SLOT_NAME + 16);
    this.image.write(name, slot + SLOT_NAME, 'latin1');
    this.image[slot + SLOT_GEOS_TYPE] = geosType;
    this.slots.push(slot);
    return slot;
  }
}

function run(args, env = {}) {
  const r = spawnSync(args[0], args.slice(1), { encoding: 'utf8', env: { ...process.env, ...env } });
  return { status: r.status, out: r.stdout, err: r.stderr };
}

function withHarness(body) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'geos-boot-'));
  try {
    const built = run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-o', path.join(dir, 'harness'), HARNESS_SOURCE]);
    assert.equal(built.status, 0, built.err);
    const asCpp = run(['c++', '-x', 'c++', '-std=gnu++17', '-Wall', '-Werror', '-fsyntax-only', HARNESS_SOURCE]);
    assert.equal(asCpp.status, 0, asCpp.err);
    const launch = (disk, time = [], version = '64', env = {}) => {
      fs.writeFileSync(path.join(dir, 'in.d81'), disk.image);
      const r = run([path.join(dir, 'harness'), version, path.join(dir, 'in.d81'), path.join(dir, 'out.prg'), path.join(dir, 'out.d81'), ...time.map(String)], env);
      const out = r.status === 0 ? fs.readFileSync(path.join(dir, 'out.prg')) : null;
      const image = r.status === 0 || r.status === POWER_CUT ? fs.readFileSync(path.join(dir, 'out.d81')) : null;
      const boot = r.out.match(/ boot=(\d+),(\d+)/);
      if (!boot) return { ...r, prg: out, image };
      const [at, size] = [Number(boot[1]), Number(boot[2])];
      assert.equal(at + size, out.length, 'the boot image ends the output');
      // the boot file as the disk holds it, load address first, and the ROM in front of it
      return { ...r, prg: out.subarray(at - 2), rom: out.subarray(0, at - 2), boot: out.subarray(at), image };
    };
    body(launch, dir);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
}

function standardDisk(driver, startUp = []) {
  const disk = new Disk();
  disk.addFile('GEOS', Buffer.from([1, 8, 0]));
  disk.addFile('GEOBOOT', bootFile(driver, startUp).file);
  return disk;
}

// GEOBOOT128 as the stock GEOS 128 2.0 disk has it: loaded at $2B19, the 1581 driver staged at $7000 with the
// reset key just below it, and the clock and date set in one run at $2C24
const GEOS128_LOAD = 0x2b19;
const RESET_KEY = [0x43, 0x42, 0x4d, 0xe4, 0x03];
const START_UP_128 = [
  0xa9, 0x00, 0x8d, 0xc5, 0x88, ...START_CLOCK,
  0xa9, 0x5c, 0x8d, 0x16, 0x85, 0xa9, 0x03, 0x8d, 0x17, 0x85, 0xa9, 0x17, 0x8d, 0x18, 0x85,
];
const geos128Layout = (load = GEOS128_LOAD, size = BODY_SIZE) => ({
  load,
  size,
  driverAt: 0x7000 - load,
  startUpAt: 0x2c24 - load,
  resetKey: { at: 0x6ff5 - load, bytes: RESET_KEY },
});
const GEOS128 = geos128Layout();
const DATE = { 0x8516: 26, 0x8517: 10, 0x8518: 21 };

function geos128Disk(startUp = START_UP_128, layout = GEOS128) {
  const disk = new Disk();
  disk.addFile('GEOS128', Buffer.from([1, 8, 0]));
  disk.addFile('GEOBOOT128', bootFile(stockDriver128(), startUp, layout).file);
  return disk;
}

test('the boot PRG carries the boot file, with the TR disk driver in place of the stock transport', { skip }, () => {
  withHarness((launch) => {
    const r = launch(standardDisk());
    assert.equal(r.status, 0, r.err);
    const { body } = bootFile();
    const place = 2 + LOAD_ADDRESS - BASIC_START;

    assert.equal(r.prg.readUInt16LE(0), BASIC_START);
    assert.equal(r.prg.length, place + BODY_SIZE);
    assert.equal(r.prg.subarray(2, 14).toString('hex'), '0b080a009e323036310000' + '00');
    assert.equal(r.prg.subarray(31, place).every((b) => b === 0), true, 'zero padding up to the load address');
    assert.deepEqual([...r.prg.subarray(2 + 12 + 14, 2 + 12 + 17)], [0x4c, 0x3c, 0x2f], 'jumps to the boot entry');

    const patched = r.prg.subarray(place + DRIVER_AT_IN_BODY, place + DRIVER_AT_IN_BODY + DRIVER_SIZE);
    const expected = Buffer.from(CODE);
    for (const at of RELOCATIONS) expected.writeUInt16LE(expected.readUInt16LE(at) + TURBO_START - DRIVER_AREA, at);
    const start = TURBO_START - DRIVER_AREA;
    assert.equal(patched.subarray(start, start + CODE.length).equals(expected), true, 'relocated driver at InitForIO');
    assert.equal(patched.subarray(start + CODE.length).equals(stockDriver().subarray(start + CODE.length)), true, 'the rest of the stock driver stays');
    for (let i = 0; i < 10; i++) assert.equal(patched.readUInt16LE(2 * i), TURBO_START + ENTRIES[i], `vector ${i}`);
    for (const [slot, entry] of [[6, 10], [7, 11], [9, 12]]) assert.equal(patched.readUInt16LE(JUMP_SLOTS + 3 * slot + 1), TURBO_START + ENTRIES[entry], `jump slot ${slot}`);
    assert.equal(patched[TYPE_BYTE], 3);
    assert.equal(r.prg.subarray(place, place + DRIVER_AT_IN_BODY).equals(body.subarray(0, DRIVER_AT_IN_BODY)), true, 'bytes before the driver');
    assert.equal(r.prg.subarray(place + DRIVER_AT_IN_BODY + DRIVER_SIZE).equals(body.subarray(DRIVER_AT_IN_BODY + DRIVER_SIZE)), true, 'bytes after the driver');
  });
});

test('the boot PRG starts GEOS with the given date and time', { skip }, () => {
  withHarness((launch) => {
    const r = launch(standardDisk(undefined, START_UP));
    const place = 2 + LOAD_ADDRESS - BASIC_START + START_AT_IN_BODY;
    const at = r.prg.subarray(place, place + START_UP.length);

    assert.match(r.out, /clock=1/);
    assert.deepEqual([at[1], at[6], at[11]], [21, 10, 26], 'day, month, year');
    assert.deepEqual(runClock(at.subarray(CLOCK_AT)), [0x02, 0x42, 0x07, PM | 0x03], '3:07:42 PM');
  });
});

test('the TOD holds noon and midnight as 12 PM and 12 AM', { skip }, () => {
  withHarness((launch) => {
    const place = 2 + LOAD_ADDRESS - BASIC_START + START_AT_IN_BODY + CLOCK_AT;
    for (const [hour, held] of [[12, PM | 0x12], [0, 0x12], [11, 0x11], [23, PM | 0x11]]) {
      const r = launch(standardDisk(undefined, START_UP), [hour, 30, 0]);
      assert.equal(r.status, 0, r.err);
      assert.deepEqual(runClock(r.prg.subarray(place, place + START_CLOCK.length)), [0x00, 0x00, 0x30, held], `${hour}:30`);
    }
  });
});

const GDOS_DATE = [0xa9, 0x16, 0x8d, 0x16, 0x85, 0xa9, 0x01, 0x8d, 0x17, 0x85, 0xa9, 0x01, 0x8d, 0x18, 0x85];
const GDOS_CLOCK = [
  0xa9, 0x81, 0x8d, 0x0b, 0xdc, 0xa9, 0x00, 0x8d, 0x0a, 0xdc, 0x8d, 0x09, 0xdc, 0x8d, 0x08, 0xdc,
  0xa9, 0x30, 0x85, 0x01, 0xa2, 0x06, 0xa9, 0x00, 0x9d, 0xf1, 0x8f, 0xca, 0x10, 0xfa, 0xa9, 0x00, 0x8d, 0xc5, 0x88,
];
const NOP = 0xea;

function setGdosClock(prg, time) {
  let result;
  withHarness((_launch, dir) => {
    const [input, output] = [path.join(dir, 'in.prg'), path.join(dir, 'out.prg')];
    fs.writeFileSync(input, prg);
    const r = run([path.join(dir, 'harness'), 'gdos', input, output, ...time.map(String)]);
    assert.equal(r.status, 0, r.err);
    result = { out: r.out, prg: fs.readFileSync(output) };
  });
  return result;
}

test('a GDOS64 start program gets the date and time, and does the rest as before', { skip }, () => {
  const prg = Buffer.from([0x01, 0x08, ...GDOS_CLOCK, NOP, ...GDOS_DATE, NOP]);
  const at = 2;
  for (const [hour, held] of [[15, PM | 0x03], [12, PM | 0x12], [0, 0x12]]) {
    const r = setGdosClock(prg, [hour, 47, 38]);
    assert.match(r.out, /clock=1/);
    assert.equal(r.prg.length, prg.length);
    const [stock, patched] = [{}, {}];
    runClock(prg.subarray(at, at + GDOS_CLOCK.length), stock, 0);
    const tod = runClock(r.prg.subarray(at, at + GDOS_CLOCK.length), patched, 0);
    assert.deepEqual(tod, [0x00, 0x38, 0x47, held], `${hour}:47:38`);
    assert.deepEqual(patched, stock);
    const date = {};
    runClock(r.prg.subarray(at + GDOS_CLOCK.length + 1, prg.length - 1), date);
    assert.deepEqual(date, { 0x8516: 26, 0x8517: 10, 0x8518: 21 });
  }
});

test('a PRG with only one of the GDOS64 runs is left alone', { skip }, () => {
  for (const run of [GDOS_CLOCK, GDOS_DATE]) {
    const prg = Buffer.from([0x01, 0x08, ...run]);
    const r = setGdosClock(prg, [15, 7, 42]);
    assert.match(r.out, /clock=0/);
    assert.equal(r.prg.equals(prg), true);
  }
});

test('a boot file without the known start-up code keeps the date and time it has', { skip }, () => {
  withHarness((launch) => {
    const place = 2 + LOAD_ADDRESS - BASIC_START;
    for (const startUp of [[], [...START_DATE, ...START_CLOCK.slice(1)]]) {
      const r = launch(standardDisk(undefined, startUp));
      assert.match(r.out, /clock=0/);
      assert.equal(r.prg.subarray(place, place + DRIVER_AT_IN_BODY).equals(bootFile(undefined, startUp).body.subarray(0, DRIVER_AT_IN_BODY)), true);
    }
  });
});

test('a boot file whose driver is not recognized is refused', { skip }, () => {
  withHarness((launch) => {
    const odd = stockDriver();
    odd[TYPE_BYTE] = 9;
    const r = launch(standardDisk(odd));
    assert.equal(r.status, 1);
    assert.match(r.err, /disk driver is not one the TR can replace/);

    const crowded = stockDriver();
    crowded.writeUInt16LE(0x9110, 2 * 7);
    assert.equal(launch(standardDisk(crowded)).status, 1, 'no room for the TR driver before ReadBlock');

    const shared = stockDriver();
    shared.writeUInt16LE(TURBO_START + 0x20, 2 * 12);
    assert.equal(launch(standardDisk(shared)).status, 1, 'a vector the TR driver does not replace points into the replaced run');

    const jumped = stockDriver();
    jumped.writeUInt16LE(TURBO_START + 0x20, JUMP_SLOTS + 3 * 2 + 1);
    assert.equal(launch(standardDisk(jumped)).status, 1, 'a jump slot the TR driver does not replace points into the replaced run');
  });
});

test('a disk with no boot file is refused', { skip }, () => {
  withHarness((launch) => {
    const disk = new Disk();
    disk.addFile('GEOS', Buffer.from([1, 8, 0]));
    const r = launch(disk);
    assert.equal(r.status, 1);
    assert.match(r.err, /boot file is not on the disk/);
  });
});

test('configuration files other than the stock CONFIGURE stop being auto-executed, and nothing else changes', { skip }, () => {
  withHarness((launch) => {
    const disk = standardDisk();
    const configure = disk.addFile('CONFIGURE', Buffer.from([1, 2, 3]), AUTO_EXEC);
    const second = disk.addFile('CONFIG 2.0r', Buffer.from([1, 2, 3]), AUTO_EXEC);
    const geos128 = ['128 CONFIGURE', '128 CONFIG 2.0r', '64 CONFIG 2.0r'].map((name) => disk.addFile(name, Buffer.from([1, 2, 3]), AUTO_EXEC));
    const other = disk.addFile('pad color mgr', Buffer.from([1, 2, 3]), AUTO_EXEC);

    const first = launch(disk);
    assert.equal(first.status, 0, first.err);
    assert.match(first.out, /changed=1/);
    assert.equal(first.image[configure + SLOT_GEOS_TYPE], SYSTEM_FILE);
    assert.equal(first.image[second + SLOT_GEOS_TYPE], SYSTEM_FILE);
    for (const slot of geos128) assert.equal(first.image[slot + SLOT_GEOS_TYPE], SYSTEM_FILE, 'GEOS 128 names CONFIG after a prefix');
    assert.equal(first.image[other + SLOT_GEOS_TYPE], AUTO_EXEC, 'other auto-exec files stay');

    const documented = standardDisk();
    const plain = documented.addFile('CONFIGURE.DOC', Buffer.from([1, 2, 3]), 0);
    const left = launch(documented);
    assert.match(left.out, /changed=0/);
    assert.equal(left.image[plain + SLOT_GEOS_TYPE], 0, 'a CONFIG file that is not auto-exec stays');

    const again = launch({ image: first.image });
    assert.match(again.out, /changed=0/);
    assert.equal(again.image.equals(first.image), true);
  });
});

test('the GEOS 128 boot image is the boot file with the TR disk driver in place and the reset key broken', { skip }, () => {
  withHarness((launch) => {
    const r = launch(geos128Disk(), [], '128');
    assert.equal(r.status, 0, r.err);
    const { file } = bootFile(stockDriver128(), START_UP_128, GEOS128);
    const driverAt = 2 + GEOS128.driverAt;
    const keyAt = 2 + GEOS128.resetKey.at;
    const startAt = 2 + GEOS128.startUpAt;

    assert.equal(r.prg.length, file.length);
    assert.equal(r.prg.readUInt16LE(0), GEOS128_LOAD);
    const patched = r.prg.subarray(driverAt, driverAt + DRIVER_SIZE);
    for (let i = 0; i < 10; i++) assert.equal(patched.readUInt16LE(2 * i), TURBO_START + ENTRIES_128[i], `vector ${i}`);
    const oldNewDisk = NEW_DISK_128 - DRIVER_AREA;
    assert.equal(patched.subarray(oldNewDisk, READ_BLOCK - DRIVER_AREA + 0x100).equals(stockDriver128().subarray(oldNewDisk, READ_BLOCK - DRIVER_AREA + 0x100)), true, 'the stock NewDisk stays');
    assert.deepEqual([...r.prg.subarray(keyAt, keyAt + RESET_KEY.length)], [0, ...RESET_KEY.slice(1)], 'the C of CBM is gone');

    const unchanged = (from, to) => assert.equal(r.prg.subarray(from, to).equals(file.subarray(from, to)), true, `bytes ${from}-${to}`);
    unchanged(0, startAt);
    unchanged(startAt + START_UP_128.length, keyAt);
    unchanged(keyAt + 1, driverAt);
    unchanged(driverAt + DRIVER_SIZE, file.length);
  });
});

test('GEOS 128 starts with the given date and time', { skip }, () => {
  withHarness((launch) => {
    const startAt = 2 + GEOS128.startUpAt;
    for (const [hour, minute, second, held] of [[0, 5, 0, 0x12], [12, 30, 9, PM | 0x12], [23, 59, 59, PM | 0x11], [15, 7, 30, PM | 0x03]]) {
      const r = launch(geos128Disk(), [hour, minute, second], '128');
      assert.match(r.out, /clock=1/);
      const memory = {};
      const tod = runClock(r.prg.subarray(startAt, startAt + START_UP_128.length), memory);
      assert.deepEqual(tod, [second % 10, parseInt(String(second), 16), parseInt(String(minute), 16), held], `${hour}:${minute}:${second}`);
      assert.deepEqual(memory, { 0x88c5: 0, [CRB]: 0, ...DATE }, 'the store before the run, CRB as GEOS set it, then year, month, day');
    }
  });
});

test('a GEOS 128 boot file without its start-up code keeps the date and time it has', { skip }, () => {
  withHarness((launch) => {
    const startAt = 2 + GEOS128.startUpAt;
    for (const startUp of [START_UP_128.slice(6), START_UP]) {
      const r = launch(geos128Disk(startUp), [], '128');
      assert.equal(r.status, 0, r.err);
      assert.match(r.out, /clock=0/, 'GEOS 64\'s runs are not GEOS 128\'s');
      assert.deepEqual([...r.prg.subarray(startAt, startAt + startUp.length)], startUp);
    }
  });
});

test('a GEOS 128 boot file whose reset key is not where GEOS 128 keeps it is refused', { skip }, () => {
  withHarness((launch) => {
    for (const bytes of [[0x43, 0x42, 0x4d, 0xe5, 0x03], [0, 0, 0, 0, 0]]) {
      const r = launch(geos128Disk(START_UP_128, { ...GEOS128, resetKey: { at: GEOS128.resetKey.at, bytes } }), [], '128');
      assert.equal(r.status, 1);
      assert.match(r.err, /reset key is not where this version keeps it/);
    }
    const early = launch(geos128Disk(START_UP_128, { ...GEOS128, load: 0x7000 }), [], '128');
    assert.equal(early.status, 1, 'a boot file loaded above the key');
    assert.match(early.err, /reset key/);
    const short = launch(geos128Disk(START_UP_128, { ...GEOS128, load: 0x0f00 }), [], '128');
    assert.equal(short.status, 1, 'a boot file that ends before the key');
    assert.match(short.err, /reset key/);
  });
});

test('the GEOS 128 boot ROM is told where the boot image goes, how many pages it has, and where to enter it', { skip }, () => {
  withHarness((launch) => {
    for (const size of [BODY_SIZE, BODY_SIZE + 1]) {
      const r = launch(geos128Disk(START_UP_128, geos128Layout(GEOS128_LOAD, size)), [], '128');
      assert.equal(r.status, 0, r.err);
      assert.equal(r.rom.length, 2 * BOOT_CHIP);
      assert.equal(r.boot.length, size, 'BOOT serves the body, without its load address');
      const roml = r.rom.subarray(0, BOOT_CHIP), romh = r.rom.subarray(BOOT_CHIP);
      assert.deepEqual([...roml.subarray(0, BOOT_PARAMS)], BOOT_ROML.slice(0, BOOT_PARAMS));
      assert.equal(roml.readUInt16LE(BOOT_PARAMS), GEOS128_LOAD);
      assert.equal(roml.readUInt16LE(BOOT_PARAMS + 2), Math.ceil(size / SECTOR), 'a short last page counts');
      assert.equal(roml.readUInt16LE(BOOT_PARAMS + 4), 0x2f3c);
      assert.deepEqual([...roml.subarray(BOOT_PARAMS + 6, BOOT_ROML.length)], BOOT_ROML.slice(BOOT_PARAMS + 6));
      for (const at of BOOT_PAGE_AT) assert.equal(roml[at], REGS_BESIDE_GEORAM, `the block device's page at ROML ${at}`);
      assert.equal(roml.subarray(BOOT_ROML.length).every((b) => b === 0), true);
      assert.deepEqual([...romh.subarray(BOOT_CHIP - BOOT_VECTORS.length)], BOOT_VECTORS, 'the CPU vectors end ROMH');
      assert.equal(romh.subarray(0, BOOT_CHIP - BOOT_VECTORS.length).every((b) => b === 0), true, 'ROMH is not a function ROM of its own');
    }
  });
});

test('a GEOS 128 boot file that would reach I/O or the shared RAM is refused', { skip }, () => {
  withHarness((launch) => {
    const fits = (load, size) => launch(geos128Disk(START_UP_128, geos128Layout(load, size)), [], '128');
    assert.equal(fits(GEOS128_LOAD, 0xa400).status, 0, 'its last page ends below $D000');
    assert.equal(fits(0x2c00, 0xa400).status, 0, 'its last page ends at $D000');
    for (const [load, size] of [[GEOS128_LOAD, 0xa401], [0x1fff, BODY_SIZE]]) {
      const r = fits(load, size);
      assert.equal(r.status, 1, `load ${load.toString(16)}, ${size} bytes`);
      assert.match(r.err, /does not fit in memory/);
    }
    assert.equal(fits(0x2000, BODY_SIZE).status, 0, 'loaded right above the shared RAM');
  });
});

test('the GEOS 128 boot ROM reaches the block device on the page the launch puts it', { skip }, () => {
  withHarness((launch) => {
    const r = launch(geos128Disk(), [], '128', { REGS_PAGE: REGS_BESIDE_REU.toString(16) });
    assert.equal(r.status, 0, r.err);
    const roml = [...r.rom.subarray(0, BOOT_ROML.length)];
    assert.ok(BOOT_PAGE_AT.length > 0);
    for (const at of BOOT_PAGE_AT) assert.equal(roml[at], REGS_BESIDE_REU, `ROML ${at}`);
    const beside = launch(geos128Disk(), [], '128');
    const moved = roml.flatMap((byte, at) => (byte === beside.rom[at] ? [] : [at]));
    assert.deepEqual(moved, BOOT_PAGE_AT, 'nothing else in the ROM changes with the page');
  });
});

// CONFIGURE as the stock disks have it: record 0 its code from $0406, and records 2 to 5 the drivers, 4 the 1581's,
// shorter than the driver area
const CONFIGURE_HEADER = path.join(FIRMWARE_ROOT, 'GEOS/TRConfigure.h');
const OLD_PROBE = [0xa9, 0x00, 0xae, 0x89, 0x84, 0xe0, 0x08, 0xd0, 0x02, 0xa9, 0x03, 0x60];
const RUNS = Object.fromEntries(['64', '128'].map((version) => {
  const bytes = arrayIn(CONFIGURE_HEADER);
  const rows = fs.readFileSync(CONFIGURE_HEADER, 'utf8').matchAll(new RegExp(`\\{ (0x[0-9a-f]+), sizeof (Geos${version}[A-Z][a-z]+),`, 'g'));
  return [version, [...rows].map(([, at, name]) => ({ at: parseInt(at, 16), code: bytes(name), stock: bytes(`${name}Stock`) }))];
}));
const RECORD_0_SIZE = 3504;
const RECORD_4_SIZE = { 64: 3179, 128: 2997 };
const CODE_RECORD = 0;
const DRIVER_RECORD = 4;
const TR_RECORD = 6;
const SLOT_BLOCKS = 30;
const BYTES_PER_BLOCK = SECTOR - 2;

function configure(version, { without = -1, driver } = {}) {
  const code = Buffer.alloc(RECORD_0_SIZE);
  for (let i = 0; i < code.length; i++) code[i] = (i * 7 + 3) & 0xff;
  RUNS[version].forEach(({ at, stock }, i) => i !== without && Buffer.from(stock).copy(code, at));
  const stock = (version === '128' ? stockDriver128() : stockDriver()).subarray(0, RECORD_4_SIZE[version]);
  return [code, ...[1, 2, 3].map((n) => Buffer.alloc(300 * n, n)), driver ?? stock, Buffer.alloc(1782, 5)];
}

const STOCK_CONFIGURE = { 64: 'CONFIGURE', 128: '128 CONFIGURE' };
const diskFor = (version) => (version === '128' ? geos128Disk() : standardDisk());
const bootDriver = (version, r) => r.prg.subarray(version === '128' ? 2 + GEOS128.driverAt : 2 + LOAD_ADDRESS - BASIC_START + DRIVER_AT_IN_BODY);

function setUpCode(version, code) {
  const wanted = Buffer.from(code);
  for (const run of RUNS[version]) Buffer.from(run.code).copy(wanted, run.at);
  return wanted;
}

function indexOf(disk, slot, image = disk.image) {
  return offsetOf(image[slot + SLOT_FIRST], image[slot + SLOT_FIRST + 1]);
}

function chainSectors(image, track, sector) {
  const at = [];
  while (track) {
    at.push(offsetOf(track, sector));
    [track, sector] = [image[at.at(-1)], image[at.at(-1) + 1]];
  }
  return at;
}

function overwriteRecord(disk, slot, i, data, image) {
  const entry = indexOf(disk, slot, image) + 2 + 2 * i;
  chainSectors(image, image[entry], image[entry + 1]).forEach((at, n) => {
    data.subarray(n * BYTES_PER_BLOCK, (n + 1) * BYTES_PER_BLOCK).copy(image, at + 2);
  });
}

// What firmware 0.9.1 left: its probe in record 0, and its driver over record 4
function oldSetUp(version) {
  const original = diskFor(version);
  const records = configure(version);
  const slot = original.addVlir(STOCK_CONFIGURE[version], records, AUTO_EXEC);
  return { original, records, slot, copyFrom(trDriver) {
    const image = Buffer.from(original.image);
    const code = Buffer.from(records[CODE_RECORD]);
    Buffer.from(OLD_PROBE).copy(code, RUNS[version][0].at);
    overwriteRecord(original, slot, CODE_RECORD, code, image);
    overwriteRecord(original, slot, DRIVER_RECORD, trDriver, image);
    return image;
  } };
}

// The disk as a launch leaves it when the power goes after each number of block writes, short of all of them
function* powerCuts(launch, image, version, env) {
  for (let writes = 0; ; writes++) {
    const r = launch({ image }, [], version, { ...env, CUT_AFTER: String(writes) });
    if (r.status !== POWER_CUT) {
      assert.equal(r.status, 0, r.err);
      return;
    }
    yield { writes, image: r.image };
  }
}

function fillDisk(image) {
  for (let track = 1; track <= TRACKS; track++) image.fill(0, bamEntry(track), bamEntry(track) + BAM_ENTRY);
}

for (const version of ['64', '128']) {
  test(`GEOS ${version}: the stock CONFIGURE runs, with the TR's driver beside the stock 1581's`, { skip }, () => {
    withHarness((launch) => {
      const disk = diskFor(version);
      const records = configure(version);
      const slot = disk.addVlir(STOCK_CONFIGURE[version], records, AUTO_EXEC);

      const first = launch(disk, [], version);
      assert.equal(first.status, 0, first.err);
      assert.match(first.out, /changed=1/);
      assert.equal(first.image[slot + SLOT_GEOS_TYPE], AUTO_EXEC);
      assert.equal(disk.record(slot, CODE_RECORD, first.image).equals(setUpCode(version, records[CODE_RECORD])), true, 'only the TR runs of code change');
      for (const i of [1, 2, 3, 4, 5]) assert.equal(disk.record(slot, i, first.image).equals(records[i]), true, `record ${i}`);
      const driver = disk.record(slot, TR_RECORD, first.image);
      assert.equal(driver.length, RECORD_4_SIZE[version]);
      assert.equal(driver.equals(bootDriver(version, first).subarray(0, driver.length)), true, 'the TR transport, as the boot image has it');

      const entry = indexOf(disk, slot, first.image) + 2 + 2 * TR_RECORD;
      const added = chainSectors(first.image, first.image[entry], first.image[entry + 1]);
      for (const at of added) assert.equal(disk.image.subarray(at, at + SECTOR).every((b) => b === 0), true, 'took free sectors');
      assert.equal(first.image.readUInt16LE(slot + SLOT_BLOCKS), disk.image.readUInt16LE(slot + SLOT_BLOCKS) + added.length);

      const again = launch({ image: first.image }, [], version);
      assert.match(again.out, /changed=0/);
      assert.equal(again.image.equals(first.image), true);
    });
  });

  test(`GEOS ${version}: a copy from firmware 0.9.1 gets the stock 1581 driver back from the original disk`, { skip }, () => {
    withHarness((launch, dir) => {
      const { original, records, slot, copyFrom } = oldSetUp(version);
      const fresh = launch(original, [], version);
      const image = copyFrom(bootDriver(version, fresh).subarray(0, RECORD_4_SIZE[version]));
      const file = path.join(dir, 'original.d81');
      fs.writeFileSync(file, original.image);

      const alone = launch({ image }, [], version);
      assert.equal(alone.status, 0, alone.err);
      assert.equal(alone.image.equals(image), true, 'without the original it is left as it was');
      assert.equal(alone.image[slot + SLOT_GEOS_TYPE], AUTO_EXEC, 'and still runs');

      const renamed = path.join(dir, 'renamed.d81');
      fs.writeFileSync(renamed, image);
      assert.equal(launch({ image }, [], version, { ORIGINAL: renamed }).image.equals(image), true, 'an original that is itself such a copy has no stock driver to give');

      const another = diskFor(version);
      another.addVlir(STOCK_CONFIGURE[version], configure(version, { driver: stockDriver().subarray(0, RECORD_4_SIZE[version] - 1) }), AUTO_EXEC);
      const replaced = path.join(dir, 'replaced.d81');
      fs.writeFileSync(replaced, another.image);
      assert.equal(launch({ image }, [], version, { ORIGINAL: replaced }).image.equals(image), true, 'nor has an original whose 1581 driver is not the one this copy had');

      const upgraded = launch({ image }, [], version, { ORIGINAL: file });
      assert.equal(upgraded.status, 0, upgraded.err);
      for (const i of [0, 1, 2, 3, 4, 5, 6]) {
        assert.equal(original.record(slot, i, upgraded.image).equals(original.record(slot, i, fresh.image)), true, `record ${i} as in a new copy`);
      }

      const full = Buffer.from(image);
      fillDisk(full);
      const kept = launch({ image: full }, [], version, { ORIGINAL: file });
      assert.equal(kept.status, 0, kept.err);
      assert.equal(kept.image.equals(full), true, 'with no room for the driver it is left as it was');

      const cut = Buffer.from(image);
      overwriteRecord(original, slot, CODE_RECORD, records[CODE_RECORD], cut);
      const healed = launch({ image: cut }, [], version, { ORIGINAL: file });
      assert.equal(healed.image.equals(upgraded.image), true, 'one whose set-up was cut short is finished');
    });
  });

  test(`GEOS ${version}: a set-up the power cut short after any write is finished by the next launch`, { skip }, () => {
    withHarness((launch, dir) => {
      const { original, records, slot, copyFrom } = oldSetUp(version);
      const fresh = launch(original, [], version);
      const old = copyFrom(bootDriver(version, fresh).subarray(0, RECORD_4_SIZE[version]));
      const oldCutShort = Buffer.from(old);
      overwriteRecord(original, slot, CODE_RECORD, records[CODE_RECORD], oldCutShort);
      const env = { ORIGINAL: path.join(dir, 'original.d81') };
      fs.writeFileSync(env.ORIGINAL, original.image);

      const holds = (image, records, like) => records.every((i) => original.record(slot, i, image).equals(original.record(slot, i, like)));
      const runs = (image) => image[slot + SLOT_GEOS_TYPE] === AUTO_EXEC;
      const unfinished = [];
      for (const [what, start] of [['a new copy', original.image], ['a 0.9.1 copy', old], ['a 0.9.1 copy itself cut short', oldCutShort]]) {
        for (const { writes, image } of powerCuts(launch, start, version, env)) {
          const next = launch({ image }, [], version, env);
          assert.equal(next.status, 0, next.err);
          if (!runs(next.image) || !holds(next.image, [0, 1, 2, 3, 4, 5, 6], fresh.image)) unfinished.push(`${what}, ${writes} writes`);

          const alone = launch({ image }, [], version);
          assert.equal(alone.status, 0, alone.err);
          const whole = holds(alone.image, [CODE_RECORD, DRIVER_RECORD], old) || holds(alone.image, [0, 4, 6], fresh.image);
          if (runs(alone.image) && !whole) unfinished.push(`${what}, ${writes} writes, run half set up without the original`);
        }
      }
      assert.deepEqual(unfinished, []);
    });
  });

  test(`GEOS ${version}: a copy's older TR disk driver is replaced in place by the firmware's`, { skip }, () => {
    withHarness((launch) => {
      const disk = diskFor(version);
      const slot = disk.addVlir(STOCK_CONFIGURE[version], configure(version), AUTO_EXEC);
      const first = launch(disk, [], version);
      const old = Buffer.from(first.image);
      const older = Buffer.from(disk.record(slot, TR_RECORD, old));
      older[TURBO_START - DRIVER_AREA + 0x20] ^= 0xff;
      overwriteRecord(disk, slot, TR_RECORD, older, old);
      const r = launch({ image: old }, [], version);
      assert.match(r.out, /changed=1/);
      assert.equal(r.image.equals(first.image), true);
    });
  });

  test(`GEOS ${version}: a stock CONFIGURE that was put aside runs again, and one with no room for the driver is put aside`, { skip }, () => {
    withHarness((launch) => {
      const disk = diskFor(version);
      const records = configure(version);
      const slot = disk.addVlir(STOCK_CONFIGURE[version], records, SYSTEM_FILE);
      const r = launch(disk, [], version);
      assert.equal(r.status, 0, r.err);
      assert.equal(r.image[slot + SLOT_GEOS_TYPE], AUTO_EXEC);

      const full = Buffer.from(disk.image);
      full[slot + SLOT_GEOS_TYPE] = AUTO_EXEC;
      fillDisk(full);
      const aside = launch({ image: full }, [], version);
      assert.equal(aside.status, 0, aside.err);
      full[slot + SLOT_GEOS_TYPE] = SYSTEM_FILE;
      assert.equal(aside.image.equals(full), true, 'nothing but its type changes');
    });
  });

  test(`GEOS ${version}: a CONFIGURE that is not the stock one, or not as the stock one is laid out, is put aside untouched`, { skip }, () => {
    withHarness((launch) => {
      const other = version === '128' ? '64' : '128';
      const stock = configure(version);
      const shortDriver = (version === '128' ? stockDriver128() : stockDriver()).subarray(0, READ_BLOCK - DRIVER_AREA - 1);
      const notADriver = Buffer.from(stock[DRIVER_RECORD]);
      notADriver[TYPE_BYTE] = 0;
      const pinned = Buffer.from(stock[DRIVER_RECORD]);
      pinned.writeUInt16LE(READ_BLOCK - 1, 2 * 10);
      const name = STOCK_CONFIGURE[version];
      const withCode = (code) => [code, ...stock.slice(1)];
      const odd = [
        ['the other version', STOCK_CONFIGURE[other], stock],
        ['another configuration program', 'CONFIG 2.0r', stock],
        ...RUNS[version].map((_, i) => [`code run ${i} not the stock one`, name, configure(version, { without: i })]),
        ['record 0 ending inside the drive detection', name, withCode(stock[CODE_RECORD].subarray(0, RUNS[version][0].at + 20))],
        ['record 0 far too long', name, withCode(Buffer.concat([stock[CODE_RECORD], Buffer.alloc(100000)]))],
        ['record 4 not a driver', name, configure(version, { driver: notADriver })],
        ['record 4 ending before ReadBlock', name, configure(version, { driver: shortDriver })],
        ['record 4 longer than the driver area', name, configure(version, { driver: Buffer.concat([stockDriver(), Buffer.alloc(9000)]) })],
        ['a record 6 of its own', name, [...stock, Buffer.alloc(stock[DRIVER_RECORD].length, 6)]],
        ['a record 6 of its own, a disk driver', name, [...stock, stock[DRIVER_RECORD]]],
        ['a vector the transport leaves alone pointing into it', name, configure(version, { driver: pinned })],
      ];
      for (const [why, called, records] of odd) {
        const disk = diskFor(version);
        const slot = disk.addVlir(called, records, AUTO_EXEC);
        const r = launch(disk, [], version);
        assert.equal(r.status, 0, `${why}: ${r.err}`);
        disk.image[slot + SLOT_GEOS_TYPE] = SYSTEM_FILE;
        assert.equal(r.image.equals(disk.image), true, why);
      }
      const emptyRecord = diskFor(version);
      const emptySlot = emptyRecord.addVlir(name, stock, AUTO_EXEC);
      emptyRecord.image[indexOf(emptyRecord, emptySlot) + 3 + 2 * TR_RECORD] = 0xff;
      const left = launch(emptyRecord, [], version);
      emptyRecord.image[emptySlot + SLOT_GEOS_TYPE] = SYSTEM_FILE;
      assert.equal(left.image.equals(emptyRecord.image), true, 'an empty record 6 of its own');
      for (const structure of ['a sequential file', 'laid out as the stock one but sequential']) {
        const disk = diskFor(version);
        const slot = structure === 'a sequential file' ? disk.addFile(name, stock[CODE_RECORD], AUTO_EXEC) : disk.addVlir(name, stock, AUTO_EXEC);
        disk.image[slot + SLOT_STRUCTURE] = 0;
        assert.equal(launch(disk, [], version).image[slot + SLOT_GEOS_TYPE], SYSTEM_FILE, structure);
      }
    });
  });

  test(`GEOS ${version}: a record whose last block says it holds no bytes is set up without overrunning it`, { skip }, () => {
    withHarness((launch) => {
      const disk = diskFor(version);
      const records = configure(version);
      const slot = disk.addVlir(STOCK_CONFIGURE[version], records, AUTO_EXEC);
      const index = offsetOf(disk.image[slot + SLOT_FIRST], disk.image[slot + SLOT_FIRST + 1]);
      let at = offsetOf(disk.image[index + 2 + 2 * CODE_RECORD], disk.image[index + 3 + 2 * CODE_RECORD]);
      while (disk.image[at]) at = offsetOf(disk.image[at], disk.image[at + 1]);
      disk.image[at + 1] = 0;

      const r = launch(disk, [], version);
      assert.equal(r.status, 0, r.err);
      assert.equal(r.image[slot + SLOT_GEOS_TYPE], AUTO_EXEC);
      assert.equal(r.image[at + 1], 0);
      assert.equal(r.image.subarray(at + 2, at + SECTOR).equals(disk.image.subarray(at + 2, at + SECTOR)), true, 'the empty last block keeps its bytes');
    });
  });
}

const MOUSE_NAME = 'TR USB MOUSE';
const SLOT_INFO = 21;
const INPUT_TYPE = { 64: 10, 128: 15 };
const MOUSE = Object.fromEntries(['64', '128'].map((version) => {
  const array = arrayIn(path.join(FIRMWARE_ROOT, `GEOS/TRMouse${version}.h`));
  return [version, { code: Buffer.from(array(`TRMouse${version}Code`)), info: Buffer.from(array(`TRMouse${version}Info`)) }];
}));

// The TR mouse driver as a copy holds it: its code in a chain, its info block in a sector of its own
function addMouse(disk, version, code, info) {
  const slot = disk.addFile(MOUSE_NAME, code, INPUT_TYPE[version]);
  const at = disk.writeChain(Buffer.alloc(SECTOR - 2));
  info.copy(disk.image, offsetOf(at.track, at.sector));
  disk.image[slot + SLOT_INFO] = at.track;
  disk.image[slot + SLOT_INFO + 1] = at.sector;
  return { slot, info: offsetOf(at.track, at.sector) };
}

for (const version of ['64', '128']) {
  test(`GEOS ${version}: a copy's older TR mouse driver is replaced in place by the firmware's`, { skip }, () => {
    withHarness((launch) => {
      const disk = diskFor(version);
      const old = Buffer.from(MOUSE[version].code.subarray(0, MOUSE[version].code.length - 30)).fill(0x60, 0, 5);
      const oldInfo = Buffer.from(MOUSE[version].info).fill(0, 0x49, 0x4b);
      const { slot, info } = addMouse(disk, version, old, oldInfo);

      const first = launch(disk, [], version);
      assert.equal(first.status, 0, first.err);
      assert.match(first.out, /mouse=1/);
      const data = offsetOf(first.image[slot + SLOT_FIRST], first.image[slot + SLOT_FIRST + 1]);
      assert.equal(first.image[data], 0, 'still one data block');
      assert.equal(first.image.subarray(data + 2, data + first.image[data + 1] + 1).equals(MOUSE[version].code), true, 'the firmware driver');
      assert.equal(first.image.subarray(info, info + SECTOR).equals(MOUSE[version].info), true, 'the firmware info block');

      const again = launch({ image: first.image }, [], version);
      assert.match(again.out, /mouse=0/);
      assert.equal(again.image.equals(first.image), true);
    });
  });

  test(`GEOS ${version}: a copy whose TR mouse driver takes another number of blocks is refused, to be deleted`, { skip }, () => {
    withHarness((launch) => {
      const disk = diskFor(version);
      addMouse(disk, version, Buffer.alloc(SECTOR + 44, 0x60), MOUSE[version].info);
      const r = launch(disk, [], version);
      assert.equal(r.status, 1);
      assert.match(r.err, /TR USB MOUSE is an old one; delete this copy/);
    });
  });

  test(`GEOS ${version}: a copy whose TR mouse driver points off the disk is refused, the disk unchanged`, { skip }, () => {
    withHarness((launch) => {
      for (const [why, damage] of [
        ['no info block', (image, { slot }) => (image[slot + SLOT_INFO] = 0)],
        ['an info block past the last track', (image, { slot }) => (image[slot + SLOT_INFO] = TRACKS + 1)],
        ['a data block linked past the last track', (image, { slot }) => {
          const data = offsetOf(image[slot + SLOT_FIRST], image[slot + SLOT_FIRST + 1]);
          image[data] = TRACKS + 1;
          image[data + 1] = 0;
        }],
      ]) {
        const disk = diskFor(version);
        const mouse = addMouse(disk, version, Buffer.from(MOUSE[version].code).fill(0x60, 0, 5), MOUSE[version].info);
        damage(disk.image, mouse);
        const r = launch(disk, [], version);
        assert.equal(r.status, 1, why);
        assert.match(r.err, /an old one; delete this copy/, why);
      }
    });
  });
}

// Wheels 4.4 as its disks have it: Toolbox's record 0 detects drives and its record 4 is the 1581 driver, whose turbo
// code ends the record; the boot file holds the driver of the drive it shipped for
const WHEELS_TYPE_1581 = 3;
const WHEELS_DRIVER_LENGTH = 2940;
const WHEELS_EXIT_TURBO = 0x9300;
const WHEELS_LEAVE = 0x9340;
const WHEELS_KEEP_STATE = 0x971e;
const WHEELS_RELEASE = 0x9755;
const WHEELS_DETECT_AT = 3 * (SECTOR - 2) + 226;   // across two sectors, as Wheels 64 has it
const WHEELS_TOOLBOX_LOAD = 0x0400;
const WHEELS_DETECT = {
  device: 0x2bbf, listen: 0x2420, cmd: 0x1333, is1541: 0x12ea, is1581: 0x1312,
};
const UNLISTEN = 0xffae;
const le = (address) => [address & 0xff, address >> 8];
const CLEAR_ALARM_LENGTH = 8;
const WHEELS64_MAINS_CHECK = [
  0x2c, 0x12, 0xd0, 0x10, 0xfb, 0xad, 0x12, 0xd0, 0xc9, 0x18, 0x90, 0xf9, 0xad, 0x11, 0xd0, 0x30, 0x03,
  0xa2, 0x00, 0x2c, 0xa2, 0x01, 0x8e, 0xa6, 0x02, 0x29, 0x80, 0x8d, 0x0e, 0xdc, 0x8d, 0x0e, 0xdd,
];
const wheelsDate = (day, month, year) => [[day, 0x18, 0x1a], [month, 0x17, 0x19], [year, 0x16, 0x18]]
  .flatMap(([value, low, copy]) => [0xa9, value, 0x8d, low, 0x85, 0x8d, copy, 0xc0]);
const WHEELS = {
  wheels64: {
    toolbox: 'Toolbox 64', boot: 'SYSTEM1', load: 0x0b00, size: 21760, driverAt: 0x5000 - 0x0b00, shippedType: 1,
    clock: [...START_CLOCK.slice(0, CLEAR_ALARM_LENGTH), ...WHEELS64_MAINS_CHECK, ...START_CLOCK.slice(CLEAR_ALARM_LENGTH)], beforeClock: WHEELS64_MAINS_CHECK,
    date: wheelsDate(1, 1, 99), driver: path.join(FIRMWARE_ROOT, 'GEOS/TRDriverWheels64.h'), prefix: 'TRDriverWheels64',
  },
  wheels128: {
    toolbox: 'Toolbox 128', boot: '128SYSTEM1', load: 0x2800, size: 38912, driverAt: 0x7000 - 0x2800, shippedType: 2,
    clock: START_CLOCK, beforeClock: [],
    date: wheelsDate(5, 12, 98), driver: path.join(FIRMWARE_ROOT, 'GEOS/TRDriverWheels128.h'), prefix: 'TRDriverWheels128',
    resetKey: { at: 0x6ff5 - 0x2800, bytes: RESET_KEY },
  },
};

function wheelsDriver() {
  const driver = Buffer.alloc(WHEELS_DRIVER_LENGTH, 0xea);
  const vectors = [0x9140, 0x9180, WHEELS_EXIT_TURBO, 0x9380, 0x93c0, 0x9400, 0x9440, 0x9480, 0x94c0, 0x9500];
  for (let i = 0; i < 24; i++) driver.writeUInt16LE(vectors[i] ?? 0x9600 + i, 2 * i);
  for (let i = 0; i < JUMP_COUNT; i++) driver.set([0x4c, ...le(0x9700 + i)], JUMP_SLOTS + 3 * i);
  driver.set([0xea, 0xea, 0x60], JUMP_SLOTS + 3 * 6);
  driver[TYPE_BYTE] = WHEELS_TYPE_1581;
  driver.set([0x8a, 0x48, 0x20, ...le(WHEELS_LEAVE), 0x20, ...le(WHEELS_KEEP_STATE), 0x68, 0xaa, 0x60], WHEELS_EXIT_TURBO - DRIVER_AREA);
  driver.set([0x20, 0x00, 0x93, 0xa5, 0x8e, 0x8d, 0x00, 0xdd, 0x2c, 0x00, 0xdd, 0x10, 0xfb, 0x60], WHEELS_RELEASE - DRIVER_AREA);
  return driver;
}

function wheelsDetection() {
  const { device, listen, cmd, is1541, is1581 } = WHEELS_DETECT;
  const code = Buffer.alloc(0x500, 0xea);
  code.set([
    0xad, ...le(device), 0x20, ...le(listen), 0x30, 0x13, 0x20, 0xae, 0xff, 0x20, ...le(cmd), 0xd0, 0x0a,
    0x20, ...le(is1541), 0xd0, 0x05, 0x20, ...le(is1581), 0xf0, 0x01, 0x60, 0x20, 0xae, 0xff, 0x20, 0xab, 0xff, 0xa9, 0x00, 0x60,
    0xea, 0xea, 0xa9, WHEELS_TYPE_1581, 0x60,
  ], WHEELS_DETECT_AT);
  return code;
}

function wheelsDisk(target, { records = [wheelsDetection(), Buffer.alloc(300, 1), Buffer.alloc(300, 2), Buffer.alloc(300, 3), wheelsDriver()] } = {}) {
  const disk = new Disk();
  const shipped = stockDriver();
  shipped[TYPE_BYTE] = target.shippedType;
  const { file, body } = bootFile(shipped, [...target.clock, ...target.date], { ...target, startUpAt: START_AT_IN_BODY });
  const toolbox = disk.addVlir(target.toolbox, records);
  disk.addFile(target.boot, file);
  return { disk, toolbox, records, body };
}

// What the detection of record 0 answers for a device, with drives of the given kinds on the bus: their type bytes
function detect(code, device, drives) {
  const ram = new Uint8Array(0x10000);
  ram.set(code, WHEELS_TOOLBOX_LOAD);
  ram[WHEELS_DETECT.device] = device;
  const type = drives[device];
  const answer = (value) => [0xa9, value, 0x60];
  ram.set(answer(type === undefined ? 0x80 : 0), WHEELS_DETECT.listen);
  ram.set(answer(type >= 0x10 ? type : 0), WHEELS_DETECT.cmd);
  ram.set(answer(type === 1 || type === 2 ? type : 0), WHEELS_DETECT.is1541);
  ram.set(answer(type === WHEELS_TYPE_1581 ? type : 0), WHEELS_DETECT.is1581);
  for (const kernal of [UNLISTEN, 0xffab]) ram[kernal] = 0x60;
  const at = WHEELS_TOOLBOX_LOAD + WHEELS_DETECT_AT;
  ram.set([0x20, ...le(at)], 0x0200);
  const cpu = new Mos6502({ read: (a) => ram[a], write: (a, v) => (ram[a] = v) });
  let listening = false;
  cpu.pc = 0x0200;
  cpu.run((c) => {
    if (c.pc === WHEELS_DETECT.listen) listening = true;
    if (c.pc === UNLISTEN) listening = false;
    if (c.pc === WHEELS_DETECT.cmd) assert.equal(listening, false, 'the device is let go before it is asked what it is');
    return c.pc === 0x0203;
  });
  return cpu.a;
}

for (const [version, target] of Object.entries(WHEELS)) {
  const name = version.replace('wheels', 'Wheels ');
  const code = arrayIn(target.driver)(`${target.prefix}Code`);
  const entries = arrayIn(target.driver)(`${target.prefix}Entries`);
  const relocations = arrayIn(target.driver)(`${target.prefix}Relocations`);
  const body = (r) => (version === 'wheels128' ? r.boot : r.prg.subarray(2 + target.load - BASIC_START));

  test(`${name}: Toolbox's 1581 driver gets the TR transport, and the boot file that driver`, { skip }, () => {
    withHarness((launch) => {
      const { disk, toolbox, records, body: stock } = wheelsDisk(target);
      const r = launch(disk, [], version);
      assert.equal(r.status, 0, r.err);
      assert.match(r.out, /changed=1/);

      const expected = wheelsDriver();
      const moved = Buffer.from(code);
      for (const at of relocations) moved.writeUInt16LE(moved.readUInt16LE(at) + WHEELS_RELEASE - DRIVER_AREA, at);
      moved.copy(expected, WHEELS_RELEASE - DRIVER_AREA);
      expected[WHEELS_LEAVE - DRIVER_AREA] = 0x60;
      for (const i of [0, 1, 4, 5, 6, 7, 8, 9]) expected.writeUInt16LE(WHEELS_RELEASE + entries[i], 2 * i);
      for (const [slot, entry] of [[7, 11], [9, 12]]) expected.writeUInt16LE(WHEELS_RELEASE + entries[entry], JUMP_SLOTS + 3 * slot + 1);
      assert.equal(disk.record(toolbox, 4, r.image).equals(expected), true, 'record 4');
      for (const i of [1, 2, 3]) assert.equal(disk.record(toolbox, i, r.image).equals(records[i]), true, `record ${i}`);

      const boot = Buffer.from(stock);
      boot.fill(0, target.driverAt, target.driverAt + DRIVER_SIZE);
      expected.copy(boot, target.driverAt);
      if (target.resetKey) boot[target.resetKey.at] = 0;
      const clockAt = START_AT_IN_BODY + target.beforeClock.length;
      const dateAt = START_AT_IN_BODY + target.clock.length;
      const memory = {};
      assert.deepEqual(runClock(body(r).subarray(clockAt, dateAt), memory), [0x02, 0x42, 0x07, PM | 0x03], '3:07:42 PM');
      assert.deepEqual(memory, { [CRB]: 0 });
      boot.set(target.beforeClock, START_AT_IN_BODY);
      body(r).copy(boot, clockAt, clockAt, dateAt);
      boot.set(wheelsDate(21, 10, 26), dateAt);
      assert.equal(body(r).equals(boot), true, 'the boot file');

      const again = launch({ image: r.image }, [], version);
      assert.match(again.out, /changed=0/);
      assert.equal(again.image.equals(r.image), true);
      assert.equal(again.prg.equals(r.prg), true);
    });
  });

  test(`${name}: Toolbox finds the TR as a 1581 at device 8, and any other drive but a 1581 as before`, { skip }, () => {
    withHarness((launch) => {
      const { disk, toolbox, records } = wheelsDisk(target);
      const patched = disk.record(toolbox, 0, launch(disk, [], version).image);
      const CMD_HD = 0x20;
      const drives = { 9: 1, 10: 2, 11: CMD_HD, 12: WHEELS_TYPE_1581 };
      assert.deepEqual([9, 10, 11].map((d) => detect(records[0], d, drives)), [1, 2, CMD_HD], 'the stand-in detection');
      assert.equal(detect(patched, 8, drives), WHEELS_TYPE_1581, 'with nothing on the serial bus');
      assert.deepEqual([9, 10, 11, 12, 13].map((d) => detect(patched, d, drives)), [1, 2, CMD_HD, 0, 0]);
    });
  });

  test(`${name}: a set-up the power cut short after any write is finished by the next launch`, { skip }, () => {
    withHarness((launch) => {
      const { disk } = wheelsDisk(target);
      const whole = launch(disk, [], version).image;
      let cuts = 0;
      for (const { writes, image } of powerCuts(launch, disk.image, version)) {
        const r = launch({ image }, [], version);
        assert.equal(r.status, 0, `cut after ${writes} writes: ${r.err}`);
        assert.equal(r.image.equals(whole), true, `cut after ${writes} writes`);
        cuts++;
      }
      assert.ok(cuts > 3);
    });
  });

  test(`${name}: a Toolbox that is not the known one is refused`, { skip }, () => {
    withHarness((launch) => {
      const other = (change) => {
        const { records } = wheelsDisk(target);
        change(records);
        return launch(wheelsDisk(target, { records }).disk, [], version);
      };
      for (const [why, change, error] of [
        ['record 4 a 1571 driver', (r) => (r[4][TYPE_BYTE] = 2), /1581 driver is not one the TR knows/],
        ['no turbo code', (r) => r[4].fill(0xea, WHEELS_RELEASE - DRIVER_AREA), /1581 driver is not one the TR knows/],
        ['another ExitTurbo', (r) => (r[4][WHEELS_EXIT_TURBO - DRIVER_AREA] = 0xea), /1581 driver is not one the TR knows/],
        ['ExitTurbo leaving through code outside the driver', (r) => r[4].writeUInt16LE(0x8000, WHEELS_EXIT_TURBO - DRIVER_AREA + 3), /1581 driver is not one the TR knows/],
        ['turbo code too short for the TR code', (r) => (r[4] = r[4].subarray(0, WHEELS_RELEASE - DRIVER_AREA + 100)), /1581 driver is not one the TR knows/],
        ['no record 4', (r) => (r.length = 4), /Toolbox is not one the TR knows/],
        ['no 1581 answer in reach of the detection', (r) => r[0].fill(0xea, WHEELS_DETECT_AT + 36), /detection is not one the TR knows/],
        ['no detection', (r) => r[0].fill(0xea), /detection is not one the TR knows/],
        ['the detection twice', (r) => (r[0] = Buffer.concat([r[0], r[0]])), /detection is not one the TR knows/],
      ]) {
        const r = other(change);
        assert.equal(r.status, 1, why);
        assert.match(r.err, error, why);
      }
    });
  });
}

test('Wheels 128 is loaded and entered in RAM bank 0', { skip }, () => {
  withHarness((launch) => {
    const r = launch(wheelsDisk(WHEELS.wheels128).disk, [], 'wheels128');
    assert.equal(r.status, 0, r.err);
    assert.deepEqual([0, 2, 4, 6].map((at) => r.rom.readUInt16LE(BOOT_PARAMS + at)), [0x2800, 38912 / SECTOR, 0x2800, 0x3e]);
  });
});
