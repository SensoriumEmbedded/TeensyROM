// SPDX-License-Identifier: MIT
// Multi IO's command mailbox (IOMailbox.h): status at $DF3E, command and reply bytes at $DF3F.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'io_mailbox_harness.cpp');
const MAILBOX = path.join(import.meta.dirname, '..', 'MinimalBoot', 'Common', 'IO_Handlers', 'IOMailbox.h');
const DEFS = path.join(import.meta.dirname, '..', 'MinimalBoot', 'Common', 'Common_Defs.h');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'io-mailbox-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

const hex = (...b) => b.map((x) => x.toString(16).padStart(2, '0').toUpperCase()).join(' ');
const IDLE = 0xa0, READY = 0x01, FULL = 0x02, BUSY = 0x04, LOST = 0x08;

test('idle reads $A0; an empty data register reads $00', { skip }, () => {
  assert.deepEqual(run(['status', 'r 2']), [`status ${hex(IDLE)}`, 'read 00 00']);
});

test('a command goes in at $DF3F and its reply comes back there, with status saying when', { skip }, () => {
  assert.deepEqual(run(['w 64 76', 'status', 'poll', 'get 2', 'busy 1', 'status', 'reply CC 64 0A', 'busy 0', 'status', 'r 3', 'status']), [
    `status ${hex(IDLE)}`, 'waiting 2', 'got 64 76', `status ${hex(IDLE | BUSY)}`, `status ${hex(IDLE | READY)}`, 'read CC 64 0A',
    `status ${hex(IDLE)}`,
  ]);
});

test('a full command ring says so, and a byte written then is lost until the C64 clears the mailbox', { skip }, () => {
  const fill = Array(127).fill('00').join(' ');
  assert.deepEqual(run([`w ${fill}`, 'status', 'w 01', 'status', 'poll', 'clear', 'status', 'poll']), [
    `status ${hex(IDLE | FULL)}`, `status ${hex(IDLE | FULL | LOST)}`, 'waiting 127', `status ${hex(IDLE | FULL)}`, 'waiting 0',
  ]);
  assert.deepEqual(run([`w ${fill}`, 'clear', 'poll', 'status']), ['waiting 0', `status ${hex(IDLE)}`]);
});

test('a reply the C64 doesn\'t read fills the ring and is marked lost; a clear drops it and the mark', { skip }, () => {
  const fill = Array(128).fill('41').join(' ');
  assert.deepEqual(run([`reply ${fill}`, 'status', 'clear', 'status', 'r 1', 'poll', 'status']), [
    'full', `status ${hex(IDLE | READY | LOST)}`, `status ${hex(IDLE | LOST)}`, 'read 00', 'waiting 0', `status ${hex(IDLE)}`,
  ]);
});

test('the rings wrap', { skip }, () => {
  const lines = [];
  const out = [];
  for (let i = 0; i < 300; i++) {
    lines.push(`w ${hex(i & 0xff)}`, 'poll', 'get 1', `reply ${hex(i & 0xff)}`, 'r 1');
    out.push('waiting 1', `got ${hex(i & 0xff)}`, `read ${hex(i & 0xff)}`);
  }
  assert.deepEqual(run(lines), out);
});

test('a refused command\'s bytes are dropped, so none of them runs as a command of its own', { skip }, () => {
  assert.deepEqual(run(['w 64 11 65 64', 'poll', 'get 1', 'drop', 'poll']), ['waiting 4', 'got 64', 'waiting 0']);
});

// Only $64xx tokens reach ProcessCommand(), and of those, reset to the menu, version info and launch file: what it already takes
// while a Special IO runs, less pause and the DMA / REU transfers into the program asking.
test('the commands the mailbox passes on are reset, version and launch; not pause, DMA or REU', { skip }, () => {
  const defs = fs.readFileSync(DEFS, 'utf8');
  const token = (name) => Number.parseInt(defs.match(new RegExp(`#define\\s+${name}\\s+0x([0-9A-Fa-f]{4})`))[1], 16);
  const yes = ['ResetC64Token', 'VersionInfoToken', 'LaunchFileToken'];
  const no = ['C64PauseOnToken', 'C64PauseOffToken', 'WriteC64MemToken', 'ReadC64MemToken', 'WriteREUToken', 'PingToken',
    'PostFileToken', 'DeleteFileToken', 'SetRTCToken', 'FWCheckToken'];
  for (const name of [...yes, ...no]) assert.equal(token(name) >> 8, 0x64, name);
  assert.deepEqual(run([...yes, ...no].map((n) => `allowed ${hex(token(n) & 0xff)}`)), [...yes.map(() => 'yes'), ...no.map(() => 'no')]);
  assert.match(fs.readFileSync(MAILBOX, 'utf8'), /#define MBX_Base\s+0x3E/);
});
