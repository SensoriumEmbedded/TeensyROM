// SPDX-License-Identifier: MIT
// When a DMA write takes R/W low. The VIC still has the memory just before Phi2 rises, and R/W low
// then can change the cells it is refreshing (DMA-Phi2-Timing.md).
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const COMMON = path.join(import.meta.dirname, '../MinimalBoot/Common');
const HARNESS_SOURCE = path.join(import.meta.dirname, 'dma_byte_harness.c');
const read = (name) => fs.readFileSync(path.join(COMMON, name), 'utf8').replaceAll('\r\n', '\n');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('cc') && !inCi && 'cc is not on PATH';

function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  return source.slice(start, source.indexOf('\n}\n', start) + 3);
}

const defines = read('Common_Defs.h');
const nS = (name) => Number(defines.match(new RegExp(`^#define Def_nS_${name}\\s+(\\d+)`, 'm'))[1]);
const SETS = ['PAL', 'NTSC', 'NTSC128'];

let harness;
function byte(kind, ba, set) {
  if (!harness) {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'dma-byte-'));
    const source = read('DMAControl.c');
    const code = path.join(dir, 'dma.c');
    fs.writeFileSync(code, 'static ' + body(source, 'inline void DataPortWriteWaitDMA(') + body(source, 'bool DMAByte(uint8_t'));
    const exe = path.join(dir, 'harness.exe');
    const built = spawnSync('cc', ['-std=gnu11', `-DDMA_CODE="${code.replaceAll('\\', '/')}"`, HARNESS_SOURCE, '-o', exe], { encoding: 'utf8' });
    assert.equal(built.status, 0, built.stderr);
    harness = exe;
  }
  const ran = spawnSync(harness, [kind, ba, nS(`DMASetup${set}`), nS('DMARWDelay'), nS(`DMADataHold${set}`)].map(String), { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  const lines = ran.stdout.trim().split(/\r?\n/);
  return { end: lines.pop(), at: Object.fromEntries(lines.map((line) => line.split(' ')).map(([what, when]) => [what, Number(when)])) };
}

test('a DMA write takes R/W low nS_DMARWDelay after the address and data, and lets it go before the address', { skip }, () => {
  for (const set of SETS) {
    const { end, at } = byte('w', 1, set);
    const setup = nS(`DMASetup${set}`);
    assert.equal(end, 'done');
    assert.deepEqual(at, { address: setup, data: setup, write: setup + nS('DMARWDelay'), read: setup + nS(`DMADataHold${set}`), release: setup + nS(`DMADataHold${set}`) }, set);
    assert.ok(at.write > at.address && at.write < at.read, set);
  }
});

test('a DMA read, and a cycle the VIC has, never take R/W low', { skip }, () => {
  for (const set of SETS) {
    assert.ok(!('write' in byte('r', 1, set).at), set);
    const skipped = byte('w', 0, set);
    assert.deepEqual([skipped.end, skipped.at], ['skipped', {}], set);
  }
});
