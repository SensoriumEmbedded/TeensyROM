#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Does a C64 lose RAM while the TeensyROM holds it by /DMA, and after how long a hold?
    dmahold.py [--holds SECS,...] [--control SECS] [--repeat N] [--burst [--burst-hold MS] [--burst-write]]

Needs a TeensyROM+ on its main image (RAM is written and read back by DMA), an SD card,
Special IO set to None and the C64 at the TR menu. Resets the C64 when done. The Special
IO handler is loaded with the program, and an NMI from one would end the idle loop: the
fill overwrites the NMI vector.

While /DMA holds the 6510, nothing drives the address bus in phase 2, yet the VIC still
strobes the DRAMs' /RAS every half cycle. On a machine where a row address moves as /RAS
falls, one row's cells can be written over another's. The remote pause is such a hold, and
this uses it to find out whether a machine is one of those and how much hold it takes.

It launches a 20-byte program that masks interrupts and loops on a JMP, so the 6510 only
reads and nothing but a hold can change RAM. Then, for each length in --holds (default
0.01, 0.1, 1, 10 and 60 s), --repeat times: $0002-$9FFF and $C000-$CFFF are filled, read
back, the C64 is paused for that long and resumed, and RAM is read again. The firmware
starts a pause at the next bad line, up to 5 ms after it is asked for, so the shortest
holds are shorter than asked by up to that much, and a hold under 0.01 s is refused: its
resume could reach the board first. --control seconds with no
pause (default 20; 0 for none), first and last, show what the DMA writes and reads do on
their own: each transfer leaves a few cycles at its ends with the bus undriven too. RAM
under the ROMs and I/O is not checked. The screen shows the fill as text for the run.

--burst makes each length in --holds a run of short holds instead of one long one: remote
pauses back to back for that long, each held --burst-hold ms (default 5), as fast as USB
lets the next one start. That is the pattern of a TeensyROM feature that holds the C64
many times a second, which one long hold does not show: on some machines the number of
holds may matter, not only the time held. A pause asked for in the border can take up to
5 ms to assert, so a hold shorter than that may be canceled by its own resume; the count
printed is of the holds asked for. --burst-write adds a one-byte DMA write to $A000 (RAM
under the BASIC ROM, which nothing here reads or checks) after each hold, so the bus also
sees a transfer start and end each time. Compare a burst run with a plain run of the same
length to see which matters on a machine.

Each byte of the fill is its row number (the low address byte) rotated right by its page
number mod 8. A 4164 holds one bit of every byte, so a row copied inside one chip spells
its source row out along the columns, whichever bit that chip is. For every row and bit
that changed, the report names the row its columns now spell and the share of them that
match it: a copy of another row matches all of them, stray flips name no other row.

