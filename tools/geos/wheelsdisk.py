#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Put the files of your Wheels master disks on one D81, for /WHEELS64 or /WHEELS128 on the SD card.

    python3 tools/geos/wheelsdisk.py wheels64.d81 side1.d64 side2.d64
    python3 tools/geos/wheelsdisk.py wheels128.d81 master.d71

Every file keeps its name, date, info block and records. Where two disks have a file of the same name, the
first one named wins.
"""

import argparse
import pathlib
import sys

from trmouse import DIR_ENTRY_SIZE, FORMATS, SECTOR_SIZE, Disk

D81_SIZE = 80 * 40 * SECTOR_SIZE
DIR_TRACK = 40
BAM_SECTORS = (1, 2)
DISK_ID = b'WH'
DOS_TYPE = b'3D'
GEOS_VLIR = 1
VLIR_RECORDS = 127
GEOS_ID_AT = 0xad
BORDER_AT = 0xab


def blank_d81(name):
    """A freshly formatted 1581 disk, with GEOS's border sector and signature."""
    image = bytearray(D81_SIZE)
    format = FORMATS[D81_SIZE]

    def put(sector, at, data):
        o = (format.starts[DIR_TRACK - 1] + sector) * SECTOR_SIZE + at
        image[o:o + len(data)] = data

    put(0, 0, bytes((DIR_TRACK, 3, ord('D'), 0)) + name.ljust(16, b'\xa0') + b'\xa0\xa0' + DISK_ID + b'\xa0' + DOS_TYPE + b'\xa0\xa0')
    for sector in BAM_SECTORS:
        link = (DIR_TRACK, 2) if sector == 1 else (0, 0xff)
        put(sector, 0, bytes((*link, ord('D'), ord('D') ^ 0xff)) + DISK_ID + b'\xc0')
    for track in range(1, 81):
        (_, sector, at), _ = format.bam(track)
        put(sector, at, b'\x28' + b'\xff' * 5)
    put(3, 0, b'\x00\xff')

    for sector in range(4):
        (_, bam, at), _ = format.bam(DIR_TRACK)
        o = (format.starts[DIR_TRACK - 1] + bam) * SECTOR_SIZE + at
        image[o] -= 1
        image[o + 1] &= ~(1 << sector)
    disk = Disk(bytes(image))
    border = disk.allocate()
    disk.image[disk.offset(*border):disk.offset(*border) + 2] = b'\x00\xff'
    put = disk.offset(DIR_TRACK, 0)
    disk.image[put + BORDER_AT:put + BORDER_AT + 2] = bytes(border)
    disk.image[put + GEOS_ID_AT:put + GEOS_ID_AT + 16] = b'GEOS format V1.1'
    return disk


def sector(disk, track, number):
    o = disk.offset(track, number)
    return bytes(disk.image[o:o + SECTOR_SIZE])


def copy_chain(source, target, first, after):
    """Copies a sector chain; returns its first sector, its last and its length."""
    blocks, at = [], tuple(first)
    while at[0]:
        block = sector(source, *at)
        blocks.append(block)
        at = (block[0], block[1])
        if len(blocks) > source.format.blocks:
            sys.exit('a file on the master disk is broken')
    places = []
    for _ in blocks:
        after = target.allocate(after)
        places.append(after)
    for i, (place, block) in enumerate(zip(places, blocks)):
        link = bytes(places[i + 1]) if i + 1 < len(places) else block[:2]
        o = target.offset(*place)
        target.image[o:o + SECTOR_SIZE] = link + block[2:]
    return places[0], places[-1], len(places)


def copy_file(source, target, slot):
    """Copies the GEOS file in directory slot `slot` (bytes 2-31 of it); returns its new slot."""
    entry = bytearray(slot)
    info, last, blocks = copy_chain(source, target, entry[19:21], None)
    entry[19:21] = bytes(info)
    if entry[21] == GEOS_VLIR:
        index = bytearray(sector(source, entry[1], entry[2]))
        place = target.allocate(last)
        last = place
        blocks += 1
        for record in range(VLIR_RECORDS):
            at = 2 + 2 * record
            if index[at]:
                first, last, n = copy_chain(source, target, index[at:at + 2], last)
                index[at:at + 2] = bytes(first)
                blocks += n
        o = target.offset(*place)
        target.image[o:o + SECTOR_SIZE] = index
        entry[1:3] = bytes(place)
    else:
        first, last, n = copy_chain(source, target, entry[1:3], last)
        entry[1:3] = bytes(first)
        blocks += n
    entry[28:30] = blocks.to_bytes(2, 'little')
    return bytes(entry)


def build(masters, name=b'WHEELS'):
    target = blank_d81(name)
    seen = set()
    slots = target.dir_slots()
    for source in masters:
        for at in list(source.dir_slots()):
            slot = bytes(source.image[at + 2:at + DIR_ENTRY_SIZE])
            # the 128 master's directory also lists a divider, which has no info block, and a broken file of no blocks
            if not slot[0] & 7 or not slot[19] or not slot[28] | slot[29] or slot[3:19] in seen:
                continue
            seen.add(slot[3:19])
            free = next(slots, None)
            if free is None:
                grown = target.grow_directory()
                free, slots = grown[0], iter(grown[1:])
            target.image[free + 2:free + DIR_ENTRY_SIZE] = copy_file(source, target, slot)
    return bytes(target.image)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('out', type=pathlib.Path, help='the D81 to write')
    parser.add_argument('master', type=pathlib.Path, nargs='+', help='your Wheels master disk images')
    args = parser.parse_args()
    if args.out.exists():
        sys.exit(f'{args.out} already exists')
    args.out.write_bytes(build([Disk(m.read_bytes()) for m in args.master]))


if __name__ == '__main__':
    main()
