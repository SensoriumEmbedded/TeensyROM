# SPDX-License-Identifier: MIT
"""dmahold.py's fill, its reading of what a hold changed, and its idle program. No hardware needed:

  python3 -m unittest discover -s tools/bench
"""
import contextlib, io, os, tempfile, unittest
from unittest import mock

import dmahold
from dmahold import (CODE_AT, JUMP_AT, LOAD_AT, MARKER, MARKER_VALUE, PROBE_VALUE, PROGRAM, PROGRAM_AT, SCRATCH, SD_REMOTE,
                     SPANS, compare, drive_counts, expected, fill_value, filled, hold_knobs, idle_runs, parse_args, report,
                     run, sd_work, set_hold_knobs, start_idle)


class HeldC64:
    """A Link's memory commands over 64 KiB of RAM, with `corrupt` applied to it while paused, and a
    6510 that, while `runs`, writes the idle program's marker whenever its JMP leads back to that code."""

    def __init__(self, corrupt=None):
        self.mem = bytearray(0x10000)
        self.corrupt = corrupt
        self.pauses = []
        self.runs = True

    def step(self):
        if self.runs and self.mem[JUMP_AT + 1] == CODE_AT & 0xFF:
            self.mem[MARKER] = self.mem[LOAD_AT]

    def peek(self, addr, length):
        self.step()
        return bytes(self.mem[addr:addr + length])

    def poke(self, addr, data, drain=0.3):
        self.step()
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


class DrivenC64(HeldC64):
    """A HeldC64 on an image with the hold drive: answers its timing commands and counts a cycle per pause."""
    LISTING = ('-----\r\nCurrent:    Variable  Val (Command)\r\n\t nS_PLAprop   178 (tp###)\r\n'
               '\t nS_KSenseSample 250 (tn###)\r\n'
               '\t HoldDriveOn    {HoldDriveOn} (tj#: 1 holds an address through a remote pause)\r\n'
               '\t nS_HoldLead    {nS_HoldLead:03} (tl###)\r\n\t nS_HoldRelease {nS_HoldRelease:03} (tu###)\r\n'
               '\t HoldBACycles   {HoldBACycles} (tg#)\r\n\t nS_HoldWake    {nS_HoldWake:03} (to###)\r\n'
               '\tHold drive counts (tc)\r\n\tSet Defaults      (td)\r\n')

    def __init__(self, corrupt=None):
        super().__init__(corrupt)
        self.knobs = {'HoldDriveOn': 0, 'nS_HoldLead': 60, 'nS_HoldRelease': 400, 'HoldBACycles': 3, 'nS_HoldWake': 150}
        self.driven, self.sent, self.reply = 7, [], ''

    def drain(self, secs=0.4):
        pass

    def wr(self, command):
        self.sent.append(command)
        self.reply = ''
        for name, pattern in dmahold.HOLD_KNOBS.items():
            if command[:2] == pattern[:2] and command != b't':
                self.knobs[name] = int(command[2:])
        if command == b'tc':
            self.reply = (f'HoldDrive: driven {self.driven}, BA skips 2, late 0, late releases 0, lost 0, no rise 1, '
                          'stalled 0\r\nHoldDrive wake: 31 to 64 nS early, timer read 44 nS\r\n'
                          'HoldDrive time: 301 nS a bus cycle in the interrupt (30.8%), longest 1210 nS\r\n'
                          'HoldDrive rise: 0 with Phi2 high at the pin writes; nS from the expected rise: -10 x 3, 0 x 997,\r\n'
                          'HoldDrive lost: 0 after a driven cycle, 0 after a BA skip, 0 after a search; nS to the Phi2 fall:\r\n'
                          'HoldDrive late: 61 nS the latest; nS past the release point: 0 x 3, 50 x 1,\r\n')
            self.driven = 0
        if command == b'tf':
            self.thread_asked_with = list(self.pauses)
            self.reply = ('Thread: 43 nS of each 977 nS bus cycle (4.4%), away 2.0 times a bus cycle, a pass of its loop 13 nS\r\n'
                          'Thread away nS: 213-266 x 102000, 426-480 x 101900,\r\nThread trace nS (thread, away): 13 230, 26 441,\r\n')
        self.reply += self.LISTING.format(**self.knobs)

    def text(self):
        return self.reply

    def pause(self, on, drain=0.3):
        super().pause(on, drain)
        if on and self.knobs['HoldDriveOn']:
            self.driven += 1000


