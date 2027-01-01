// SPDX-License-Identifier: MIT
// The USB Keyboard Out Special IO (IOH_UsbKbd.c): HID usage presses and releases written at
// $DF0B, boot-protocol reports out of the device port.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'usb_kbd_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'usb-kbd-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function runRaw(lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

// Each test starts the handler; its first, empty report is left out of what run() returns
function run(lines) {
  const out = runRaw(['init', ...lines]);
  assert.match(out[0], /^report 00 00 00 00 00 00 00/);
  return out.slice(1);
}

const press = (usage) => `w 0 ${usage.toString(16)}`;
const release = (usage) => `w 1 ${usage.toString(16)}`;
const report = (mods, ...keys) =>
  'report ' + [mods, ...keys, ...Array(6 - keys.length).fill(0)].map((b) => b.toString(16).padStart(2, '0')).join(' ');
const EMPTY = report(0);
const A = 0x04, B = 0x05, C = 0x06, D = 0x07, E = 0x08, F = 0x09, G = 0x0a, LSHIFT = 0xe1, LCTRL = 0xe0;

test('the version and status read back at $DF0B; the descriptor at $DF38 says USB Keyboard Out runs; nothing else answers', { skip }, () => {
  assert.deepEqual(run(['r 2', 'r 0', 'r 3', 'r 4', 'r ff']), ['read 02', 'read 01', 'read 00', 'open', 'open']);
  assert.deepEqual(run(['r2 38', 'r2 39', 'r2 3a', 'r2 3b', 'r2 3c', 'r2 3d', 'r2 3e', 'r2 00', 'r2 0a', 'r2 0f', 'r2 80']),
    ['read 54', 'read 52', 'read 00', 'read 04', 'read 00', 'read 00', 'open', 'open', 'open', 'open', 'open'], '"TR", then Mask2 $04');
  assert.deepEqual(runRaw(['io1']), ['none'], 'nothing in IO1: SwiftLink can have $DE00');
});

test('a press and a release are each a report, even within one poll', { skip }, () => {
  assert.deepEqual(run([press(A), 'poll', release(A), 'poll']), [report(0, A), EMPTY]);
  assert.deepEqual(run([press(A), release(A), 'poll']), [report(0, A), EMPTY]);
});

test('presses are counted per usage', { skip }, () => {
  assert.deepEqual(run([press(A), press(A), release(A), 'poll', release(A), 'poll', release(A), 'poll']),
    [report(0, A), EMPTY]);
});

test('modifiers go in the modifier byte', { skip }, () => {
  assert.deepEqual(run([press(LSHIFT), press(A), press(LCTRL), release(LSHIFT), 'poll']),
    [report(2), report(2, A), report(3, A), report(1, A)]);
});

test('keys stay in their slots, and a seventh waits for one', { skip }, () => {
  assert.deepEqual(run([A, B, C, D, E, F, G].map(press).concat([release(B), release(G), release(A), 'poll'])), [
    report(0, A), report(0, A, B), report(0, A, B, C), report(0, A, B, C, D), report(0, A, B, C, D, E),
    report(0, A, B, C, D, E, F), report(0, A, C, D, E, F, G), report(0, A, C, D, E, F), report(0, C, D, E, F),
  ]);
});

test('usages outside the boot report are ignored', { skip }, () => {
  assert.deepEqual(run([press(0), press(1), press(3), press(0x80), press(0xe8), press(0xff), release(A), 'poll']), []);
});

test('writing $DE02 releases everything, and so does the handler going away', { skip }, () => {
  assert.deepEqual(run([press(A), press(LSHIFT), 'w 2 0', 'poll', release(A), 'poll']),
    [report(0, A), report(2, A), EMPTY]);
  assert.deepEqual(run([press(A), 'poll', 'end']), [report(0, A), EMPTY]);
  assert.deepEqual(run(['end']), []);
});

test('the menu and remote launches end it whether or not it ran, and it starts again', { skip }, () => {
  assert.deepEqual(runRaw(['end', 'poll', 'end']), [], 'never started: nothing to release');
  assert.deepEqual(run([press(A), 'poll', 'end', 'end', 'poll']), [report(0, A), EMPTY]);
  assert.deepEqual(run([press(A), 'poll', 'end', 'init', press(B), 'poll']), [report(0, A), EMPTY, EMPTY, report(0, B)]);
  assert.deepEqual(run([press(A), 'poll', 'init', 'poll']), [report(0, A), EMPTY], 'started again while running');
  assert.deepEqual(run(['host 0', press(A), 'poll', 'end', 'end']), [`${report(0, A)} (no host)`, `${EMPTY} (no host)`],
    'ended twice with a release no host took');
});

test('with no memory to count keys in, it sends nothing and ends cleanly', { skip }, () => {
  assert.deepEqual(runRaw(['oom', 'init', press(A), 'poll', 'ms 5000', 'poll', 'end', 'end']), ['serial OOM UsbKbd']);
  assert.deepEqual(runRaw(['oom', 'init', press(A), 'poll', 'init', press(B), 'poll']), ['serial OOM UsbKbd', EMPTY, report(0, B)],
    'started again once memory is free');
});

test('a full queue says so, drops writes, and still takes a release-all', { skip }, () => {
  const fill = Array.from({ length: 63 }, (_, i) => press(0x04 + (i % 6)));
  const out = run([...fill, 'r 0', press(G), 'poll', 'r 0', release(A), 'poll']);
  assert.equal(out[0], 'read 03');
  assert.ok(!out.some((l) => l.includes(' 0a')), 'the 64th write was dropped');
  assert.equal(out.at(-2), report(0, A, B, C, D, E, F));
  assert.equal(out.at(-1), 'read 01', 'drained, and A is still held: it was pressed 11 times');

  const allUp = run([...fill, 'w 2 0', 'poll', press(B), 'poll']);
  assert.deepEqual(allUp, [EMPTY, report(0, B)], 'the presses queued before it never land');
});

test('a release-all landing on a full queue mid-poll drops only what came before it', { skip }, () => {
  const fill = Array.from({ length: 63 }, (_, i) => press(0x04 + (i % 6)));
  // while A's report goes out a slot frees: G fills it, the release-all finds the queue full,
  // and while the release's own report goes out B is pressed, after it
  const out = run([...fill, `onsend 1 0 ${G.toString(16)}`, 'onsend 1 2 0', `onsend 2 0 ${B.toString(16)}`, 'poll']);
  assert.deepEqual(out, [report(0, A), EMPTY, report(0, B)]);
});

test('held keys are released after 3 s with no register written', { skip }, () => {
  assert.deepEqual(run([press(A), 'poll', 'ms 2999', 'poll', 'ms 1', 'poll', 'ms 5000', 'poll']),
    [report(0, A), EMPTY]);
  assert.deepEqual(run([press(A), 'poll', 'ms 2000', 'w 3 fe', 'ms 2000', 'poll', 'ms 1000', 'poll']),
    [report(0, A), EMPTY]);
});

test('with no USB host the report waits for one, and the status says so', { skip }, () => {
  const out = run(['host 0', 'poll', 'r 0', press(A), 'poll', 'poll', 'host 1', 'poll', 'poll', 'r 0']);
  assert.deepEqual(out, ['read 00', report(0, A) + ' (no host)', report(0, A), 'read 01']);
});

test('the host LEDs read back at $DF0C', { skip }, () => {
  assert.deepEqual(run(['leds 2', 'poll', 'r 1']), ['read 02']);
});
