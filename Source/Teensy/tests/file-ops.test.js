// SPDX-License-Identifier: MIT
// The menu's folder delete and rename (FileOps/FileOps.h), against a real directory tree.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const HARNESS_SOURCE = path.join(FIRMWARE_ROOT, 'tests/file_ops_harness.c');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const missingTool = ['cc', 'c++'].find((tool) => !commandExists(tool));
const skip = missingTool && !inCi && `${missingTool} is not on PATH`;

function build(t) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'file-ops-'));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  const harness = path.join(dir, 'harness');
  const flags = ['-std=c99', '-Wall', '-Wextra', '-Werror', '-o', harness, HARNESS_SOURCE];
  let built = spawnSync('cc', ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-g', ...flags],
    { encoding: 'utf8' });
  if (built.status !== 0) built = spawnSync('cc', flags, { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  const drive = path.join(dir, 'drive');
  fs.mkdirSync(drive);
  const run = (args, env = {}) => {
    const r = spawnSync(harness, args, { encoding: 'utf8', env: { ...process.env, ...env } });
    return { status: r.status, out: r.stdout.trim(), err: r.stderr.trim() };
  };
  return { drive, run };
}

// { 'a.prg': '', sub: { 'b.d64': '' } }: a string is a file, an object a folder
function makeTree(root, tree) {
  for (const [name, value] of Object.entries(tree)) {
    const p = path.join(root, name);
    if (typeof value === 'string') fs.writeFileSync(p, value);
    else {
      fs.mkdirSync(p);
      makeTree(p, value);
    }
  }
}

const games = {
  'game.prg': 'x',
  '.hidden': 'x',
  docs: { 'readme.txt': 'x', 'notes.txt': 'x' },
  disks: { side1: { 'a.d64': 'x' }, side2: { 'b.d64': 'x' }, empty: {} },
};

test('the header compiles as C++ too, as the firmware builds it', { skip }, () => {
  const r = spawnSync('c++', ['-x', 'c++', '-std=gnu++17', '-Wall', '-Werror', '-fsyntax-only', HARNESS_SOURCE],
    { encoding: 'utf8' });
  assert.equal(r.status, 0, r.stderr);
});

test('counting a folder counts every level, hidden files included', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { games });
  assert.deepEqual(run([drive, 'count', '/games']), { status: 0, out: 'files=6 folders=5 capped=0', err: '' });
  makeTree(drive, { bare: {} });
  assert.equal(run([drive, 'count', '/bare']).out, 'files=0 folders=0 capped=0');
});

test('counting stops at the cap and says so', { skip }, (t) => {
  const { drive, run } = build(t);
  fs.mkdirSync(path.join(drive, 'big'));
  for (let i = 0; i < 10001; i++) fs.writeFileSync(path.join(drive, 'big', `f${i}`), '');
  assert.equal(run([drive, 'count', '/big']).out, 'files=9999 folders=0 capped=1');
});

test('counting refuses folders nested deeper than it walks, before anything is deleted', { skip }, (t) => {
  const { drive, run } = build(t);
  let p = path.join(drive, 'deep');
  for (let i = 0; i < 26; i++) p = path.join(p, 'd');
  fs.mkdirSync(p, { recursive: true });
  fs.writeFileSync(path.join(drive, 'deep', 'top.prg'), 'x');
  const r = run([drive, 'count', '/deep']);
  assert.equal(r.status, 1);
  assert.match(r.err, /nested too deep/);
  assert.ok(fs.existsSync(path.join(drive, 'deep', 'top.prg')));
});

test('counting refuses a path longer than the firmware can hold', { skip }, (t) => {
  const { drive, run } = build(t);
  const long = 'n'.repeat(200);
  fs.mkdirSync(path.join(drive, 'f', long, long), { recursive: true });
  const r = run([drive, 'count', '/f']);
  assert.equal(r.status, 1);
  assert.match(r.err, /Path too long/);
});

test('deleting a folder removes everything in it, then the folder', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { games, keep: { 'k.prg': 'x' } });
  assert.deepEqual(run([drive, 'delete', '/games']), { status: 0, out: 'files=6 folders=5', err: '' });
  assert.deepEqual(fs.readdirSync(drive), ['keep']);
  assert.ok(fs.existsSync(path.join(drive, 'keep', 'k.prg')));
});

