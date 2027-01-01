// SPDX-License-Identifier: MIT
// The Multi IO service sets (IO_Handlers/IOServices.h): which services each board runs together, the settings page's rows and
// their settings, the a/A list cut to Special IO Off / On, menu programs' sets and the default services they keep, and that the
// IO map agrees with the handlers' own register splits.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'io_services_harness.cpp');
const COMMON = path.join(import.meta.dirname, '..', 'MinimalBoot', 'Common');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

const harnesses = {};
function harness(board) {
  if (harnesses[board]) return harnesses[board];
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'io-services-'));
  const out = path.join(dir, 'harness');
  const flags = board === 'tr-plus' ? ['-DTRPLUS'] : [];
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', ...flags, '-o', out, HARNESS_SOURCE],
    { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return (harnesses[board] = out);
}

function run(board, lines) {
  const ran = spawnSync(harness(board), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

// a picked set (EEPROM layout): one TDrive bit, reserved
const MIDI = 1, SWIFT = 2, REU = 4, GEORAM = 8, MOUSE = 16, TDRIVE = 32, DEBUG = 256, KREPL = 512, KBDOUT = 1024;
// a running set (IOS_Run): TDrive as its KERNAL or the agent (reserved registers in the IO map)
const KERNAL = 32, AGENT = 64;
const DATEL = 0, SEQUENTIAL = 1, PASSPORT = 2, NAMESOFT = 3;
const NOWEB = 8;        // cfg: SwiftLink without the browser
const TAGENT = 0x20;    // cfg: always run the TDrive agent
const ALLOW = 0x8000;   // cfg: untested sets allowed
const SIZE = (v) => v << 8;   // cfg: REU / GeoRAM size
const TYPES = [DATEL, SEQUENTIAL, PASSPORT, NAMESOFT];
const ROW = { midi: 0, swift: 1, reu: 2, georam: 3, krepl: 4, tdrive: 5, debug: 6, mouse: 7, untested: 8, kbdout: 9 };

const fits = (board, runMask, cfg = DATEL) => run(board, [`fits ${runMask} ${cfg}`])[0] === 'fits';
const possible = (board, mask, cfg = DATEL) => run(board, [`possible ${mask} ${cfg}`])[0] === 'yes';
const steps = (board, mask, cfg, row, n) => {
  const out = [];
  for (let i = 0; i < n; i++) {
    [mask, cfg] = run(board, [`steprow ${mask} ${cfg} ${row}`])[0].split(' ').map(Number);
    out.push(`${mask} ${cfg}`);
  }
  return out;
};
// steps with untested sets allowed, the cfg shown without that bit: what is possible, regardless of what has been tested
const stepsAny = (board, mask, cfg, row, n) =>
  steps(board, mask, cfg | ALLOW, row, n).map((l) => { const [m, c] = l.split(' ').map(Number); return `${m} ${c & ~ALLOW}`; });

// the compatibility list, as eepAdMultiIOMask1 values
const LISTED = [0x00, 0x01, 0x11, 0x21, 0x31, 0x02, 0x06, 0x12, 0x16, 0x22, 0x26, 0x32, 0x36, 0x04, 0x10, 0x14, 0x20, 0x24, 0x30,
  0x34, 0x08, 0x18];
const possibleFirstByte = (board, cfg) => {
  const out = [];
  for (let m = 0; m < 256; m++) if (possible(board, m, cfg)) out.push(m);
  return out;
};

test('the REU and Kernal Replace are TR+ only; GeoRAM, Debug and the rest run on both; TDrive is reserved', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['board', 'runboard']),
    [String(MIDI | SWIFT | REU | GEORAM | MOUSE | DEBUG | KREPL | KBDOUT), String(MIDI | SWIFT | REU | GEORAM | MOUSE | DEBUG | KREPL | KBDOUT)]);
  assert.deepEqual(run('tr', ['board', 'runboard']),
    [String(MIDI | SWIFT | GEORAM | MOUSE | DEBUG | KBDOUT), String(MIDI | SWIFT | GEORAM | MOUSE | DEBUG | KBDOUT)]);
  for (const bit of [REU, KREPL]) assert.ok(!possible('tr', bit), `bit ${bit} on the TR`);
  for (const board of ['tr', 'tr-plus']) {
    for (const bit of [TDRIVE, 0x40, 0x80, 0x800]) assert.ok(!possible(board, bit), `reserved bit ${bit}`);
    assert.ok(!possible(board, TDRIVE, TAGENT), 'TDrive as the agent is reserved too');
  }
});


