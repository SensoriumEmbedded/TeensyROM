#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// node tools/gdos64/make-starter.mjs GDOS64.d81 [--out DIR] [--vice X64SC]: from a GDOS64 1.03 release disk, makes the
// files that start it on a TR+ with no disk drive. See docs/GDOS64_Usage.md.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { parseArgs } from 'node:util';

import { addMouseDriver, iniFor, letGeoDeskSeeTheButtonGoUp, startProgram } from './lib/gdos-files.mjs';
import { GeosDisk, d81, dnp } from './lib/geos-disk.mjs';
import { DISK_TRACKS, REU_SIZE, keepOnlyTheReuDisk, reuWithDisk } from './lib/reu-image.mjs';
import { readSetupArchive } from './lib/setup-archive.mjs';
import { startOnceInVice } from './lib/vice.mjs';

const USAGE = 'usage: node tools/gdos64/make-starter.mjs GDOS64.d81 [--out DIR] [--vice X64SC]';
const MOUSE_DRIVER = path.join(import.meta.dirname, 'trmouse-gdos.bin');
const NO_DRIVE = 0;
const C1581 = 0x03;
const REU_NATIVE = 0xa4;

function diskWith(geometry, name, files) {
  const disk = GeosDisk.format(geometry, name);
  for (const file of files) disk.add(file);
  return disk.image;
}

function startFrom(bootDisk, reu, { work, vice }) {
  const d81Path = path.join(work, 'boot.d81'), reuPath = path.join(work, 'gdos64.reu');
  fs.writeFileSync(d81Path, bootDisk);
  fs.writeFileSync(reuPath, reu);
  startOnceInVice(vice, d81Path, reuPath);
  return { bootDisk: fs.readFileSync(d81Path), reu: fs.readFileSync(reuPath) };
}

// GDOS64 writes GD.INI on its first start
function makeIni(files, options) {
  const { bootDisk } = startFrom(diskWith(d81(), 'GDOSBOOT', files.values()), Buffer.alloc(REU_SIZE), options);
  return new GeosDisk(bootDisk, d81()).read('GD.INI');
}

function makeReu(files, options) {
  const ini = makeIni(files, options);
  const bootDisk = diskWith(d81(), 'GDOSBOOT', [...files.values(), iniFor(ini, [C1581, REU_NATIVE, NO_DRIVE, NO_DRIVE])]);
  const reuDisk = diskWith(dnp(DISK_TRACKS), 'REUDISK', [...files.values(), iniFor(ini, [REU_NATIVE, NO_DRIVE, NO_DRIVE, NO_DRIVE])]);
  const { reu } = startFrom(bootDisk, reuWithDisk(reuDisk), options);
  keepOnlyTheReuDisk(reu);
  return reu;
}

function makeStarter(releasePath, vice) {
  const files = readSetupArchive(fs.readFileSync(releasePath));
  addMouseDriver(files, fs.readFileSync(MOUSE_DRIVER));
  letGeoDeskSeeTheButtonGoUp(files);
  const work = fs.mkdtempSync(path.join(os.tmpdir(), 'gdos64-'));
  try {
    return { 'gdos64.reu': makeReu(files, { work, vice }), 'gdos64.prg': startProgram(files), 'reu.cfg': 'size=16M\n' };
  } finally {
    fs.rmSync(work, { recursive: true, force: true });
  }
}

const { values, positionals } = parseArgs({
  allowPositionals: true,
  options: { out: { type: 'string', default: 'gdos64' }, vice: { type: 'string', default: 'x64sc' } },
});
if (positionals.length !== 1) {
  console.error(USAGE);
  process.exit(2);
}
try {
  console.log('Starting GDOS64 in VICE, twice. This takes about half a minute.');
  const starter = makeStarter(positionals[0], values.vice);
  fs.mkdirSync(values.out, { recursive: true });
  for (const [name, contents] of Object.entries(starter)) fs.writeFileSync(path.join(values.out, name), contents);
  console.log(`Wrote ${Object.keys(starter).join(', ')} to ${path.resolve(values.out)}`);
} catch (error) {
  console.error(error.message);
  process.exit(1);
}