test('deleting an empty folder, and one inside another', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { a: { b: { 'x.prg': 'x' }, c: {} } });
  assert.equal(run([drive, 'delete', '/a/c']).out, 'files=0 folders=0');
  assert.equal(run([drive, 'delete', '/a/b']).out, 'files=1 folders=0');
  assert.deepEqual(fs.readdirSync(path.join(drive, 'a')), []);
});

test('a file that will not go stops the delete there and says which', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { games });
  const r = run([drive, 'delete', '/games'], { FAIL_REMOVE: '/games/disks/side2/b.d64' });
  assert.equal(r.status, 1);
  assert.equal(r.err, "Couldn't remove b.d64");
  assert.ok(fs.existsSync(path.join(drive, 'games', 'disks', 'side2', 'b.d64')));
  assert.ok(fs.existsSync(path.join(drive, 'games')));
  // what it reports as removed is what is gone
  const [files, folders] = r.out.match(/\d+/g).map(Number);
  const left = run([drive, 'count', '/games']).out.match(/\d+/g).map(Number);
  assert.equal(files + left[0], 6);
  assert.equal(folders + left[1], 5);
});

test('a folder that will not go, or cannot be read, stops the delete', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { games });
  let r = run([drive, 'delete', '/games'], { FAIL_REMOVE: '/games' });
  assert.equal(r.status, 1);
  assert.equal(r.err, "Couldn't remove folder games");
  assert.deepEqual(fs.readdirSync(path.join(drive, 'games')), []);

  makeTree(drive, { more: { inner: { 'x.prg': 'x' } } });
  r = run([drive, 'delete', '/more'], { FAIL_SCAN: '/more/inner' });
  assert.equal(r.status, 1);
  assert.equal(r.err, "Couldn't read folder inner");
  assert.ok(fs.existsSync(path.join(drive, 'more', 'inner', 'x.prg')));
});

test('renaming a file or a folder, at the root and below it', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { 'old.prg': 'x', games: { 'g.d64': 'x' } });
  assert.equal(run([drive, 'rename', '/', 'old.prg', 'New Game.prg']).out, 'done');
  assert.equal(run([drive, 'rename', '/', 'games', 'Games 2026']).out, 'done');
  assert.equal(run([drive, 'rename', '/Games 2026', 'g.d64', 'side_a.d64']).out, 'done');
  assert.deepEqual(fs.readdirSync(drive).sort(), ['Games 2026', 'New Game.prg']);
  assert.deepEqual(fs.readdirSync(path.join(drive, 'Games 2026')), ['side_a.d64']);
});

test('a name already there is refused, whatever its case, and nothing moves', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { 'a.prg': '1', 'B.PRG': '2' });
  const r = run([drive, 'rename', '/', 'a.prg', 'b.prg']);
  assert.deepEqual(r, { status: 1, out: '', err: 'b.prg is already there' });
  assert.equal(fs.readFileSync(path.join(drive, 'a.prg'), 'utf8'), '1');
  assert.equal(fs.readFileSync(path.join(drive, 'B.PRG'), 'utf8'), '2');
});

test('a change of letter case goes through a temporary name', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { games: { 'x.prg': 'x' } });
  assert.equal(run([drive, 'rename', '/', 'games', 'Games']).out, 'done');
  assert.deepEqual(fs.readdirSync(drive), ['Games']);
  assert.ok(fs.existsSync(path.join(drive, 'Games', 'x.prg')));
});

test('if the second step of a case change fails, the old name comes back', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { games: {} });
  const r = run([drive, 'rename', '/', 'games', 'GAMES'], { FAIL_RENAME: '2' });
  assert.deepEqual(r, { status: 1, out: '', err: 'Rename failed' });
  assert.deepEqual(fs.readdirSync(drive), ['games']);
});

test('a failed rename says so and changes nothing', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { 'a.prg': 'x' });
  assert.deepEqual(run([drive, 'rename', '/', 'a.prg', 'c.prg'], { FAIL_RENAME: '1' }),
    { status: 1, out: '', err: 'Rename failed' });
  assert.deepEqual(fs.readdirSync(drive), ['a.prg']);
});

