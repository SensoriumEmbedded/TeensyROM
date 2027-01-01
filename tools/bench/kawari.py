#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Flash or verify a VIC-II Kawari with no keypresses.   kawari.py <op> <flasher.prg> [image] [options]

  kawari.py board  mailbox_flash.prg
  kawari.py verify mailbox_flash.prg kawari_flash_1.19_MAINLH_multiboot.zip
  kawari.py flash  mailbox_flash.prg kawari_flash_1.19_MAINLH_multiboot.zip --expect-version 1.19

Pushes the Kawari flasher's mailbox build (mailbox_flash.prg, from vicii-kawari's
disks/util/flash) to the SD card, launches it, and serves each file it asks for
from the image by DMA writes, reading its state and its KFLASH records by DMA
reads. `board` prints what the flasher measured; `verify` compares the Kawari's
flash with the image; `flash` runs the drive test, the flash and a full verify.
Each KFLASH record is printed as it appears, and the C64 is reset to the TR menu
once the flasher has its result. Exits 0 on RESULT PASS, and for `board` once
the flasher waits for its op; a locked or unrecognized flash stops it first with
RESULT FAIL, and exits 1. The Kawari loads a new image only at power-up, so a
flash takes effect at the next power cycle.

The image is a release zip (its flash.d81, else its one D64), a .d81, a .d64, or
a folder of plain files (info, i000, ...). A D64 set is several disks; given
one of them, the flasher asks for the last chunk before erasing and stops.

The flash-lock jumper has to be off for `verify` and `flash`: the flasher reports
LOCK=1 and stops otherwise.

  --expect-version V, --expect-variant V   the flasher refuses an image that differs
  --poll-hard                              read status back to back, no sleeps
  --remote PATH                            where the flasher goes on the SD card

Needs a Fab 0.4 board (a TR+) for DMA, at the TR menu, with Special IO set to
None.
"""
import argparse
import os
import sys
import time
import zipfile

MB = 0x7800
MAGIC = b'KFMB'
PROTOCOL = 1
HEADER_BYTES = 35
STATE, SEQ, RESULT, COUNT, SESSION, NAME = 5, 6, 7, 8, 9, 16
NAME_BYTES = 16
OP, STATUS, REPLY = 32, 33, 34
EXPECT_VERSION, EXPECT_VARIANT, EXPECT_BYTES = 36, 68, 32
RECORDS, RECORD_SIZE, RECORD_SLOTS = 128, 120, 16

WAIT_START, WANT_FILE, BUSY, DONE = 1, 2, 3, 4
PASS, FAIL = 1, 2
FOUND, NOT_FOUND = 0, 1
OPS = {'verify': ord('V'), 'flash': ord('F')}

# The longest the flasher goes without a new state, request or record: an erase
# of a whole image is about 10 s on a W25Q16, a drive test of 8 chunks less.
STALL_LIMIT = 120.0
POLL_INTERVAL = 0.05
LAUNCH_LIMIT = 30.0
MENU_LIMIT = 20
# The board prints a line or two after a launch, which a read with no settling
# drain would take for its reply.
LAUNCH_CHATTER = 1.0


# ---------------------------------------------------------------- disk images

D64_TRACKS = [21] * 17 + [19] * 7 + [18] * 6 + [17] * 5
D64_DIRECTORY = (18, 1)
D81_SECTORS, D81_DIRECTORY = 40, (40, 3)
SECTOR = 256
PRG = 0x82
PAD = 0xa0


def d64_offset(track, sector):
    return (sum(D64_TRACKS[:track - 1]) + sector) * SECTOR


def d81_offset(track, sector):
    return ((track - 1) * D81_SECTORS + sector) * SECTOR


def disk_files(image):
    """{name: bytes} for every closed PRG on a .d64 or .d81, names lowercased."""
    if len(image) in (174848, 175531):
        offset, first = d64_offset, D64_DIRECTORY
    elif len(image) == 819200:
        offset, first = d81_offset, D81_DIRECTORY
    else:
        raise ValueError(f'{len(image)} bytes is neither a D64 nor a D81')

    def chain(track, sector):
        seen = set()
        while track:
            if (track, sector) in seen:
                raise ValueError(f'sector chain loops at {track}/{sector}')
            seen.add((track, sector))
            block = image[offset(track, sector):offset(track, sector) + SECTOR]
            track, sector = block[0], block[1]
            yield block[2:] if track else block[2:sector + 1]

    files = {}
    for block in chain(*first):
        for entry in range(0, len(block), 32):
            raw = block[entry:entry + 30]
            if raw[0] != PRG:
                continue
            name = raw[3:19].rstrip(bytes([PAD])).decode('latin1').lower()
            files[name] = b''.join(chain(raw[1], raw[2]))
    return files


def image_files(path):
    """{name: bytes} for the flasher's files, from a release zip, a disk image or a folder."""
    if os.path.isdir(path):
        return {name.lower(): open(os.path.join(path, name), 'rb').read()
                for name in os.listdir(path)}
    if path.lower().endswith('.zip'):
        with zipfile.ZipFile(path) as archive:
            names = archive.namelist()
            disks = ([n for n in names if n.lower().endswith('.d81')]
                     or [n for n in names if n.lower().endswith('.d64')])
            if len(disks) == 1:
                return disk_files(archive.read(disks[0]))
            if disks:
                raise SystemExit(f'{path} holds several disks and no D81: '
                                 f'{", ".join(disks)}; give one of them')
            return {os.path.basename(n).lower(): archive.read(n)
                    for n in names if not n.endswith('/')}
    with open(path, 'rb') as disk:
        return disk_files(disk.read())