class CardC64(HeldC64):
    """A HeldC64 with an SD card: the file commands, each taking `seconds`, and `fail` raised by the write it numbers."""

    def __init__(self, seconds=2.0, fail=None):
        super().__init__()
        self.seconds, self.fail = seconds, fail
        self.files, self.calls, self.clock = {}, [], 1000.0

    def now(self):
        return self.clock

    def drain(self, secs=0.4):
        self.drained = secs

    def sleep(self, seconds):
        self.clock += seconds

    def post(self, local, remote, log=print):
        self.calls.append('paused' if self.pauses[-1:] == [True] else 'running')
        self.clock += self.seconds
        if self.fail == len(self.calls):
            raise SystemExit('post data: FAIL - Rec 100 of 4096 bytes')
        with open(local, 'rb') as source:
            self.files[remote] = len(source.read())
        return self.seconds / 4

    def listdir(self, path='/'):
        return [{'type': 'dir', 'name': 'Games'}] + [{'type': 'file', 'name': name[1:], 'size': size}
                                                      for name, size in self.files.items()]

    def delete(self, remote):
        self.files.pop(remote, None)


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
        self.assertEqual((CODE_AT, LOAD_AT, JUMP_AT), (PROGRAM_AT + code, PROGRAM_AT + code + 2, PROGRAM_AT + jump))
        self.assertEqual(CODE_AT >> 8, JUMP_AT >> 8)                 # the check moves the JMP by its low byte alone
        self.assertNotIn(PROBE_VALUE, (MARKER_VALUE, 0))

    def test_a_running_6510_writes_the_probe_and_the_program_is_put_back(self):
        c64 = HeldC64()
        c64.poke(PROGRAM_AT, PROGRAM)
        c64.poke(MARKER, [MARKER_VALUE])
        self.assertTrue(idle_runs(c64))
        c64.step()
        self.assertEqual((bytes(c64.mem[PROGRAM_AT:PROGRAM_AT + len(PROGRAM)]), c64.mem[MARKER]), (PROGRAM, MARKER_VALUE))

    def test_a_stopped_6510_writes_nothing_and_the_program_is_put_back(self):
        c64 = HeldC64()
        c64.poke(PROGRAM_AT, PROGRAM)
        c64.poke(MARKER, [MARKER_VALUE])
        c64.runs = False
        self.assertFalse(idle_runs(c64))
        self.assertEqual((bytes(c64.mem[PROGRAM_AT:PROGRAM_AT + len(PROGRAM)]), c64.mem[MARKER]), (PROGRAM, MARKER_VALUE))


class Runs(unittest.TestCase):
    def setUp(self):
        patcher = mock.patch.object(dmahold.time, 'sleep')
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_a_hold_that_changes_nothing_is_clean_and_ends_with_a_resume(self):
        c64 = HeldC64()
        row = run(c64, 1, hold=True)
        self.assertEqual((row['changed'], row['not_filled'], row['groups'], row['idle']), (0, 0, [], True))
        self.assertEqual(c64.pauses, [True, False])
        self.assertEqual(bytes(c64.mem[PROGRAM_AT:PROGRAM_AT + len(PROGRAM)]), PROGRAM)

    def test_a_hold_that_stops_the_6510_and_leaves_ram_alone_is_not_idle(self):
        class Derailed(HeldC64):
            def pause(self, on, drain=0.3):
                super().pause(on, drain)
                self.runs = on
        row = run(Derailed(), 1, hold=True)
        self.assertEqual((row['changed'], row['idle']), (0, False))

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


