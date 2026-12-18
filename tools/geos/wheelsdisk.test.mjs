// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { commandExists } from '../lib/toolchain.mjs';

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('python3') && !inCi && 'python3 is not on PATH';

const CHECK = `
from trmouse import Disk
from wheelsdisk import blank_d81, build, sector, VLIR_RECORDS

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
out = Disk(build([master(b'x', divider, broken), master(b'y')]))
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

test('the files of the master disks keep their records, info blocks and names on the D81', { skip }, () => {
  const r = spawnSync('python3', ['-B', '-c', CHECK], { encoding: 'utf8', cwd: import.meta.dirname });
  assert.equal(r.status, 0, r.stderr);
});