# ---------------------------------------------------------------- the mailbox

def record_text(slot):
    return slot.split(b'\0', 1)[0].decode('ascii', 'replace')


def padded(text, size):
    data = text.encode('ascii')
    if len(data) >= size:
        raise SystemExit(f'{text!r} is longer than the mailbox holds ({size - 1})')
    return data + bytes(size - len(data))


class Flasher:
    """The host side of the mailbox. `mem` is anything with peek(addr, n) and
    poke(addr, data): a TeensyROM link, or a fake in the tests."""

    def __init__(self, mem, files, log=print, clock=time.monotonic, sleep=time.sleep,
                 interval=POLL_INTERVAL, stall_limit=STALL_LIMIT):
        self.mem, self.files, self.log = mem, files, log
        self.clock, self.sleep, self.interval = clock, sleep, interval
        self.stall_limit = stall_limit
        self.records, self.seen, self.served, self.polls = [], 0, 0, 0

    def header(self):
        self.polls += 1
        return self.mem.peek(MB, HEADER_BYTES)

    def session(self):
        """The session byte of whatever mailbox is in memory now, or None."""
        head = self.header()
        return head[SESSION] if head[:4] == MAGIC else None

    def wait_for_start(self, before, limit=LAUNCH_LIMIT):
        """Waits for a flasher launched after `before` was read to wait for its op.
        Returns its header; a flasher that stopped before that returns DONE."""
        deadline = self.clock() + limit
        while True:
            head = self.header()
            fresh = (head[:4] == MAGIC and head[4] == PROTOCOL
                     and (before is None or head[SESSION] != before))
            if fresh:
                self.read_records(head)
                if head[STATE] in (WAIT_START, DONE):
                    return head
            if self.clock() >= deadline:
                raise SystemExit(f'no flasher answered at ${MB:04X} within {limit:g} s')
            self.sleep(self.interval)

    def start(self, op, version=bytes(EXPECT_BYTES), variant=bytes(EXPECT_BYTES)):
        self.mem.poke(MB + EXPECT_VERSION, version)
        self.mem.poke(MB + EXPECT_VARIANT, variant)
        self.mem.poke(MB + OP, bytes([op]))

    def read_records(self, head):
        count = head[COUNT]
        behind = (count - self.seen) % 256
        if behind > RECORD_SLOTS:
            self.log(f'(records lost: the flasher wrote {behind} since the last read, '
                     f'and keeps {RECORD_SLOTS})')
            self.seen = (count - RECORD_SLOTS) % 256
        while self.seen != count:
            slot = self.seen % RECORD_SLOTS
            text = record_text(self.mem.peek(MB + RECORDS + slot * RECORD_SIZE, RECORD_SIZE))
            self.records.append(text)
            self.log(text)
            self.seen = (self.seen + 1) % 256

    def serve(self, head):
        seq = head[SEQ]
        if seq == self.served:
            return
        name = head[NAME:NAME + NAME_BYTES].split(b'\0', 1)[0].decode('ascii', 'replace').lower()
        data = self.files.get(name)
        if data is None or len(data) < 2:
            self.mem.poke(MB + STATUS, bytes([NOT_FOUND]))
        else:
            self.mem.poke(data[0] | data[1] << 8, data[2:])
            self.mem.poke(MB + STATUS, bytes([FOUND]))
        self.mem.poke(MB + REPLY, bytes([seq]))
        self.served = seq

    def run(self):
        """Serves the flasher until it is DONE. Returns its result byte."""
        last, stalled_since = None, self.clock()
        while True:
            head = self.header()
            self.read_records(head)
            state = head[STATE]
            if state == DONE:
                return head[RESULT]
            if state == WANT_FILE:
                self.serve(head)
            progress = (state, head[SEQ], head[COUNT])
            if progress != last:
                last, stalled_since = progress, self.clock()
            elif self.clock() - stalled_since > self.stall_limit:
                raise SystemExit(f'the flasher made no progress for {self.stall_limit:g} s '
                                 f'(state {state}, request {head[SEQ]})')
            if self.interval:
                self.sleep(self.interval)