class Driven(unittest.TestCase):
    def setUp(self):
        patcher = mock.patch.object(dmahold.time, 'sleep')
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_the_settings_are_read_from_the_listing_and_an_image_without_them_has_none(self):
        board = DrivenC64()
        board.wr(b't')
        self.assertEqual(hold_knobs(board.text()), board.knobs)
        self.assertEqual(hold_knobs('\t nS_PLAprop   178 (tp###)\r\n\t KSenseMode    9, in effect 0 (tx#: 0 Skoe)\r\n'), {})

    def test_settings_are_sent_as_their_commands_and_read_back(self):
        board = DrivenC64()
        now = set_hold_knobs(board, {'nS_HoldLead': 45, 'HoldBACycles': 0, 'HoldDriveOn': 1})
        self.assertEqual(board.sent, [b'tl045', b'tg0', b'tj1'])
        self.assertEqual(now, {'HoldDriveOn': 1, 'nS_HoldLead': 45, 'nS_HoldRelease': 400, 'HoldBACycles': 0,
                               'nS_HoldWake': 150})

    def test_a_setting_the_board_did_not_take_stops_the_run(self):
        class Deaf(DrivenC64):
            def wr(self, command):
                super().wr(b't')
        with self.assertRaises(SystemExit):
            set_hold_knobs(Deaf(), {'HoldDriveOn': 1})

    def test_a_setting_whose_digits_the_board_missed_is_sent_once_more(self):
        class Misses(DrivenC64):
            """Reads the first `misses` settings before their digits arrive, as the firmware says it."""
            def __init__(self, misses):
                super().__init__()
                self.misses = misses

            def wr(self, command):
                if self.misses and command != b't':
                    self.misses -= 1
                    self.sent.append(command)
                    self.reply = '-----\r\n\r\nNot enough Digits!\r\n\r\n' + self.LISTING.format(**self.knobs)
                else:
                    super().wr(command)

        board = Misses(1)
        self.assertEqual(set_hold_knobs(board, {'nS_HoldLead': 45, 'HoldDriveOn': 1})['nS_HoldLead'], 45)
        self.assertEqual(board.sent, [b'tl045', b'tl045', b'tj1'])
        with self.assertRaises(SystemExit):
            set_hold_knobs(Misses(2), {'HoldDriveOn': 1})

    def test_a_driven_hold_carries_the_cycles_of_that_hold_alone(self):
        board = DrivenC64()
        board.knobs['HoldDriveOn'] = 1
        row = run(board, 1, hold=True, driven=True)
        self.assertEqual(row['drive'], {'driven': 1000, 'BA skips': 2, 'late': 0, 'late releases': 0, 'lost': 0,
                                        'no rise': 1, 'stalled': 0})
        self.assertEqual(row['drive_lines'], {
            'wake': '31 to 64 nS early, timer read 44 nS',
            'time': '301 nS a bus cycle in the interrupt (30.8%), longest 1210 nS',
            'rise': '0 with Phi2 high at the pin writes; nS from the expected rise: -10 x 3, 0 x 997',
            'lost': '0 after a driven cycle, 0 after a BA skip, 0 after a search; nS to the Phi2 fall:',
            'late': '61 nS the latest; nS past the release point: 0 x 3, 50 x 1'})
        self.assertEqual(board.pauses, [True, False])

    def test_a_run_with_no_hold_reads_no_counts(self):
        board = DrivenC64()
        self.assertNotIn('drive', run(board, 1, hold=False, driven=True))
        self.assertEqual(board.sent, [])

    def test_a_reply_without_counts_stops_the_run(self):
        class Plain(DrivenC64):
            def text(self):
                return 'No changes\r\n'
        with self.assertRaises(SystemExit):
            drive_counts(Plain())

    def test_the_threads_time_is_measured_while_the_c64_is_held(self):
        board = DrivenC64()
        row = run(board, 1, hold=True, thread=True)
        self.assertEqual(row['thread'], ['43 nS of each 977 nS bus cycle (4.4%), away 2.0 times a bus cycle, a pass of its loop 13 nS',
                                         'away nS: 213-266 x 102000, 426-480 x 101900', 'trace nS (thread, away): 13 230, 26 441'])
        self.assertEqual((board.thread_asked_with, board.pauses), ([True], [True, False]))

    def test_a_run_with_no_hold_measures_the_thread_beside_the_running_c64(self):
        board = DrivenC64()
        self.assertEqual(len(run(board, 1, hold=False, thread=True)['thread']), 3)
        self.assertEqual((board.thread_asked_with, board.pauses), ([], []))
        self.assertNotIn('thread', run(DrivenC64(), 1, hold=False))

    def test_an_image_without_the_thread_command_stops_the_run_and_resumes_the_c64(self):
        class Older(DrivenC64):
            def wr(self, command):
                super().wr(b't' if command == b'tf' else command)
        board = Older()
        with self.assertRaises(SystemExit):
            run(board, 1, hold=True, thread=True)
        self.assertEqual(board.pauses, [True, False])


