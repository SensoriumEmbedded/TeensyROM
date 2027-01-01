// SPDX-License-Identifier: MIT
// Runs the Settings menu from its committed header on the host 6502 with a mocked TeensyROM (settings-sim.mjs) and checks the
// Special IO rows on the TeensyROM General page: each setting prints next to its key, a switches Special IO On and Off and Off
// greys the rows but keeps them, b-i (but h, reserved for TDrive), q and r step a row, and the menu stays on its page, on the TR and the TR+.
import test from 'node:test';
import assert from 'node:assert/strict';
import { commandExists } from '../lib/toolchain.mjs';
import { SettingsSim, R } from './settings-sim.mjs';

const skip = !commandExists('c++') && 'c++ is not on PATH';

const field = (sim, row, col, width = 3) => sim.screen()[row].slice(col, col + width).padEnd(width);
const DRKGREY = 11;

function page(board) {
  const sim = new SettingsSim({ board });
  assert.equal(sim.start(), 'idle');
  assert.equal(sim.press('2'), 'idle');
  assert.match(sim.screen()[2], /Config: TeensyROM General/);
  return sim;
}

// rows 5-9, the settings at columns 14 and 34, then q and r at column 29; h (TDrive) is reserved and has no row yet
const rows = (sim) => ({
  special: field(sim, 5, 14), midi: field(sim, 6, 14, 13), swift: field(sim, 7, 14), reu: field(sim, 8, 14),
  georam: field(sim, 9, 14), krepl: field(sim, 7, 34), debug: field(sim, 9, 34), mouse: field(sim, 5, 34),
  kbdout: field(sim, 14, 29), untested: field(sim, 15, 29, 5),
});

test('the TR+ page: Special IO Off greys the rows and keeps them, and b-i step them while it is On', { skip }, () => {
  const sim = page('tr-plus');
  assert.match(sim.screen()[5], /^.a.Special IO:Off .f.USB Mouse In:Off$/);
  assert.match(sim.screen()[7], /^.c. SwiftLink:Off .g. Kernal Repl:Off$/);
  assert.match(sim.screen()[14], /^ {4}.q. {4}USB Keyboard Out: Off$/);
  assert.match(sim.screen()[15], /^ {4}.r.  Untested IO combos: Hide$/);
  assert.match(sim.screen()[8], /^.d.       REU:Off$/, 'no TDrive row');
  assert.equal(sim.color(6, 14), DRKGREY);
  assert.equal(sim.press('d'), 'idle');
  assert.equal(sim.mask, 0, 'nothing changes while Special IO is Off');
  assert.equal(sim.press('a'), 'idle');
  assert.ok(sim.on);
  assert.notEqual(sim.color(6, 14), DRKGREY);
  for (const k of ['d', 'h', 'f', 'q']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, sim.cfg, field(sim, 5, 34), field(sim, 14, 29)], [4, 0, '-- ', '-- '],
    'h does nothing; the REU beside the mouse or USB Keyboard Out is untested');
  for (const k of ['r', 'g', 'f', 'b']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, sim.cfg], [4 | 16 | 512, 0x8000], 'untested sets allowed (the top bit of the second cfg byte): Kernal Replace and the mouse join');
  assert.deepEqual(rows(sim), { special: 'On ', midi: '--           ', swift: 'Off', reu: 'On ', georam: '-- ', krepl: 'On ',
    debug: 'Off', mouse: 'On ', kbdout: 'Off', untested: 'Allow' });
  assert.equal(sim.press('q'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 14, 29)], [4 | 16 | 512 | 1024, 'On '], 'q: USB Keyboard Out joins the set');
  assert.equal(sim.press('q'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 14, 29)], [4 | 16 | 512, 'Off'], 'and leaves it');
  assert.match(sim.screen()[8], /^.d.       REU:On$/);
  assert.equal(sim.press('A'), 'idle');
  assert.ok(!sim.on);
  assert.deepEqual([sim.mask, field(sim, 8, 14), sim.color(8, 14)], [4 | 16 | 512, 'On ', DRKGREY]);
  assert.ok(!sim.log.some((l) => /scrolled|PLOT/.test(l)), sim.log.join('; '));
});

test('the TR page offers GeoRAM, not the REU or Kernal Replace', { skip }, () => {
  const sim = page('tr');
  assert.equal(sim.press('a'), 'idle');
  assert.deepEqual([field(sim, 8, 14), field(sim, 9, 14), field(sim, 7, 34)], ['-- ', 'Off', '-- ']);
  for (const k of ['d', 'g', 'e']) assert.equal(sim.press(k), 'idle');
  assert.equal(sim.mask, 8);
  assert.equal(field(sim, 9, 14), 'On ');
  for (const k of ['e', 'h']) assert.equal(sim.press(k), 'idle');
  assert.deepEqual([sim.mask, sim.cfg], [0, 0], 'GeoRAM Off again; h does nothing');
  assert.equal(sim.press('q'), 'idle');
  assert.deepEqual([sim.mask, field(sim, 14, 29)], [1024, 'On '], 'USB Keyboard Out runs on the TR too');
});

// The REU rows sit under the Multi IO rows (s/S, t), and the User Interface/other settings keep the page of their own on +.
test('the TR+ page keeps the REU size and the freezer REU under the Multi IO rows, and + holds none of them', { skip }, () => {
  const sim = page('tr-plus');
  assert.match(sim.screen()[16], /^ {2}.s\/S. {8}TR\+ REU Size: Auto \(RAM\)/);
  assert.match(sim.screen()[17], /^ {4}.t.RR\/FC3-101\/SS TR\+REU: On/);
  assert.equal(sim.press('t'), 'idle');
  assert.equal(sim.io1[R.rwRegPwrUpDefaults3] & R.rpud3FreezerREUDisable, R.rpud3FreezerREUDisable, 't turns the freezer REU off');
  assert.match(sim.screen()[17], /TR\+REU: Off/);
  assert.equal(sim.press('s'), 'idle');
  assert.equal(sim.io1[R.rwRegMultiIOCfg2] & R.rmio2RAMSizeMask, R.rmio2RAMSizeMin, 's steps the REU size to 128K');
  assert.equal(sim.press('+'), 'idle');
  assert.match(sim.screen()[2], /Config: User Interface\/Other/);
  assert.ok(!sim.screen().some((l) => /Untested IO combos|Special IO|TR\+REU/.test(l)), 'the Multi IO and REU rows stay on the General page');
  assert.ok(!sim.log.some((l) => /scrolled|PLOT/.test(l)), sim.log.join('; '));
});
