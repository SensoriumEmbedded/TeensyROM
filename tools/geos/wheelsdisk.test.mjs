// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { commandExists } from '../lib/toolchain.mjs';

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('python3') && !inCi && 'python3 is not on PATH';

const CHECK = `
from trmouse import Disk
from wheelsdisk import NativePartition, blank_d81, build, sector, VLIR_RECORDS

INFO = bytes(range(254))
RECORDS = {0: b'a' * 700, 1: b'b' * 30, 4: b'c' * 3000}

def put_chain(disk, data):
    places = []
    for _ in range(0, len(data), 254):
        places.append(disk.allocate(places[-1] if places else None))
    for i, place in enumerate(places):
        part = data[254 * i:254 * i + 254]
        link = bytes(places[i + 1]) if i + 1 < len(places) else bytes((0, len(part) + 1))
        o = disk.offset(*place)
        disk.image[o:o + 2 + len(part)] = link + part
    return bytes(places[0])

def chain(disk, at):
    out = b''
    while at[0]:
        block = sector(disk, *at)
        out += block[2:] if block[0] else block[2:block[1] + 1]
        at = block[:2]
    return out

def entry(name, first, info, structure, blocks):
    return bytes((0x83,)) + first + name.ljust(16, b'\\xa0') + info + bytes((structure, 4, 99, 1, 1, 0, 0)) + blocks.to_bytes(2, 'little')

def master(fill, *extra):
    disk = blank_d81(b'MASTER')
    slots = disk.dir_slots()
    def add(slot):
        o = next(slots)
        disk.image[o + 2:o + 32] = slot
    index = bytearray(254)
    for record, data in RECORDS.items():
        index[2 * record:2 * record + 2] = put_chain(disk, data)
    index[4:6] = b'\\x00\\xff'
    add(entry(b'Toolbox', put_chain(disk, bytes(index)), put_chain(disk, INFO), 1, 18))
    add(entry(b'SYSTEM1', put_chain(disk, fill * 600), put_chain(disk, INFO), 0, 4))
    for slot in extra:
        add(slot)
    return disk

divider = entry(b'--- Side 2', b'\\x01\\x00', b'\\x00\\x00', 0, 1)
broken = entry(b'Dashboard_128', b'\\x01\\x00', b'\\x01\\x01', 0, 0)
masters = [master(b'x', divider, broken), master(b'y')]

class Native:
    # a CMD native partition read by its layout: 256 sectors a track, header at 1/1, BAM at 1/2 with sector 0 in the top bit
    def __init__(self, image):
        self.image = image

    def offset(self, track, number):
        return ((track - 1) * 256 + number) * 256

    def dir_slots(self):
        at = self.image[0x100:0x102]
        while at[0]:
            o = self.offset(*at)
            yield from range(o, o + 256, 32)
            at = self.image[o:o + 2]

    def used(self):
        return [(t, s) for t in range(1, 256) for s in range(256) if not self.image[0x200 + 32 * t + s // 8] & 0x80 >> s % 8]

if FORMAT == 'dnp':
    out = Native(build(masters, NativePartition))
    assert len(out.image) == 255 * 65536
    assert out.image[0x102:0x103] == out.image[0x202:0x203] == b'H' and out.image[0x208] == 255
    system, border, files_blocks = 35, 1, 18 + 4
    assert out.used() == [(1, s) for s in range(system + border + files_blocks)], out.used()
else:
    out = Disk(build(masters))
files = {bytes(out.image[o + 5:o + 21]).rstrip(b'\\xa0'): bytes(out.image[o + 2:o + 32]) for o in out.dir_slots() if out.image[o + 2]}
assert list(files) == [b'Toolbox', b'SYSTEM1'], files
tool, system = files.values()
assert chain(out, tool[19:21]) == INFO and chain(out, system[19:21]) == INFO
assert chain(out, system[1:3]) == b'x' * 600, 'the first master wins'
assert int.from_bytes(system[28:30], 'little') == 4 and int.from_bytes(tool[28:30], 'little') == 18
index = sector(out, *tool[1:3])
for record in range(VLIR_RECORDS):
    at = index[2 + 2 * record:4 + 2 * record]
    if record in RECORDS:
        assert chain(out, at) == RECORDS[record], record
    else:
        assert at == (b'\\x00\\xff' if record == 2 else b'\\x00\\x00'), record
`.replaceAll('\\\\', '\\');

for (const format of ['d81', 'dnp']) test(`the files of the master disks keep their records, info blocks and names on the .${format}`, { skip }, () => {
  const r = spawnSync('python3', ['-B', '-c', `FORMAT = '${format}'\n${CHECK}`], { encoding: 'utf8', cwd: import.meta.dirname });
  assert.equal(r.status, 0, r.stderr);
});

const GROWN = `
from wheelsdisk import NativePartition
p = NativePartition(b'P')
slots = list(p.dir_slots()) + p.grow_directory()
assert len(slots) == 16
assert p.image[p.offset(1, 34):p.offset(1, 34) + 2] == bytes(p.chain[1])
assert p.image[p.offset(*p.chain[1]):p.offset(*p.chain[1]) + 2] == b'\\x00\\xff'
p.next_free = (1, 255)
assert [p.allocate(), p.allocate()] == [(1, 255), (2, 0)]
p.next_free = (255, 255)
assert p.allocate() == (255, 255)
try:
    p.allocate()
    raise AssertionError('allocated past the last track')
except SystemExit as e:
    assert e.code == 'the partition is full', e.code
`;

test('a native partition grows its directory and allocates up to its last sector', { skip }, () => {
  const r = spawnSync('python3', ['-B', '-c', GROWN], { encoding: 'utf8', cwd: import.meta.dirname });
  assert.equal(r.status, 0, r.stderr);
});

test('the output name chooses the format, and any other name is refused', { skip }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'wheelsdisk-test-'));
  try {
    const run = (...args) => spawnSync('python3', ['-B', ...args], { encoding: 'utf8', cwd: import.meta.dirname });
    const master = path.join(dir, 'master');
    assert.equal(run('-c', `import sys; from wheelsdisk import blank_d81; open(sys.argv[1], 'wb').write(blank_d81(b'M').image)`, master).status, 0);
    for (const [name, size] of [['a.d81', 819200], ['b.D81', 819200], ['c.dnp', 255 * 65536], ['d.DNP', 255 * 65536]]) {
      const r = run('wheelsdisk.py', path.join(dir, name), master);
      assert.equal(r.status, 0, r.stderr);
      assert.equal(fs.statSync(path.join(dir, name)).size, size, name);
    }
    const refused = run('wheelsdisk.py', path.join(dir, 'e.d64'), master);
    assert.equal(refused.status, 1);
    assert.match(refused.stderr, /neither a \.d81 nor a \.dnp/);
    assert.equal(fs.existsSync(path.join(dir, 'e.d64')), false);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