class Card(unittest.TestCase):
    def setUp(self):
        self.board = CardC64()
        for name, fake in (('time', self.board.now), ('sleep', self.board.sleep)):
            patcher = mock.patch.object(dmahold.time, name, fake)
            patcher.start()
            self.addCleanup(patcher.stop)
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.local = os.path.join(work.name, 'dmahold.bin')
        with open(self.local, 'wb') as out:
            out.write(bytes(4096))

    def test_rounds_fill_the_time_and_leave_no_file(self):
        work = sd_work(self.board, 5, self.local, 4096)
        self.assertEqual(work, {'size': 4096, 'writes': [0.5, 0.5, 0.5], 'error': None})
        self.assertEqual(self.board.files, {})

    def test_a_time_shorter_than_a_round_still_gets_one(self):
        self.assertEqual(sd_work(self.board, 0.01, self.local, 4096)['writes'], [0.5])

    def test_a_round_that_fails_is_the_last_and_the_time_is_waited_out(self):
        self.board.fail = 2
        work = sd_work(self.board, 60, self.local, 4096)
        self.assertEqual((work['writes'], work['error']), ([0.5], 'post data: FAIL - Rec 100 of 4096 bytes'))
        self.assertEqual((self.board.clock, self.board.drained), (1060.0, 1))

    def test_a_file_listed_at_another_size_is_a_failed_round(self):
        self.board.listdir = lambda path='/': [{'type': 'file', 'name': SD_REMOTE[1:], 'size': 4000}]
        self.assertIn('[4000]', sd_work(self.board, 1, self.local, 4096)['error'])

    def test_a_hold_works_the_card_while_the_c64_is_paused_and_then_resumes_it(self):
        row = run(self.board, 3, hold=True, sd=(self.local, 4096))
        self.assertEqual((self.board.calls, self.board.pauses), (['paused', 'paused'], [True, False]))
        self.assertEqual((row['sd']['writes'], row['held'], row['changed']), ([0.5, 0.5], 4.0, 0))

    def test_a_run_with_no_hold_works_the_card_beside_the_running_c64(self):
        run(self.board, 1, hold=False, sd=(self.local, 4096))
        self.assertEqual((self.board.calls, self.board.pauses), (['running'], []))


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
        self.assertTrue(out.getvalue().endswith('no burst changed RAM or stopped the 6510\n'))

    def test_a_driven_burst_counts_the_cycles_of_all_its_holds(self):
        board = DrivenC64()
        board.knobs['HoldDriveOn'] = 1
        row = run(board, 1, hold=True, driven=True, bursts={'hold_ms': 125, 'write': False})
        self.assertEqual((row['burst']['holds'], row['drive']['driven']), (8, 8000))
        self.assertTrue(row['idle'])

    def test_sd_and_thread_are_refused_with_a_burst(self):
        for extra in (['--sd'], ['--thread']):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                parse_args(['--burst'] + extra)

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

    def test_a_driven_hold_prints_its_cycles(self):
        text = self.printed({'hold': True, 'seconds': 1, 'held': 1.0, 'not_filled': 0, **compare({2: 1}, {2: 1}),
                             'drive': {'driven': 990, 'BA skips': 8, 'late': 1, 'late releases': 4, 'lost': 0,
                                       'no rise': 1, 'stalled': 0}, 'drive_lines': {'wake': '31 to 64 nS early'}})
        self.assertEqual(text, 'hold 1 s (1.000 s): clean\n'
                               '    drove 990 of 1000 cycles; BA skips 8, late 1, late releases 4, lost 0, no rise 1, stalled 0\n'
                               '    wakes 31 to 64 nS early\n')

    def test_the_interrupts_time_and_the_cards_writes_are_printed(self):
        row = {'hold': True, 'seconds': 10, 'held': 11.5, 'not_filled': 0, **compare({2: 1}, {2: 1}),
               'drive': {'driven': 9, 'BA skips': 1, 'late': 0, 'late releases': 0, 'lost': 0, 'no rise': 0, 'stalled': 0},
               'drive_lines': {'time': '301 nS a bus cycle in the interrupt (30.8%), longest 1210 nS', 'lost': '2 after a BA skip'},
               'sd': {'size': 262144, 'writes': [1.0, 3.0], 'error': 'post data: no reply'}}
        self.assertEqual(self.printed(row).splitlines()[2:],
                         ['    interrupt 301 nS a bus cycle in the interrupt (30.8%), longest 1210 nS',
                          '    lost cycles 2 after a BA skip',
                          '    SD: 2 writes of 256 KB, 1.000 to 3.000 s each, 128 KB/s',
                          '    SD: round 3 failed: post data: no reply'])

    def test_the_threads_lines_are_printed_under_the_run(self):
        row = {'hold': False, 'seconds': 5, 'held': 5.6, 'not_filled': 0, **compare({2: 1}, {2: 1}),
               'thread': ['743 nS of each 977 nS bus cycle (76.0%)', 'away nS: 213-266 x 102000']}
        self.assertEqual(self.printed(row), 'no hold 5 s (5.600 s): clean\n'
                                            '    thread 743 nS of each 977 nS bus cycle (76.0%)\n'
                                            '    thread away nS: 213-266 x 102000\n')
    def test_a_burst_says_how_many_holds_and_how_fast(self):
        text = self.printed({'hold': True, 'seconds': 10, 'held': 10.004, 'not_filled': 0,
                             'burst': {'holds': 1500, 'writes': 1500, 'hold_ms': 5}, **compare({2: 1}, {2: 1})})
        self.assertEqual(text, 'burst 10 s (10.004 s): 1500 holds of 5 ms, 150 a second, 1500 writes: clean\n')

    def test_a_clean_run_is_one_line(self):
        text = self.printed({'hold': False, 'seconds': 20, 'held': 20.0, 'not_filled': 0, **compare({2: 1}, {2: 1})})
        self.assertEqual(text, 'no hold 20 s (20.000 s): clean\n')

    def test_a_stopped_6510_is_printed_under_a_run_whose_ram_is_clean(self):
        text = self.printed({'hold': True, 'seconds': 1, 'held': 1.0, 'not_filled': 0, 'idle': False, **compare({2: 1}, {2: 1})})
        self.assertEqual(text, 'hold 1 s (1.000 s): clean\n    the 6510 no longer runs the idle program\n')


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

    def test_the_hold_drive_settings_need_driven_and_fit_their_commands(self):
        self.assertEqual(parse_args(['--driven', '--lead', '45', '--ba-cycles', '0', '--wake', '120']).knobs,
                         {'nS_HoldLead': 45, 'HoldBACycles': 0, 'nS_HoldWake': 120})
        self.assertEqual((parse_args([]).driven, parse_args([]).knobs), (False, {}))
        self.assertEqual((parse_args([]).thread, parse_args(['--thread']).thread), (False, True))
        self.assertEqual((parse_args(['--driven']).mask_phi2, parse_args(['--driven', '--mask-phi2']).mask_phi2), (False, True))
        for argv in (['--lead', '45'], ['--driven', '--release', '1000'], ['--driven', '--ba-cycles', '10'],
                     ['--driven', '--lead', '-1'], ['--mask-phi2']):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                parse_args(argv)

    def test_the_cards_file_has_a_size_only_with_sd(self):
        self.assertEqual((parse_args([]).sd_bytes, parse_args(['--sd']).sd_bytes,
                          parse_args(['--sd', '--sd-kb', '8']).sd_bytes), (0, 262144, 8192))
        for argv in (['--sd-kb', '8'], ['--sd', '--sd-kb', '0']):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                parse_args(argv)


