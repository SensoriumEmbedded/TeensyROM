// SPDX-License-Identifier: MIT
// The shared D64/D71/D81 engine (Source/Teensy/DiskImage), built with the firmware's warnings as C and as C++.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const HARNESS_SOURCE = path.join(FIRMWARE_ROOT, 'tests/disk_image_harness.c');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const missingTool = ['cc', 'c++'].find((tool) => !commandExists(tool));
const skip = missingTool && !inCi && `${missingTool} is not on PATH`;

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  assert.equal(missingTool, undefined, 'CI installs every tool this test needs, so it must not skip there');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'disk-image-'));
  harnessPath = path.join(dir, 'harness');
  const built = spawnSync('cc', ['-std=c99', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const asCpp = spawnSync('c++', ['-x', 'c++', '-std=gnu++17', '-Wall', '-Werror', '-fsyntax-only', HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(asCpp.status, 0, `the firmware compiles this as C++: ${asCpp.stderr}`);
  return harnessPath;
}

const runHarness = (...args) => {
  const ran = spawnSync(harness(), args, { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trim();
};

// 1541 DOS order: a file starts on the track next to the directory (18, or 40 on a 1581), at sector 0
const NEW_DISKS = {
  d64: 'free=664,661 blocks=3 first=17/0 same=1',
  d71: 'free=1328,1325 blocks=3 first=17/0 same=1',
  d81: 'free=3160,3157 blocks=3 first=39/0 same=1',
};

for (const [kind, expected] of Object.entries(NEW_DISKS)) {
  test(`${kind}: a file saved on a blank disk reads back, and takes its blocks from the free count`, { skip }, () => {
    assert.equal(runHarness('new', kind), expected);
  });
}

test('the image kind follows the file size, error bytes and 40-track D64s included', { skip }, () => {
  const sizes = {
    174847: 'none',
    174848: 'd64 35',
    175531: 'd64 35',
    196608: 'd64 40',
    197376: 'd64 40',
    349696: 'd71 70',
    351062: 'd71 70',
    819200: 'd81 80',
    822400: 'd81 80',
  };
  for (const [size, expected] of Object.entries(sizes)) assert.equal(runHarness('size', size), expected, `${size} bytes`);
});

test('a file grows into tracks before its last one in the allocation order once a scratch frees them', { skip }, () => {
  assert.equal(runHarness('wrap'), 'append=0 write=600 close=0 same=1');
});

// The first write of the close is the last data sector, the second the directory entry
for (const how of ['new', 'append', 'copy']) {
  for (const nth of [1, 2]) {
    test(`${how}: a close whose write ${nth} fails leaves the disk as it was before the write began`, { skip }, () => {
      assert.equal(runHarness('closefail', how, String(nth)), 'close=-1 free=662,662 files=1 old=2,1');
    });
  }
}

test('"@:" replaces a file once the new one is written, freeing the old blocks', { skip }, () => {
  assert.equal(runHarness('replace', 'fit'), 'create=0 write=5080 close=0 free=654,644 files=1 data=new');
});

test('"@:" with room for the new file only after the old one is freed fails, and keeps the old file', { skip }, () => {
  assert.equal(runHarness('replace', 'full'), 'create=0 write=-3 close=0 free=15,15 files=1 data=old');
});

test('"@:" over a locked file refuses before writing anything', { skip }, () => {
  assert.equal(runHarness('replace', 'locked'), 'create=-7 write=0 close=0 free=654,654 files=1 data=old');
});

test('a directory listing tells a small buffer apart from an image it cannot read', { skip }, () => {
  const results = { fits: 'dir=ok', small: 'dir=-12', unreadable: 'dir=-1', loop: 'dir=-2' };
  for (const [how, expected] of Object.entries(results)) assert.equal(runHarness('dir', how), expected, how);
});

test('scratching a file with a block on tracks 36-40 of a 40-track D64 frees the rest and drops the entry', { skip }, () => {
  assert.equal(runHarness('scratch40'), 'scratch=1 files=0 free=662,664');
});

// After a failed write the file is gone; a write or close on that handle must not bring it back
for (const how of ['new', 'replace']) {
  test(`${how}: a write and a close after a failed write refuse, and leave the disk as it was`, { skip }, () => {
    assert.equal(runHarness('writefail', how), 'write=-3 again=-1 close=-1 free=15,15 files=1 data=old');
  });
}

test('a close after a failed write leaves alone a file saved since into the blocks it freed', { skip }, () => {
  assert.equal(runHarness('writefail', 'reuse'), 'write=-3 again=-1 close=-1 free=15,0 files=2 data=old other=new');
});

test('the exact open takes only those sizes, and nothing between them', { skip }, () => {
  const sizes = {
    174848: 'd64 35',
    175531: 'd64 35',
    175532: 'none',
    180000: 'none',
    196608: 'd64 40',
    197376: 'd64 40',
    349696: 'd71 70',
    351062: 'd71 70',
    819200: 'd81 80',
    819201: 'none',
    822400: 'd81 80',
    1000000: 'none',
  };
  for (const [size, expected] of Object.entries(sizes)) assert.equal(runHarness('exact', size), expected, `${size} bytes`);
});