test('the same name is no change, and a bad name is refused before the drive is touched', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { 'a.prg': 'x' });
  assert.equal(run([drive, 'rename', '/', 'a.prg', 'a.prg']).out, 'unchanged');
  for (const [name, err] of [
    ['', 'No name typed'],
    ['.a.prg', 'A name starting with . is hidden'],
    ['a.', "A name can't end in a dot or space"],
    ['a ', "A name can't end in a dot or space"],
    ['a/b', 'A name can\'t hold / \\ < > : " | ? *'],
    ['a:b', 'A name can\'t hold / \\ < > : " | ? *'],
  ]) {
    assert.deepEqual(run([drive, 'rename', '/', 'a.prg', name], { FAIL_RENAME: '1' }), { status: 1, out: '', err }, name);
  }
  assert.deepEqual(fs.readdirSync(drive), ['a.prg']);
});

test('the name editor maps C64 keys to the name and echoes what it took', { skip }, (t) => {
  const { run } = build(t);
  // a, shift-B, 1, space, C= @ (underscore), '.', DEL, '-'
  assert.equal(run(['type', '', '41', 'c2', '31', '20', 'a4', '2e', '14', '2d']).out,
    '41 c2 31 20 a4 2e 14 2d [aB1 _-]');
  // keys a name can't hold, cursor and colour keys, and DEL on nothing are ignored
  assert.equal(run(['type', '', '14', '2f', '3a', '22', '2a', '3f', '91', '11', '0d', '5c', '90', 'b0']).out,
    '00 00 00 00 00 00 00 00 00 00 00 00 []');
});

test('the editor starts on the current name, unless it will not fit the line', { skip }, (t) => {
  const { run } = build(t);
  assert.equal(run(['type', 'game.prg', '14', '14', '14', '44']).out, '14 14 14 44 [game.d]');
  const long = 'x'.repeat(39);
  assert.equal(run(['type', long, '41']).out, '41 [a]');
  const full = 'y'.repeat(38);
  assert.equal(run(['type', full, '41', '14']).out, `00 14 [${'y'.repeat(37)}]`);
});

test('the info page gives a size in bytes and in 256-byte blocks', { skip }, (t) => {
  const { run } = build(t);
  const size = (n) => run(['size', String(n)]).out;
  assert.equal(size(0), '0 bytes|(0 blocks)');
  assert.equal(size(1), '1 byte|(1 block)');
  assert.equal(size(256), '256 bytes|(1 block)');
  assert.equal(size(257), '257 bytes|(2 blocks)');
  assert.equal(size(174848), '174,848 bytes|(683 blocks)');
  assert.equal(size(1524288), '1,524,288 bytes|(5,955 blocks)');
  assert.equal(size(5000000000), '5,000,000,000 bytes|(19,531,250 blocks)');
  // FAT32's largest file, then the largest a 64-bit size can hold
  assert.equal(size(4294967295), '4,294,967,295 bytes|(16,777,216 blocks)');
  assert.equal(size(18446744073709551615n), '18,446,744,073,709,551,615 bytes|(72,057,594,037,927,936 blocks)');
});

test('the info page names a type the way the list does', { skip }, (t) => {
  const { run } = build(t);
  const word = (type) => run(['typeword', String(type)]).out;
  assert.equal(word(2), 'Folder');
  assert.equal(word(0), 'File');
  assert.equal(word(1), 'File');
  assert.equal(word(3), 'D64 file');
  assert.equal(word(6), 'Prg file');
  assert.equal(word(10), 'SID file');
  assert.equal(word(22), 'Zip file');
  assert.equal(word(23), 'File');
  assert.equal(word(63), 'File');
});

test('the info page shows a timestamp as date and time', { skip }, (t) => {
  const { run } = build(t);
  assert.equal(run(['time', '2026', '12', '18', '13', '5', '9']).out, '2026-12-18 13:05:09');
  assert.equal(run(['time', '1980', '1', '1', '0', '0', '0']).out, '1980-01-01 00:00:00');
});

