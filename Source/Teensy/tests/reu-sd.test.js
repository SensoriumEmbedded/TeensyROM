// SPDX-License-Identifier: MIT
// The REU sized by the TR menu's setting, and kept on the SD card when that is over 512K (REUSD.c).
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'reu_sd_harness.cpp');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'reu-sd-'));
  harnessPath = path.join(dir, 'harness');
  // the REU's DMA loops spin on an empty body, which the firmware's own build allows
  const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-empty-body', '-o', harnessPath,
    HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function run(lines) {
  const ran = spawnSync(harness(), { input: lines.join('\n') + '\n', encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

const hex = (n) => n.toString(16);
const COMPLETE = '50';            // Complete, and the 1764/1750 chip bit
const FAULT = '30';               // Fault, and the chip bit
const STASH = 0, FETCH = 1, SWAP = 2, VERIFY = 3;
// the byte the harness's fill puts N bytes past its start
const filled = (seed, n) => hex(256 + ((seed + n * 7 + (n >> 8)) & 0xff)).slice(1);
const xfer = (type, c64, reu, len, ctl = 0) => `xfer ${type} ${hex(c64)} ${hex(reu)} ${hex(len)} ${hex(ctl)}`;
// 28 banks: the page table and 27 pages of cache
const SETTING = { '1M': 'a', '2M': 'b', '4M': 'c', '8M': 'd', '16M': 'e' };
const sdReu = (size = '1M', banks = 0x1c) => [`setting ${SETTING[size]}`, `ram ${hex(banks)}`, 'init'];

test('Auto is as much RAM as there is, loaded from the image chosen in the TR menu', { skip }, () => {
  assert.deepEqual(run(['ram 2c', 'init', 'state', 'save', 'saved']), ['ram 40000 SD:/reu.reu', 'SD:/reu.reu']);
});

test('the setting is 2^(10+value) bytes: up to 512K in RAM, more on the card', { skip }, () => {
  const state = (value) => run([`setting ${hex(value)}`, 'ram 40', 'init', 'state'])[0];
  assert.deepEqual([7, 8, 9].map(state), ['ram 20000 SD:/reu.reu', 'ram 40000 SD:/reu.reu', 'ram 80000 SD:/reu.reu']);
  assert.deepEqual([10, 11, 12, 13, 14].map(state),
    ['100000', '200000', '400000', '800000', '1000000'].map((size) => `sd ${size} 3f /reu.reu`));
});

test('an unused value is Auto, and the setting\'s other bits do not count', { skip }, () => {
  for (const value of [1, 6, 0xf, 0xf0])
    assert.deepEqual(run([`setting ${hex(value)}`, 'ram 40', 'init', 'state']), ['ram 80000 SD:/reu.reu'], `value ${value}`);
  assert.deepEqual(run(['setting fa', 'ram 40', 'init', 'state']), ['sd 100000 3f /reu.reu']);
});

test('512K where less than that fits is a smaller RAM REU, not one on the card', { skip }, () => {
  assert.deepEqual(run(['setting 9', 'ram 3f', 'init', 'state', 'exists /reu.reu']), ['ram 40000 SD:/reu.reu', 'no']);
});

// Multi IO beside SwiftLink holds Ethernet's RAM2 back while the REU allocates; a saved size still wins.
test('held short of RAM, a saved size goes on the card at that size, or no REU runs; autosize and a size that fits stay in RAM', { skip }, () => {
  assert.deepEqual(run(['short', 'setting 9', 'ram 14', 'init', 'state', 'size']), ['sd 80000 13 /reu.reu', '80000']);
  assert.deepEqual(run(['short', 'setting 8', 'ram 14', 'init', 'state']), ['sd 40000 13 /reu.reu']);
  assert.deepEqual(run(['short', 'setting 8', 'ram 20', 'init', 'state', 'exists /reu.reu']), ['ram 40000 SD:/reu.reu', 'no']);
  assert.deepEqual(run(['short', 'ram 14', 'init', 'state']), ['ram 20000 SD:/reu.reu']);
  assert.deepEqual(run(['short', 'card gone', 'setting 9', 'ram 14', 'init', 'state', 'begins']), ['off', '0']);
  assert.deepEqual(run(['short', 'card free 40000', 'setting 9', 'ram 14', 'init', 'state', 'exists /reu.reu']), ['off', 'no']);
  assert.deepEqual(run(['short', 'setting 9', 'ram 14', 'init', 'free', 'setting 9', 'ram 14', 'card gone', 'init', 'state']), ['ram 20000 SD:/reu.reu'],
    'only the next start');
});

test('with no card in the slot, a size for the card is a RAM REU, without beginning the card', { skip }, () => {
  assert.deepEqual(run(['card gone', 'setting e', 'ram 40', 'init', 'state', 'begins']), ['ram 80000 SD:/reu.reu', '0']);
});

test('more than RAM holds puts the REU in its file on the card, made that size, with RAM caching it', { skip }, () => {
  assert.deepEqual(run([...sdReu('16M'), 'state', 'size']), ['sd 1000000 1b /reu.reu', '1000000']);
});

test('the file on the card is the image chosen in the TR menu, or /reu.reu if that is not on the card', { skip }, () => {
  assert.deepEqual(run(['image SD:/games/big.reu', ...sdReu('2M'), 'state', 'size']), ['sd 200000 1b /games/big.reu', '200000']);
  assert.deepEqual(run(['image sd:/x.reu', ...sdReu('2M'), 'state']), ['sd 200000 1b /x.reu']);
  for (const image of ['USB:/big.reu', 'SD:', 'SD:/', ''])
    assert.deepEqual(run([`image ${image}`, ...sdReu('2M'), 'state']), ['sd 200000 1b /reu.reu'], image);
});

test('fewer banks than the smallest REU is no REU; the fewest it starts with cache an SD-backed one', { skip }, () => {
  assert.deepEqual(run(['setting a', 'ram a', 'init', 'state']), ['off']);
  assert.deepEqual(run(['setting c', 'ram 10', 'init', 'state']), ['sd 400000 f /reu.reu']);
});

test('a card without room for the file leaves it as it was, and the REU is as much RAM as there is', { skip }, () => {
  // made here: removed, not left filling the card
  assert.deepEqual(run(['setting e', 'ram 1c', 'card free 100000', 'init', 'state', 'exists /reu.reu']),
    ['ram 20000 SD:/reu.reu', 'no']);
  // already there: cut back to the size it had
  assert.deepEqual(run([...sdReu('1M'), 'free', 'card free 80000', 'setting b', 'init', 'state', 'size']),
    ['ram 20000 SD:/reu.reu', '100000']);
});

test('a stash beyond the cache holds the C64 until the main loop has read its pages in, then completes', { skip }, () => {
  const out = run([...sdReu(), 'fill 1000 8000 5', 'sum 1000 8000', xfer(STASH, 0x1000, 0xf0000, 0x8000), 'poll',
    'fill 1000 8000 0', xfer(FETCH, 0x1000, 0xf0000, 0x8000), 'sum 1000 8000']);
  // the fetch finds the pages the stash brought in still cached
  assert.deepEqual(out.slice(1), ['10 held', COMPLETE, COMPLETE, out[0]]);
});

test('what the C64 stashes survives being evicted, and reaches the file', { skip }, () => {
  // 64K at a time through 27 pages of cache: each stash evicts what the one before left
  const lines = [...sdReu()];
  for (let block = 0; block < 8; block++) lines.push(`fill 0 10000 ${hex(block * 3 + 1)}`, xfer(STASH, 0, block * 0x10000, 0x10000), 'poll');
  for (let block = 0; block < 8; block++) lines.push(`fill 0 10000 ${hex(block * 3 + 1)}`, 'sum 0 10000', 'fill 0 10000 0', xfer(FETCH, 0, block * 0x10000, 0x10000), 'poll', 'sum 0 10000');
  lines.push('free', 'file 0', 'file 70000', 'file 7ffff');
  const out = run(lines).slice(16);
  for (let block = 0; block < 8; block++) {
    const [want, , , got] = out.slice(block * 4, block * 4 + 4);
    assert.equal(got, want, `block ${block}`);
  }
  assert.deepEqual(out.slice(32), [filled(1, 0), filled(22, 0), filled(22, 0xffff)]);
});

test('all 16M holds what the C64 stashes, as an REU checker writes and verifies it, 64K at a time', { skip }, () => {
  const lines = [...sdReu('16M', 0x40)];
  for (let bank = 0; bank < 256; bank++) lines.push(`fill 0 10000 ${hex(bank)}`, xfer(STASH, 0, bank * 0x10000, 0x10000), 'poll');
  for (let bank = 0; bank < 256; bank++) lines.push(`fill 0 10000 ${hex(bank)}`, xfer(VERIFY, 0, bank * 0x10000, 0x10000), 'poll');
  const out = run(lines);
  assert.equal(out.length, 1024);
  out.forEach((status, at) => { if (at % 2) assert.equal(status, COMPLETE, `bank ${hex(at >> 1 & 0xff)}`); });
});

test('a transfer that runs off the end of the REU wraps to its start, as the 8726\'s address counter does', { skip }, () => {
  const out = run([...sdReu(), 'fill 0 4000 9', 'sum 0 4000', xfer(STASH, 0, 0xfe000, 0x4000), 'poll',
    'fill 0 4000 0', xfer(FETCH, 0, 0xfe000, 0x4000), 'poll', 'sum 0 4000', 'free', 'file fe000', 'file 0']);
  assert.equal(out[5], out[0]);
  assert.deepEqual(out.slice(6), [filled(9, 0), filled(9, 0x2000)]);
});

test('swap and verify through the cache', { skip }, () => {
  const out = run([...sdReu(), 'fill 0 2000 3', xfer(STASH, 0, 0x80000, 0x2000), 'poll',
    'fill 0 2000 3', xfer(VERIFY, 0, 0x80000, 0x2000), 'poll',
    'poke 10 ff', xfer(VERIFY, 0, 0x80000, 0x2000), 'poll',
    'fill 0 2000 40', 'sum 0 2000', xfer(SWAP, 0, 0x80000, 0x2000), 'poll', 'peek 0',
    xfer(FETCH, 0, 0x80000, 0x2000), 'poll', 'sum 0 2000']);
  // cached after the stash: the verify that matches completes, the one that does not faults; the swap
  // leaves the stash's bytes in the C64 and the C64's in the REU
  assert.deepEqual(out, ['10 held', COMPLETE, COMPLETE, COMPLETE, '70', '70', out[6], COMPLETE, COMPLETE,
    filled(3, 0), COMPLETE, COMPLETE, out[6]]);
});

test('reading in a transfer\'s pages never evicts another page that transfer needs', { skip }, () => {
  // 16 banks: 15 pages of cache, filled in turn. Page 40 goes in first and page 50-5d after it, so
  // page 40's slot is the next to be reused when a 64K fetch from page 40 needs it and pages 41-48.
  const fill = [0x40, ...Array.from({ length: 14 }, (_, n) => 0x50 + n)].flatMap((page) => [xfer(FETCH, 0x8000, page * 0x2000, 1), 'poll']);
  const out = run([...sdReu('1M', 0x10), ...fill, xfer(FETCH, 0, 0x80000, 0x10000), 'poll']);
  assert.deepEqual(out.slice(-2), ['10 held', COMPLETE]);
});

test('a fixed REU address needs only its one page', { skip }, () => {
  // every C64 byte goes to the one REU address, so the last is what it holds
  const [before, ...out] = run([...sdReu(), 'counts', 'poke ff 5a', xfer(STASH, 0, 0xc1234, 0x100, 0x40), 'poll', 'counts', 'free', 'file c1234']);
  const [reads, writes] = before.split(' ').map((n) => parseInt(n, 16));
  assert.deepEqual(out, ['10 held', COMPLETE, `${hex(reads + 1)} ${hex(writes)}`, '5a']);
});

test('a page that cannot be read lets the C64 go with Fault, not Complete, and nothing transferred', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'poke 0 77', 'card fail-reads', xfer(FETCH, 0, 0xf0000, 0x100), 'poll', 'peek 0']),
    ['10 held', FAULT, '77']);
});

