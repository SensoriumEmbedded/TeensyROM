#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""How long the end of each PHI2 interrupt waits, under whatever the C64 is running.
Needs an image built with Dbg_SerIsrWait in TeensyROM.h.

  isrwait.py [SECS]     time them for SECS seconds (default 30), then report
  isrwait.py arm        start timing, and let go of the port
  isrwait.py take       stop timing and report

  --symbols FILE        name the interrupted code, from `arm-none-eabi-nm -S -C` of that image's ELF

The core's GPIO dispatcher, which calls isrPHI2, ends with a DSB, which waits for memory writes
already under way in the code it interrupted. Normally that takes under 10 nS. When one of those
writes is slow to finish, the interrupt is still open at the next Phi2 rise and the C64's cycles
go unanswered: a register read finds whatever was left on the bus, and a register write can be lost.

Start the C64 program first, or arm, start it with another script, then take. Exits non-zero on
any wait over 78 nS, and on a report that timed nothing. A few hundred nS may cost the C64
nothing, but it is the same overlap, and another build can make it longer. A clean run covers
only the build and the load it ran under: where the linker and the heap put things decides
whether two of them meet.
"""
import argparse
import re
import time
from trlink import Link

HEADER = re.compile(r'PHI2 interrupt exits, (\d+) timed, (\d+) waited more than (\d+) nS:')
EVENT = re.compile(r'(worst|long) wait (\d+) nS, interrupted pc=0x([0-9a-f]{8})')
TIMING = 'PHI2 interrupt exits: timing'
NOT_TIMING = 'PHI2 interrupt exits: not timing'
END = 'PHI2 interrupt exits: end'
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
    """Why a 'W0' reply fails, or None for a whole report with no long wait in it."""
    if NOT_TIMING in text:
        return 'FAILED: not timing; arm it first (a reboot stops it)'
    head = HEADER.search(text)
    if not head:
        return 'FAILED: ' + NOT_BUILT_IN
    if END not in text[head.end():]:
        return 'FAILED: the report was cut short'
    timed, waited, limit = (int(n) for n in head.groups())
    if timed == 0:
        return 'FAILED: no PHI2 interrupt was timed: is the C64 on?'
    if waited:
        return f'FAILED: {waited} of {timed} PHI2 interrupts waited more than {limit} nS to end'
    return None


def report(text, symbols=()):
    """The reply as printed: from its header on, with the interrupted code named where it can be."""
    head = HEADER.search(text)
    if not head:
        return ''
    lines = []
    for line in text[head.start():].split(END)[0].splitlines():
        event = EVENT.search(line)
        name = name_of(int(event[3], 16), symbols) if event else None
        lines.append(line.rstrip() + (f'  {name}' if name else ''))
    return '\n'.join(lines).rstrip()


def arm(tr):
    tr.drain(0.2)
    tr.wr(b'W1')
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
    print('no long waits')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('what', nargs='?', default='30', metavar='SECS|arm|take')
    parser.add_argument('--symbols', metavar='FILE')
    args = parser.parse_args()
    if args.what not in ('arm', 'take') and not args.what.isdigit():
        parser.error('give a number of seconds, arm or take')
    symbols = ()
    if args.symbols:
        with open(args.symbols, encoding='utf-8') as f:
            symbols = symbols_from(f.read())
        if not symbols:
            parser.error(f'{args.symbols} has no symbols with sizes: make it with nm -S -C')
    with Link() as tr:
        if args.what != 'take':
            arm(tr)
        if args.what == 'arm':
            print('timing; isrwait.py take reports')
            return
        if args.what != 'take':
            time.sleep(int(args.what))
        take(tr, symbols)


if __name__ == '__main__':
    main()
