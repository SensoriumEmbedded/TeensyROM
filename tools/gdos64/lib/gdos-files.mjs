// SPDX-License-Identifier: MIT
// GDOS64 1.03's own files, as a TeensyROM needs them: the TR USB mouse driver beside the stock ones, the two GeoDesk
// changes the mouse needs, the settings that go with it, and a start program that looks in the REU.
import { ENTRY, paddedName } from './geos-disk.mjs';

export const MOUSE_DRIVER_NAME = 'TR USB Mouse';
const STOCK_DRIVER = 'MicroMysX0';
const DRIVER_BASE = 0xfe80;
const DRIVER_SPACE = 0x17a;

// a GEOS info block without its two link bytes
const INFO = { load: 0x45, end: 0x47, class: 0x4b, author: 0x5f, text: 0x9e };
const INFO_STRING = 20;
const INFO_TEXT = 96;

// GD.INI, as the symbol files on the GDOS64 source disks lay it out: GDOS64's settings, then GeoDesk's
const INI = { version: 0, check: 1, drives: 7, inputDriver: 184, mouseWheel: 299, size: 508 };
const INI_VERSION = 0x07;
const INI_CHECK = 0xc0;
const NAME_FIELD = 17;
const WHEEL_ON = 0x80;
const WHEEL_PAGE_A_NOTCH = 0x2a;

// GD.FBOOT's start drive and the RAM expansion it starts from: drive 8, and the first 4 MB of a C= REU
const FBOOT_SETUP = { at: 17, stock: [0, 0, 0, 0, 0], reu: [8, 0x40, 0x40, 0, 0] };
const BASIC_START = 0x0801;
const JMP = 0x4c;
const START_JUMP = { opcode: 14, target: 15 };
// GD.FBOOT opens GD.INI on the last device used, and waits for ever if that was the keyboard or the tape
const USE_DRIVE_8 = [0xa9, 8, 0x85, 0xba, JMP];

// GeoDesk's long-press test keeps interrupts off and reads the port, so a driver that needs the interrupt to see the
// button go up never does. The replacement waits on mouseData with interrupts on.
const LONG_PRESS = Buffer.from(
  '0878a50148a9358501a9ff8d02dca0008c03dc8d00dca00f2c11d010fb2c11d030fbad01dc2910d00688d0eca0ff2ca0006885012898f00238601860', 'hex');
const LONG_PRESS_BY_MOUSEDATA = Buffer.from(
  'ad158548' + 'a90f8d1585' + 'ad0585' + '300b' + 'ad1585' + 'd0f6' + '688d15853860' + '688d15851860', 'hex');
const NOP = 0xea;

const notThisRelease = (what) => new Error(`${what} is not as GDOS64 1.03 has it`);

export function addMouseDriver(files, code) {
  const stock = files.get(STOCK_DRIVER);
  const entry = Buffer.from(stock.entry);
  const info = Buffer.from(stock.info);
  const write = (text, at, length) => info.fill(0, at, at + length).write(text, at, 'latin1');
  if (info.readUInt16LE(INFO.load) !== DRIVER_BASE) throw notThisRelease(STOCK_DRIVER);
  if (code.length > DRIVER_SPACE) throw new Error(`the mouse driver is ${code.length} bytes, over the ${DRIVER_SPACE} it has`);
  info.writeUInt16LE(DRIVER_BASE + code.length, INFO.end);
  write('InputDevice V1.0', INFO.class, INFO_STRING);
  write('TeensyROM', INFO.author, INFO_STRING);
  write('USB mouse on a TeensyROM.\rL/M/R: Click', INFO.text, INFO_TEXT);
  paddedName(MOUSE_DRIVER_NAME).copy(entry, ENTRY.name);
  files.set(MOUSE_DRIVER_NAME, { entry, info, data: code });
}

export function letGeoDeskSeeTheButtonGoUp(files) {
  const { records } = files.get('GEODESK');
  const holders = records.filter((record) => record?.includes(LONG_PRESS));
  if (holders.length !== 1) throw notThisRelease('GEODESK');
  const at = holders[0].indexOf(LONG_PRESS);
  holders[0].fill(NOP, at, at + LONG_PRESS.length).set(LONG_PRESS_BY_MOUSEDATA, at);
}

// The GD.INI that GDOS64 made, for these drives A to D, the TR mouse and its wheel
export function iniFor(stock, drives) {
  const data = Buffer.from(stock.data);
  const driver = data.subarray(INI.inputDriver, INI.inputDriver + NAME_FIELD);
  const asMade = data.length === INI.size && data[INI.version] === INI_VERSION && data[INI.check] === INI_CHECK
    && !driver.some(Boolean) && data[INI.mouseWheel] === WHEEL_PAGE_A_NOTCH;
  if (!asMade) throw notThisRelease('GD.INI');
  data.set(drives, INI.drives);
  driver.write(MOUSE_DRIVER_NAME, 'latin1');
  data[INI.mouseWheel] |= WHEEL_ON;
  return { entry: stock.entry, data };
}

export function startProgram(files) {
  const fboot = files.get('GD.FBOOT').data;
  const setup = Buffer.from(FBOOT_SETUP.stock);
  const known = fboot.readUInt16LE(0) === BASIC_START && fboot[START_JUMP.opcode] === JMP
    && fboot.subarray(FBOOT_SETUP.at, FBOOT_SETUP.at + setup.length).equals(setup);
  if (!known) throw notThisRelease('GD.FBOOT');
  const start = fboot.subarray(START_JUMP.target, START_JUMP.target + 2);
  const prg = Buffer.concat([fboot, Buffer.from(USE_DRIVE_8), start]);
  prg.set(FBOOT_SETUP.reu, FBOOT_SETUP.at);
  prg.writeUInt16LE(BASIC_START + fboot.length - 2, START_JUMP.target);
  return prg;
}
