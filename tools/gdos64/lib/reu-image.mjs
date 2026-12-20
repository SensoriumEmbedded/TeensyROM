// SPDX-License-Identifier: MIT
// A 16 MB REU that holds GDOS64: the running system as GDOS64 keeps it for a restart in the first 4 MB, then its REU
// disk, a CMD native partition.
import { MOUSE_DRIVER_NAME } from './gdos-files.mjs';

const MB = 1024 * 1024;
export const REU_SIZE = 16 * MB;
export const DISK_TRACKS = 191;
const DISK_AT = 4 * MB;
const DISK_BANK = DISK_AT >> 16;

// The disk drivers of drives A to D, and the variables with a byte for each
const DISK_DRIVERS = { at: 0x8300, size: 0xd80 };
const VARIABLES_SAVED_LOWER_BY = 0xb00;
const DRIVE_TYPE = 0x848e - VARIABLES_SAVED_LOWER_BY;
const DRIVE_DATA = 0x88bf - VARIABLES_SAVED_LOWER_BY;
const RAM_BASE = 0x88c7 - VARIABLES_SAVED_LOWER_BY;

export function reuWithDisk(disk) {
  const reu = Buffer.alloc(REU_SIZE);
  reu.set(disk, DISK_AT);
  return reu;
}

// VICE starts GDOS64 from a 1581 as drive A, with the REU disk as drive B. On a TeensyROM there is only the REU disk.
export function keepOnlyTheReuDisk(reu) {
  const { at, size } = DISK_DRIVERS;
  if (reu[RAM_BASE + 1] !== DISK_BANK) throw new Error('GDOS64 did not find its disk in the REU');
  if (!reu.subarray(0, DISK_AT).includes(`${MOUSE_DRIVER_NAME}\0`)) throw new Error('GDOS64 did not load the TR mouse driver');
  reu.copyWithin(at, at + size, at + 2 * size);
  for (const drive of [DRIVE_TYPE, DRIVE_DATA, RAM_BASE]) {
    reu[drive] = reu[drive + 1];
    reu[drive + 1] = 0;
  }
}