test('every service runs on its own, MIDI as each type', { skip }, () => {
  for (const bit of [SWIFT, REU, GEORAM, MOUSE, KREPL, DEBUG, KBDOUT]) assert.ok(possible('tr-plus', bit), `bit ${bit}`);
  for (const bit of [SWIFT, GEORAM, MOUSE, DEBUG, KBDOUT]) assert.ok(possible('tr', bit), `bit ${bit}`);
  for (const type of TYPES) {
    assert.ok(possible('tr-plus', MIDI, type));
    assert.ok(possible('tr', MIDI, type));
  }
});

// Every listed set fits the IO map of the Multi IO layout. TDrive's are listed too, for when it is added, but no board offers its bit.
test('possible sets are the compatibility list, less TDrive\'s', { skip }, () => {
  const sorted = (l) => [...l].sort((a, b) => a - b);
  const plus = LISTED.filter((m) => !(m & TDRIVE));
  assert.deepEqual(possibleFirstByte('tr-plus', DATEL), sorted(plus));
  assert.deepEqual(possibleFirstByte('tr-plus', PASSPORT), sorted(plus));
  const tr = plus.filter((m) => !(m & REU));
  assert.deepEqual(possibleFirstByte('tr', DATEL), sorted(tr));
  assert.deepEqual(possibleFirstByte('tr', PASSPORT), sorted(tr));
});

test('sets off the list stay apart even where the map would hold them', { skip }, () => {
  for (const type of TYPES) assert.ok(!possible('tr-plus', MIDI | REU, type), 'MIDI and the REU both drive the IRQ');
  assert.ok(fits('tr-plus', MIDI | SWIFT, PASSPORT) && !possible('tr-plus', MIDI | SWIFT, PASSPORT),
    'Passport MIDI and SwiftLink: the map holds them, the list leaves them out');
  assert.ok(!possible('tr', GEORAM | SWIFT), 'GeoRAM fills IO1');
  assert.ok(!possible('tr-plus', GEORAM | REU), 'GeoRAM and the REU both take the RAM banks');
  assert.ok(possible('tr-plus', KREPL | REU | SWIFT), 'Kernal Replace shares the snoop with the REU, and answers no register');
});

test('Debug runs beside any set: it answers no register and holds nothing', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    const all = run(board, ['fitting 0'])[0].split(' ').map(Number);
    for (const m of all.filter((m) => !(m & DEBUG))) assert.ok(all.includes(m | DEBUG), `${board} set ${m} with Debug`);
    for (const m of possibleFirstByte(board, DATEL)) assert.ok(possible(board, m | DEBUG), `${board} picked set ${m} with Debug`);
  }
});

test('with untested sets allowed, each row steps through its settings, skipping those that do not fit, and back to Off', { skip }, () => {
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.midi, 5), ['1 0', '1 1', '1 2', '1 3', '0 3']);
  assert.deepEqual(stepsAny('tr-plus', SWIFT, 0, ROW.midi, 1), [`${SWIFT} 0`], 'no MIDI beside SwiftLink');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.reu, 2), [`${REU} 0`, '0 0'], 'the REU is On or Off');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.swift, 3), [`${SWIFT} ${NOWEB}`, `${SWIFT} 0`, '0 0'],
    'SwiftLink: On (a terminal), Web (with the browser), Off');
  assert.deepEqual(stepsAny('tr', MOUSE, PASSPORT, ROW.swift, 2), [`${MOUSE | SWIFT} ${PASSPORT | NOWEB}`, `${MOUSE | SWIFT} ${PASSPORT}`],
    'the browser bit leaves the MIDI type alone');
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(stepsAny(board, 0, 0, ROW.tdrive, 1), ['0 0'], 'TDrive\'s row (h) is reserved: it steps nowhere');
    assert.deepEqual(stepsAny(board, SWIFT, TAGENT, ROW.tdrive, 1), [`${SWIFT} ${TAGENT}`], 'and leaves the set and cfg alone');
  }
  assert.deepEqual(stepsAny('tr-plus', REU, 0, ROW.krepl, 1), [`${REU | KREPL} 0`], 'Kernal Replace beside the REU');
  assert.deepEqual(stepsAny('tr-plus', REU, 0, ROW.georam, 1), [`${REU} 0`], 'GeoRAM cannot join the REU');
  assert.deepEqual(stepsAny('tr-plus', 0, 0, ROW.georam, 2), [`${GEORAM} 0`, '0 0'], 'GeoRAM on the TR+');
  assert.deepEqual(stepsAny('tr', 0, 0, ROW.reu, 1), ['0 0'], 'the TR: no REU');
  assert.deepEqual(stepsAny('tr-plus', MIDI | MOUSE, DATEL, ROW.debug, 2), [`${MIDI | MOUSE | DEBUG} ${DATEL}`, `${MIDI | MOUSE} ${DATEL}`]);
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(stepsAny(board, 0, 0, ROW.kbdout, 2), [`${KBDOUT} 0`, '0 0'], 'USB Keyboard Out (q) is On or Off');
    assert.deepEqual(stepsAny(board, SWIFT | MOUSE, NOWEB, ROW.kbdout, 1), [`${SWIFT | MOUSE | KBDOUT} ${NOWEB}`],
      'and runs beside a set: it takes IO2 $0B-$0E, in the REU\'s repeats');
  }
  assert.deepEqual(stepsAny('tr-plus', 0, 0, 10, 1), ['0 0'], 'no row past u');
});

