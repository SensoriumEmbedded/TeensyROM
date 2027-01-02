// SPDX-License-Identifier: MIT
// 1581 (.d81) and CMD native (.dnp) disk images: read a file's sectors, format a GEOS disk, add a GEOS file.

export const SECTOR = 256;
export const SECTOR_DATA = 254;
export const VLIR_RECORDS = 127;
const ENTRY_SIZE = 30;
const SLOT_SIZE = 32;
const SLOTS = 8;
const CLOSED = 0x80;
const LAST_SECTOR = [0x00, 0xff];
const GEOS_SIGNATURE = Buffer.from('GEOS format V1.0');
const BORDER_AT = 0xab;
const SIGNATURE_AT = 0xad;
const DISK_ID = Buffer.from('TR');
const NAME_LENGTH = 16;
const NAME_PAD = 0xa0;

export const ENTRY = { firstTrack: 1, name: 3, infoTrack: 19, structure: 21, geosType: 22, blocks: 28 };
const VLIR = 1;

export const paddedName = (name) => Buffer.from(name.padEnd(NAME_LENGTH, String.fromCharCode(NAME_PAD)), 'latin1');

const D81 = {
  tracks: 80,
  sectors: 40,
  header: [40, 0],
  directory: [40, 3],
  reserved: (track) => track === 40,
  bamBit(track, sector) {
    const half = track <= 40 ? 1 : 2;
    const entry = 0x10 + 6 * ((track - 1) % 40);
    return { at: this.offset(40, half) + entry + 1 + (sector >> 3), mask: 1 << (sector & 7), countAt: this.offset(40, half) + entry };
  },
  formatBam(image) {
    for (const [half, link] of [[1, [40, 2]], [2, LAST_SECTOR]]) {
      image.set([...link, 0x44, 0x44 ^ 0xff, ...DISK_ID, 0xc0, 0], this.offset(40, half));
    }
  },
  headerStart: [40, 3, 0x44, 0],
  dosType: '3D',
};

const DNP_ROOT_SECTORS = 35;
const DNP = {
  sectors: 256,
  header: [1, 1],
  directory: [1, 34],
  reserved: (track, sector) => track === 1 && sector < DNP_ROOT_SECTORS,
  bamBit(track, sector) {
    return { at: this.offset(1, 2) + track * 32 + (sector >> 3), mask: 0x80 >> (sector & 7) };
  },
  formatBam(image) {
    image.set([0, 0, 0x48, 0x48 ^ 0xff, ...DISK_ID, 0xc0, 0, this.tracks], this.offset(1, 2));
  },
  headerStart: [1, 34, 0x48, 0],
  dosType: '1H',
};

const withOffset = (geometry) => ({
  ...geometry,
  offset(track, sector) {
    return ((track - 1) * this.sectors + sector) * SECTOR;
  },
});

export const d81 = () => withOffset(D81);
export const dnp = (tracks) => withOffset({ ...DNP, tracks });

export class GeosDisk {
  constructor(image, geometry) {
    this.image = image;
    this.geometry = geometry;
  }

  static format(geometry, name) {
    const image = Buffer.alloc(geometry.tracks * geometry.sectors * SECTOR);
    const disk = new GeosDisk(image, geometry);
    geometry.formatBam(image);
    for (let track = 1; track <= geometry.tracks; track++) {
      for (let sector = 0; sector < geometry.sectors; sector++) {
        if (!geometry.reserved(track, sector)) disk.#setFree(track, sector, true);
      }
    }
    const header = disk.sector(...geometry.header);
    header.set(geometry.headerStart);
    header.set(paddedName(name), 4);
    header.fill(NAME_PAD, 0x14, 0x1d);
    header.set(DISK_ID, 0x16);
    header.write(geometry.dosType, 0x19, 'latin1');
    if (geometry.dosType === DNP.dosType) header.set(geometry.header, 0x20);
    disk.sector(...geometry.directory).set(LAST_SECTOR);
    const border = disk.allocate();
    disk.sector(...border).set(LAST_SECTOR);
    header.set(border, BORDER_AT);
    header.set(GEOS_SIGNATURE, SIGNATURE_AT);
    return disk;
  }

  sector(track, sector) {
    if (!track || track > this.geometry.tracks || sector >= this.geometry.sectors) {
      throw new Error(`track ${track} sector ${sector} is not on the disk`);
    }
    const at = this.geometry.offset(track, sector);
    return this.image.subarray(at, at + SECTOR);
  }

