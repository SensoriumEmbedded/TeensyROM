#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Does a C64 lose RAM while the TeensyROM holds it by /DMA, and after how long a hold?
    dmahold.py [--holds SECS,...] [--control SECS] [--repeat N] [--burst [--burst-hold MS] [--burst-write]]
               [--driven [--lead NS] [--release NS] [--ba-cycles N] [--wake NS] [--mask-phi2]]
               [--sd [--sd-kb N]] [--thread]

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

After every run the idle program is checked: its JMP is pointed back at the code that
writes its marker, with another value to write, and the marker is read. A 6510 that a
resume derailed can stop on the next byte it meets and leave RAM as it was, so the
compare alone would call that hold clean, and every hold after it, with no 6510 running.
When the check fails the C64 is reset and the program started again for the next run.

--burst makes each length in --holds a run of short holds instead of one long one: remote
pauses back to back for that long, each held --burst-hold ms (default 5), as fast as USB
lets the next one start. That is the pattern of a TeensyROM feature that holds the C64
many times a second, which one long hold does not show: on some machines the number of
holds may matter, not only the time held. A pause asked for in the border can take up to
5 ms to assert, so a hold shorter than that may be canceled by its own resume; the count
printed is of the holds asked for. --burst-write adds a one-byte DMA write to $A000 (RAM
under the BASIC ROM, which nothing here reads or checks) after each hold, so the bus also
sees a transfer start and end each time. Compare a burst run with a plain run of the same
length to see which matters on a machine. --driven drives each of the short holds; --sd
and --thread work inside one long hold and are refused with --burst.

Each byte of the fill is its row number (the low address byte) rotated right by its page
number mod 8. A 4164 holds one bit of every byte, so a row copied inside one chip spells
its source row out along the columns, whichever bit that chip is. For every row and bit
that changed, the report names the row its columns now spell and the share of them that
match it: a copy of another row matches all of them, stray flips name no other row.

--driven is for an image built with DbgDMAHoldDrive and Dbg_SerTimChg in TeensyROM.h, a
test of the TeensyROM holding an address on the bus through the pause. It turns that on
for the holds (tj1), sets nS_HoldLead, nS_HoldRelease, HoldBACycles and nS_HoldWake where
--lead, --release, --ba-cycles and --wake give them, prints the firmware's count of the
cycles it drove and of the time its interrupt took after each hold, with where the
driven cycles saw their Phi2 rise, what the lost ones followed and how late the late
releases came, and puts the settings back when done. --mask-phi2 asks for the drive
that keeps isrPHI2 out of its cycles (tj2).

--thread, for that image too, has the board measure at the start of every run how much
of each bus cycle its main thread gets (tf), which lengthens the run by under a second.

--sd, for that image too, works the SD card through every run, the ones with no hold
included: a file of --sd-kb KB (default 256) is written, found in the root listing and
deleted, round after round until the run's time is up. The link waits about 3 s a round
between its commands, and the card is idle then. A run does at least one round, so a
short one lasts as long as a round takes. Each run prints how long the writes took, to
set the card's speed in a hold against its speed with none, and with --driven against
the drive's counts. A round that fails ends the card's work for that run and can leave
/DMAHOLD.BIN on the card. Other images refuse file commands while a program runs.

