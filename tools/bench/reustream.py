#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fill the REU from the C64, read it back, and check the status of every transfer.

  reustream.py [--first N] [--pages N] [--writes N] [--reads N] [--full] [--overwrite]

  --first N, --pages N   the 8K pages to test (default: the whole REU)
  --writes N, --reads N  passes over them (default 1 each, at most 255)
  --full                 check every byte read back, not four in each 256; about 3 times slower
  --overwrite            go ahead when the REU is kept in a file on the SD card

It overwrites the REU. One larger than RAM is kept in a file on the SD card, and what that file held
is lost, so the script stops there without --overwrite, naming the file.

Needs a TR+ with Special IO set to an REU, acme on PATH and the C64 at the menu. The size is the
one the board reports as the REU starts. Runs reustream.a, which writes 256 bytes at a time and reads
8K at a time, with a pattern of its own each run. A status other than the one a good transfer leaves
($50, or $40 at 128K) is a transfer that failed, or a $DF00 read the TR+ did not answer in time,
which finds whatever was left on the bus. The border turns green or red at the end, and the C64 is
reset to the menu.

The script leaves the board alone while the C64 works, since a host command can itself cost the C64
a register access. 16M takes about a minute and a half. To see what held up a late answer, run
isrwait.py arm before this and isrwait.py take after it.
"""
import argparse, os, random, re, subprocess, tempfile, time
from protocol import DRIVE_SD
from trlink import Link

REMOTE = '/REUSTRM.PRG'
PAR = 0x0E00
MARKER, GO, DONE, FIRST = 0x00, 0x01, 0x02, 0x03  # reustream.a's, from PAR
BAD, FAULTS, NOEOB, FSEEN, FPAGE, FBLOCK, LOGX, ODD, BADLOG = 0x10, 0x13, 0x15, 0x17, 0x18, 0x1A, 0x1E, 0x24, 0xA0
READY, FINISHED = 0x5A, 0xA5
LOGGED = 16
PAGE_KB, BLOCKS = 8, 32
WRITE_S, READ_S, READ_FULL_S = 0.0148, 0.0165, 0.100  # per page, measured with the REU on the SD card
# The whole line: one cut off before the file's name would read as an REU in RAM, and be overwritten
SIZE = re.compile(r'REU Size: (\d+)K bytes(?:, kept in ([^\r\n]+?) on the SD card[^\r\n]*)?\r?\n')


def reu_from(text):
    """(size in K, the file it is kept in or None) from what the board prints as the REU starts, or None."""
    found = SIZE.search(text)
    return (int(found[1]), found[2]) if found else None


def pages_from(size_kb, first, count):
    """The pages to test: (first, how many). Raises SystemExit when they are not all in the REU."""
    total = size_kb // PAGE_KB
    count = total - first if count is None else count
    if first < 0 or count < 1 or first + count > total:
        raise SystemExit(f'pages {first} to {first + count - 1} are not in a {size_kb}K REU, which has {total}')
    return first, count


def seconds(count, writes, reads, full):
    return count * (writes * WRITE_S + reads * (READ_FULL_S if full else READ_S))


def good_status(size_kb):
    """$DF00 after a transfer that went well, with the REU's interrupts off: End of Block, and the chip
    bit an REU over 128K has."""
    return 0x50 if size_kb > 128 else 0x40


def parameters(first, count, writes, reads, full, seed, size_kb):
    return (first.to_bytes(2, 'little') + count.to_bytes(2, 'little')
            + bytes([writes, reads, 2 if full else 1, seed, good_status(size_kb)]))


def results_from(block):
    """reustream.a's results: what the run counted, and the first of each kind."""
    word = lambda at: block[at] | block[at + 1] << 8
    log = [block[at:at + 6] for at in range(BADLOG, BADLOG + min(block[LOGX], 6 * LOGGED), 6)]
    return {
        'bad': word(BAD) | block[BAD + 2] << 16, 'faults': word(FAULTS), 'no_eob': word(NOEOB), 'odd': word(ODD),
        'first_bad': (word(FPAGE), *block[FBLOCK:FBLOCK + 4]) if block[FSEEN] else None,
        'statuses': [(s[0], 'write' if s[1] == 1 else 'read', s[2] if s[1] == 1 else s[3], s[4] | s[5] << 8) for s in log],
    }