  #setFree(track, sector, free) {
    const { at, mask, countAt } = this.geometry.bamBit(track, sector);
    this.image[at] = free ? this.image[at] | mask : this.image[at] & ~mask;
    if (countAt !== undefined) this.image[countAt] += free ? 1 : -1;
  }

  isFree(track, sector) {
    const { at, mask } = this.geometry.bamBit(track, sector);
    return (this.image[at] & mask) !== 0;
  }

  allocate() {
    for (let track = 1; track <= this.geometry.tracks; track++) {
      for (let sector = 0; sector < this.geometry.sectors; sector++) {
        if (this.geometry.reserved(track, sector) || !this.isFree(track, sector)) continue;
        this.#setFree(track, sector, false);
        return [track, sector];
      }
    }
    throw new Error('the disk is full');
  }

  // the sectors of the chain that starts at track, sector
  *chain(track, sector) {
    const seen = new Set();
    while (track) {
      const key = track * SECTOR + sector;
      if (seen.has(key)) throw new Error(`the sector chain through track ${track} sector ${sector} loops`);
      seen.add(key);
      const data = this.sector(track, sector);
      yield data;
      [track, sector] = data;
    }
  }

  readChain(track, sector) {
    return Buffer.concat([...this.chain(track, sector)].map((s) => (s[0] ? s.subarray(2) : s.subarray(2, s[1] + 1))));
  }

  *entries() {
    for (const block of this.chain(...this.geometry.directory)) {
      for (let slot = 0; slot < SLOTS; slot++) yield block.subarray(slot * SLOT_SIZE + 2, slot * SLOT_SIZE + 2 + ENTRY_SIZE);
    }
  }

  find(name) {
    const wanted = paddedName(name);
    for (const entry of this.entries()) {
      if (entry[0] & CLOSED && entry.subarray(ENTRY.name, ENTRY.name + NAME_LENGTH).equals(wanted)) return entry;
    }
    throw new Error(`${name} is not on the disk`);
  }

  // a file that is not a VLIR file
  read(name) {
    const entry = this.find(name);
    return { entry: Buffer.from(entry), data: this.readChain(entry[ENTRY.firstTrack], entry[ENTRY.firstTrack + 1]) };
  }

  #newEntry() {
    for (const entry of this.entries()) if (!entry[0]) return entry;
    const last = [...this.chain(...this.geometry.directory)].at(-1);
    const next = this.#allocateDirectory();
    const block = this.sector(...next);
    last.set(next);
    block.set(LAST_SECTOR);
    return block.subarray(2, 2 + ENTRY_SIZE);
  }

  // a 1581 keeps its directory on the header's track
  #allocateDirectory() {
    const [track] = this.geometry.directory;
    if (!this.geometry.reserved(track, this.geometry.sectors - 1)) return this.allocate();
    const used = [...this.chain(...this.geometry.directory)].length;
    return [track, this.geometry.directory[1] + used];
  }

  writeChain(data) {
    const pieces = Array.from({ length: Math.max(1, Math.ceil(data.length / SECTOR_DATA)) }, (_, i) =>
      data.subarray(i * SECTOR_DATA, (i + 1) * SECTOR_DATA));
    const places = pieces.map(() => this.allocate());
    pieces.forEach((piece, i) => {
      const block = this.sector(...places[i]);
      block.set(places[i + 1] ?? [0, piece.length + 1]);
      block.set(piece, 2);
    });
    return { first: places[0], blocks: pieces.length };
  }

  // file: { entry, info, data } or, for a VLIR file, { entry, info, records }, a record being its data, or null where
  // the file has none. A file that is not a GEOS file has no info.
  add(file) {
    const body = file.records ? this.#writeRecords(file.records) : this.writeChain(file.data);
    const entry = this.#newEntry();
    entry.set(file.entry);
    entry.set(body.first, ENTRY.firstTrack);
    entry.set(file.info ? this.#writeInfo(file.info) : [0, 0], ENTRY.infoTrack);
    entry.writeUInt16LE(body.blocks + (file.info ? 1 : 0), ENTRY.blocks);
    return entry;
  }

  #writeInfo(info) {
    const place = this.allocate();
    const block = this.sector(...place);
    block.set(LAST_SECTOR);
    block.set(info, 2);
    return place;
  }

  #writeRecords(records) {
    const first = this.allocate();
    const index = this.sector(...first);
    let blocks = 1;
    index.set(LAST_SECTOR);
    records.forEach((record, i) => {
      if (record === undefined) return;
      const chain = record ? this.writeChain(record) : { first: LAST_SECTOR, blocks: 0 };
      index.set(chain.first, 2 + 2 * i);
      blocks += chain.blocks;
    });
    return { first, blocks };
  }
}

// A GEOS file as a .cvt holds it: its directory entry, its info block, and its data or its VLIR records
export function parseCvt(cvt) {
  const block = (i) => cvt.subarray(i * SECTOR_DATA, (i + 1) * SECTOR_DATA);
  const entry = Buffer.from(block(0).subarray(0, ENTRY_SIZE));
  const file = { entry, info: block(1) };
  if (entry[ENTRY.structure] !== VLIR) return { ...file, data: cvt.subarray(2 * SECTOR_DATA) };

  const index = block(2);
  let at = 3 * SECTOR_DATA;
  const records = Array.from({ length: VLIR_RECORDS }, (_, i) => {
    const [blocks, last] = index.subarray(2 * i, 2 * i + 2);
    if (!blocks) return last ? null : undefined;
    const record = cvt.subarray(at, at + (blocks - 1) * SECTOR_DATA + last - 1);
    at += blocks * SECTOR_DATA;
    return record;
  });
  return { ...file, records };
}

export const geosName = (entry) =>
  entry.subarray(ENTRY.name, ENTRY.name + NAME_LENGTH).toString('latin1').replace(/\xa0+$/, '');
