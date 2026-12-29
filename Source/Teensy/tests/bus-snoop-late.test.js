// SPDX-License-Identifier: MIT
// The address isrPHI2 gives the late bus snoop hook, and which images call it.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const COMMON = path.join(import.meta.dirname, '../MinimalBoot/Common');
const HARNESS_SOURCE = path.join(import.meta.dirname, 'bus_snoop_late_harness.cpp');
const read = (name) => fs.readFileSync(path.join(COMMON, name), 'utf8').replaceAll('\r\n', '\n');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

function isrCode() {
  const gate = read('Common_Defs.h').match(/^#if [^\n]*\n +#define FeatBusSnoopLate[^\n]*\n#endif\n/m);
  assert.ok(gate, 'FeatBusSnoopLate gate');
  const source = read('ISRs.c');
  const start = source.indexOf('FASTRUN void isrPHI2()');
  assert.ok(start >= 0, 'isrPHI2');
  return gate[0] + source.slice(start, source.indexOf('\n}\n', start) + 3);
}

const built = new Map();
function cycle(address, access, ...defines) {
  const key = defines.join(' ');
  if (!built.has(key)) {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'bus-snoop-late-'));
    const code = path.join(dir, 'isr.c');
    fs.writeFileSync(code, isrCode());
    const exe = path.join(dir, 'harness.exe');
    const result = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', `-DISR_CODE="${code.replaceAll('\\', '/')}"`,
      ...defines, HARNESS_SOURCE, '-o', exe], { encoding: 'utf8' });
    assert.equal(result.status, 0, result.stderr);
    built.set(key, exe);
  }
  const ran = spawnSync(built.get(key), [address, access], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trim();
}

test('the late snoop gets the whole address, and the IO handlers the offset in their page', { skip }, () => {
  assert.equal(cycle('d418', 'w'), 'late d418=5a');
  assert.equal(cycle('de00', 'w'), 'io1 00 late de00=5a');
  assert.equal(cycle('df42', 'w'), 'io2 42 late df42=5a');
  assert.equal(cycle('0000', 'w'), '');
  assert.equal(cycle('de00', 'r'), 'io1 00');
});

test('a minimal image calls the late snoop only as a host built with --host-bus-snoop', { skip }, () => {
  assert.equal(cycle('d418', 'w', '-DMinimumBuild'), '');
  assert.equal(cycle('d418', 'w', '-DMinimumBuild', '-DVM_HOST_BUS_SNOOP'), 'late d418=5a');
});