class Rate:
    """Status reads per second, for --poll-hard."""

    def __init__(self, flasher, clock=time.monotonic):
        self.flasher, self.clock, self.began = flasher, clock, clock()

    def __str__(self):
        spent = max(self.clock() - self.began, 1e-9)
        return f'{self.flasher.polls} status reads in {spent:.1f} s ({self.flasher.polls / spent:.1f}/s)'


# ---------------------------------------------------------------- the bench

class Memory:
    """peek/poke over a TeensyROM link, without the settling drain each one does,
    because the flasher prints nothing over serial and a poll loop pays that drain
    on every read."""

    def __init__(self, link):
        self.link = link

    def peek(self, addr, length):
        return self.link.peek(addr, length, settle=0)

    def poke(self, addr, data):
        if not self.link.poke(addr, data, settle=0):
            raise SystemExit(f'DMA write of {len(data)} bytes at ${addr:04X} refused')


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('op', choices=['board', *OPS])
    parser.add_argument('flasher')
    parser.add_argument('image', nargs='?')
    parser.add_argument('--expect-version', default='')
    parser.add_argument('--expect-variant', default='')
    parser.add_argument('--poll-hard', action='store_true')
    parser.add_argument('--remote', default='/mailbox_flash.prg')
    args = parser.parse_args(argv)
    if args.op != 'board' and not args.image:
        parser.error(f'{args.op} needs an image')
    files = image_files(args.image) if args.image else {}
    if args.image and 'info' not in files:
        raise SystemExit(f'{args.image} has no info file')
    expected = (padded(args.expect_version, EXPECT_BYTES),
                padded(args.expect_variant, EXPECT_BYTES))

    from trlink import Link
    with Link() as tr:
        # The SD card is refused while anything but the TR menu runs, as a finished
        # flasher from an earlier run does.
        tr.reset()
        tr.wait_for('F1 Teensy Mem', MENU_LIMIT)
        tr.post(args.flasher, args.remote)
        flasher = Flasher(Memory(tr), files, interval=0 if args.poll_hard else POLL_INTERVAL)
        before = flasher.session()
        tr.launch(args.remote)
        tr.drain(LAUNCH_CHATTER)
        head = flasher.wait_for_start(before)
        if head[STATE] == DONE:
            result = head[RESULT]
        elif args.op == 'board':
            result = PASS
        else:
            rate = Rate(flasher)
            flasher.start(OPS[args.op], *expected)
            result = flasher.run()
            if args.poll_hard:
                print(rate)
        tr.reset()
        tr.wait_for('F1 Teensy Mem', MENU_LIMIT)
        if args.op == 'flash' and result == PASS:
            print('The new image loads at the next power cycle.')
        return 0 if result == PASS else 1


if __name__ == '__main__':
    sys.exit(main())
