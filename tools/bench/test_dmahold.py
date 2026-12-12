# SPDX-License-Identifier: MIT
"""dmahold.py's fill, its reading of what a hold changed, and its idle program. No hardware needed:

  python3 -m unittest discover -s tools/bench
"""
import contextlib, io, unittest
from unittest import mock

import dmahold
from dmahold import (MARKER, MARKER_VALUE, PROGRAM, PROGRAM_AT, SCRATCH, SPANS, compare, expected, fill_value,
                     filled, parse_args, report, run, start_idle)


class HeldC64:
    """A Link's memory commands over 64 KiB of RAM, with `corrupt` applied to it while paused."""

    def __init__(self, corrupt=None):
        self.mem = bytearray(0x10000)
        self.corrupt = corrupt
        self.pauses = []

    def peek(self, addr, length):
        return bytes(self.mem[addr:addr + length])

    def poke(self, addr, data, drain=0.3):
        self.mem[addr:addr + len(data)] = bytes(data)
        return True

    def pause(self, on, drain=0.3):
        self.pauses.append(on)
        if on and self.corrupt:
            self.corrupt(self.mem)

    def pause_for(self, seconds):
        self.pause(True)
        dmahold.time.sleep(seconds)
        self.pause(False)


class HeldBoard(HeldC64):
    """HeldC64 with what main() also asks of a Link: its banner, the program's post and launch, a reset."""

    def version(self):
        return 'FW: TeensyROM+ (fake)'

    def post(self, local, remote):
        pass

    def launch(self, remote, drive):
        self.mem[MARKER] = MARKER_VALUE

    def reset(self):
        pass


def copy_row(source, target, bit):
    """Inside the chip holding `bit`: row `source`'s cells written over row `target`'s, in every column."""
    def corrupt(mem):
        for page in range(256):
            mem[page << 8 | target] = mem[page << 8 | target] & ~(1 << bit) | mem[page << 8 | source] & 1 << bit
    return corrupt


def flip(*addresses):
    def corrupt(mem):
        for a in addresses:
            mem[a] ^= 0x08
    return corrupt


class Fill(unittest.TestCase):
    def test_every_row_reads_differently_in_every_chip(self):
        for bit in range(8):
            spelled = {tuple(fill_value(page << 8 | row) >> bit & 1 for page in range(8)) for row in range(256)}
            self.assertEqual(len(spelled), 256, f'bit {bit}')

    def test_the_program_and_its_marker_are_written_as_themselves(self):
        self.assertEqual(expected(MARKER), MARKER_VALUE)
        self.assertEqual(bytes(expected(a) for a in range(PROGRAM_AT, PROGRAM_AT + len(PROGRAM))), PROGRAM)
        self.assertFalse(filled(PROGRAM_AT + len(PROGRAM) - 1))
        self.assertTrue(filled(PROGRAM_AT + len(PROGRAM)))
        self.assertEqual(expected(0x1234), fill_value(0x1234))

    def test_the_spans_stay_in_ram_a_dma_read_reaches(self):
        for first, length in SPANS:
            self.assertGreaterEqual(first, 2)                       # not the 6510's port
            self.assertTrue(first + length <= 0xA000 or 0xC000 <= first and first + length <= 0xD000)


class IdleProgram(unittest.TestCase):
    def test_basic_starts_the_code_and_the_code_loops_on_itself(self):
        text = PROGRAM[4:PROGRAM.index(0, 4)]
        self.assertEqual(text[0], 0x9E)                              # SYS
        code = int(text[1:].decode()) - PROGRAM_AT
        self.assertEqual(int.from_bytes(PROGRAM[:2], 'little'), PROGRAM_AT + code - 2)
        self.assertEqual(PROGRAM[code:code + 5], bytes([0x78, 0xA9, MARKER_VALUE, 0x85, MARKER]))
        jump = code + 5
        self.assertEqual(PROGRAM[jump], 0x4C)
        self.assertEqual(int.from_bytes(PROGRAM[jump + 1:jump + 3], 'little'), PROGRAM_AT + jump)
        self.assertEqual(len(PROGRAM), jump + 3)


