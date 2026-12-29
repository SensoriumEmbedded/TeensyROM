# SPDX-License-Identifier: MIT
"""isrwait.py's reading of the board's 'W0' reply. No hardware needed:

  python3 -m unittest discover -s tools/bench
"""
import pathlib
import re
import unittest
from isrwait import END, NOT_TIMING, TIMING, name_of, report, symbols_from, verdict

FIRMWARE = (pathlib.Path(__file__).resolve().parents[2] / 'Source' / 'Teensy' / 'IsrWait.h').read_text(encoding='utf-8')

NM = """6007c410 00000008 t ___ZN7FatFile7seekSetEm_veneer
0000ca41 00000100 T loop
20214400 B no_size
"""


def firmware_format(starts):
    """The firmware's own printf format that starts so, as Python's % takes it."""
    text = re.search(r'printf\(PSTR\("(' + re.escape(starts) + r'[^"]*)"', FIRMWARE)[1]
    return re.sub(r'%(\d*)l([ux])', r'%\1\2', text).replace('%u', '%d').replace('\\n', '\n')


def reply(timed=12051642, late=(), missed=0, overran=(), doubled=(), waited=(), end=True, stock='off'):
    kinds = {'late': late, 'overran': overran, 'doubled': doubled, 'waited': waited}
    text = 'stray menu text\n' + firmware_format('PHI2 interrupts, ') % (timed, stock)
    text += firmware_format('%lu late, ') % (len(late), missed, len(overran), len(doubled), len(waited))
    text += firmware_format('%lu empty passes') % (0, 0, 7)
    text += firmware_format('%5lu nS long and up') % (156, timed)
    event = firmware_format('%s %s %lu nS')
    text += ''.join(event % (('worst', kind) + max(found)) for kind, found in kinds.items() if found)
    text += ''.join(event % (('event', kind) + one) for kind, found in kinds.items() for one in found)
    return text + (END + '\n' if end else '')


STUCK = (4330, 0x6007c410)


class Verdict(unittest.TestCase):
    def test_a_clean_report_passes(self):
        self.assertIsNone(verdict(reply()))

    def test_late_entries_under_half_a_cycle_pass(self):
        self.assertIsNone(verdict(reply(late=((255, 0x0000ca8a),))))

    def test_each_kind_of_lost_time_fails_with_its_count(self):
        self.assertIn('of 12051642 PHI2 interrupts, 1 started more than half', verdict(reply(late=(STUCK,), missed=1)))
        self.assertIn('2 were still open', verdict(reply(overran=(STUCK, STUCK))))
        self.assertIn('1 were entered twice', verdict(reply(doubled=(STUCK,))))
        self.assertIn('1 waited more than 78 nS', verdict(reply(waited=(STUCK,), stock='on')))

    def test_every_kind_found_is_named(self):
        problem = verdict(reply(overran=(STUCK,), waited=(STUCK,), stock='on'))
        self.assertIn('still open', problem)
        self.assertIn('at the DSB', problem)

    def test_a_reply_cut_short_fails_even_with_nothing_wrong_in_it(self):
        self.assertIn('cut short', verdict(reply(end=False)))

    def test_timing_nothing_fails(self):
        self.assertIn('no PHI2 interrupt', verdict(reply(timed=0)))

    def test_not_armed_fails(self):
        self.assertIn('not timing', verdict(NOT_TIMING + '\n'))

    def test_no_report_means_the_command_is_not_in_the_image(self):
        self.assertIn('Dbg_SerIsrWait', verdict('stray menu text\n'))

    def test_a_report_without_its_counts_fails(self):
        self.assertIn('no counts', verdict(reply().replace(' overran, ', ' ')))

    def test_the_limit_named_is_the_firmwares(self):
        self.assertRegex(FIRMWARE, r'#define IsrWaitLongCyc +64 +// 78 nS')

    def test_the_replies_are_the_firmwares(self):
        for text in (TIMING, NOT_TIMING, END):
            self.assertIn(f'PSTR("{text}")', FIRMWARE)
        self.assertNotIn(TIMING, NOT_TIMING)
        for kind in ('late', 'overran', 'doubled', 'waited'):
            self.assertIn(f'"{kind}"', FIRMWARE)


class Report(unittest.TestCase):
    def test_the_interrupted_code_is_named(self):
        lines = report(reply(late=((255, 0x0000ca8a),), overran=(STUCK,)), symbols_from(NM)).splitlines()
        self.assertEqual(lines[0], 'PHI2 interrupts, 12051642 timed, stock dsb off:')
        self.assertIn('worst overran 4330 nS, interrupted pc=0x6007c410  ___ZN7FatFile7seekSetEm_veneer+0x0', lines)
        self.assertIn('event late 255 nS, interrupted pc=0x0000ca8a  loop+0x4a', lines)

    def test_a_pc_outside_every_symbol_keeps_its_address(self):
        self.assertIsNone(name_of(0x0000cb40, symbols_from(NM)))
        self.assertTrue(report(reply(overran=(STUCK,)), ()).splitlines()[-1].endswith('pc=0x6007c410'))


if __name__ == '__main__':
    unittest.main()