test('while a host job is mid-handshake on /DMA, a miss faults at once rather than taking /DMA from it', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'dma a', xfer(FETCH, 0, 0xf0000, 0x100)]), [FAULT]);
});

test('a host DMA job that takes a held C64 over and lets it go leaves the transfer undone, with Fault', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'poke 0 77', xfer(FETCH, 0, 0xf0000, 0x100), 'release', 'poll', 'peek 0']),
    ['10 held', FAULT, '77']);
});

test('a host pause that lands while the C64 waits for a page is still in force once the transfer has run', { skip }, () => {
  const START_ASYNCH = '7', IDLE = '0';
  // DMA_S_StartAsynch, its two waits for a safe cycle, and DMA_S_TransferReady once one has come
  for (const state of [7, 8, 9, 2])
    assert.deepEqual(run([...sdReu(), xfer(FETCH, 0, 0xf0000, 0x100), `pause ${state}`, 'poll', 'dmastate']), ['10 held', COMPLETE, START_ASYNCH], `state ${state}`);
  assert.deepEqual(run([...sdReu(), xfer(FETCH, 0, 0xf0000, 0x100), 'poll', 'dmastate']), ['10 held', COMPLETE, IDLE]);
});

test('a paused C64 that a host DMA job let go is not stopped again by a transfer that misses', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'pause 2', 'release', xfer(FETCH, 0, 0xf0000, 0x100), 'poll', 'dmastate']), ['10 held', COMPLETE, '0']);
});

