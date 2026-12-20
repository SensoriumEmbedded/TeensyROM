// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { ENTRY, GeosDisk, SECTOR_DATA, d81, dnp, geosName, paddedName, parseCvt } from './lib/geos-disk.mjs';

const CLOSED_USR = 0x83;
const geometries = { D81: d81(), DNP: dnp(3) };
const bytes = (length, from = 1) => Buffer.from(Array.from({ length }, (_, i) => (i * 7 + from) & 0xff));

function geosFile(name, contents) {
  const entry = Buffer.alloc(30);
  entry[0] = CLOSED_USR;
  paddedName(name).copy(entry, ENTRY.name);
  if (contents.records) entry[ENTRY.structure] = 1;
  return { entry, info: bytes(SECTOR_DATA, 9), ...contents };
}

const freeSectors = (disk) => {
  let free = 0;
  for (let t = 1; t <= disk.geometry.tracks; t++) for (let s = 0; s < disk.geometry.sectors; s++) free += disk.isFree(t, s);
  return free;
};

for (const [kind, geometry] of Object.entries(geometries)) {
  test(`${kind}: a file reads back as it was written, at sizes about a sector's end`, () => {
    for (const size of [1, SECTOR_DATA, SECTOR_DATA + 1, 5000]) {
      const disk = GeosDisk.format(geometry, 'TEST');
      disk.add(geosFile('A FILE', { data: bytes(size) }));
      assert.deepEqual(disk.read('A FILE').data, bytes(size));
    }
  });

  test(`${kind}: every sector a file uses is taken in the map, and its block count says how many`, () => {
    const disk = GeosDisk.format(geometry, 'TEST');
    const before = freeSectors(disk);
    const entry = disk.add(geosFile('VLIR', { records: [bytes(300), null, bytes(10), undefined] }));
    assert.equal(before - freeSectors(disk), 5, 'info, index, two sectors and one sector');
    assert.equal(entry.readUInt16LE(ENTRY.blocks), 5);
  });

  test(`${kind}: a directory of more than one sector holds every file`, () => {
    const disk = GeosDisk.format(geometry, 'TEST');
    const names = Array.from({ length: 20 }, (_, i) => `FILE ${i}`);
    for (const name of names) disk.add(geosFile(name, { data: bytes(3) }));
    assert.deepEqual([...disk.entries()].filter((e) => e[0]).map(geosName), names);
  });

  test(`${kind}: a full disk is refused`, () => {
    const disk = GeosDisk.format(geometry, 'TEST');
    assert.throws(() => disk.add(geosFile('BIG', { data: Buffer.alloc(geometry.tracks * geometry.sectors * 256) })), /disk is full/);
  });
}

test('a VLIR record that is empty and one that is absent stay apart', () => {
  const disk = GeosDisk.format(d81(), 'TEST');
  const entry = disk.add(geosFile('VLIR', { records: [null, undefined] }));
  assert.deepEqual([...disk.sector(entry[1], entry[2]).subarray(2, 6)], [0x00, 0xff, 0, 0]);
});

test('the D81 map counts the free sectors of each track', () => {
  const disk = GeosDisk.format(d81(), 'TEST');
  disk.add(geosFile('A FILE', { data: bytes(5000) }));
  for (let track = 1; track <= 80; track++) {
    let free = 0;
    for (let sector = 0; sector < 40; sector++) free += disk.isFree(track, sector);
    assert.equal(disk.sector(40, track <= 40 ? 1 : 2)[0x10 + 6 * ((track - 1) % 40)], free, `track ${track}`);
  }
});

test('a chain that loops or leaves the disk is refused', () => {
  const disk = GeosDisk.format(d81(), 'TEST');
  disk.sector(1, 1).set([1, 1]);
  assert.throws(() => disk.readChain(1, 1), /loops/);
  disk.sector(1, 1).set([81, 0]);
  assert.throws(() => disk.readChain(1, 1), /not on the disk/);
});

test('a .cvt gives its VLIR records at their own lengths', () => {
  const entry = geosFile('VLIR', { records: [] }).entry;
  const block = (contents) => Buffer.concat([contents], SECTOR_DATA);
  const index = Buffer.alloc(SECTOR_DATA);
  index.set([2, 11, 0, 0xff, 1, 5]);
  const long = bytes(SECTOR_DATA + 10), short = bytes(4);
  const file = parseCvt(Buffer.concat([block(entry), bytes(SECTOR_DATA), index, block(long.subarray(0, SECTOR_DATA)), block(long.subarray(SECTOR_DATA)), short]));
  assert.deepEqual(file.records.slice(0, 4), [long, null, short, undefined]);
});
