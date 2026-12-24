#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Whether each PHI2 interrupt starts and ends in time, under whatever the C64 is running.
Needs an image built with Dbg_SerIsrWait in TeensyROM.h.

  isrwait.py [SECS]     time them for SECS seconds (default 30), then report
  isrwait.py arm        start timing, and let go of the port
  isrwait.py take       stop timing and report

  --stock               end them as the stock Teensy core does, with its DSB, and time that too
  --symbols FILE        name the interrupted code, from `arm-none-eabi-nm -S -C` of that image's ELF

The stock core's GPIO dispatcher, which calls isrPHI2, ends with a DSB, which waits for memory
writes already under way in the code it interrupted. When one is slow to finish, the interrupt is
still open at the next Phi2 rise and the C64's cycles go unanswered: a register read finds whatever
was left on the bus, and a register write can be lost. build-firmware.mjs takes the DSB out, and
--stock shows what it would have waited for. An Arduino IDE build keeps it, and is always timed
with it: the report's first line says which.

Start the C64 program first, or arm, start it with another script, then take. REU transfers and
host DMA jobs, which hold one interrupt for many cycles, are counted and left out. Exits non-zero when

  - an interrupt started more than half a cycle late, so a whole read or write went unanswered
  - one overran: it was still open at the next Phi2 rise
  - one was doubled: entered twice for one Phi2 rise
  - one waited more than 78 nS at the DSB, where there is one
  - nothing was timed

Late entries under half a cycle are listed but don't fail: code that masks interrupts makes them
too. An empty pass found nothing to serve; it matters only if it ends near the next rise. A clean
run covers only the build and the load it ran under: where the linker and the heap put things
decides which code meets which.
"""
import argparse
import re
import time
from trlink import Link

HEADER = re.compile(r'PHI2 interrupts, (\d+) timed, stock dsb (on|off):')
COUNTS = re.compile(r'(\d+) late, (\d+) of them a whole read or write, (\d+) overran, (\d+) doubled, (\d+) waited at the dsb')
EVENT = re.compile(r'(?:worst|event) (?:late|overran|doubled|waited) \d+ nS, interrupted pc=0x([0-9a-f]{8})')
TIMING = 'PHI2 interrupts: timing'
NOT_TIMING = 'PHI2 interrupts: not timing'
END = 'PHI2 interrupts: end'
NOT_BUILT_IN = 'no reply: this image was built without Dbg_SerIsrWait, or is not the main image'


def symbols_from(text):
    """[(start, end, name)] from `nm -S -C` output. Bit 0 of a Thumb function's address is not part of it."""
    found = re.findall(r'^([0-9a-f]{8}) ([0-9a-f]{8}) \w (.+?)\s*$', text, re.M)
    return [(int(at, 16) & ~1, (int(at, 16) & ~1) + int(size, 16), name) for at, size, name in found]


def name_of(pc, symbols):
    for start, end, name in symbols:
        if start <= pc < end:
            return f'{name}+0x{pc - start:x}'
    return None


def verdict(text):
    """Why a 'W0' reply fails, or None for a whole report with nothing wrong in it."""
    if NOT_TIMING in text:
        return 'FAILED: not timing; arm it first (a reboot stops it)'
    head = HEADER.search(text)
    if not head:
        return 'FAILED: ' + NOT_BUILT_IN
    if END not in text[head.end():]:
        return 'FAILED: the report was cut short'
    timed = int(head[1])
    if timed == 0:
        return 'FAILED: no PHI2 interrupt was timed: is the C64 on?'
    counts = COUNTS.search(text, head.end())
    if not counts:
        return 'FAILED: the report has no counts: is isrwait.py from the same commit as the image?'
    _, missed, overran, doubled, waited = (int(n) for n in counts.groups())
    wrong = [f'{count} {what}' for count, what in (
        (missed, 'started more than half a cycle late'), (overran, 'were still open at the next Phi2 rise'),
        (doubled, 'were entered twice for one rise'), (waited, 'waited more than 78 nS at the DSB')) if count]
    return f'FAILED: of {timed} PHI2 interrupts, ' + ', '.join(wrong) if wrong else None


def report(text, symbols=()):
    """The reply as printed: from its header on, with the interrupted code named where it can be."""
    head = HEADER.search(text)
    if not head:
        return ''
    lines = []
    for line in text[head.start():].split(END)[0].splitlines():
        event = EVENT.search(line)
        name = name_of(int(event[1], 16), symbols) if event else None
        lines.append(line.rstrip() + (f'  {name}' if name else ''))
    return '\n'.join(lines).rstrip()


def arm(tr, stock=False):
    tr.drain(0.2)
    tr.wr(b'W2' if stock else b'W1')
    if TIMING not in tr.text(idle=0.3, timeout=5):
        raise SystemExit(NOT_BUILT_IN)


def take(tr, symbols):
    tr.drain(0.2)
    tr.wr(b'W0')
    text = tr.text(idle=0.5, timeout=5)
    print(report(text, symbols))
    problem = verdict(text)
    if problem:
        raise SystemExit(problem)
    print('no interrupt overran, was doubled, or came more than half a cycle late')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('what', nargs='?', default='30', metavar='SECS|arm|take')
    parser.add_argument('--stock', action='store_true')
    parser.add_argument('--symbols', metavar='FILE')
    args = parser.parse_args()
    if args.what not in ('arm', 'take') and not args.what.isdigit():
        parser.error('give a number of seconds, arm or take')
    if args.stock and args.what == 'take':
        parser.error('--stock goes with arm, or with a number of seconds')
    symbols = ()
    if args.symbols:
        with open(args.symbols, encoding='utf-8') as f:
            symbols = symbols_from(f.read())
        if not symbols:
            parser.error(f'{args.symbols} has no symbols with sizes: make it with nm -S -C')
    with Link() as tr:
        if args.what != 'take':
            arm(tr, args.stock)
        if args.what == 'arm':
            print('timing; isrwait.py take reports')
            return
        if args.what != 'take':
            time.sleep(int(args.what))
        take(tr, symbols)


if __name__ == '__main__':
    main()