test('a page that cannot be read faults the transfer of a C64 paused meanwhile, and leaves it paused', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'card fail-reads', xfer(FETCH, 0, 0xf0000, 0x100), 'pause 2', 'poll', 'dmastate']), ['10 held', FAULT, '7']);
});

test('a dirty page whose write-back fails is not evicted: the transfer that needed its slot faults, and it stays cached', { skip }, () => {
  // 16 banks: pages 0-e cached from the start, page 0 in the slot the next miss reuses
  assert.deepEqual(run([...sdReu('1M', 0x10), 'poke 0 5c', xfer(STASH, 0, 0, 1), 'card fail-writes',
    xfer(FETCH, 0, 0xf0000, 1), 'poll', 'card ok', 'poke 0 0', xfer(FETCH, 0, 0, 1), 'peek 0', 'free', 'file 0']),
  [COMPLETE, '10 held', FAULT, COMPLETE, '5c', '5c']);
});

test('a cached transfer runs at once, in the ISR, without the main loop', { skip }, () => {
  const [before, ...out] = run([...sdReu(), 'counts', 'fill 0 100 1', xfer(STASH, 0, 0x1000, 0x100), 'counts']);
  assert.deepEqual(out, [COMPLETE, before]);
});

// one byte stashed to REU address `at`, a page that is cached from the start
const store = (value, at = 0) => [`poke 0 ${value}`, xfer(STASH, 0, at, 1)];
const quiet = (out) => out.filter((line) => line !== COMPLETE);