class Main(unittest.TestCase):
    def test_a_run_that_fails_keeps_its_error_when_the_settings_cannot_be_put_back(self):
        class Opened(DrivenC64):
            def __enter__(self):
                return self

            def __exit__(self, *error):
                return False

            def version(self):
                return 'FW: TeensyROM+'

            def reset(self):
                pass

        def goes_quiet(board):
            board.text = lambda: ''
            raise OSError('the read that failed')

        board, out = Opened(), io.StringIO()
        with mock.patch.object(dmahold, 'Link', lambda: board), mock.patch.object(dmahold, 'start_idle', goes_quiet), \
                mock.patch('sys.argv', ['dmahold.py', '--driven']), contextlib.redirect_stdout(out), \
                self.assertRaisesRegex(OSError, 'the read that failed'):
            dmahold.main()
        self.assertIn('the hold drive settings were not put back: the board did not take', out.getvalue())

    def test_a_failed_round_of_sd_work_fails_a_run_that_was_otherwise_clean(self):
        class Opened(CardC64, DrivenC64):
            def __enter__(self):
                return self

            def __exit__(self, *error):
                return False

            def version(self):
                return 'FW: TeensyROM+'

            def reset(self):
                pass

        board, out = Opened(fail=1), io.StringIO()
        with mock.patch.object(dmahold, 'Link', lambda: board), mock.patch.object(dmahold, 'start_idle'), \
                mock.patch.object(dmahold.time, 'time', board.now), mock.patch.object(dmahold.time, 'sleep', board.sleep), \
                mock.patch('sys.argv', ['dmahold.py', '--sd', '--sd-kb', '4', '--holds', '1', '--control', '0']), \
                contextlib.redirect_stdout(out), self.assertRaisesRegex(SystemExit, 'a round of SD work failed'):
            dmahold.main()
        self.assertIn('hold 1 s (2.000 s): clean\n    SD: round 1 failed: post data: FAIL', out.getvalue())

    def test_a_hold_that_stops_the_6510_fails_the_run_and_the_next_hold_gets_a_running_one(self):
        class Opened(HeldC64):
            resets = 0

            def __enter__(self):
                return self

            def __exit__(self, *error):
                return False

            def version(self):
                return 'FW: TeensyROM+'

            def reset(self):
                self.resets += 1

            def pause(self, on, drain=0.3):
                super().pause(on, drain)
                if self.pauses == [True, False]:
                    self.runs = False                                # the first resume derails it

        def started(board):
            board.runs = True

        board, out = Opened(), io.StringIO()
        with mock.patch.object(dmahold, 'Link', lambda: board), mock.patch.object(dmahold, 'start_idle', started), \
                mock.patch.object(dmahold.time, 'sleep'), \
                mock.patch('sys.argv', ['dmahold.py', '--holds', '1', '--repeat', '2', '--control', '0']), \
                contextlib.redirect_stdout(out), self.assertRaisesRegex(SystemExit, 'the 6510 was stopped after a hold of 1 s'):
            dmahold.main()
        self.assertEqual(out.getvalue().count('the 6510 no longer runs the idle program'), 1)
        self.assertEqual(board.resets, 2)                            # after the stop, and when done


if __name__ == '__main__':
    unittest.main()
