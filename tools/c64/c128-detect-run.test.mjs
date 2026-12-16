// SPDX-License-Identifier: MIT
// build-c64.test.mjs keeps the committed headers run here in step with the source.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Mos6502 } from '../lib/mos6502.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const menuRegs = fs.readFileSync(path.join(root, 'Source/C64/MainMenuCRT/source/Menu_Regs.i'), 'utf8');
const rvtcC128 = parseInt(menuRegs.match(/rvtcC128 = 0b([01]+)/)[1], 2);

const LOAD = 0x1000;
const CALLER = 0x0200;
const IO = 0xd000;
const KERNAL = 0xe000;
const NTSC_60HZ = 0x03;
const LDA_D030_AND_2 = Buffer.from([0xad, 0x30, 0xd0, 0x29, 0x02]);

const MACHINES = [
  { name: 'a C128', d030: 0xfc, d03f: 0xff, c128: true },
  { name: 'a C64', d030: 0xff, d03f: 0xff, c128: false },
  { name: 'an unlocked Kawari, math result $00', d030: 0x00, d03f: 0x00, c128: false },
  { name: 'an unlocked Kawari, math result $FC', d030: 0xfc, d03f: 0x00, c128: false },
  { name: 'an unlocked Kawari, math result $FF', d030: 0xff, d03f: 0x00, c128: false },
  { name: 'an unlocked Kawari, every $D03F flag set', d030: 0x00, d03f: 0x7f, c128: false },
];

function cpuAtCheck(file, { d030, d03f }, onIoWrite = () => {}) {
  const header = fs.readFileSync(path.join(root, 'Source/Teensy/TRMenuFiles/ROMs', file), 'utf8');
  const image = Buffer.from([...header.slice(header.indexOf('{')).matchAll(/0x([0-9a-f]{2})/gi)].map((m) => parseInt(m[1], 16)));
  const check = image.indexOf(LDA_D030_AND_2);
  assert.notEqual(check, -1, `${file} has a C128 check`);
  assert.equal(image.indexOf(LDA_D030_AND_2, check + 1), -1, `${file} has only one C128 check`);

  const ram = new Uint8Array(0x10000);
  ram.set(image.subarray(check, check + 0x100), LOAD);
  const cpu = new Mos6502({
    read: (a) => (a === 0xd030 ? d030 : a === 0xd03f ? d03f : ram[a]),
    write: (a, v) => { if (a >= IO) onIoWrite(v); else ram[a] = v; },
  });
  cpu.pc = LOAD;
  cpu.s = 0xff;
  return cpu;
}

for (const machine of MACHINES) {
  test(`the menu reports ${machine.name} as a ${machine.c128 ? 'C128' : 'C64'}`, () => {
    let report = null;
    const cpu = cpuAtCheck('TeensyROMC64.h', machine, (v) => { report = v; });
    cpu.x = NTSC_60HZ;
    cpu.run(() => report !== null, 100);
    assert.equal(report, machine.c128 ? NTSC_60HZ | rvtcC128 : NTSC_60HZ);
  });

  test(`the C128 2MHz test ${machine.c128 ? 'runs' : 'refuses to run'} on ${machine.name}`, () => {
    const cpu = cpuAtCheck('C128FastTest.prg.h', machine);
    cpu.push((CALLER - 1) >> 8);
    cpu.push((CALLER - 1) & 0xff);
    // Accepted, it returns; refused, it calls the KERNAL to place its message
    cpu.run((c) => c.pc === CALLER || c.pc >= KERNAL, 100);
    assert.equal(cpu.pc === CALLER, machine.c128);
  });
}