test('only sets run on hardware are offered, unless untested ones are allowed', { skip }, () => {
  assert.deepEqual(run('tr-plus', [`status 0 0`, `status ${SWIFT} 0`, `status ${SWIFT | DEBUG} 0`, `status ${SWIFT | REU} 0`,
    `status ${KREPL | REU} 0`, `status ${TDRIVE} 0`, `status ${MIDI | SWIFT} ${PASSPORT}`]),
  ['3', '3', '3', '1', '1', '0', '0'], 'none or one service (Debug aside) is tested; no set of two has been run yet');
  assert.deepEqual(run('tr', [`status ${SWIFT} 0`, `status ${SWIFT | MOUSE} 0`]), ['3', '1'], 'the TR the same');
  assert.deepEqual(steps('tr-plus', SWIFT, 0, ROW.reu, 1), [`${SWIFT} 0`], 'SwiftLink + REU is untested');
  assert.deepEqual(steps('tr-plus', SWIFT, ALLOW, ROW.reu, 2), [`${SWIFT | REU} ${ALLOW}`, `${SWIFT} ${ALLOW}`]);
  assert.deepEqual(steps('tr-plus', 0, 0, ROW.untested, 2), [`0 ${ALLOW}`, '0 0']);
  assert.deepEqual(steps('tr-plus', SWIFT | DEBUG, ALLOW | PASSPORT, ROW.untested, 1), [`${SWIFT | DEBUG} ${PASSPORT}`],
    'hiding untested sets keeps a tested one');
  assert.deepEqual(steps('tr-plus', SWIFT | REU, ALLOW | NOWEB, ROW.untested, 1), [`0 ${NOWEB}`], 'and clears an untested one');
  assert.deepEqual(run('tr-plus', [`saved ${SWIFT | REU} 0 0 0`, `saved ${SWIFT | REU} 0 0 128`]), ['0 0', `${SWIFT | REU} ${ALLOW}`],
    'the allow bit sits in the top of the second cfg byte');
});

test('the settings fields: Special IO On / Off, then each row in row order but TDrive\'s, each a fixed width', { skip }, () => {
  const size = Number(run('tr-plus', ['describesize'])[0]);
  const widths = [3, 13, 3, 3, 3, 3, 3, 3, 5, 3];
  const parse = (line) => {
    const fields = [...line.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
    assert.equal(Number(line.split(' ').at(-1)), size, 'the fields fill IOS_DescribeSize');
    assert.deepEqual(fields.map((f) => f.length), widths);
    return fields.map((f) => f.trimEnd());
  };
  //                                                          a      b MIDI          c SwiftLink  d REU  e GeoRAM  g KRepl  i Debug  f Mouse  r untested  q KbdOut
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${SWIFT} ${PASSPORT}`])[0]),
    ['On', '--', 'Web', '--', '--', '--', 'Off', '--', 'Hide', '--'], 'beside one service, only Debug keeps the set tested');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${SWIFT} ${PASSPORT | ALLOW}`])[0]),
    ['On', '--', 'Web', 'Off', '--', 'Off', 'Off', 'Off', 'Allow', 'Off']);
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${MIDI | MOUSE} ${PASSPORT | ALLOW}`])[0]),
    ['On', 'Passport/Sent', '--', '--', '--', 'Off', 'Off', 'On', 'Allow', 'Off']);
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${REU | KREPL | DEBUG} ${DATEL | ALLOW}`])[0]),
    ['On', '--', 'Off', 'On', '--', 'On', 'On', 'Off', 'Allow', 'Off'], 'the REU and Kernal Replace share the bus snoop');
  assert.deepEqual(parse(run('tr-plus', [`describe 1 ${SWIFT} ${NOWEB}`])[0])[2], 'On');
  assert.deepEqual(parse(run('tr', [`describe 0 0 ${NAMESOFT}`])[0]),
    ['Off', 'Off', 'Off', '--', 'Off', '--', 'Off', 'Off', 'Hide', 'Off']);
});