class Runs(unittest.TestCase):
    def setUp(self):
        patcher = mock.patch.object(dmahold.time, 'sleep')
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_a_hold_that_changes_nothing_is_clean_and_ends_with_a_resume(self):
        c64 = HeldC64()
        row = run(c64, 1, hold=True)
        self.assertEqual((row['changed'], row['not_filled'], row['groups']), (0, 0, []))
        self.assertEqual(c64.pauses, [True, False])
        self.assertEqual(bytes(c64.mem[PROGRAM_AT:PROGRAM_AT + len(PROGRAM)]), PROGRAM)

    def test_a_run_with_no_hold_never_pauses(self):
        c64 = HeldC64(copy_row(0xA3, 0x17, 5))
        self.assertEqual(run(c64, 1, hold=False)['changed'], 0)
        self.assertEqual(c64.pauses, [])

    def test_a_row_copied_inside_one_chip_names_its_source(self):
        row = run(HeldC64(copy_row(0xA3, 0x17, 5)), 1, hold=True)
        self.assertEqual(row['by_row'], [(0x17, row['changed'])])
        self.assertEqual(row['by_bit'], [(5, row['changed'])])
        self.assertEqual(row['bits_up'] + row['bits_down'], row['changed'])
        self.assertEqual(row['groups'], [{'row': 0x17, 'bit': 5, 'changed': row['changed'],
                                          'source_row': 0xA3, 'match': 1.0}])

    def test_the_source_is_named_whichever_chip_and_rows(self):
        for source, target, bit in ((0x54, 0x55, 0), (0x00, 0xFF, 7), (0xFE, 0x67, 3)):
            group, = run(HeldC64(copy_row(source, target, bit)), 1, hold=True)['groups']
            self.assertEqual((group['row'], group['bit'], group['source_row'], group['match']),
                             (target, bit, source, 1.0))

    def test_stray_flips_name_no_other_row(self):
        row = run(HeldC64(flip(0x1234, 0x4567, 0xC0FE)), 1, hold=True)
        self.assertEqual((row['changed'], row['bits_up'] + row['bits_down']), (3, 3))
        self.assertEqual([g['source_row'] for g in row['groups']], [None, None, None])

    def test_ram_that_did_not_take_the_fill_is_counted(self):
        class Stuck(HeldC64):
            def poke(self, addr, data):
                super().poke(addr, data)
                self.mem[0x00A2] = 0x99                              # a jiffy clock still counting
                return True
        self.assertEqual(run(Stuck(), 1, hold=False)['not_filled'], 1)

    def test_a_refused_write_stops_the_run(self):
        class Refusing(HeldC64):
            def poke(self, addr, data):
                return False
        with self.assertRaises(SystemExit):
            run(Refusing(), 1, hold=True)


class Bursts(unittest.TestCase):
    """Runs of short holds, on a clock that only the waits move."""

    def setUp(self):
        self.now = 0.0

        def sleep(seconds):
            self.now += seconds
        for name, fake in (('sleep', sleep), ('monotonic', lambda: self.now), ('time', lambda: self.now)):
            patcher = mock.patch.object(dmahold.time, name, side_effect=fake)
            patcher.start()
            self.addCleanup(patcher.stop)

    def test_a_burst_holds_over_and_over_for_its_length_and_ends_resumed(self):
        c64 = HeldC64()
        row = run(c64, 1, hold=True, bursts={'hold_ms': 5, 'write': False})
        self.assertEqual(row['burst'], {'holds': 200, 'writes': 0, 'hold_ms': 5})
        self.assertEqual(c64.pauses, [True, False] * 200)
        self.assertEqual((row['changed'], row['not_filled']), (0, 0))

    def test_burst_writes_land_on_scratch_ram_that_is_not_checked(self):
        c64 = HeldC64()
        row = run(c64, 1, hold=True, bursts={'hold_ms': 125, 'write': True})
        self.assertEqual((row['burst']['holds'], row['burst']['writes']), (8, 8))
        self.assertEqual(c64.mem[SCRATCH], 0xAA)
        self.assertFalse(any(first <= SCRATCH < first + length for first, length in SPANS))

    def test_a_refused_burst_write_stops_the_run_with_the_c64_resumed(self):
        class Refusing(HeldC64):
            def poke(self, addr, data, drain=0.3):
                return addr != SCRATCH and super().poke(addr, data)
        c64 = Refusing()
        with self.assertRaises(SystemExit):
            run(c64, 1, hold=True, bursts={'hold_ms': 5, 'write': True})
        self.assertEqual(c64.pauses, [True, False])

    def test_a_burst_that_copies_a_row_names_its_source(self):
        group, = run(HeldC64(copy_row(0xA3, 0x17, 5)), 1, hold=True, bursts={'hold_ms': 5, 'write': False})['groups']
        self.assertEqual((group['row'], group['bit'], group['source_row']), (0x17, 5, 0xA3))

    def test_a_clean_burst_run_says_so_as_a_burst(self):
        out = io.StringIO()
        with mock.patch.object(dmahold, 'Link', return_value=contextlib.nullcontext(HeldBoard())), \
                mock.patch('sys.argv', ['dmahold.py', '--holds', '0.5', '--control', '0', '--burst']), \
                contextlib.redirect_stdout(out):
            dmahold.main()
        self.assertTrue(out.getvalue().endswith('no burst changed RAM\n'))

    def test_a_run_with_no_hold_never_bursts(self):
        c64 = HeldC64()
        row = run(c64, 1, hold=False, bursts={'hold_ms': 5, 'write': True})
        self.assertEqual((row['burst'], c64.pauses, c64.mem[SCRATCH]), (None, [], 0))