test('a changed page is written once it has gone a second unchanged, and synced, with no save', { skip }, () => {
  assert.deepEqual(quiet(run([...sdReu(), 'wait 2000', 'writes', 'syncs', ...store('11'), 'wait 900', 'file 0', 'writes',
    'wait 200', 'file 0', 'writes', 'wait 1000', 'syncs', 'wait 5000', 'writes', 'syncs'])).slice(2),
  ['00', '0', '11', '1', '1', '0', '0']);
});

test('a burst of stores to a page is one write to the card', { skip }, () => {
  const burst = Array.from({ length: 30 }, (_, n) => [...store(hex(n + 1)), 'wait 100']).flat();
  assert.deepEqual(quiet(run([...sdReu(), 'writes', ...burst, 'writes', 'wait 1100', 'writes', 'file 0'])).slice(1), ['0', '1', '1e']);
});

test('pages written one after another are one sync, once the last is on the card', { skip }, () => {
  const spread = Array.from({ length: 10 }, (_, n) => [...store('61', n * 0x2000), 'wait 400']).flat();
  assert.deepEqual(quiet(run([...sdReu(), 'wait 2000', 'writes', 'syncs', ...spread, 'wait 1000', 'writes', 'syncs', 'wait 3000', 'writes', 'syncs'])).slice(2),
    ['10', '0', '0', '1']);
});

test('a sync the card refuses is tried again once a second, until it is taken', { skip }, () => {
  assert.deepEqual(quiet(run([...sdReu(), 'wait 2000', ...store('62'), 'wait 1500', 'writes', 'syncs', 'card fail-writes', 'wait 5000', 'syncs',
    'card ok', 'wait 1100', 'syncs', 'wait 3000', 'syncs'])).slice(2), ['5', '1', '0']);
});

test('a page that never stops changing is written every 5 seconds', { skip }, () => {
  const busy = Array.from({ length: 200 }, (_, n) => [...store(hex(n + 1)), 'wait 100']).flat();
  const [, first, writes] = quiet(run([...sdReu(), 'writes', ...busy.slice(0, 3 * 48), 'writes', ...busy, 'writes']));
  assert.equal(first, '0');
  assert.equal(writes, '4');
});

