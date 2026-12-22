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


def reply(timed=12051642, waits=((4330, 0x6007c410), (255, 0x0000ca8a)), end=True):
    text = 'stray menu text\n' + firmware_format('PHI2 interrupt exits, ') % (timed, len(waits), 78)
    text += firmware_format('%7lu nS up') % (9, timed - len(waits))
    event = firmware_format('%s wait')
    text += event % (('worst',) + (max(waits) if waits else (13, 0x0000ca8a)))
    text += ''.join(event % (('long',) + wait) for wait in waits)
    return text + (END + '\n' if end else '')


class Verdict(unittest.TestCase):
    def test_long_waits_fail_with_their_count(self):
        self.assertIn('2 of 12051642', verdict(reply()))

    def test_no_long_wait_passes(self):
        self.assertIsNone(verdict(reply(waits=())))

    def test_a_reply_cut_short_fails_even_with_no_long_wait(self):
        self.assertIn('cut short', verdict(reply(waits=(), end=False)))

    def test_timing_nothing_fails(self):
        self.assertIn('no PHI2 interrupt', verdict(reply(timed=0, waits=())))

    def test_not_armed_fails(self):
        self.assertIn('not timing', verdict(NOT_TIMING + '\n'))

    def test_no_report_means_the_command_is_not_in_the_image(self):
        self.assertIn('Dbg_SerIsrWait', verdict('stray menu text\n'))

    def test_the_replies_are_the_firmwares(self):
        for text in (TIMING, NOT_TIMING, END):
            self.assertIn(f'PSTR("{text}")', FIRMWARE)
        self.assertNotIn(TIMING, NOT_TIMING)


class Report(unittest.TestCase):
    def test_the_interrupted_code_is_named(self):
        lines = report(reply(), symbols_from(NM)).splitlines()
        self.assertTrue(lines[0].startswith('PHI2 interrupt exits, 12051642 timed'))
        self.assertEqual(lines[2], 'worst wait 4330 nS, interrupted pc=0x6007c410  ___ZN7FatFile7seekSetEm_veneer+0x0')
        self.assertEqual(lines[4], 'long wait 255 nS, interrupted pc=0x0000ca8a  loop+0x4a')

    def test_a_pc_outside_every_symbol_keeps_its_address(self):
        self.assertIsNone(name_of(0x0000cb40, symbols_from(NM)))
        self.assertTrue(report(reply(), ()).splitlines()[2].endswith('pc=0x6007c410'))


if __name__ == '__main__':
    unittest.main()