def report(results, transfers, asked_early):
    """(the lines to print, whether the run passed)."""
    wrong = results['faults'] + results['no_eob'] + results['odd']
    lines = [f"{transfers} transfers: {results['faults']} with Fault in their status, "
             f"{results['no_eob']} without End of Block, {results['odd']} with another wrong status, "
             f"{results['bad']} bytes read back wrong"]
    lines += [f'  status ${status:02X} on page {page}, {kind} pass {number}'
              for status, kind, number, page in results['statuses']]
    if len(results['statuses']) == LOGGED:
        lines.append(f'  only the first {LOGGED} bad statuses are kept')
    if results['first_bad']:
        page, block, offset, got, want = results['first_bad']
        lines.append(f'  first wrong byte: page {page}, block {block}, offset {offset}: ${got:02X}, not ${want:02X}')
    passed = not (wrong or results['bad'])
    if asked_early and not passed:
        lines.append('  the run took longer than expected and was asked for its result before the end, '
                     'which can itself cause a bad status: run it again')
    return lines, passed


def start(tr):
    """The client loaded and waiting: what the board printed as the REU started."""
    here = os.path.dirname(os.path.abspath(__file__))
    with tempfile.TemporaryDirectory() as work:
        prg = os.path.join(work, 'reustream.prg')
        subprocess.run(['acme', '-f', 'cbm', '-o', prg, os.path.join(here, 'reustream.a')], check=True, cwd=work)
        tr.post(prg, REMOTE)
    tr.launch(REMOTE, DRIVE_SD)
    text, end = '', time.time() + 60  # the first start of a 16M REU makes its file
    while time.time() < end and not reu_from(text):
        text += tr.text(idle=0.5, timeout=2)
    reu = reu_from(text)
    if not reu:
        raise SystemExit('the board started no REU: set Special IO to one in Settings. It said:\n' + text.strip())
    end = time.time() + 15
    while time.time() < end:
        time.sleep(0.5)
        try:
            if tr.peek(PAR + MARKER, 1)[0] == READY:
                return reu
        except SystemExit:
            pass
    raise SystemExit('the client never reported ready')


def run(tr, args):
    size_kb, kept_in = start(tr)
    first, count = pages_from(size_kb, args.first, args.pages)
    if kept_in and not args.overwrite:
        raise SystemExit(f'the REU is {kept_in} on the SD card, and this test overwrites it. It has written nothing yet. '
                         'If you can lose what the file holds, add --overwrite')
    seed = random.randrange(256)
    expected = seconds(count, args.writes, args.reads, args.full)
    quiet = expected * 1.25 + 3
    print(f'{size_kb}K REU' + (f', kept in {kept_in}' if kept_in else ' in RAM')
          + f': pages {first} to {first + count - 1}, {args.writes} write and {args.reads} read passes, '
          f'seed ${seed:02X}, about {expected:.0f} s; asking for the result in {quiet:.0f} s')
    setup = parameters(first, count, args.writes, args.reads, args.full, seed, size_kb)
    if not tr.poke(PAR + FIRST, setup) or not tr.poke(PAR + GO, [1]):
        raise SystemExit('the board refused the write that starts the run')
    time.sleep(quiet)
    asked_early, end = False, time.time() + expected + 60
    while tr.peek(PAR + DONE, 1)[0] != FINISHED:
        asked_early = True
        if time.time() > end:
            raise SystemExit('the C64 never finished')
        time.sleep(5)
    return report(results_from(tr.peek(PAR, 256)), count * (BLOCKS * args.writes + args.reads), asked_early)


def passes(text):
    number = int(text)
    if not 1 <= number <= 255:
        raise argparse.ArgumentTypeError('1 to 255')
    return number


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--first', type=int, default=0, metavar='N')
    parser.add_argument('--pages', type=int, metavar='N')
    parser.add_argument('--writes', type=passes, default=1, metavar='N')
    parser.add_argument('--reads', type=passes, default=1, metavar='N')
    parser.add_argument('--full', action='store_true')
    parser.add_argument('--overwrite', action='store_true')
    args = parser.parse_args()
    with Link() as tr:
        try:
            lines, passed = run(tr, args)
        finally:
            tr.reset()
            time.sleep(3)
            tr.delete(REMOTE)
    print('\n'.join(lines))
    if not passed:
        raise SystemExit('FAILED')
    print('passed')


if __name__ == '__main__':
    main()