class Start(unittest.TestCase):
    def test_a_board_that_cannot_read_ram_is_refused_before_anything_is_posted(self):
        class NoRead(HeldC64):
            posted = False

            def peek(self, addr, length):
                raise SystemExit('no reply -- DMA read is not compiled into this image')

            def post(self, local, remote):
                self.posted = True
        board = NoRead()
        with self.assertRaises(SystemExit) as refused:
            start_idle(board)
        self.assertIn('DMA read', str(refused.exception))
        self.assertFalse(board.posted)


class Report(unittest.TestCase):
    def printed(self, row):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            report(row)
        return out.getvalue()

    def test_a_copy_is_printed_with_its_rows_and_bit(self):
        before = {a: expected(a) for first, length in SPANS for a in range(first, first + length)}
        after = dict(before)
        for a in (a for a in before if a & 0xFF == 0x17):
            after[a] = after[a] & ~0x20 | fill_value(a & 0xFF00 | 0xA3) & 0x20
        text = self.printed({'hold': True, 'seconds': 10, 'held': 10.02, 'not_filled': 0, **compare(before, after)})
        self.assertIn('hold 10 s (10.020 s): ', text)
        self.assertIn('$xx17', text)
        self.assertIn('row $17 bit 5: ', text)
        self.assertIn('spells row $A3 (100% of its columns)', text)

    def test_a_burst_says_how_many_holds_and_how_fast(self):
        text = self.printed({'hold': True, 'seconds': 10, 'held': 10.004, 'not_filled': 0,
                             'burst': {'holds': 1500, 'writes': 1500, 'hold_ms': 5}, **compare({2: 1}, {2: 1})})
        self.assertEqual(text, 'burst 10 s (10.004 s): 1500 holds of 5 ms, 150 a second, 1500 writes: clean\n')

    def test_a_clean_run_is_one_line(self):
        text = self.printed({'hold': False, 'seconds': 20, 'held': 20.0, 'not_filled': 0, **compare({2: 1}, {2: 1})})
        self.assertEqual(text, 'no hold 20 s (20.000 s): clean\n')


class Arguments(unittest.TestCase):
    def test_the_defaults_and_a_list_of_holds(self):
        self.assertEqual((parse_args([]).holds, parse_args([]).control, parse_args([]).repeat), ([0.01, 0.1, 1, 10, 60], 20, 1))
        self.assertEqual(parse_args(['--holds', '0.01, 5']).holds, [0.01, 5])

    def test_bursts_take_their_hold_and_write_only_with_burst(self):
        args = parse_args(['--burst'])
        self.assertEqual((args.burst, args.burst_hold, args.burst_write), (True, 5, False))
        args = parse_args(['--burst', '--burst-hold', '2', '--burst-write'])
        self.assertEqual((args.burst_hold, args.burst_write), (2, True))

    def test_holds_that_are_not_lengths_are_refused(self):
        for argv in (['--holds', 'long'], ['--holds', '0'], ['--holds', '1,0.005'], ['--holds', ''],
                     ['--repeat', '0'], ['--control', '-1'], ['--burst-hold', '5'], ['--burst-write'],
                     ['--burst', '--burst-hold', '0.5']):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                parse_args(argv)


if __name__ == '__main__':
    unittest.main()