Prints the build banner, a line per run and what changed. Exits non-zero when a hold
changed RAM or stopped the 6510, when a run with no hold did either or did not take its
fill, since the holds cannot be judged then, when a --driven hold or burst drove no cycle, or when
a round of --sd failed.
"""
import argparse, collections, os, re, tempfile, time
from protocol import DRIVE_SD
from trlink import Link

REMOTE = '/DMAHOLD.PRG'
SD_REMOTE = '/DMAHOLD.BIN'
MARKER, MARKER_VALUE = 0x0002, 0x5A
PROGRAM_AT = 0x0801
PROGRAM = bytes.fromhex('0b08ea079e32303631000000'   # 2026 SYS2061
                        '78a95a85024c1208')           # SEI : LDA #$5A : STA $02 : JMP *
CODE_AT = PROGRAM_AT + 12                              # the SEI
LOAD_AT = CODE_AT + 2                                  # the value the LDA loads
JUMP_AT = PROGRAM_AT + len(PROGRAM) - 3
PROBE_VALUE = MARKER_VALUE ^ 0xFF
MENU_WAIT = 4                                          # seconds from a reset to a menu that reads RAM and launches
SPANS = [(0x0002, 0x9FFE), (0xC000, 0x1000)]
WRITE_CHUNK, READ_CHUNK = 0x1000, 0x4000
LISTED = 16
# The firmware acknowledges a pause, then asserts /DMA at the next bad line or after
# DMA_TIMEOUT_CYCLES (5000) of reads, about 5 ms. A resume before that cancels the pause.
MIN_HOLD = 0.01
# The hold drive's settings as the timing listing names them, and the command that sets each.
HOLD_KNOBS = {'HoldDriveOn': b'tj%d', 'nS_HoldLead': b'tl%03d', 'nS_HoldRelease': b'tu%03d',
              'HoldBACycles': b'tg%d', 'nS_HoldWake': b'to%03d'}
# The firmware reads a timing command's digits without waiting for them, and now and then (1 send in 60,
# from Windows) they have not arrived: it says this, sets nothing, and ignores them when they do.
NO_DIGITS = 'Not enough Digits!'
# The counts of cycles a hold could have driven, as tc names them.
DRIVE_CYCLES = ('driven', 'BA skips', 'late', 'lost', 'no rise')
# tc's other lines, by the name each starts with after "HoldDrive", and how a run's report labels them.
DRIVE_LINES = {'wake': 'wakes', 'time': 'interrupt', 'rise': 'rises', 'lost': 'lost cycles', 'late': 'late releases'}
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


def idle_runs(tr):
    """Whether the 6510 still runs the idle program: its loop is sent back through the code that
    writes the marker, with another value to write. The link waits out 0.3 s before each command,
    which is the 6510's time to get there. The program is put back, running or not."""
    tr.poke(LOAD_AT, [PROBE_VALUE])
    tr.poke(JUMP_AT + 1, [CODE_AT & 0xFF])
    runs = tr.peek(MARKER, 1)[0] == PROBE_VALUE
    tr.poke(LOAD_AT, [MARKER_VALUE])
    tr.poke(JUMP_AT + 1, [JUMP_AT & 0xFF])
    return runs


def restart_idle(tr):
    """After a run that left the 6510 stopped: the menu a run starts from, then the idle program."""
    tr.reset()
    time.sleep(MENU_WAIT)
    start_idle(tr)


def timing(tr, command):
    """The board's reply to a serial timing command (Dbg_SerTimChg)."""
    tr.drain(0.2)
    tr.wr(command)
    return tr.text()


def hold_knobs(text):
    """{name: value} from the hold drive's lines of a timing listing: empty when the image has none."""
    found = dict(re.findall(r'^\s*(\w+)\s+(\d+) \(t[jlugo]#', text, re.M))
    return {name: int(found[name]) for name in HOLD_KNOBS if name in found}


def set_hold_knobs(tr, values):
    """Sets each of `values` and returns every setting as the board then lists it."""
    text = ''
    for name, value in values.items():
        text = timing(tr, HOLD_KNOBS[name] % value)
        if NO_DIGITS in text:
            text = timing(tr, HOLD_KNOBS[name] % value)
    now = hold_knobs(text)
    wrong = [name for name, value in values.items() if now.get(name) != value]
    if wrong:
        raise SystemExit(f"the board did not take {', '.join(wrong)}")
    return now


def drive_counts(tr):
    """The hold drive's counts since they were last read, which clears them, and its other lines by name
    (wake, time, rise, lost, late), fewer on an older image."""
    text = timing(tr, b'tc')
    line = re.search(r'HoldDrive: (.+)', text)
    if not line:
        raise SystemExit('the board sent no hold drive counts')
    counts = {name: int(count) for name, count in (item.rsplit(' ', 1) for item in line.group(1).strip().split(', '))}
    return counts, {name: said.strip().rstrip(',') for name, said in re.findall(r'HoldDrive (\w+): ([^\r\n]+)', text)}


def thread_time(tr):
    """The board's lines on what its main thread got of the 100 ms it just measured (tf)."""
    lines = re.findall(r'^Thread:? ?([^\r\n]+)', timing(tr, b'tf'), re.M)
    if not lines:
        raise SystemExit('the board sent no thread time: --thread needs an image whose timing commands have tf')
    return [line.strip().rstrip(',') for line in lines]


def sd_round(tr, local, size):
    """Writes `local` to the SD card, finds it in the root listing and deletes it. The seconds the write took."""
    took = tr.post(local, SD_REMOTE, log=lambda line: None)
    sizes = [entry.get('size') for entry in tr.listdir('/') if entry.get('name') == SD_REMOTE[1:]]
    tr.delete(SD_REMOTE)
    if sizes != [size]:
        raise SystemExit(f'{SD_REMOTE} is listed with sizes {sizes}, not as one file of {size} bytes')
    return took


def sd_work(tr, seconds, local, size):
    """Rounds of sd_round() until `seconds` have passed, at least one. A round that fails is the last:
    the board may be part way through a command, so what it still says is read off, or the resume
    that follows would take it for its reply, and the rest of the time is waited out."""
    end = time.time() + seconds
    work = {'size': size, 'writes': [], 'error': None}
    while not work['writes'] or time.time() < end:
        try:
            work['writes'].append(sd_round(tr, local, size))
        except SystemExit as error:
            work['error'] = str(error)
            tr.drain(1)
            time.sleep(max(0, end - time.time()))
            break
    return work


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