test('the settings page prints the ten fields where they fit on the line', { skip }, () => {
  const asm = fs.readFileSync(path.join(import.meta.dirname, '..', '..', 'C64', 'SettingsMenu', 'source', 'Pg_TRSettings.asm'),
    'utf8');
  const calls = [...asm.matchAll(/^(?:\+)?\s*\+MultiIOField\s+(\d+),\s*(\d+)/gm)].map((m) => [Number(m[1]), Number(m[2])]);
  const widths = [3, 13, 3, 3, 3, 3, 3, 3, 5, 3];
  assert.equal(calls.length, widths.length);
  calls.forEach(([, col], i) => assert.ok(col + widths[i] <= 40, `field ${i} at column ${col}`));
  const seen = new Set();
  calls.forEach(([row, col], i) => {
    for (let c = col; c < col + widths[i]; c++) {
      assert.ok(!seen.has(`${row}:${c}`), `field ${i} overlaps another at row ${row}, column ${c}`);
      seen.add(`${row}:${c}`);
    }
  });
});

test('the a/A list holds Special IO Off and On only', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(run(board, ['list']), ['IOH_None', 'IOH_MultiIO']);
    assert.deepEqual(run(board, ['step IOH_None IOH_Swiftlink', 'step IOH_MultiIO IOH_TeensyROM', 'step IOH_None IOH_None']),
      ['IOH_MultiIO', 'IOH_None', 'IOH_None']);
  }
  assert.deepEqual(run('tr-plus', ['step IOH_USBMouse IOH_UsbKbd', 'step IOH_UsbKbd IOH_MultiIO']), ['IOH_MultiIO', 'IOH_MultiIO']);
});

test('menu programs have sets that fit on their own', { skip }, () => {
  const sets = ['MIO_SwiftLink', 'MIO_USBMouse', 'MIO_REU', 'MIO_MIDIDatel', 'MIO_MIDISequential', 'MIO_MIDIPassport'];
  assert.deepEqual(run('tr-plus', sets.map((s) => `menuset ${s}`)),
    [`${SWIFT} 0`, `${MOUSE} 0`, `${REU} 0`, `${MIDI} ${DATEL}`, `${MIDI} ${SEQUENTIAL}`, `${MIDI} ${PASSPORT}`]);
  assert.deepEqual(run('tr', ['menuset MIO_REU']), ['0 0']);
  for (const board of ['tr', 'tr-plus']) {
    for (const line of run(board, sets.map((s) => `menuset ${s}`)).filter((l) => l !== '0 0')) {
      const [mask, cfg] = line.split(' ').map(Number);
      assert.ok(possible(board, mask, cfg), `${board} ${line}`);
    }
  }
});

