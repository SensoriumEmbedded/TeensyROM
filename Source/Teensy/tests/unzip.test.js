// SPDX-License-Identifier: MIT
// The firmware's .zip extractor (Unzip/Unzip.h), against archives node:zlib builds.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const HARNESS_SOURCE = path.join(FIRMWARE_ROOT, 'tests/unzip_harness.c');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const missingTool = ['cc', 'c++'].find((tool) => !commandExists(tool));
const skip = missingTool && !inCi && `${missingTool} is not on PATH`;

// Entries are { name, data?, method?: 0|8, level?, strategy?, crc?, flags?, packed? (raw bytes to store) }
function makeZip(entries, { comment = Buffer.alloc(0) } = {}) {
  const locals = [];
  const central = [];
  let offset = 0;
  for (const e of entries) {
    const name = Buffer.from(e.name, 'latin1');
    const raw = Buffer.from(e.data ?? '');
    const method = e.method ?? 8;
    const packed = e.packed ?? (method === 8
      ? zlib.deflateRawSync(raw, { level: e.level ?? 6, strategy: e.strategy ?? zlib.constants.Z_DEFAULT_STRATEGY })
      : raw);
    const crc = e.crc ?? zlib.crc32(raw);
    const local = Buffer.alloc(30);
    local.writeUInt32LE(0x04034b50, 0);
    local.writeUInt16LE(20, 4);
    local.writeUInt16LE(e.flags ?? 0, 6);
    local.writeUInt16LE(method, 8);
    local.writeUInt32LE(crc, 14);
    local.writeUInt32LE(packed.length, 18);
    local.writeUInt32LE(raw.length, 22);
    local.writeUInt16LE(name.length, 26);
    locals.push(local, name, packed);

    const cd = Buffer.alloc(46);
    cd.writeUInt32LE(0x02014b50, 0);
    cd.writeUInt16LE(20, 4);
    cd.writeUInt16LE(20, 6);
    cd.writeUInt16LE(e.flags ?? 0, 8);
    cd.writeUInt16LE(method, 10);
    cd.writeUInt32LE(crc, 16);
    cd.writeUInt32LE(packed.length, 20);
    cd.writeUInt32LE(raw.length, 24);
    cd.writeUInt16LE(name.length, 28);
    cd.writeUInt32LE(offset, 42);
    central.push(cd, name);
    offset += local.length + name.length + packed.length;
  }
  const cdBuf = Buffer.concat(central);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt16LE(entries.length, 8);
  end.writeUInt16LE(entries.length, 10);
  end.writeUInt32LE(cdBuf.length, 12);
  end.writeUInt32LE(offset, 16);
  end.writeUInt16LE(comment.length, 20);
  return Buffer.concat([...locals, cdBuf, end, comment]);
}

// Deterministic, so a failure reproduces
function prng(seed) {
  let s = seed >>> 0;
  return () => ((s = (Math.imul(s, 1664525) + 1013904223) >>> 0) / 2 ** 32);
}

// Text-like data: words from a small vocabulary, so deflate finds matches near and far
function words(rand, size) {
  const vocab = Array.from({ length: 64 }, (_, i) => `w${i}${'x'.repeat(i % 7)} `);
  let s = '';
  while (s.length < size) s += vocab[Math.floor(rand() * vocab.length)];
  return Buffer.from(s.slice(0, size));
}

function noise(rand, size) {
  return Buffer.from(Array.from({ length: size }, () => Math.floor(rand() * 256)));
}

// A raw deflate stream written by hand, for what zlib will not make. Fields go in LSB first, Huffman codes MSB first.
function deflateBits(write) {
  const bytes = [];
  let acc = 0, n = 0;
  const field = (value, count) => {
    for (let i = 0; i < count; i++) {
      acc |= ((value >> i) & 1) << n;
      if (++n === 8) { bytes.push(acc); acc = n = 0; }
    }
  };
  const code = (value, count) => { for (let i = count - 1; i >= 0; i--) field((value >> i) & 1, 1); };
  write(field, code);
  if (n) bytes.push(acc);
  return Buffer.from(bytes);
}