def run(tr, seconds, hold, driven=False, sd=None, thread=False, bursts=None):
    """One fill, wait and compare, with the C64 paused through the wait when `hold`, or paused
    over and over when `bursts` is {'hold_ms': ..., 'write': ...}, and the SD card worked
    through it when `sd` is (the file to write, its size). With `thread` the board first
    measures what its main thread gets, which adds under a second to the wait."""
    write_fill(tr)
    before = read_ram(tr)
    not_filled = sum(before[a] != expected(a) for a in before)
    driven = driven and hold
    if driven:
        drive_counts(tr)
    row = {'hold': hold, 'seconds': seconds, 'not_filled': not_filled, 'burst': None}
    work = lines = None
    if hold and bursts:
        holds, writes, row['held'] = burst(tr, seconds, bursts['hold_ms'], bursts['write'])
        row['burst'] = {'holds': holds, 'writes': writes, 'hold_ms': bursts['hold_ms']}
    else:
        if hold:
            tr.pause(True)
        began = time.time()
        try:
            if thread:
                lines = thread_time(tr)
            if sd:
                work = sd_work(tr, seconds, *sd)
            else:
                time.sleep(seconds)
        finally:
            row['held'] = time.time() - began
            if hold:
                tr.pause(False, drain=0)
    row.update(compare(before, read_ram(tr)))
    if work:
        row['sd'] = work
    if lines:
        row['thread'] = lines
    if driven:
        row['drive'], row['drive_lines'] = drive_counts(tr)
    row['idle'] = idle_runs(tr)
    return row


def report(row):
    label = f"{'hold' if row['hold'] else 'no hold'} {row['seconds']:g} s ({row['held']:.3f} s)"
    if row.get('burst'):
        b = row['burst']
        label = (f"burst {row['seconds']:g} s ({row['held']:.3f} s): {b['holds']} holds of {b['hold_ms']:g} ms, "
                 f"{b['holds'] / row['held']:.0f} a second" + (f", {b['writes']} writes" if b['writes'] else ''))
    if row['not_filled']:
        print(f"{label}: {row['not_filled']} bytes did not take the fill; is something else writing RAM?")
    print(f"{label}: {row['changed']} bytes changed, {row['bits_up']} bits 0->1, {row['bits_down']} bits 1->0"
          if row['changed'] else f'{label}: clean')
    if not row.get('idle', True):
        print('    the 6510 no longer runs the idle program')
    if 'drive' in row:
        counts = row['drive']
        print(f"    drove {counts['driven']} of {sum(counts[name] for name in DRIVE_CYCLES)} cycles; "
              + ', '.join(f'{name} {count}' for name, count in counts.items() if name != 'driven'))
        for name, label in DRIVE_LINES.items():
            if name in row.get('drive_lines', ()):
                print(f"    {label} {row['drive_lines'][name]}")
    for line in row.get('thread', ()):
        print(f'    thread {line}')
    if 'sd' in row:
        work = row['sd']
        writes, kb = work['writes'], work['size'] / 1024
        if writes:
            print(f"    SD: {len(writes)} writes of {kb:g} KB, {min(writes):.3f} to {max(writes):.3f} s each, "
                  f"{kb * len(writes) / sum(writes):.0f} KB/s")
        if work['error']:
            print(f"    SD: round {len(writes) + 1} failed: {work['error']}")
    if not row['changed']:
        return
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
    parser.add_argument('--driven', action='store_true', help='hold an address on the bus through each hold (a DbgDMAHoldDrive image)')
    parser.add_argument('--lead', type=int, help='with --driven: nS_HoldLead, 0-999 (at 60 and under its pin writes end at the Phi2 rise and it loses cycles)')
    parser.add_argument('--release', type=int, help='with --driven: nS_HoldRelease, 0-999')
    parser.add_argument('--ba-cycles', type=int, help='with --driven: HoldBACycles, 0-9')
    parser.add_argument('--wake', type=int, help='with --driven: nS_HoldWake, 0-999')
    parser.add_argument('--mask-phi2', action='store_true',
                        help='with --driven: keep isrPHI2 out of the driven cycles (tj2), which gives the main thread its time back')
    parser.add_argument('--sd', action='store_true', help='work the SD card through every run (a DbgDMAHoldDrive image)')
    parser.add_argument('--sd-kb', type=int, help='with --sd: KB in the file each round writes (default 256)')
    parser.add_argument('--thread', action='store_true',
                        help="measure what the board's main thread gets, at the start of every run (a DbgDMAHoldDrive image)")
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
    args.knobs = {name: value for name, value in (('nS_HoldLead', args.lead), ('nS_HoldRelease', args.release),
                                                  ('HoldBACycles', args.ba_cycles), ('nS_HoldWake', args.wake))
                  if value is not None}
    if (args.knobs or args.mask_phi2) and not args.driven:
        parser.error('--lead, --release, --ba-cycles, --wake and --mask-phi2 set the hold drive: they need --driven')
    if any(not 0 <= value <= (9 if name == 'HoldBACycles' else 999) for name, value in args.knobs.items()):
        parser.error('--lead, --release and --wake are 0-999 nS, --ba-cycles is 0-9')
    if args.sd_kb is not None and (not args.sd or args.sd_kb < 1):
        parser.error('--sd-kb is 1 or more, and needs --sd')
    args.sd_bytes = (args.sd_kb or 256) * 1024 if args.sd else 0
    if not args.burst and (args.burst_hold is not None or args.burst_write):
        parser.error('--burst-hold and --burst-write shape the bursts: they need --burst')
    if args.burst_hold is None:
        args.burst_hold = BURST_HOLD_MS
    if args.burst_hold < MIN_BURST_HOLD_MS:
        parser.error(f'--burst-hold is {MIN_BURST_HOLD_MS} ms or more')
    if args.burst and (args.sd or args.thread):
        parser.error('--sd and --thread work inside one long hold: not with --burst')
    return args