test('the remote rename moves files and folders by their paths', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { 'a.prg': 'a', games: { 'g.d64': 'g' }, sub: {} });
  assert.equal(run([drive, 'move', '/a.prg', '/sub/b.prg']).out, 'done');
  assert.equal(run([drive, 'move', '/games', '/sub/games']).out, 'done');
  assert.equal(run([drive, 'move', '/sub', '/sub2']).out, 'done'); // starts with the old name, but isn't in it
  assert.equal(fs.readFileSync(path.join(drive, 'sub2/b.prg'), 'utf8'), 'a');
  assert.equal(fs.readFileSync(path.join(drive, 'sub2/games/g.d64'), 'utf8'), 'g');
});

test('the remote rename replaces nothing and moves no folder into itself', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { 'a.prg': 'a', 'B.PRG': 'b', games: { sub: {} } });
  const refused = (from, to, why, env) => assert.deepEqual(run([drive, 'move', from, to], env),
    { status: 1, out: '', err: why }, `${from} to ${to}`);
  refused('/none', '/x', 'File not found');
  refused('/a.prg', '/b.prg', 'File already exists');
  refused('/a.prg', '/A.prg', 'File already exists');
  refused('/games', '/games/x', "Can't move a folder into itself");
  refused('/games/', '/games/x', "Can't move a folder into itself");
  refused('/games', '//games//sub/x', "Can't move a folder into itself");
  fs.symlinkSync('games', path.join(drive, 'GAMES~1')); // another name for it, as FAT's 8.3 names are
  refused('/games', '/GAMES~1/sub/x', "Can't move a folder into itself");
  fs.unlinkSync(path.join(drive, 'GAMES~1'));
  refused('/games', '/none/x', 'No such folder to move to');
  refused('/ a.prg', '/x', "A name can't start with a space or be just dots");
  refused('/a.prg', '/games/ x', "A name can't start with a space or be just dots");
  refused('/a.prg', '/games/../x', "A name can't start with a space or be just dots");
  makeTree(drive, { elsewhere: {} });
  refused('/games', '/elsewhere/g', 'Rename failed', { FAIL_RENAME: '2' });
  refused('/', '/x', 'Not the drive itself');
  fs.rmdirSync(path.join(drive, 'elsewhere'));
  refused('/a.prg', '/c.prg', 'Rename failed', { FAIL_RENAME: '1' });
  assert.deepEqual(fs.readdirSync(drive).sort(), ['B.PRG', 'a.prg', 'games']);
});

test('the remote folder delete takes one folder, never the drive, and says if anything went', { skip }, (t) => {
  const { drive, run } = build(t);
  makeTree(drive, { games, keep: { 'k.prg': 'x' } });
  for (const all of ['/', '', '//']) {
    assert.deepEqual(run([drive, 'deletefolder', all]),
      { status: 1, out: 'changed=0', err: 'Not the drive itself' });
  }
  assert.equal(run([drive, 'deletefolder', '/none']).err, "Couldn't read folder none");
  assert.equal(run([drive, 'deletefolder', '/keep/k.prg']).status, 1);
  assert.equal(run([drive, 'deletefolder', '/ games']).out, 'changed=0');
  const r = run([drive, 'deletefolder', '/games'], { FAIL_REMOVE: '/games' });
  assert.deepEqual(r, { status: 1, out: 'changed=1', err: "Couldn't remove folder games" });
  assert.deepEqual(run([drive, 'deletefolder', '/games']), { status: 0, out: 'changed=1', err: '' });
  assert.deepEqual(run([drive, 'count', '/keep']).out, 'files=1 folders=0 capped=0');
});

test('the remote folder delete refuses what it can\'t finish, however much comes before that', { skip }, (t) => {
  const { drive, run } = build(t);
  fs.mkdirSync(path.join(drive, 'big', ...Array(26).fill('d')), { recursive: true });
  for (let i = 0; i < 12000; i++) fs.writeFileSync(path.join(drive, 'big', `f${i}`), '');
  const r = run([drive, 'deletefolder', '/big']);
  assert.deepEqual(r, { status: 1, out: 'changed=0', err: 'Folders nested too deep: d' });
  assert.equal(fs.readdirSync(path.join(drive, 'big')).length, 12001);
});
