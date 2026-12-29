// SPDX-License-Identifier: MIT
// USBHost_t36's isochronous OUT: the siTD words against EHCI 1.0 section 3.4, the
// microframe a packet starts in, and which frames the refill queues.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'iso_out_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'iso-out-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(line) {
  const ran = spawnSync(harness(), { input: line + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trim();
}

const play = (depth, waits) => run(`play ${depth} ${waits.join(' ')}`);

test('a packet that fits one start-split goes out whole', { skip }, () => {
  // 188 = 0xbc bytes: T-count 1, position "all", one microframe.
  assert.equal(run('route 5 3 0 0 bc 1 20201200'),
    '00000305 00000002 80bc0080 20201200 20202001 00000001');
});

test('a longer packet begins in one start-split and ends in the next, through its hub', { skip }, () => {
  // 192 = 0xc0 bytes: T-count 2, position "begin", two microframes.
  assert.equal(run('route 7 3 2 4 c0 1 20201f00'),
    '04020307 00000006 80c00080 20201f00 2020200a 00000001');
});

test('a packet never begins in microframe 0, even when that one is the emptiest', { skip }, () => {
  assert.equal(run('start 1 10 0 0 0 0 0 0 0 0'), 'microframe 1');
  assert.equal(run('start 2 10 0 9 9 9 9 9 9 9'), 'microframe 1');
});

test('a packet starts where the busiest microframe it uses is least busy', { skip }, () => {
  assert.equal(run('start 1 10 0 9 9 9 5 9 0 0'), 'microframe 4');
  assert.equal(run('start 2 10 0 9 0 9 5 5 0 0'), 'microframe 4');
});

test('no start-split goes out after microframe 5', { skip }, () => {
  assert.equal(run('start 1 10 0 9 9 9 9 5 0 0'), 'microframe 5');
  assert.equal(run('start 2 10 0 9 9 9 9 0 0 0'), 'microframe 1');
});

test('a stream is refused once every microframe would pass 80%', { skip }, () => {
  assert.equal(run('start 2 10 0 177 177 177 177 177 0 0'), 'microframe 1');
  assert.equal(run('start 2 10 0 178 178 178 178 178 0 0'), 'no room');
});

test('a refill every frame leaves no frame silent and stays within the depth', { skip }, () => {
  assert.equal(play(4, Array(200).fill(1)), 'silent 0 missed 0 furthest 4');
});

test('a refill two frames late still leaves none silent', { skip }, () => {
  assert.equal(play(4, Array(60).fill([1, 1, 3]).flat()), 'silent 0 missed 0 furthest 4');
});

test('a refill that comes too late counts the frames that went out empty', { skip }, () => {
  const { silent, missed } = play(4, [1, 1, 10, 1, 1, 1]).match(/silent (?<silent>\d+) missed (?<missed>\d+)/).groups;
  assert.ok(Number(silent) > 0);
  assert.equal(missed, silent);
});

test('a late refill resumes two frames ahead, at full depth', { skip }, () => {
  assert.equal(run('plan 10 12 4'), 'fill 3 from 12 missed 0');
  assert.equal(run('plan 10 11 4'), 'fill 3 from 12 missed 1');
  assert.equal(run('plan 31 30 4'), 'fill 3 from 1 missed 3');
});

test('a next slot past the depth is a stall that wrapped, not a full queue', { skip }, () => {
  assert.equal(run('plan 10 15 4'), 'fill 0 from 15 missed 0');
  assert.equal(run('plan 10 16 4'), 'fill 3 from 12 missed 28');
});
