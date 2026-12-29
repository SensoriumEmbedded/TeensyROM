# SPDX-License-Identifier: MIT
"""reustream.py's reading of the board and of reustream.a's results. No hardware needed:

  python3 -m unittest discover -s tools/bench
"""
import os, re, unittest
import reustream
from reustream import PAR, good_status, pages_from, parameters, report, results_from, reu_from, seconds

CLIENT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'reustream.a')


def block(bad=0, faults=0, no_eob=0, odd=0, first=None, log=()):
    data = bytearray(256)
    data[reustream.BAD:reustream.BAD + 3] = bad.to_bytes(3, 'little')
    data[reustream.FAULTS:reustream.FAULTS + 2] = faults.to_bytes(2, 'little')
    data[reustream.NOEOB:reustream.NOEOB + 2] = no_eob.to_bytes(2, 'little')
    data[reustream.ODD:reustream.ODD + 2] = odd.to_bytes(2, 'little')
    if first:
        page, *rest = first
        data[reustream.FSEEN] = 1
        data[reustream.FPAGE:reustream.FPAGE + 2] = page.to_bytes(2, 'little')
        data[reustream.FBLOCK:reustream.FBLOCK + 4] = bytes(rest)
    data[reustream.LOGX] = 6 * len(log)
    for n, (status, phase, wpass, rpass, page) in enumerate(log):
        at = reustream.BADLOG + 6 * n
        data[at:at + 6] = bytes([status, phase, wpass, rpass]) + page.to_bytes(2, 'little')
    return bytes(data)


class Board(unittest.TestCase):
    def test_an_reu_kept_on_the_card_names_its_file(self):
        text = 'Loading IO handler: 512KB REU\r\nREU Size: 16384K bytes, kept in /my reus/geos.reu on the SD card, 504K of it in RAM\r\n'
        self.assertEqual(reu_from(text), (16384, '/my reus/geos.reu'))

    def test_an_reu_in_ram_has_no_file(self):
        self.assertEqual(reu_from('REU Size: 512K bytes\r\nLoading: SD:/reu.reu\r\n'), (512, None))

    def test_a_line_cut_off_anywhere_is_not_an_reu_yet(self):
        line = 'REU Size: 16384K bytes, kept in /reu.reu on the SD card, 504K of it in RAM\n'
        for end in range(len(line)):
            self.assertIsNone(reu_from(line[:end]), line[:end])
        self.assertEqual(reu_from(line), (16384, '/reu.reu'))

    def test_no_reu_line_means_no_reu(self):
        self.assertIsNone(reu_from('Loading IO handler: None\r\n'))


class Pages(unittest.TestCase):
    def test_the_whole_reu_unless_asked_for_less(self):
        self.assertEqual(pages_from(16384, 0, None), (0, 2048))
        self.assertEqual(pages_from(512, 8, None), (8, 56))
        self.assertEqual(pages_from(512, 0, 63), (0, 63))

    def test_pages_past_the_end_are_refused(self):
        for first, count in ((0, 65), (64, None), (-1, 2), (0, 0)):
            with self.assertRaises(SystemExit):
                pages_from(512, first, count)

    def test_16m_takes_about_a_minute(self):
        self.assertAlmostEqual(seconds(2048, 1, 1, False), 64, delta=3)


class Client(unittest.TestCase):
    def test_the_offsets_are_the_clients(self):
        with open(CLIENT, encoding='utf-8') as source:
            at = {name: int(value, 16) for name, value in re.findall(r'^(\w+) *= *par\+\$(\w+)', source.read(), re.M)}
        ours = dict(marker='MARKER', go='GO', done='DONE', first='FIRST', bad='BAD', faults='FAULTS', noeob='NOEOB',
                    fseen='FSEEN', fpage='FPAGE', fblock='FBLOCK', logx='LOGX', odd='ODD', badlog='BADLOG')
        self.assertEqual({name: at[name] for name in ours}, {name: getattr(reustream, ours[name]) for name in ours})
        self.assertEqual([at[name] - at['first'] for name in ('count', 'wpasses', 'passes', 'level', 'seed', 'good')], [2, 4, 5, 6, 7, 8])
        self.assertEqual([at[name] - at['fblock'] for name in ('foff', 'fgot', 'fwant')], [1, 2, 3])
        self.assertEqual(PAR, 0x0E00)

    def test_the_parameters_are_in_the_clients_order(self):
        self.assertEqual(parameters(0x0123, 0x0456, 32, 1, True, 0x3C, 16384), bytes([0x23, 0x01, 0x56, 0x04, 32, 1, 2, 0x3C, 0x50]))

    def test_only_a_128k_reu_leaves_the_chip_bit_clear(self):
        self.assertEqual([good_status(size) for size in (128, 256, 16384)], [0x40, 0x50, 0x50])


class Report(unittest.TestCase):
    def test_a_clean_run_passes(self):
        lines, passed = report(results_from(block()), 67584, False)
        self.assertTrue(passed)
        self.assertEqual(len(lines), 1)

    def test_a_bad_status_fails_and_says_where(self):
        log = [(0xFF, 1, 3, 0, 260), (0x10, 2, 32, 1, 5)]
        lines, passed = report(results_from(block(faults=1, no_eob=1, log=log)), 100, False)
        self.assertFalse(passed)
        self.assertEqual(lines[1:], ['  status $FF on page 260, write pass 3', '  status $10 on page 5, read pass 1'])

    def test_a_status_that_is_only_nearly_right_fails(self):
        lines, passed = report(results_from(block(odd=1, log=[(0xD4, 1, 1, 0, 7)])), 100, False)
        self.assertFalse(passed)
        self.assertIn('1 with another wrong status', lines[0])
        self.assertEqual(lines[1], '  status $D4 on page 7, write pass 1')

    def test_a_wrong_byte_fails_with_good_statuses(self):
        lines, passed = report(results_from(block(bad=0x010203, first=(49, 2, 0, 0x92, 0xB7))), 100, False)
        self.assertFalse(passed)
        self.assertIn('66051 bytes', lines[0])
        self.assertEqual(lines[1], '  first wrong byte: page 49, block 2, offset 0: $92, not $B7')

    def test_a_full_log_says_there_may_be_more(self):
        lines, _ = report(results_from(block(faults=20, log=[(0xFF, 1, 1, 0, 0)] * 16)), 100, False)
        self.assertIn('only the first 16', lines[-1])

    def test_a_status_counted_both_ways_is_one_transfer(self):
        lines, _ = report(results_from(block(faults=1, no_eob=1, log=[(0x30, 2, 1, 1, 1)])), 99, False)
        self.assertEqual(lines[1:], ['  status $30 on page 1, read pass 1'])

    def test_a_result_asked_for_early_is_only_doubted_when_it_is_bad(self):
        self.assertIn('run it again', report(results_from(block(faults=1)), 100, True)[0][-1])
        self.assertEqual(len(report(results_from(block()), 100, True)[0]), 1)


if __name__ == '__main__':
    unittest.main()
