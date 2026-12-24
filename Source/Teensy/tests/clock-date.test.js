// SPDX-License-Identifier: MIT
// The RTC's build-date minimum, and the year and month steps of Settings page 6.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'clock_date_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = process.platform === 'win32' ? 'needs timegm' : !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'clock-date-'));
  harnessPath = path.join(dir, 'clock_date_harness');
  const built = spawnSync('c++', ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

const seconds = (iso) => Date.parse(`${iso}Z`) / 1000;

function run(...args) {
  const ran = spawnSync(harness(), args.map(String), { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return new Date(Number(ran.stdout) * 1000).toISOString().slice(0, 19);
}

const floor = (clock, build) => run('floor', seconds(clock), seconds(build));
const shift = (clock, months) => run('shift', seconds(clock), months);

test('every month the compiler can stamp is read', { skip }, () => {
  ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'].forEach((name, i) => {
    assert.equal(run('build', `${name} 19 2026`), `2026-${String(i + 1).padStart(2, '0')}-19T00:00:00`);
  });
});

test('a one-digit day, which the compiler pads with a space, is read', { skip }, () => {
  assert.equal(run('build', 'Dec  5 2026'), '2026-12-05T00:00:00');
});

test('a clock that lost its time starts at the build date', { skip }, () => {
  assert.equal(floor('2019-01-01T00:00:05', '2026-12-19T00:00:00'), '2026-12-19T00:00:00');
});

test('a clock at or after the build date is left alone', { skip }, () => {
  assert.equal(floor('2026-12-19T00:00:00', '2026-12-19T00:00:00'), '2026-12-19T00:00:00');
  assert.equal(floor('2031-03-04T05:06:07', '2026-12-19T00:00:00'), '2031-03-04T05:06:07');
});

test('a correct clock is left alone by a build stamped 14 hours ahead of UTC', { skip }, () => {
  assert.equal(floor('2026-12-18T10:00:00', '2026-12-19T00:00:00'), '2026-12-18T10:00:00');
});

test('a month step carries into the year and keeps the time of day', { skip }, () => {
  assert.equal(shift('2026-12-19T13:14:15', 1), '2027-01-19T13:14:15');
  assert.equal(shift('2027-01-19T13:14:15', -1), '2026-12-19T13:14:15');
});

test('a day the new month does not have becomes its last day', { skip }, () => {
  assert.equal(shift('2027-01-31T08:00:00', 1), '2027-02-28T08:00:00');
  assert.equal(shift('2028-01-31T08:00:00', 1), '2028-02-29T08:00:00');
  assert.equal(shift('2027-05-31T08:00:00', -1), '2027-04-30T08:00:00');
  assert.equal(shift('2028-02-29T08:00:00', 12), '2029-02-28T08:00:00');
  assert.equal(shift('2027-07-31T08:00:00', 1), '2027-08-31T08:00:00');
});

test('every month ends on its own last day', { skip }, () => {
  [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31].forEach((lastDay, i) => {
    assert.equal(shift('2026-12-31T08:00:00', i + 1), `2027-${String(i + 1).padStart(2, '0')}-${lastDay}T08:00:00`);
  });
});

test('a step out of 2000-2099 changes nothing', { skip }, () => {
  assert.equal(shift('2099-06-15T08:00:00', 12), '2099-06-15T08:00:00');
  assert.equal(shift('2099-12-15T08:00:00', 1), '2099-12-15T08:00:00');
  assert.equal(shift('2000-06-15T08:00:00', -12), '2000-06-15T08:00:00');
  assert.equal(shift('2000-01-15T08:00:00', -1), '2000-01-15T08:00:00');
});

test('the Settings page takes its AM/PM flag from the read the date came from', () => {
  // The C64's clock runs ahead of the RTC. Taking the flag from it on a page opened just before
  // midnight leaves the old date up until noon.
  const read = (file) => fs.readFileSync(path.join(import.meta.dirname, '../..', file), 'utf8').replaceAll('\r\n', '\n');
  const page = read('C64/SettingsMenu/source/Pg_TimeRTCSettings.asm');
  assert.match(page, /lda rRegLastHourBCD\+IO1Port\n\s*and #\$80\n\s*sta smcShownPmFlag\+1/);

  const handlers = read('Teensy/MinimalBoot/Common/IO_Handlers/StatusFunctions.c');
  const body = handlers.slice(handlers.indexOf('void MakeRTCDateStr()')).split('\n}')[0];
  assert.match(body, /C64TODfromRTC\(\);[\s\S]*Teensy3Clock\.get\(\)/);
});

test('every C64 program clears the tenths before it loads the RTC hour into the TOD', () => {
  // Over xx:59:59.9 the CIA still carries after the hour is written, so 12am read 1am.
  const root = path.join(import.meta.dirname, '../../C64');
  let loads = 0;
  for (const file of fs.readdirSync(root, { recursive: true }).filter((name) => name.endsWith('.asm'))) {
    const code = fs.readFileSync(path.join(root, file), 'latin1').split(/\r?\n/).map((line) => line.split(';')[0].trim()).filter(Boolean);
    code.forEach((line, at) => {
      if (line !== 'sta TODHoursBCD' || code[at - 1] !== 'lda rRegLastHourBCD+IO1Port') return;
      loads += 1;
      assert.match(code.slice(Math.max(0, at - 3), at).join('\n'), /lda #0\nsta TODTenthSecBCD/, `${file}: sta TODHoursBCD`);
    });
  }
  assert.ok(loads >= 5, `found ${loads} TOD loads`);
});