// Programs the menu pairs with a set keep the default set's Kernal Replace and Debug, and a terminal the default REU too
// (IOSMenuSets); the REU tests run exactly their set. A merge that isn't allowed (not possible, or untested while those are
// hidden) runs the program's own set.
test('menu programs run their row of IOSMenuSets under the default set', { skip }, () => {
  assert.deepEqual(run('tr-plus', [
    `launch ${REU} MIO_SwiftLink ${NOWEB}`, `launch ${SWIFT | REU} MIO_REU 0`, `launch ${KREPL | DEBUG} MIO_MIDIPassport 0`,
    `launch ${DEBUG} MIO_USBMouse 0`,
  ]), [`${SWIFT} 0`, `${REU} 0`, `${MIDI} ${PASSPORT}`, `${MOUSE | DEBUG} 0`],
  'a SwiftLink program gets the browser; untested merges run the program\'s own set; Debug keeps one tested');
  // with untested sets allowed, whatever is possible
  assert.deepEqual(run('tr-plus', [
    `launch ${REU} MIO_SwiftLink ${ALLOW | NOWEB}`, `launch ${KREPL | DEBUG | GEORAM} MIO_MIDIDatel ${ALLOW | NOWEB | SEQUENTIAL}`,
    `launch ${REU | MOUSE} MIO_MIDIDatel ${ALLOW}`,
  ]), [`${SWIFT | REU} ${ALLOW}`, `${KREPL | DEBUG | MIDI} ${ALLOW | NOWEB | DATEL}`, `${MIDI} ${ALLOW}`]);
  assert.deepEqual(run('tr', [`launch ${MOUSE} MIO_SwiftLink 0`, 'launch 0 MIO_REU 0', `launch ${DEBUG} MIO_SwiftLink 0`]),
    [`${SWIFT} 0`, 'none', `${SWIFT | DEBUG} 0`]);
});

test('the saved size is the REU or GeoRAM\'s largest, up to what the board allows', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['rambanks 0 64', `rambanks ${SIZE(7)} 64`, `rambanks ${SIZE(8)} 64`, `rambanks ${SIZE(9)} 64`,
    `rambanks ${SIZE(14)} 64`, `rambanks ${SIZE(3)} 64`]), ['64', '16', '32', '64', '64', '64'],
  'autosize, 128 KB, 256 KB, 512 KB, 16 MB (capped), an unused value');
});

// The menu shuts Ethernet down, and SwiftLink's first dial starts it again after the REU has its banks.
test('with SwiftLink beside the REU, Multi IO keeps Ethernet\'s RAM2 free while the REU allocates, unless Ethernet is up', { skip }, () => {
  assert.deepEqual(run('tr-plus', [`ethroom ${SWIFT | REU} 0`, `ethroom ${SWIFT | REU | MOUSE} 0`, `ethroom ${SWIFT | REU} 1`,
    `ethroom ${REU | MOUSE} 0`, `ethroom ${SWIFT | MOUSE} 0`, 'ethroom 0 0']), ['99552', '99552', '0', '0', '0', '0']);
});

// A page with one service in it goes straight to that service's handler, unless that handler answers more of the page than the
// map gives it (GeoRAM's IO2); a page with two goes through the table. (Running sets.)
test('a page with one service goes straight to its handler', { skip }, () => {
  assert.deepEqual(run('tr-plus', ['direct 0 0', `direct ${MIDI} 0`, `direct ${SWIFT | REU} 0`, `direct ${KERNAL | SWIFT} 0`,
    `direct ${KERNAL | REU} 0`, `direct ${KERNAL | SWIFT | REU} 0`, `direct ${MOUSE} 0`, `direct ${GEORAM | MOUSE} 0`,
    `direct ${AGENT} 0`, `direct ${KREPL} 0`]),
  ['none / none', 'MIDI / none', 'SwiftLink / REU', 'table / TDrive KERNAL', 'TDrive KERNAL / table', 'table / table',
    'none / USB Mouse', 'GeoRAM / table', 'TDrive Agent / TDrive Agent', 'none / none']);
});

function sourceHex(file, name) {
  const text = fs.readFileSync(path.join(COMMON, file), 'utf8');
  const m = new RegExp(`#define\\s+${name}\\s+(0x[0-9a-fA-F]+|\\d+)`).exec(text);
  assert.ok(m, `${name} in ${file}`);
  return Number(m[1]);
}

