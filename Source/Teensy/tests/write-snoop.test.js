// SPDX-License-Identifier: MIT
// The write snoop tap: which addresses it watches, and its queue.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'write_snoop_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'write-snoop-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(...commands) {
  const ran = spawnSync(harness(), { input: commands.join('\n'), encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trim();
}

test('only the addresses asked for are watched, across pages and up to the last one', { skip }, () => {
  assert.equal(run('watched'), '');
  assert.equal(run('watch d400 d418', 'watched'), '1 d400-d418');
  assert.equal(run('watch d4fe d501', 'watched'), '1 d4fe-d501');
  assert.equal(run('watch 0 0', 'watch ffff ffff', 'watched'), '1 1 0000-0000 ffff-ffff');
});

test('ranges in one page share it', { skip }, () => {
  assert.equal(run('watch d400 d418', 'watch d420 d438', 'watch df40 df50', 'watched'),
    '1 1 1 d400-d418 d420-d438 df40-df50');
});

test('a range that needs too many pages is refused whole', { skip }, () => {
  assert.equal(run('watch d400 d6ff', 'watched'), '0');
  assert.equal(run('watch d400 d418', 'watch d500 d600', 'watched'), '1 0 d400-d418');
});

test('writes come out in order with their stamp, address and data', { skip }, () => {
  assert.equal(run('push 10 d400 ab', 'push 20 df50 0', 'pop', 'pop', 'pop'), '10:d400=ab 20:df50=00 empty');
});

test('a full queue keeps what it holds, counts what it loses, and goes on once drained', { skip }, () => {
  assert.equal(run('push 1 d400 1', 'counts'), 'dropped 0 high 1');
  const fill = [1, 2, 3, 4, 5, 6].map((n) => `push ${n} d400 ${n}`);
  assert.equal(run(...fill, 'counts', 'pop', 'push 7 d400 7', 'pop', 'pop', 'pop', 'pop', 'pop'),
    'dropped 2 high 4 1:d400=01 2:d400=02 3:d400=03 4:d400=04 7:d400=07 empty');
});