Prints the build banner, a line per run and what changed. Exits non-zero when a hold
changed RAM, or when a run with no hold did or did not take its fill, since the holds
cannot be judged then.
"""
import argparse, collections, os, tempfile, time
from protocol import DRIVE_SD
from trlink import Link

REMOTE = '/DMAHOLD.PRG'
MARKER, MARKER_VALUE = 0x0002, 0x5A
PROGRAM_AT = 0x0801
PROGRAM = bytes.fromhex('0b08ea079e32303631000000'   # 2026 SYS2061
                        '78a95a85024c1208')           # SEI : LDA #$5A : STA $02 : JMP *
SPANS = [(0x0002, 0x9FFE), (0xC000, 0x1000)]
WRITE_CHUNK, READ_CHUNK = 0x1000, 0x4000
LISTED = 16
# The firmware acknowledges a pause, then asserts /DMA at the next bad line or after
# DMA_TIMEOUT_CYCLES (5000) of reads, about 5 ms. A resume before that cancels the pause.
MIN_HOLD = 0.01
BURST_HOLD_MS, MIN_BURST_HOLD_MS = 5, 1
SCRATCH = 0xA000


def fill_value(address):
    row, turn = address & 0xFF, (address >> 8) & 7
    return (row >> turn | row << (8 - turn)) & 0xFF


def filled(address):
    return address != MARKER and not PROGRAM_AT <= address < PROGRAM_AT + len(PROGRAM)


def expected(address):
    """What the fill leaves there: the running program and its marker are written as themselves."""
    if address == MARKER:
        return MARKER_VALUE
    return fill_value(address) if filled(address) else PROGRAM[address - PROGRAM_AT]


def source_row(after, row, bit):
    """(the row whose fill bit `bit` of `row`'s columns spell, the share of the columns that match it)."""
    columns = [a for a in range(row, 0x10000, 0x100) if a in after and filled(a)]
    votes = [[0, 0] for _ in range(8)]
    for a in columns:
        votes[(a >> 8) & 7][after[a] >> bit & 1] += 1
    source = 0
    for turn, (zeros, ones) in enumerate(votes):
        if ones > zeros:
            source |= 1 << ((bit + turn) & 7)
    match = sum((after[a] >> bit & 1) == (fill_value(a & 0xFF00 | source) >> bit & 1) for a in columns)
    return source, match / len(columns)


def compare(before, after):
    """What differs between two {address: byte} reads of RAM."""
    changed = [a for a in before if before[a] != after[a]]
    by_row, by_bit, hit = collections.Counter(), collections.Counter(), collections.Counter()
    ups = downs = 0
    for a in changed:
        by_row[a & 0xFF] += 1
        for bit in range(8):
            was, now = before[a] >> bit & 1, after[a] >> bit & 1
            if was != now:
                ups += now
                downs += was
                by_bit[bit] += 1
                hit[a & 0xFF, bit] += 1
    groups = []
    for (row, bit), count in sorted(hit.items(), key=lambda item: -item[1])[:LISTED]:
        source, match = source_row(after, row, bit)
        groups.append({'row': row, 'bit': bit, 'changed': count,
                       'source_row': None if source == row else source, 'match': match})
    return {'changed': len(changed), 'bits_up': ups, 'bits_down': downs,
            'by_row': by_row.most_common(LISTED), 'by_bit': sorted(by_bit.items()), 'groups': groups,
            'first': [(a, before[a], after[a]) for a in changed[:LISTED]]}


def read_ram(tr):
    ram = {}
    for first, length in SPANS:
        for at in range(first, first + length, READ_CHUNK):
            size = min(READ_CHUNK, first + length - at)
            ram.update(zip(range(at, at + size), tr.peek(at, size)))
    return ram


def write_fill(tr):
    for first, length in SPANS:
        for at in range(first, first + length, WRITE_CHUNK):
            size = min(WRITE_CHUNK, first + length - at)
            if not tr.poke(at, bytes(expected(a) for a in range(at, at + size))):
                raise SystemExit(f'write of ${at:04X} refused')


def start_idle(tr):
    # A board that cannot read RAM says so here: the poll below takes a refusal for a C64 still starting.
    tr.peek(MARKER, 1)
    with tempfile.TemporaryDirectory() as work:
        local = os.path.join(work, 'dmahold.prg')
        with open(local, 'wb') as out:
            out.write(PROGRAM_AT.to_bytes(2, 'little') + PROGRAM)
        tr.post(local, REMOTE)
    tr.launch(REMOTE, DRIVE_SD)
    end = time.time() + 15
    while time.time() < end:
        time.sleep(0.5)
        try:
            if tr.peek(MARKER, 1)[0] == MARKER_VALUE:
                return
        except SystemExit:
            pass
    raise SystemExit('the idle program never started')


def burst(tr, seconds, hold_ms, write):
    """Holds of `hold_ms` back to back for `seconds`, each followed by a write to SCRATCH when `write`.
    Returns (holds, writes, the seconds it took)."""
    holds = writes = 0
    began = time.monotonic()
    while time.monotonic() - began < seconds:
        tr.pause_for(hold_ms / 1000)
        holds += 1
        if write:
            if not tr.poke(SCRATCH, [0x55 if holds & 1 else 0xAA], drain=0):
                raise SystemExit(f'write of ${SCRATCH:04X} refused after {holds} holds')
            writes += 1
    return holds, writes, time.monotonic() - began


def run(tr, seconds, hold, bursts=None):
    """One fill, wait and compare, with the C64 paused through the wait when `hold`, or paused
    over and over when `bursts` is {'hold_ms': ..., 'write': ...}."""
    write_fill(tr)
    before = read_ram(tr)
    not_filled = sum(before[a] != expected(a) for a in before)
    row = {'hold': hold, 'seconds': seconds, 'not_filled': not_filled, 'burst': None}
    if hold and bursts:
        holds, writes, row['held'] = burst(tr, seconds, bursts['hold_ms'], bursts['write'])
        row['burst'] = {'holds': holds, 'writes': writes, 'hold_ms': bursts['hold_ms']}
    else:
        if hold:
            tr.pause(True)
        began = time.time()
        try:
            time.sleep(seconds)
        finally:
            row['held'] = time.time() - began
            if hold:
                tr.pause(False, drain=0)
    return {**row, **compare(before, read_ram(tr))}


def report(row):
    label = f"{'hold' if row['hold'] else 'no hold'} {row['seconds']:g} s ({row['held']:.3f} s)"
    if row.get('burst'):
        b = row['burst']
        label = (f"burst {row['seconds']:g} s ({row['held']:.3f} s): {b['holds']} holds of {b['hold_ms']:g} ms, "
                 f"{b['holds'] / row['held']:.0f} a second" + (f", {b['writes']} writes" if b['writes'] else ''))
    if row['not_filled']:
        print(f"{label}: {row['not_filled']} bytes did not take the fill; is something else writing RAM?")
    if not row['changed']:
        print(f'{label}: clean')
        return
    print(f"{label}: {row['changed']} bytes changed, {row['bits_up']} bits 0->1, {row['bits_down']} bits 1->0")
    print('    by low address byte: ' + ', '.join(f'$xx{r:02X} {n}' for r, n in row['by_row']))
    print('    by bit: ' + ', '.join(f'{b}: {n}' for b, n in row['by_bit']))
    for g in row['groups']:
        spelled = ('no other row' if g['source_row'] is None else
                   f"row ${g['source_row']:02X} ({g['match']:.0%} of its columns)")
        print(f"    row ${g['row']:02X} bit {g['bit']}: {g['changed']} changed, spells {spelled}")
    print('    ' + ', '.join(f'${a:04X}: ${was:02X}->${now:02X}' for a, was, now in row['first']))


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--holds', default='0.01,0.1,1,10,60', help='seconds held, in order (default 0.01,0.1,1,10,60)')
    parser.add_argument('--control', type=float, default=20, help='seconds of the runs with no hold (default 20, 0 for none)')
    parser.add_argument('--repeat', type=int, default=1, help='times each hold runs (default 1)')
    parser.add_argument('--burst', action='store_true',
                        help='each length in --holds is that long of short holds back to back, not one hold')
    parser.add_argument('--burst-hold', type=float, help=f'with --burst: ms each hold lasts (default {BURST_HOLD_MS})')
    parser.add_argument('--burst-write', action='store_true',
                        help=f'with --burst: a one-byte DMA write to ${SCRATCH:04X} after each hold')
    args = parser.parse_args(argv)
    try:
        args.holds = [float(s) for s in args.holds.split(',') if s.strip()]
    except ValueError:
        parser.error('--holds is a list of seconds, such as 1,10,60')
    if not args.holds or min(args.holds) < MIN_HOLD or args.repeat < 1 or args.control < 0:
        parser.error(f'--holds are seconds, {MIN_HOLD:g} or more, --repeat is 1 or more, --control 0 or more')
    if not args.burst and (args.burst_hold is not None or args.burst_write):
        parser.error('--burst-hold and --burst-write shape the bursts: they need --burst')
    if args.burst_hold is None:
        args.burst_hold = BURST_HOLD_MS
    if args.burst_hold < MIN_BURST_HOLD_MS:
        parser.error(f'--burst-hold is {MIN_BURST_HOLD_MS} ms or more')
    return args


def main():
    args = parse_args()
    plan = [(seconds, True) for seconds in args.holds for _ in range(args.repeat)]
    bursts = {'hold_ms': args.burst_hold, 'write': args.burst_write} if args.burst else None
    if args.control:
        plan = [(args.control, False)] + plan + [(args.control, False)]
    rows = []
    with Link() as tr:
        print(tr.version())
        try:
            start_idle(tr)
            for seconds, hold in plan:
                rows.append(run(tr, seconds, hold, bursts))
                report(rows[-1])
        finally:
            tr.reset()
    controls = [r for r in rows if not r['hold']]
    if any(r['changed'] for r in controls):
        raise SystemExit('RAM changed with no hold: the holds above cannot be judged')
    if any(r['not_filled'] for r in controls):
        raise SystemExit('RAM did not take the fill in a run with no hold: the holds above cannot be judged')
    corrupting = [r['seconds'] for r in rows if r['hold'] and r['changed']]
    if corrupting:
        raise SystemExit(f"RAM changed after {'a burst' if bursts else 'a hold'} of {min(corrupting):g} s")
    print(f"no {'burst' if bursts else 'hold'} changed RAM")


if __name__ == '__main__':
    main()