// Multi IO hands each register to the service the map names, so the map has to agree with where the handlers themselves answer.
// TDrive isn't in this firmware yet, but the map keeps its registers for it: its mailbox, window and agent.
test('the IO map agrees with the registers the handlers answer, and keeps TDrive\'s', { skip }, () => {
  const mbox = 0x0a, win = 0x80, agent = 0x0a, agentRegs = 0x40;
  const enhanced = sourceHex('IO_Handlers/IOH_Swiftlink.c', 'IORegEnhancedSpeed');
  const runs = (board, mask, type = DATEL) => run(board, [`map ${mask} ${type}`]).map((l) => {
    const [page, lo, hi, ...service] = l.split(' ');
    return { page, lo: Number(lo), hi: Number(hi), service: service.join(' ') };
  });
  const first = (rs, service, page) => Math.min(...rs.filter((r) => r.service === service && r.page === page).map((r) => r.lo));
  const set = runs('tr-plus', KERNAL | SWIFT | REU);
  assert.equal(first(set, 'TDrive KERNAL', 'IO1'), mbox);
  assert.equal(first(set, 'TDrive KERNAL', 'IO2'), win);
  assert.ok(set.some((r) => r.service === 'SwiftLink' && r.page === 'IO1' && r.lo <= enhanced && enhanced <= r.hi));
  assert.ok(set.filter((r) => r.service === 'SwiftLink').every((r) => r.hi < mbox));
  const desc = sourceHex('IO_Handlers/IOServices.h', 'IOS_DescBase');
  assert.deepEqual(set.filter((r) => r.service === 'REU'), [{ page: 'IO2', lo: 0, hi: desc - 1, service: 'REU' },
    { page: 'IO2', lo: desc + 8, hi: win - 1, service: 'REU' }], 'the REU\'s repeats leave the descriptor and the mailbox alone');
  // the descriptor and the command mailbox after it (IOMailbox.h), whatever the set: IO2 $38-$3D, then $3E-$3F
  for (const [board, s] of [['tr-plus', 0], ['tr-plus', KERNAL | SWIFT | REU], ['tr', AGENT | MOUSE], ['tr-plus', GEORAM | MOUSE]]) {
    assert.deepEqual(runs(board, s).filter((r) => r.service === 'Descriptor'), [{ page: 'IO2', lo: desc, hi: desc + 7, service: 'Descriptor' }], `set ${s}`);
  }
  assert.equal(first(runs('tr', AGENT), 'TDrive Agent', 'IO1'), agent);
  const agentSet = runs('tr', AGENT | MIDI, PASSPORT);
  assert.deepEqual(agentSet.filter((r) => r.service === 'TDrive Agent'), [{ page: 'IO1', lo: agent, hi: 0xff, service: 'TDrive Agent' },
    { page: 'IO2', lo: agentRegs, hi: agentRegs + 7, service: 'TDrive Agent' },
    { page: 'IO2', lo: win, hi: 0xff, service: 'TDrive Agent' }]);
  // USB Keyboard Out at IO2 $0B-$0E, just past the REU's registers, in its repeats, clear of SwiftLink's IO1
  const kbd = runs('tr-plus', KBDOUT | SWIFT | REU);
  assert.deepEqual(kbd.filter((r) => r.service === 'USB Kbd Out'), [{ page: 'IO2', lo: 0x0b, hi: 0x0e, service: 'USB Kbd Out' }]);
  assert.ok(kbd.filter((r) => r.service === 'REU').every((r) => r.hi < 0x0b || r.lo > 0x0e), 'the REU repeats around it');
  assert.deepEqual(run('tr-plus', [`direct ${KBDOUT} 0`]), ['none / USB Kbd Out'], 'alone it takes IO2 directly, after the descriptor');
  // the mouse alone, in its own page of the layout wherever it runs: its eight registers, ID at $DF33
  const mouseBase = sourceHex('IO_Handlers/IOServices.h', 'IOS_MouseBase');
  for (const set of [REU | MOUSE, SWIFT | MOUSE, AGENT | MOUSE | SWIFT | REU, GEORAM | MOUSE]) {
    assert.deepEqual(runs('tr-plus', set).filter((r) => r.service === 'USB Mouse'), [{ page: 'IO2', lo: mouseBase, hi: mouseBase + 7, service: 'USB Mouse' }], `set ${set}`);
  }
});

