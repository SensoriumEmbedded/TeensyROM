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

const X = 0, Y = 1, BUTTONS = 2, WHEEL = 6, FEATURES = 7;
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

const report = (dx, dy, buttons = 0, wheel = 0) => [`report ${dx} ${dy} ${buttons.toString(16)} ${wheel}`, 'poll'];
const read = (offset) => `r ${offset}`;
const signed = (byte) => (parseInt(byte, 16) << 24) >> 24;
const floorSteps = (counts, divider) => Math.floor(counts / divider) + 0;   // + 0 turns -0 into 0

test('the id is TRM at +3, the feature byte at +7 reads 0, and nothing answers from +8', { skip }, () => {
  assert.deepEqual(run([3, 4, 5, FEATURES, 8, 0x0f].map(read)), ['54', '52', '4d', '00', 'open', 'open']);
});

test('IOH_USBMouse answers IO1 reads of its registers and never drives a write', { skip }, () => {
  // a write the C64 makes must not be driven against it, and must not take movement either
  const writes = [0, 1, 2, 3, 4, 5, 6, 7].map((offset) => `io1 w ${offset}`);
  const reads = [0, 1, 2, 3, 4, 5, 6, 7, 8].map((offset) => `io1 r ${offset}`);
  const got = run([...report(3 * COUNTS_PER_STEP, 0, 1, 2), ...writes, ...reads]);
  assert.deepEqual(got, [...Array(8).fill('open'), '03', '00', '81', '54', '52', '4d', '02', '00', 'open']);
});

test('IOH_USBMouse answers IO2 reads at $DF30-$DF37 only, and never drives a write', { skip }, () => {
  const writes = [0x30, 0x32, 0x37].map((offset) => `io2 w ${offset.toString(16)}`);
  const reads = [0x00, 0x03, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0xb0].map((offset) => `io2 r ${offset.toString(16)}`);
  const got = run([...report(3 * COUNTS_PER_STEP, -2 * COUNTS_PER_STEP, 1, 2), ...writes, ...reads]);
  assert.deepEqual(got, [...Array(3).fill('open'), 'open', 'open', 'open', '03', 'fe', '81', '54', '52', '4d', '02', '00', 'open', 'open']);
});