def main():
    args = parse_args()
    plan = [(seconds, True) for seconds in args.holds for _ in range(args.repeat)]
    bursts = {'hold_ms': args.burst_hold, 'write': args.burst_write} if args.burst else None
    if args.control:
        plan = [(args.control, False)] + plan + [(args.control, False)]
    rows = []
    with Link() as tr, tempfile.TemporaryDirectory() as work:
        print(tr.version())
        debug_image = args.driven or args.sd or args.thread
        listed = hold_knobs(timing(tr, b't')) if debug_image else {}
        if debug_image and len(listed) < len(HOLD_KNOBS):
            raise SystemExit('--driven, --sd and --thread need an image built with DbgDMAHoldDrive and Dbg_SerTimChg')
        knobs_were = listed if args.driven else {}
        sd = None
        if args.sd:
            sd = os.path.join(work, 'dmahold.bin'), args.sd_bytes
            with open(sd[0], 'wb') as out:
                out.write(bytes(fill_value(at) for at in range(args.sd_bytes)))
        failed = True
        try:
            if args.driven:
                now = set_hold_knobs(tr, {**args.knobs, 'HoldDriveOn': 2 if args.mask_phi2 else 1})
                print(f"hold drive on{', isrPHI2 masked' if args.mask_phi2 else ''}: "
                      + ', '.join(f'{name} {value}' for name, value in now.items() if name != 'HoldDriveOn'))
            start_idle(tr)
            for seconds, hold in plan:
                rows.append(run(tr, seconds, hold, args.driven, sd, args.thread, bursts))
                report(rows[-1])
                if not rows[-1]['idle']:
                    restart_idle(tr)
            failed = False
        finally:
            try:
                if knobs_were:
                    set_hold_knobs(tr, knobs_were)
            except (SystemExit, OSError) as error:
                if not failed:
                    raise
                # A SystemExit raised here would be all that is printed, in place of what ended the run.
                print(f'the hold drive settings were not put back: {error}')
            finally:
                tr.reset()
    controls = [r for r in rows if not r['hold']]
    if any(r['changed'] for r in controls):
        raise SystemExit('RAM changed with no hold: the holds above cannot be judged')
    if any(r['not_filled'] for r in controls):
        raise SystemExit('RAM did not take the fill in a run with no hold: the holds above cannot be judged')
    if not all(r['idle'] for r in controls):
        raise SystemExit('the 6510 stopped in a run with no hold: the holds above cannot be judged')
    held = 'a burst' if bursts else 'a hold'
    undriven = [r['seconds'] for r in rows if 'drive' in r and not r['drive']['driven']]
    if undriven:
        raise SystemExit(f'{held} of {min(undriven):g} s drove no cycle')
    corrupting = [r['seconds'] for r in rows if r['hold'] and r['changed']]
    if corrupting:
        raise SystemExit(f'RAM changed after {held} of {min(corrupting):g} s')
    stopped = [r['seconds'] for r in rows if r['hold'] and not r['idle']]
    if stopped:
        raise SystemExit(f'the 6510 was stopped after {held} of {min(stopped):g} s, with RAM as it was')
    if any(r['sd']['error'] for r in rows if 'sd' in r):
        raise SystemExit('no hold changed RAM or stopped the 6510, but a round of SD work failed')
    print(f"no {'burst' if bursts else 'hold'} changed RAM or stopped the 6510")


if __name__ == '__main__':
    main()