test('the descriptor reads TR, then the running set in the EEPROM layout, with TDrive as it runs', { skip }, () => {
  const hex = (...b) => b.map((x) => x.toString(16).toUpperCase().padStart(2, '0')).join(' ');
  assert.deepEqual(run('tr-plus', [`desc 0 0`]), [hex(0x54, 0x52, 0, 0, 0, 0)], 'no services: TR and zeros');
  assert.deepEqual(run('tr-plus', [`desc ${KERNAL | SWIFT | REU} ${NOWEB | SIZE(9)}`]),
    [hex(0x54, 0x52, KERNAL | SWIFT | REU, 0, NOWEB, SIZE(9) >> 8)], 'TDrive KERNAL: Mask1 $20, Cfg1 $20 clear');
  assert.deepEqual(run('tr-plus', [`desc ${KERNAL} ${TAGENT}`]), [hex(0x54, 0x52, 0x20, 0, 0, 0)], 'a saved Agent bit that did not run is cleared');
  assert.deepEqual(run('tr', [`desc ${AGENT | MOUSE} 0`]), [hex(0x54, 0x52, 0x20 | MOUSE, 0, TAGENT, 0)],
    'the agent shows as TDrive with Cfg1 $20 (Auto on the TR), not as the running set\'s bit 6');
  assert.deepEqual(run('tr-plus', [`desc ${AGENT | KREPL} ${ALLOW}`]), [hex(0x54, 0x52, 0x20, KREPL >> 8, TAGENT, ALLOW >> 8)], 'Mask2 and Cfg2 in the high bytes');
  assert.deepEqual(run('tr-plus', [`desc ${SWIFT} ${TAGENT}`]), [hex(0x54, 0x52, SWIFT, 0, TAGENT, 0)], 'without TDrive, Cfg1 as saved');
});

test('saved bytes that were never written, from another layout, or a set that cannot run here, run nothing', { skip }, () => {
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(run(board, ['saved 255 255 255 255', 'saved 0 0 0 0', 'saved 0 8 0 0', 'saved 64 0 0 0']),
      [`0 ${NOWEB | TAGENT | 0x40 | ALLOW}`, '0 0', '0 0', '0 0'],
      'unwritten bytes or reserved bits; a reserved MIDI type and an unused size read as none');
    assert.deepEqual(run(board, ['saved 0 1 0 0']), [`${DEBUG} 0`], 'Debug lives in the second byte');
    assert.deepEqual(run(board, [`saved ${MIDI} 0 4 0`, `saved ${MIDI} 0 ${0x18 | SEQUENTIAL} 0`]),
      [`${MIDI} 0`, `${MIDI} ${NOWEB | SEQUENTIAL}`], 'a reserved MIDI type is Datel; reserved SwiftLink bits are dropped');
  }
  assert.deepEqual(run('tr-plus', [`saved 0 2 0 0`, `saved ${0x20 | 0x40} 0 0 0`, `saved ${0x20 | 0x80} 0 0 0`]),
    [`${KREPL} 0`, '0 0', '0 0'], 'Kernal Replace in the second byte; the old layout\'s TDrive Agent and Kernal Replace bits run nothing');
  for (const board of ['tr', 'tr-plus']) {
    assert.deepEqual(run(board, [`saved ${TDRIVE} 0 0 0`, `saved ${TDRIVE | SWIFT} 0 ${TAGENT} 128`]), ['0 0', `0 ${TAGENT | ALLOW}`],
      'TDrive is reserved: a set saved with it runs nothing');
  }
  assert.deepEqual(run('tr-plus', [`saved ${REU} 0 0 7`, `saved ${REU} 0 0 3`, `saved ${REU} 0 0 ${0x80 | 14}`, `saved ${GEORAM} 0 0 0`]),
    [`${REU} ${SIZE(7)}`, `${REU} 0`, `${REU} ${ALLOW | SIZE(14)}`, `${GEORAM} 0`], 'sizes 7-14 are kept, 1-6 read as autosize');
  assert.deepEqual(run('tr', ['saved 0 2 0 0']), ['0 0'], 'the TR: no Kernal Replace');
  assert.deepEqual(run('tr', [`saved ${GEORAM | MOUSE} 0 0 128`, `saved ${GEORAM | MOUSE} 0 0 0`, `saved ${REU} 0 0 0`]),
    [`${GEORAM | MOUSE} ${ALLOW}`, '0 0', '0 0'], 'an untested set runs only while untested sets are allowed');
});

test('USB Keyboard keeps its number, and Multi IO comes after it', { skip }, () => {
  // PR 124 put USB Keyboard right after USB Mouse; a saved Special IO is a number, so nothing after it may move.
  // Swift-Turbo No Web (after SwiftLink) moved them all up one, with eepSettingsVer 0x6416 to reset the saved numbers
  assert.deepEqual(run('tr-plus', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_MultiIO']), ['12', '13', '14']);
  assert.deepEqual(run('tr', ['num IOH_USBMouse', 'num IOH_UsbKbd', 'num IOH_MultiIO']), ['9', '10', '11']);
  for (const board of ['tr', 'tr-plus']) assert.ok(!run(board, ['list']).includes('IOH_UsbKbd'), `${board}: the slot isn't in the a/A list`);
});