// Today's shift floored; any divider must too, or the dead zone at 0 would be wider than a step.
for (const divider of [1, 3, 4, 31]) {
  test(`divider ${divider}: each read is the floored change in counts over the divider, in both directions`, { skip }, () => {
    const counts = [-1, -2, 5, 7, -9, 2, 30, -61, 1, 33];
    const lines = [`divider ${divider}`, 'init'];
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

test('a changed divider takes effect when the handler next starts', { skip }, () => {
  const got = run(['divider 1', ...report(8, 0), read(X), 'init', ...report(8, 0), read(X)]).map(signed);
  assert.deepEqual(got, [2, 8]);
});

test('the wheel at +6 counts notches since its last read, signed, with no divider', { skip }, () => {
  const got = run(['divider 31', 'init', ...report(0, 0, 0, 3), read(WHEEL), ...report(0, 0, 0, -2), ...report(0, 0, 0, -1), read(WHEEL), read(WHEEL), read(X)]).map(signed);
  assert.deepEqual(got, [3, -3, 0, 0]);
});

test('a large wheel movement arrives over several reads, 127 at most each', { skip }, () => {
  const got = run([...report(0, 0, 0, 100), ...report(0, 0, 0, 100), ...report(0, 0, 0, 100), ...Array(5).fill(read(WHEEL))]).map(signed);
  assert.deepEqual(got, [MAX_STEP, MAX_STEP, 300 - 2 * MAX_STEP, 0, 0]);
});

test('bit 7 of the buttons register is set from the start, so a driver can tell +6 and +7 answer', { skip }, () => {
  assert.deepEqual(run([read(BUTTONS), read(WHEEL), read(FEATURES)]), ['80', '00', '00']);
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

// A driver reads +0, +1 and +6 from its interrupt, so any read can land while PollUSBMouse
// is part way through updating the byte the next read will drive.
const axes = [
  { name: 'X', axis: 0, offset: X, move: (steps) => report(steps * COUNTS_PER_STEP, 0) },
  { name: 'Y', axis: 1, offset: Y, move: (steps) => report(0, steps * COUNTS_PER_STEP) },
  { name: 'the wheel', axis: 2, offset: WHEEL, move: (notches) => report(0, 0, 0, notches) },
];
for (const { name, axis, offset, move } of axes) {
  test(`${name}: a read landing during the poll's update neither repeats nor loses movement`, { skip }, () => {
    const unread = 100, more = 20;
    const lines = run([...move(unread), `race ${axis}`, ...move(more), ...Array(5).fill(read(offset))]);
    assert.equal(lines[0], `race ${unread.toString(16)}`);
    assert.deepEqual(lines.slice(1).map(signed), [more, 0, 0, 0, 0]);
  });

  test(`${name}: a read landing during the poll's update that leaves the same byte ready does not repeat movement`, { skip }, () => {
    const steps = 10;
    const lines = run([...move(steps), `race ${axis}`, ...move(steps), ...Array(3).fill(read(offset))]);
    assert.equal(lines[0], `race ${steps.toString(16).padStart(2, '0')}`);
    assert.deepEqual(lines.slice(1).map(signed), [steps, 0, 0]);
  });
}

test('a weak compare-exchange failing for no reason still leaves the new movement ready', { skip }, () => {
  assert.deepEqual(run(['spurious 0', ...report(20 * COUNTS_PER_STEP, 0), read(X)]).map(signed), [20]);
});

test('the handler starting discards movement from before it, both polled and still in the controller', { skip }, () => {
  const polled = report(40 * COUNTS_PER_STEP, 40 * COUNTS_PER_STEP, 0, 40);
  const pending = `report ${30 * COUNTS_PER_STEP} ${30 * COUNTS_PER_STEP} 0 30`;
  const got = run([...polled, pending, 'init', 'poll', read(X), read(Y), read(WHEEL), ...report(COUNTS_PER_STEP, -COUNTS_PER_STEP, 0, -1), read(X), read(Y), read(WHEEL)]).map(signed);
  assert.deepEqual(got, [0, 0, 0, 1, -1, -1]);
});

test('the handler starting clears buttons held before it', { skip }, () => {
  assert.deepEqual(run([...report(0, 0, 0b11), read(BUTTONS), 'init', read(BUTTONS)]), ['83', '80']);
});

test('the buttons register follows the latest report with bit 7 set, and keeps only bit 7 when the mouse is unplugged', { skip }, () => {
  const got = run([...report(0, 0, 0b101), read(BUTTONS), ...report(0, 0, 0b010), read(BUTTONS), 'unplug', 'poll', read(BUTTONS), read(WHEEL)]);
  assert.deepEqual(got, ['85', '82', '80', '00']);
});

test('a report the controller held when the mouse was unplugged is not delivered on replug', { skip }, () => {
  const got = run(['unplug', `report ${10 * COUNTS_PER_STEP} 0 1 5`, 'poll', 'plug', 'poll', read(X), read(BUTTONS), read(WHEEL)]);
  assert.deepEqual(got, ['00', '80', '00']);
});

// The TR menu's counts: MainMenu.asm steps the cursor once per wheel step and selects once
// for any number of clicks since it last looked.
const menuReport = (buttons, wheel = 0, dx = 0) => [`report ${dx} 0 ${buttons.toString(16)} ${wheel}`, 'menupoll'];

test('at the menu, wheel steps add to a running count, up positive, wrapping at 256', { skip }, () => {
  const got = run(['menuinit', ...menuReport(0, 1), ...menuReport(0, 2), ...menuReport(0, -4), ...menuReport(0, -127), ...menuReport(0, 127)]);
  assert.deepEqual(got, ['01 00', '03 00', 'ff 00', '80 00', 'ff 00']);
});

test('at the menu, a click counts on the left button going down, not while it is held or on release', { skip }, () => {
  const got = run(['menuinit', ...menuReport(1), ...menuReport(1, 0, 5), ...menuReport(0), ...menuReport(0b011), ...menuReport(0b010), ...menuReport(0b011)]);
  assert.deepEqual(got, ['00 01', '00 01', '00 01', '00 02', '00 02', '00 03']);
});

test('at the menu, the right and middle buttons and movement alone count nothing', { skip }, () => {
  const got = run(['menuinit', ...menuReport(0b110, 0, 40), ...menuReport(0, 0, -40)]);
  assert.deepEqual(got, ['00 00', '00 00']);
});

test('at the menu, a poll with no new report changes neither count, and a held button stays held', { skip }, () => {
  const got = run(['menuinit', ...menuReport(1, 1), 'menupoll', 'menupoll', ...menuReport(1)]);
  assert.deepEqual(got, ['01 01', '01 01', '01 01', '01 01']);
});

test('at the menu, unplugging with the button down lets the next press after replug count', { skip }, () => {
  const got = run(['menuinit', ...menuReport(1), 'unplug', 'menupoll', 'plug', ...menuReport(1)]);
  assert.deepEqual(got, ['00 01', '00 01', '00 02']);
});

test('the menu starting drops a wheel turn or press the controller still held from before', { skip }, () => {
  const got = run(['report 0 0 1 3', 'menuinit', 'menupoll', ...menuReport(0, 1)]);
  assert.deepEqual(got, ['00 00', '01 00']);
});
