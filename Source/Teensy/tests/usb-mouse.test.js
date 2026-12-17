// SPDX-License-Identifier: MIT
// The USB mouse registers GeoRAM serves at $DF00, held to the register map in USBMouse.c, and
// IOH_USBMouse's IO1 handler that serves them alone at $DE00.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'usb_mouse_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

const X = 0, Y = 1, BUTTONS = 2;
const COUNTS_PER_STEP = 4;   // the divider with the setting never changed
const MAX_STEP = 127;

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'usb-mouse-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  // A MinGW build of the harness writes its lines as \r\n: stdout is in text mode there.
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

const report = (dx, dy, buttons = 0) => [`report ${dx} ${dy} ${buttons.toString(16)}`, 'poll'];
const read = (offset) => `r ${offset}`;
const signed = (byte) => (parseInt(byte, 16) << 24) >> 24;
const floorSteps = (counts, divider) => Math.floor(counts / divider) + 0;   // + 0 turns -0 into 0

test('the id is TRM at +3, and nothing answers after it', { skip }, () => {
  assert.deepEqual(run([3, 4, 5, 6, 7].map(read)), ['54', '52', '4d', 'open', 'open']);
});

test('IOH_USBMouse answers IO1 reads of its registers and never drives a write', { skip }, () => {
  // a write the C64 makes must not be driven against it, and must not take movement either
  const writes = [0, 1, 2, 3, 4, 5].map((offset) => `io1 w ${offset}`);
  const reads = [0, 1, 2, 3, 4, 5, 6].map((offset) => `io1 r ${offset}`);
  const got = run([...report(3 * COUNTS_PER_STEP, 0, 1), ...writes, ...reads]);
  assert.deepEqual(got, [...Array(6).fill('open'), '03', '00', '01', '54', '52', '4d', 'open']);
});

// Today's shift floored; any divider must too, or the dead zone at 0 would be wider than a step.
for (const divider of [1, 3, 4, 31]) {
  test(`divider ${divider}: each read is the floored change in counts over the divider, in both directions`, { skip }, () => {
    const counts = [-1, -2, 5, 7, -9, 2, 30, -61, 1, 33];
    const lines = [`settings ${divider.toString(16)}`, 'init'];
    const expected = [];
    let total = 0;
    for (const c of counts) {
      lines.push(...report(c, -c), read(X), read(Y));
      expected.push(floorSteps(total + c, divider) - floorSteps(total, divider), floorSteps(-total - c, divider) - floorSteps(-total, divider));
      total += c;
    }
    assert.deepEqual(run(lines).map(signed), expected);
  });
}

test('a stored divider of 0 reads as 4, and only bits 4:0 of the settings byte are the divider', { skip }, () => {
  const got = run(['settings 0', 'init', ...report(40, 0), read(X), 'settings e3', 'init', ...report(30, 0), read(X)]).map(signed);
  assert.deepEqual(got, [10, 10]);
});

test('a changed divider takes effect when the handler next starts', { skip }, () => {
  const got = run(['settings 1', ...report(8, 0), read(X), 'init', ...report(8, 0), read(X)]).map(signed);
  assert.deepEqual(got, [2, 8]);
});

test('a large movement arrives over several reads, 127 at most each, then the remainder', { skip }, () => {
  const steps = 300;
  const got = run([...report(steps * COUNTS_PER_STEP, 0), ...Array(5).fill(read(X))]).map(signed);
  assert.deepEqual(got, [MAX_STEP, MAX_STEP, steps - 2 * MAX_STEP, 0, 0]);
});

test('X and Y keep their own movement, whatever order they are read in', { skip }, () => {
  const got = run([...report(200 * COUNTS_PER_STEP, -150 * COUNTS_PER_STEP), ...[X, Y, Y, X, Y, X, X].map(read)]).map(signed);
  assert.deepEqual(got, [127, -127, -23, 73, 0, 0, 0]);
});

test('counts below a step carry over to the next report, rounding toward negative', { skip }, () => {
  assert.deepEqual(run([...report(3, -1), read(X), read(Y), ...report(1, 0), read(X), read(Y)]).map(signed), [0, -1, 1, 0]);
});

// A driver reads +0 and +1 from its interrupt, so any read can land while PollUSBMouse
// is part way through updating the byte the next read will drive.
for (const axis of [X, Y]) {
  test(`axis ${axis}: a read landing during the poll's update neither repeats nor loses movement`, { skip }, () => {
    const unread = 100, more = 20;
    const move = (steps) => report(axis === X ? steps * COUNTS_PER_STEP : 0, axis === Y ? steps * COUNTS_PER_STEP : 0);
    const lines = run([...move(unread), `race ${axis}`, ...move(more), ...Array(5).fill(read(axis))]);
    assert.equal(lines[0], `race ${unread.toString(16)}`);
    assert.deepEqual(lines.slice(1).map(signed), [more, 0, 0, 0, 0]);
  });

  test(`axis ${axis}: a read landing during the poll's update that leaves the same byte ready does not repeat movement`, { skip }, () => {
    const steps = 10;
    const move = (n) => report(axis === X ? n * COUNTS_PER_STEP : 0, axis === Y ? n * COUNTS_PER_STEP : 0);
    const lines = run([...move(steps), `race ${axis}`, ...move(steps), ...Array(3).fill(read(axis))]);
    assert.equal(lines[0], `race ${steps.toString(16).padStart(2, '0')}`);
    assert.deepEqual(lines.slice(1).map(signed), [steps, 0, 0]);
  });
}

test('a weak compare-exchange failing for no reason still leaves the new movement ready', { skip }, () => {
  assert.deepEqual(run(['spurious 0', ...report(20 * COUNTS_PER_STEP, 0), read(X)]).map(signed), [20]);
});

test('the handler starting discards movement from before it, both polled and still in the controller', { skip }, () => {
  const polled = report(40 * COUNTS_PER_STEP, 40 * COUNTS_PER_STEP);
  const pending = `report ${30 * COUNTS_PER_STEP} ${30 * COUNTS_PER_STEP} 0`;
  const got = run([...polled, pending, 'init', 'poll', read(X), read(Y), ...report(COUNTS_PER_STEP, -COUNTS_PER_STEP), read(X), read(Y)]).map(signed);
  assert.deepEqual(got, [0, 0, 1, -1]);
});

test('the buttons register follows the latest report, and clears when the mouse is unplugged', { skip }, () => {
  const got = run([...report(0, 0, 0b101), read(BUTTONS), ...report(0, 0, 0b010), read(BUTTONS), 'unplug', 'poll', read(BUTTONS)]);
  assert.deepEqual(got, ['05', '02', '00']);
});

test('a report the controller held when the mouse was unplugged is not delivered on replug', { skip }, () => {
  const got = run(['unplug', `report ${10 * COUNTS_PER_STEP} 0 1`, 'poll', 'plug', 'poll', read(X), read(BUTTONS)]);
  assert.deepEqual(got, ['00', '00']);
});