test('the firmware unzips what zlib zips', { skip }, async (t) => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'unzip-'));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));

  const harness = path.join(dir, 'harness');
  // Sanitizers where the compiler has them, so a bad archive that reads or writes out of bounds fails here
  const flags = ['-std=c99', '-Wall', '-Wextra', '-Werror', '-o', harness, HARNESS_SOURCE];
  let built = spawnSync('cc', ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-g', ...flags],
    { encoding: 'utf8' });
  if (built.status !== 0) built = spawnSync('cc', flags, { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  // The sketch compiles the header as C++
  const asCpp = spawnSync('c++', ['-x', 'c++', '-std=gnu++17', '-Wall', '-Werror', '-fsyntax-only', HARNESS_SOURCE],
    { encoding: 'utf8' });
  assert.equal(asCpp.status, 0, asCpp.stderr);

  let n = 0;
  // `before` maps paths to what is in the zip's folder already: a string for a file, null for a folder. `dest` is
  // where a zip extracts that is not all in one folder.
  function unzip(zip, { name = 'pack.zip', maxName, env = {}, before = {} } = {}) {
    const zipPath = path.join(dir, `zip${n}`, name);
    const out = path.join(dir, `out${n++}`);
    fs.mkdirSync(path.dirname(zipPath));
    fs.writeFileSync(zipPath, zip);
    fs.mkdirSync(out);
    for (const [name, data] of Object.entries(before)) {
      if (data === null) fs.mkdirSync(path.join(out, name), { recursive: true });
      else {
        fs.mkdirSync(path.dirname(path.join(out, name)), { recursive: true });
        fs.writeFileSync(path.join(out, name), data);
      }
    }
    const r = spawnSync(harness, [zipPath, out, ...(maxName === undefined ? [] : [String(maxName)])],
      { encoding: 'utf8', env: { ...process.env, ...env } });
    assert.ok(r.status === 0 || r.status === 1, `harness crashed: ${r.status} ${r.signal}\n${r.stderr}`);
    return { status: r.status, stdout: r.stdout.trim(), stderr: r.stderr.trim(), out, dest: path.join(out, 'pack') };
  }
  const listing = (root) => fs.readdirSync(root, { recursive: true }).map((p) => p.split(path.sep).join('/')).sort();

  await t.test('every block type, nested folders, and windows past 32 KB', () => {
    const rand = prng(1);
    const entries = [
      { name: 'readme.txt', data: 'hello, C64\n', method: 0 },
      { name: 'empty.prg', data: '', method: 0 },
      { name: 'empty-deflated.prg', data: '' },
      { name: 'games/', method: 0 },
      { name: 'games/big.d64', data: words(rand, 174848), level: 9 },
      { name: 'games/fixed.prg', data: words(rand, 40000), strategy: zlib.constants.Z_FIXED },
      { name: 'games/stored-blocks.bin', data: noise(rand, 70000), level: 0 },
      { name: 'games/noise.bin', data: noise(rand, 5000) },
      { name: 'implicit/deep/er/file.seq', data: words(rand, 3000), level: 1 },
      { name: 'runs.bin', data: Buffer.alloc(100000, 0xa5), strategy: zlib.constants.Z_RLE },
    ];
    const r = unzip(makeZip(entries));
    assert.equal(r.status, 0, r.stderr);
    const bytes = entries.reduce((sum, e) => sum + Buffer.from(e.data ?? '').length, 0);
    assert.equal(r.stdout, `dest=pack files=9 folders=1 bytes=${bytes}`);
    for (const e of entries.filter((e) => !e.name.endsWith('/')))
      assert.deepEqual(fs.readFileSync(path.join(r.dest, e.name)), Buffer.from(e.data ?? ''), e.name);
  });

  await t.test('random sizes and data at every level', () => {
    const rand = prng(2);
    for (let i = 0; i < 40; i++) {
      const size = Math.floor(rand() ** 3 * 150000);
      const data = Buffer.concat([words(rand, size >> 1), noise(rand, size >> 2), words(rand, size >> 2)]);
      const r = unzip(makeZip([{ name: `f${i}.bin`, data, level: i % 10 }]));
      assert.equal(r.status, 0, r.stderr);
      assert.deepEqual(fs.readFileSync(path.join(r.dest, `f${i}.bin`)), data, `case ${i}`);
    }
  });

  await t.test('names that would leave the folder are refused before anything is written', () => {
    for (const name of ['../evil.prg', '/abs.prg', 'a/../../evil.prg', 'a\\..\\..\\evil.prg', 'C:evil.prg',
      'a//b.prg', './x.prg', 'what?.prg', 'nul\x01.prg']) {
      const r = unzip(makeZip([{ name: 'fine.prg', data: 'ok' }, { name, data: 'bad' }]));
      assert.equal(r.status, 1, name);
      assert.match(r.stderr, /^check: Unsafe name/, name);
      assert.deepEqual(listing(r.out), [], name);
    }
  });

  await t.test('a backslash is a folder separator', () => {
    const r = unzip(makeZip([{ name: 'dir\\file.prg', data: 'x' }]));
    assert.equal(r.status, 0, r.stderr);
    assert.deepEqual(listing(r.out), ['dir', 'dir/file.prg']);
  });

  await t.test('macOS resource forks are left out', () => {
    const r = unzip(makeZip([{ name: '__MACOSX/', method: 0 }, { name: '__MACOSX/._game.prg', data: 'fork' },
      { name: 'game.prg', data: 'game' }]));
    assert.equal(r.status, 0, r.stderr);
    assert.deepEqual(listing(r.out), ['pack', 'pack/game.prg']);
  });

  await t.test('what this extractor cannot read is refused before anything is written', () => {
    const cases = [
      [[{ name: 'f.prg', data: 'x', flags: 1 }], /^check: Encrypted/],
      [[{ name: 'f.prg', data: 'x', method: 12, packed: Buffer.from('x') }], /^check: Unsupported entry/],
      [[{ name: 'f.prg', data: 'xx', method: 0, packed: Buffer.from('x') }], /^check: Unsupported entry/],
      [[{ name: 'x'.repeat(40), data: 'x' }], /^check: Path too long/],
      [[{ name: 'd/', data: 'x', method: 0 }], /^check: Unsupported entry: d\//],
    ];
    for (const [entries, error] of cases) {
      const r = unzip(makeZip([{ name: 'first.prg', data: 'ok' }, ...entries]), { maxName: 39 });
      assert.equal(r.status, 1);
      assert.match(r.stderr, error);
      assert.deepEqual(listing(r.out), []);
    }
    for (const junk of [Buffer.alloc(0), Buffer.from('PK'), Buffer.alloc(5000, 7)]) {
      const r = unzip(junk);
      assert.match(r.stderr, /^check: Not a zip file/);
    }
  });

  await t.test('a damaged or unsupported directory is refused before anything is written', () => {
    // Each patches one field of a good two-entry archive; e is the end record's offset, c the central directory's
    const patched = (patch, entries = [{ name: 'a.prg', data: 'aaa' }, { name: 'b.prg', data: 'bbb' }]) => {
      const zip = makeZip(entries);
      const e = zip.length - 22;
      patch(zip, e, zip.readUInt32LE(e + 16));
      return zip;
    };
    const secondCentral = (zip, c) => c + 46 + zip.readUInt16LE(c + 28);
    const cases = [
      [(z, e) => z.writeUInt16LE(1, e + 4), /^check: Multi-part/],
      [(z, e) => { z.writeUInt16LE(0xffff, e + 8); z.writeUInt16LE(0xffff, e + 10); }, /^check: ZIP64/],
      [(z, e) => z.writeUInt32LE(e + 1, e + 16), /^check: Damaged zip directory/],
      [(z, e) => { z.writeUInt16LE(3, e + 8); z.writeUInt16LE(3, e + 10); }, /^check: Damaged zip directory/],
      [(z, e, c) => z.writeUInt16LE(0x8000, secondCentral(z, c) + 30), /^check: Damaged zip directory/],
      [(z, e, c) => z.writeUInt32LE(0xffffffff, secondCentral(z, c) + 24), /^check: ZIP64/],
      [(z, e, c) => z.writeUInt32LE(c, secondCentral(z, c) + 42), /^check: Damaged entry: b\.prg/],
      [(z, e, c) => z.writeUInt32LE(1, secondCentral(z, c) + 42), /^check: Damaged entry: b\.prg/],
      [(z, e, c) => z.writeUInt32LE(c, secondCentral(z, c) + 20), /^check: Damaged entry: b\.prg/],
      [(z, e, c) => { z.writeUInt32LE(0x80000000, c + 24); z.writeUInt32LE(0x80000000, secondCentral(z, c) + 24); },
        /^check: Too big/],
    ];
    for (const [patch, error] of cases) {
      const r = unzip(patched(patch));
      assert.equal(r.status, 1, String(error));
      assert.match(r.stderr, error);
      assert.deepEqual(listing(r.out), []);
    }
    const r = unzip(makeZip([{ name: 'x'.repeat(256), data: 'x' }]));
    assert.match(r.stderr, /^check: Name too long/);
  });

  await t.test('an entry under a name a file already took is refused, and the file is removed again', () => {
    const r = unzip(makeZip([{ name: 'a', data: 'file' }, { name: 'a/b.prg', data: 'x' }]));
    assert.match(r.stderr, /^Can't make folder: pack\/a$/);
    assert.deepEqual(listing(r.out), []);
  });

  await t.test('the zip extracts into a new folder named after it, beside what is there', () => {
    const before = { 'readme.txt': 'mine', 'games/a.prg': 'mine too' };
    const entries = [{ name: 'readme.txt', data: 'theirs' }, { name: 'games/a.prg', data: 'theirs too' }];
    const r = unzip(makeZip(entries), { name: 'Game Pack.ZIP', before });
    assert.equal(r.status, 0, r.stderr);
    assert.match(r.stdout, /^dest=Game Pack /);
    assert.deepEqual(listing(r.out), ['Game Pack', 'Game Pack/games', 'Game Pack/games/a.prg', 'Game Pack/readme.txt',
      'games', 'games/a.prg', 'readme.txt']);
    assert.equal(fs.readFileSync(path.join(r.out, 'readme.txt'), 'utf8'), 'mine');
    assert.equal(fs.readFileSync(path.join(r.out, 'Game Pack/readme.txt'), 'utf8'), 'theirs');
  });

  await t.test('a zip with nothing to extract still makes its folder, as it reports', () => {
    for (const entries of [[], [{ name: '__MACOSX/._game.prg', data: 'fork' }]]) {
      const r = unzip(makeZip(entries));
      assert.equal(r.status, 0, r.stderr);
      assert.match(r.stdout, /^dest=pack files=0 /);
      assert.deepEqual(listing(r.out), ['pack']);
    }
    const r = unzip(makeZip([]), { env: { FAIL_MKDIR: 'pack' } });
    assert.equal(r.stderr, "Can't make folder: pack");
    assert.deepEqual(listing(r.out), []);
  });

  await t.test('a zip all in one folder extracts as it is, not into a second folder', () => {
    const entries = [{ name: 'game/', method: 0 }, { name: '__MACOSX/._game', data: 'fork' },
      { name: 'game/a.prg', data: 'a' }, { name: 'game/sub/b.prg', data: 'b' }];
    const r = unzip(makeZip(entries));
    assert.equal(r.status, 0, r.stderr);
    assert.match(r.stdout, /^dest=game /);
    assert.deepEqual(listing(r.out), ['game', 'game/a.prg', 'game/sub', 'game/sub/b.prg']);

    for (const names of [['a/x', 'b/y'], ['a/x', 'a.txt'], ['a/x', 'ab/y'], ['ab/x', 'a/y'], ['a.txt', 'a/x']]) {
      const mixed = unzip(makeZip(names.map((name) => ({ name, data: name }))));
      assert.equal(mixed.status, 0, mixed.stderr);
      assert.deepEqual(listing(mixed.out).filter((p) => !p.includes('/')), ['pack'], names.join(' '));
    }
  });

  await t.test('a folder or file already where the zip would extract refuses it before anything is written', () => {
    const cases = [
      [[{ name: 'new.prg', data: 'x' }], { 'pack/': null }, 'pack'],
      [[{ name: 'new.prg', data: 'x' }], { pack: 'a file' }, 'pack'],
      [[{ name: 'game/new.prg', data: 'x' }], { 'game/': null }, 'game'],
      [[{ name: 'game/', method: 0 }], { game: 'a file' }, 'game'],
    ];
    for (const [entries, before, taken] of cases) {
      const r = unzip(makeZip(entries), { before });
      assert.equal(r.stderr, `check: Already exists: ${taken}`);
      assert.deepEqual(listing(r.out), Object.keys(before).map((p) => p.replace(/\/$/, '')));
    }
  });

  await t.test("the zip's folder counts toward the longest path the drive takes", () => {
    const loose = unzip(makeZip([{ name: 'x'.repeat(35), data: 'x' }]), { maxName: 39 });
    assert.equal(loose.stderr, 'check: Path too long: pack/');
    const wrapped = unzip(makeZip([{ name: `d/${'x'.repeat(37)}`, data: 'x' }]), { maxName: 39 });
    assert.equal(wrapped.status, 0, wrapped.stderr);
  });

  await t.test('a failure removes what was made, and only that', () => {
    const before = { 'games/old.prg': 'old', 'empty/': null, 'readme.txt': 'keep' };
    const entries = [
      { name: 'games/new.prg', data: 'new' },
      { name: 'empty/inside.prg', data: 'x' },
      { name: 'fresh/deep/a.prg', data: 'a' },
      { name: 'fresh/b.prg', data: 'bad', crc: 1 },
    ];
    const r = unzip(makeZip(entries), { before });
    assert.equal(r.stderr, 'Damaged data: pack/fresh/b.prg');
    assert.deepEqual(listing(r.out), ['empty', 'games', 'games/old.prg', 'readme.txt']);
  });

  await t.test('a folder the drive will not make is reported, and what came before it removed', () => {
    const zip = makeZip([{ name: 'a.prg', data: 'a' }, { name: 'dir/b.prg', data: 'b' }]);
    for (const folder of ['pack', 'pack/dir']) {
      const r = unzip(zip, { env: { FAIL_MKDIR: folder } });
      assert.equal(r.stderr, `Can't make folder: ${folder}`);
      assert.deepEqual(listing(r.out), []);
    }
  });

  await t.test('what the undo cannot remove is counted', () => {
    const entries = [{ name: 'keep.prg', data: 'k' }, { name: 'dir/a.prg', data: 'a' }, { name: 'bad.prg', data: 'x', crc: 1 }];
    const r = unzip(makeZip(entries), { env: { FAIL_REMOVE: 'pack/dir/a.prg' } });
    assert.equal(r.stderr, 'Damaged data: pack/bad.prg left=3');
    assert.deepEqual(listing(r.out), ['pack', 'pack/dir', 'pack/dir/a.prg']);
  });

  await t.test('running out of memory for the undo log stops the extraction and removes what it made', () => {
    const zip = makeZip([{ name: 'a.prg', data: 'a' }, { name: 'dir/b.prg', data: 'b' }]);
    for (const after of ['0', '1', '2', '3']) {
      const r = unzip(zip, { env: { FAIL_ALLOC_AFTER: after } });
      assert.equal(r.stderr, 'Not enough memory');
      assert.deepEqual(listing(r.out), []);
    }
  });

  await t.test('a comment holding an end-record signature does not fool the search', () => {
    const fake = Buffer.alloc(30);
    fake.writeUInt32LE(0x06054b50, 4);
    const r = unzip(makeZip([{ name: 'a.prg', data: 'aaa' }], { comment: fake }));
    assert.equal(r.status, 0, r.stderr);
    assert.deepEqual(listing(r.out), ['pack', 'pack/a.prg']);
  });

  await t.test('an end record that straddles two reads of the search is still found', () => {
    // 22 + 491 puts its signature across the first 512-byte read from the end
    const r = unzip(makeZip([{ name: 'a.prg', data: 'aaa' }], { comment: Buffer.alloc(491) }));
    assert.equal(r.status, 0, r.stderr);
    assert.deepEqual(listing(r.out), ['pack', 'pack/a.prg']);
  });

  await t.test('a stream zlib would refuse is damaged data, even when its CRC matches what it decodes to', () => {
    // Fixed codes: a copy of distance 1 as the entry's first symbol, which reaches before the entry starts
    const before = deflateBits((field, code) => {
      field(1, 1); field(1, 2);
      code(0b0000001, 7); code(0, 5);  // length 3, distance 1
      code(0, 7);  // end of block
    });
    const early = unzip(makeZip([{ name: 'a.prg', data: Buffer.alloc(3), packed: before }]));
    assert.equal(early.stderr, 'Damaged data: pack/a.prg');

    // Dynamic codes: a literal/length code of two 2-bit codes, half of the code space unused
    const incomplete = deflateBits((field, code) => {
      field(1, 1); field(2, 2);
      field(0, 5); field(0, 5); field(16 - 4, 4);  // 257 literal/length codes, 1 distance code, 16 code-length codes
      const clen = [0, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2];  // 18 -> '0', 0 -> '10', 2 -> '11'
      for (const len of clen) field(len, 3);
      code(0, 1); field(65 - 11, 7);  // 65 zeros
      code(0b11, 2);                  // 'A': length 2
      code(0, 1); field(138 - 11, 7);
      code(0, 1); field(52 - 11, 7);  // zeros up to 255
      code(0b11, 2);                  // end of block: length 2
      code(0b10, 2);                  // the one distance code: length 0
      for (let i = 0; i < 3; i++) code(0b00, 2);  // 'A'
      code(0b01, 2);                  // end of block
    });
    const r = unzip(makeZip([{ name: 'b.prg', data: 'AAA', packed: incomplete }]));
    assert.equal(r.stderr, 'Damaged data: pack/b.prg');
    assert.deepEqual(listing(r.out), []);
  });

  await t.test('code lengths and symbols outside what deflate defines are damaged data', () => {
    // Dynamic codes giving 'A' and end-of-block one bit each. The code-length code: 1 -> '00', 16 -> '01',
    // 17 -> '10', 18 -> '11'. `lead` writes the first lengths, `dist` the distance code's.
    const dynamic = ({ nDist, lead = (code, field) => { code(0b11, 2); field(65 - 11, 7); }, dist }) =>
      deflateBits((field, code) => {
        field(1, 1); field(2, 2);
        field(0, 5); field(nDist - 1, 5); field(18 - 4, 4);
        const clen = [2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2];
        for (const len of clen) field(len, 3);
        lead(code, field);                       // up to 'A' at 65
        code(0b00, 2);                           // 'A': length 1
        code(0b11, 2); field(138 - 11, 7);
        code(0b11, 2); field(52 - 11, 7);        // zeros up to 255
        code(0b00, 2);                           // end of block: length 1
        dist(code, field);
        for (let i = 0; i < 3; i++) code(0, 1);  // 'A'
        code(1, 1);                              // end of block
      });
    const threeZeros = (code, field) => { code(0b10, 2); field(0, 3); };
    const good = unzip(makeZip([{ name: 'b.prg', data: 'AAA', packed: dynamic({ nDist: 3, dist: threeZeros }) }]));
    assert.equal(good.status, 0, good.stderr);

    const cases = {
      'a repeat with no length before it': dynamic({
        nDist: 3, dist: threeZeros,
        lead: (code, field) => { code(0b01, 2); field(0, 2); code(0b11, 2); field(62 - 11, 7); },
      }),
      'a repeat past the last code': dynamic({ nDist: 1, dist: threeZeros }),
      '31 distance codes': dynamic({ nDist: 31, dist: (code, field) => { code(0b11, 2); field(31 - 11, 7); } }),
      'literal/length symbol 286': deflateBits((field, code) => { field(1, 1); field(1, 2); code(0b11000110, 8); }),
      'distance code 11110, which the fixed code leaves unassigned': deflateBits((field, code) => {
        field(1, 1); field(1, 2);
        code(0b0110001, 8); code(0b0000001, 7); code(0b11110, 5);  // '\x01', then length 3
      }),
    };
    for (const [why, packed] of Object.entries(cases)) {
      const r = unzip(makeZip([{ name: 'b.prg', data: 'AAA', packed }]));
      assert.equal(r.stderr, 'Damaged data: pack/b.prg', why);
    }
  });

  await t.test('an entry that inflates past its stated size stops there, before writing any of it', () => {
    const packed = zlib.deflateRawSync(Buffer.alloc(100000));
    const r = unzip(makeZip([{ name: 'a.prg', data: Buffer.alloc(10), packed }]), { env: { FAIL_WRITE_AFTER: '50000' } });
    assert.equal(r.stderr, 'Damaged data: pack/a.prg');
  });

  await t.test('damaged data is caught, not written as good', () => {
    const data = words(prng(3), 50000);
    const wrongCrc = unzip(makeZip([{ name: 'a.prg', data, crc: (zlib.crc32(data) ^ 1) >>> 0 }]));
    assert.match(wrongCrc.stderr, /^Damaged data: pack\/a\.prg/);

    const packed = zlib.deflateRawSync(data);
    const truncated = unzip(makeZip([{ name: 'a.prg', data, packed: packed.subarray(0, packed.length >> 1) }]));
    assert.match(truncated.stderr, /^Damaged data: pack\/a\.prg/);

    // Bytes flipped anywhere in the stream: a refusal or, rarely, a CRC that still matches -- never a crash
    const rand = prng(4);
    for (let i = 0; i < 300; i++) {
      const bad = Buffer.from(packed);
      for (let k = 0; k < 1 + (i % 4); k++) bad[Math.floor(rand() * bad.length)] ^= 1 << Math.floor(rand() * 8);
      const r = unzip(makeZip([{ name: 'a.prg', data, packed: bad }]));
      if (r.status === 0) assert.deepEqual(fs.readFileSync(path.join(r.dest, 'a.prg')), data);
    }
  });

  await t.test('a second entry of the same name is refused, and the first removed again', () => {
    const r = unzip(makeZip([{ name: 'a.prg', data: '1' }, { name: 'a.prg', data: '2' }]));
    assert.equal(r.stderr, "Can't create: pack/a.prg");
    assert.deepEqual(listing(r.out), []);
  });

  await t.test("the zip's new folder goes in the zip's own folder, and a path cut short is refused", () => {
    const folder = (p) => spawnSync(harness, ['--folder', p], { encoding: 'utf8' }).stdout.trim();
    assert.equal(folder('/games/pack.zip'), String('/games'.length));
    assert.equal(folder('/games/PACK.ZIP'), String('/games'.length));
    assert.equal(folder('/pack.zip'), '0');
    // What the menu's 358-byte path keeps of a long name in a long folder: no extension, maybe no dot at all
    assert.equal(folder(`/${'d'.repeat(250)}/${'n'.repeat(106)}`), '-1');
    assert.equal(folder('/v1.2/long-name-cut-sho'), '-1');
    assert.equal(folder('/games/.zip'), '-1');
  });

  await t.test('a full drive is reported as a failed write, and the partial file removed', () => {
    const r = unzip(makeZip([{ name: 'done.prg', data: 'x' }, { name: 'a.prg', data: words(prng(5), 80000) }]),
      { env: { FAIL_WRITE_AFTER: '40000' } });
    assert.equal(r.stderr, 'Write failed: pack/a.prg');
    assert.deepEqual(listing(r.out), []);
  });
});