test('a held page is written by the save button, by an eviction and by the teardown, without waiting', { skip }, () => {
  const held = [...sdReu('1M', 0x10), ...store('33'), 'wait 100', 'file 0'];
  assert.deepEqual(quiet(run([...held, 'save', 'file 0'])), ['00', '33']);
  assert.deepEqual(quiet(run([...held, xfer(FETCH, 0, 0xf0000, 1), 'poll', 'file 0'])), ['00', '10 held', '33']);
  assert.deepEqual(quiet(run([...held, 'free', 'file 0'])), ['00', '33']);
});

test('once written, a page is not written again until it changes', { skip }, () => {
  assert.deepEqual(quiet(run([...sdReu(), 'writes', ...store('44'), 'wait 1100', 'writes', 'save', 'wait 3000', 'writes'])).slice(1), ['1', '0']);
});

test('a card that refuses the idle write is tried again once a second, and has the page when it recovers', { skip }, () => {
  assert.deepEqual(quiet(run([...sdReu(), 'card fail-writes', 'refusals', ...store('55'), ...store('56', 0x2000), 'wait 10000', 'refusals',
    'card ok', 'wait 3000', 'file 0', 'file 2000'])).slice(1), ['9', '55', '56']);
});

test('a restart does not hold what the last run could not write', { skip }, () => {
  assert.deepEqual(quiet(run([...sdReu(), ...store('57'), 'wait 100', 'card fail-writes', 'free', 'card ok', 'init', 'writes', 'wait 7000', 'writes'])).slice(1), ['0']);
});

test('tearing the handler down writes the cache back and lets a held C64 go', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'poke 0 44', xfer(STASH, 0, 0x6000, 1), xfer(FETCH, 0, 0xf0000, 1), 'free', 'closes', 'file 6000', 'state']),
    [COMPLETE, '10 held', '1', '44', 'off']);
});

test('a host write lands in the page it names, read in if it is not cached', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'host 0 66', 'host f8001 67', 'free', 'file 0', 'file f8001']), ['66', '67']);
  assert.deepEqual(run([...sdReu(), 'card fail-reads', 'host f8001 67']), ['refused']);
});

test('a page whose write-back fails stays dirty, and is written once the card takes it', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'poke 0 55', xfer(STASH, 0, 0, 1), 'card fail-writes', 'save', 'card ok', 'file 0', 'save', 'file 0']),
    [COMPLETE, '00', '55']);
});

test('around an SD.begin the file is reopened, but not when it is another card\'s', { skip }, () => {
  assert.deepEqual(run([...sdReu(), 'sdinit', xfer(FETCH, 0, 0xf0000, 1), 'poll']), ['10 held', COMPLETE]);
  assert.deepEqual(run([...sdReu(), 'serial 2', 'sdinit', xfer(FETCH, 0, 0xf0000, 1), 'poll']), ['10 held', FAULT]);
});

test('a smaller file already there keeps its bytes and is extended; a larger one is not cut', { skip }, () => {
  assert.deepEqual(run([...sdReu('1M'), 'free', 'setting b', 'init', 'size', 'free', 'setting a', 'init', 'state', 'size']),
    ['200000', 'sd 100000 1b /reu.reu', '200000']);
});

// The harness has no caches to show it: Constraints.md, "A write to RAM2 just before a flash read".
test('what thread mode writes while the C64 runs is in RAM1, and a page table change ends in a DSB', () => {
  const source = fs.readFileSync(path.join(import.meta.dirname, '../MinimalBoot/Common/IO_Handlers/REUSD.c'), 'utf8');
  assert.match(source, /^static uint32_t REUSD_DirtyBits\[/m);
  assert.match(source, /^static uint16_t REUSD_SlotPage\[/m);
  assert.match(source, /^static struct stcREUSDHold \{[^}]*\} REUSD_Hold\[/m);
  assert.deepEqual(source.match(/REUSD_Dirty = [^;]*;/g), ['REUSD_Dirty = REUSD_DirtyBits;', 'REUSD_Dirty = NULL;']);
  assert.equal(source.match(/REU_PageTbl\[[^;\n]*\] = /g).length, 1);
  assert.match(source, /REU_PageTbl\[Page\] = RAM;\s*#ifdef __arm__[^\n]*\s*asm volatile\("dsb" ::: "memory"\);/);
});
