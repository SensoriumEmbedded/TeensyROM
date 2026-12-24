// SPDX-License-Identifier: MIT
// The files inside a GDOS64 release disk. Its one program, SetupGDOS64, carries them run-length packed and XORed.
import { ENTRY, GeosDisk, SECTOR_DATA, d81, geosName, parseCvt } from './geos-disk.mjs';

const D81_SIZE = 819200;
const CVT_SIGNATURE = 'formatted GEOS file';
const INFO_RECORD = 1;
const DATA_RECORD = 2;
const KEY = 0xca;
const LIST_AT = 3;
const LIST_ENTRY = 32;
const LAST_BYTE = 1;
const BLOCKS = 30;

function unpack(packed, marker) {
  const out = [];
  for (let i = 0; i < packed.length; i++) {
    const value = packed[i] ^ KEY;
    if (value !== marker) {
      out.push(value);
      continue;
    }
    const repeated = packed[i + 1] ^ KEY;
    const count = (packed[i + 2] ^ KEY) || 256;
    for (let n = 0; n < count; n++) out.push(repeated);
    i += 2;
  }
  return Buffer.from(out);
}

function setupRecords(disk) {
  const setup = [...disk.entries()].find((entry) => entry[0] && geosName(entry).startsWith('Setup'));
  if (!setup || setup[ENTRY.structure] !== 1) throw new Error('not a GDOS64 release disk: it has no Setup program');
  const index = disk.sector(setup[1], setup[2]);
  return [INFO_RECORD, DATA_RECORD].map((i) => disk.readChain(index[2 + 2 * i], index[3 + 2 * i]));
}

export function readSetupArchive(image) {
  if (image.length !== D81_SIZE) throw new Error(`not a D81 image (${image.length} bytes, expected ${D81_SIZE})`);
  const [list, packed] = setupRecords(new GeosDisk(image, d81()));
  const data = unpack(packed, list[0]);
  const files = [];
  let at = 0;
  for (let i = LIST_AT; i + LIST_ENTRY <= list.length; i += LIST_ENTRY) {
    const size = list.readUInt16LE(i + BLOCKS) * SECTOR_DATA;
    const cvt = data.subarray(at, at + size - SECTOR_DATA + list[i + LAST_BYTE] - 1);
    if (!cvt.subarray(0, SECTOR_DATA).includes(CVT_SIGNATURE)) throw new Error('this GDOS64 release packs its files another way');
    files.push(parseCvt(cvt));
    at += size;
  }
  return new Map(files.map((file) => [geosName(file.entry), file]));
}
