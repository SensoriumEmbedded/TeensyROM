# SPDX-License-Identifier: MIT
"""Tests for kawari.py: disk images built here, and the mailbox against a fake
flasher that keeps the vicii-kawari flasher's side of the protocol. No hardware.
"""
import contextlib
import io
import os
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

import kawari
from kawari import (BUSY, COUNT, DONE, FAIL, MAGIC, MB, NAME, OP, PASS, PROTOCOL,
                    RECORD_SIZE, RECORD_SLOTS, RECORDS, REPLY, RESULT, SEQ, SESSION,
                    STATE, STATUS, WAIT_START, WANT_FILE, Flasher)

PAD = 0xa0
PRG = 0x82


def build_disk(size, offset, directory, files, skip_track):
    image = bytearray(size)
    free = ((t, s) for t in range(1, 81) if t != skip_track for s in range(40)
            if offset(t, s) + 256 <= size and (t < 36 or size == 819200))
    entries = []
    for name, data in files.items():
        blocks = [data[i:i + 254] for i in range(0, len(data), 254)] or [b'']
        sectors = [next(free) for _ in blocks]
        for n, (block, (t, s)) in enumerate(zip(blocks, sectors)):
            at = offset(t, s)
            if n + 1 < len(sectors):
                image[at:at + 2] = bytes(sectors[n + 1])
            else:
                image[at:at + 2] = bytes([0, len(block) + 1])
            image[at + 2:at + 2 + len(block)] = block
        entries.append(bytes([PRG, *sectors[0]]) + name.encode('latin1').ljust(16, bytes([PAD])))
    pages = [entries[i:i + 8] for i in range(0, len(entries), 8)] or [[]]
    t, s = directory
    for n, page in enumerate(pages):
        at = offset(t, s)
        following = (t, s + 1) if n + 1 < len(pages) else (0, 0xff)
        image[at:at + 2] = bytes(following)
        for k, entry in enumerate(page):
            image[at + 2 + k * 32:at + 2 + k * 32 + len(entry)] = entry
        s += 1
    return bytes(image)


def d81(files):
    return build_disk(819200, kawari.d81_offset, kawari.D81_DIRECTORY, files, 40)


def d64(files):
    def offset(track, sector):
        if track > 35 or sector >= kawari.D64_TRACKS[track - 1]:
            return 1 << 30
        return kawari.d64_offset(track, sector)
    return build_disk(174848, offset, kawari.D64_DIRECTORY, files, 18)


def chunk(n):
    return bytes([0x00, 0x60]) + bytes([n]) * 4100


INFO = bytes([0x04, 0xa0]) + b'kawari\n1.19\n8192\n0\nMAINLH\n4096\n1\n'


class DiskImages(unittest.TestCase):
    def test_reads_every_entry_of_a_full_directory_sector(self):
        files = {f'i{n:03d}': chunk(n) for n in range(17)}
        self.assertEqual(kawari.disk_files(d81(files)), files)

    def test_last_block_keeps_only_its_used_bytes(self):
        files = {'info': INFO, 'odd': bytes(range(256)) * 3}
        self.assertEqual(kawari.disk_files(d81(files)), files)

    def test_d64_directory_on_track_18(self):
        files = {'info': INFO, 'i000': chunk(0)}
        self.assertEqual(kawari.disk_files(d64(files)), files)

    def test_names_are_lowercased(self):
        self.assertEqual(set(kawari.disk_files(d81({'INFO': INFO}))), {'info'})

    def test_a_looping_chain_is_refused(self):
        image = bytearray(d81({'info': INFO}))
        first = kawari.d81_offset(1, 0)
        image[first:first + 2] = bytes([1, 0])
        with self.assertRaisesRegex(ValueError, 'loops'):
            kawari.disk_files(bytes(image))

    def test_zip_prefers_its_d81(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, 'release.zip')
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('flash1.d64', d64({'info': INFO}))
                archive.writestr('flash.d81', d81({'info': INFO, 'i000': chunk(0)}))
            self.assertEqual(set(kawari.image_files(path)), {'info', 'i000'})

    def test_zip_of_several_d64s_and_no_d81_is_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, 'release.zip')
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('flash1.d64', d64({'info': INFO}))
                archive.writestr('flash2.d64', d64({'i034': chunk(34)}))
            with self.assertRaisesRegex(SystemExit, 'several disks'):
                kawari.image_files(path)

    def test_zip_of_plain_files(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, 'release.zip')
            with zipfile.ZipFile(path, 'w') as archive:
                archive.writestr('Kawari_1.19/info', INFO)
                archive.writestr('Kawari_1.19/i000', chunk(0))
            self.assertEqual(kawari.image_files(path), {'info': INFO, 'i000': chunk(0)})


class FakeFlasher:
    """C64 memory with the flasher's side of the mailbox, advanced one step on
    each status read, as a C64 running between DMA reads would be."""

    def __init__(self, wants, records=('KFLASH 1 UTIL 1.4',), session=7, result=PASS):
        self.mem = bytearray(65536)
        self.wants = list(wants)
        self.loaded = {}
        self.pokes = []
        self.result = result
        self.count = 0
        self.mem[MB:MB + 4] = MAGIC
        self.mem[MB + 4] = PROTOCOL
        self.mem[MB + SESSION] = session
        for text in records:
            self.record(text)
        self.mem[MB + STATE] = WAIT_START
        self.peeks = 0

    def record(self, text):
        at = MB + RECORDS + (self.count % RECORD_SLOTS) * RECORD_SIZE
        line = text.encode('ascii')
        self.mem[at:at + RECORD_SIZE] = line + bytes(RECORD_SIZE - len(line))
        self.count += 1
        self.mem[MB + COUNT] = self.count % 256

    def step(self):
        m = self.mem
        if m[MB + STATE] == WAIT_START and m[MB + OP]:
            m[MB + STATE] = BUSY
            self.ask()
        elif m[MB + STATE] == WANT_FILE and m[MB + REPLY] == m[MB + SEQ]:
            m[MB + STATE] = BUSY
            name = self.asked
            if m[MB + STATUS]:
                self.record(f'KFLASH 1 RESULT FAIL FILE={name.upper()} REASON=NOTFOUND')
                self.done(FAIL)
            else:
                self.loaded[name] = True
                self.ask()

    def ask(self):
        if not self.wants:
            self.record('KFLASH 1 RESULT PASS' if self.result == PASS else 'KFLASH 1 RESULT FAIL')
            self.done(self.result)
            return
        self.asked = self.wants.pop(0)
        name = self.asked.upper().encode('ascii')
        self.mem[MB + NAME:MB + NAME + 16] = name + bytes(16 - len(name))
        self.mem[MB + SEQ] = (self.mem[MB + SEQ] + 1) % 256
        self.mem[MB + STATE] = WANT_FILE

    def done(self, result):
        self.mem[MB + RESULT] = result
        self.mem[MB + STATE] = DONE

    def peek(self, addr, length):
        if addr == MB:
            self.peeks += 1
            self.step()
        return bytes(self.mem[addr:addr + length])

    def poke(self, addr, data):
        self.pokes.append((addr, bytes(data)))
        self.mem[addr:addr + len(data)] = data


class Clock:
    def __init__(self):
        self.now = 0.0

    def __call__(self):
        return self.now

    def sleep(self, secs):
        self.now += secs or 0.01


def flasher(fake, files, stall_limit=kawari.STALL_LIMIT):
    clock, logged = Clock(), []
    host = Flasher(fake, files, log=logged.append, clock=clock, sleep=clock.sleep,
                   stall_limit=stall_limit)
    return host, logged


class FakeLink:
    """The calls main() makes on a TeensyROM link. Until the launch the C64 is
    at the TR menu, where the mailbox holds nothing."""

    def __init__(self, fake):
        self.fake, self.calls, self.launched = fake, [], False

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False

    def reset(self):
        self.calls.append('reset')

    def wait_for(self, phrase, timeout):
        self.calls.append('menu')

    def post(self, local, remote):
        self.calls.append('post')

    def launch(self, remote):
        self.calls.append('launch')
        self.launched = True

    def drain(self, secs):
        pass

    def peek(self, addr, length, settle=0.3):
        if not self.launched:
            return bytes(length)
        return self.fake.peek(addr, length)

    def poke(self, addr, data, settle=0.3):
        self.fake.poke(addr, data)
        return True


def run_main(fake, *argv):
    link = FakeLink(fake)
    with tempfile.TemporaryDirectory() as folder:
        for name, data in (('info', INFO), ('i000', chunk(0))):
            with open(os.path.join(folder, name), 'wb') as out:
                out.write(data)
        with mock.patch.dict(sys.modules, {'trlink': mock.Mock(Link=lambda: link)}), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = kawari.main([argv[0], 'mailbox_flash.prg', folder, *argv[1:], '--poll-hard'])
    return code, link.calls, out.getvalue().splitlines()


class Session(unittest.TestCase):
    def test_a_passing_flash_returns_to_the_menu_and_asks_for_a_power_cycle(self):
        code, calls, lines = run_main(FakeFlasher(['info', 'i000']), 'flash')
        self.assertEqual(code, 0)
        self.assertEqual(calls, ['reset', 'menu', 'post', 'launch', 'reset', 'menu'])
        self.assertIn('power cycle', lines[-1])

    def test_a_failed_run_returns_to_the_menu_without_asking_for_a_power_cycle(self):
        code, calls, lines = run_main(FakeFlasher(['info'], result=FAIL), 'flash')
        self.assertEqual(code, 1)
        self.assertEqual(calls[-2:], ['reset', 'menu'])
        self.assertFalse(any('power cycle' in line for line in lines))

    def test_a_flasher_that_stops_before_its_op_returns_to_the_menu(self):
        fake = FakeFlasher([], records=('KFLASH 1 RESULT FAIL LOCK=1',))
        fake.done(FAIL)
        code, calls, lines = run_main(fake, 'flash')
        self.assertEqual(code, 1)
        self.assertEqual(calls[-2:], ['reset', 'menu'])
        self.assertFalse(any('power cycle' in line for line in lines))

    def test_board_returns_to_the_menu_once_the_flasher_waits_for_its_op(self):
        code, calls, lines = run_main(FakeFlasher([]), 'board')
        self.assertEqual(code, 0)
        self.assertEqual(calls[-2:], ['reset', 'menu'])
        self.assertFalse(any('power cycle' in line for line in lines))

    def test_a_passing_verify_does_not_ask_for_a_power_cycle(self):
        code, _, lines = run_main(FakeFlasher(['info', 'i000']), 'verify')
        self.assertEqual(code, 0)
        self.assertFalse(any('power cycle' in line for line in lines))


class Mailbox(unittest.TestCase):
    def test_serves_each_file_at_its_load_address_and_passes(self):
        fake = FakeFlasher(['info', 'i000'])
        host, logged = flasher(fake, {'info': INFO, 'i000': chunk(3)})
        host.wait_for_start(None)
        host.start(ord('V'))
        self.assertEqual(host.run(), PASS)
        self.assertEqual(fake.mem[0xa004:0xa004 + len(INFO) - 2], INFO[2:])
        self.assertEqual(fake.mem[0x6000:0x6000 + 4100], chunk(3)[2:])
        self.assertEqual(logged, ['KFLASH 1 UTIL 1.4', 'KFLASH 1 RESULT PASS'])

    def test_status_is_written_before_the_reply_that_releases_the_flasher(self):
        fake = FakeFlasher(['info'])
        host, _ = flasher(fake, {'info': INFO})
        host.wait_for_start(None)
        host.start(ord('V'))
        host.run()
        order = [addr for addr, _ in fake.pokes if addr in (MB + STATUS, MB + REPLY)]
        self.assertEqual(order, [MB + STATUS, MB + REPLY])

    def test_the_op_is_written_after_the_expected_values(self):
        fake = FakeFlasher([])
        host, _ = flasher(fake, {})
        host.wait_for_start(None)
        host.start(ord('F'), kawari.padded('1.19', kawari.EXPECT_BYTES),
                   kawari.padded('MAINLH', kawari.EXPECT_BYTES))
        self.assertEqual([addr - MB for addr, _ in fake.pokes],
                         [kawari.EXPECT_VERSION, kawari.EXPECT_VARIANT, OP])
        self.assertEqual(fake.pokes[0][1][:5], b'1.19\0')
        self.assertEqual(fake.pokes[2][1], b'F')

    def test_an_expected_value_too_long_for_the_mailbox_is_refused_before_the_board_is_touched(self):
        class Untouchable:
            def __init__(self):
                raise AssertionError('the board was reset before the arguments were checked')
        with tempfile.TemporaryDirectory() as folder:
            with open(os.path.join(folder, 'info'), 'wb') as info:
                info.write(INFO)
            with mock.patch.dict(sys.modules, {'trlink': mock.Mock(Link=Untouchable)}):
                with self.assertRaisesRegex(SystemExit, 'longer'):
                    kawari.main(['flash', 'mailbox_flash.prg', folder,
                                 '--expect-version', 'X' * 32])

    def test_a_missing_file_is_answered_not_found(self):
        fake = FakeFlasher(['info', 'i160'])
        host, logged = flasher(fake, {'info': INFO})
        host.wait_for_start(None)
        host.start(ord('F'))
        self.assertEqual(host.run(), FAIL)
        self.assertEqual(logged[-1], 'KFLASH 1 RESULT FAIL FILE=I160 REASON=NOTFOUND')
        self.assertNotIn('i160', fake.loaded)

    def test_a_request_is_served_once_however_often_it_is_read(self):
        fake = FakeFlasher(['info'])
        host, _ = flasher(fake, {'info': INFO})
        fake.mem[MB + STATE], fake.mem[MB + SEQ] = WANT_FILE, 1
        fake.asked = 'info'
        head = bytes(fake.mem[MB:MB + kawari.HEADER_BYTES])
        host.serve(head)
        host.serve(head)
        self.assertEqual(sum(1 for addr, _ in fake.pokes if addr == MB + REPLY), 1)

    def test_a_mailbox_left_by_an_earlier_run_is_not_taken_for_the_new_one(self):
        fake = FakeFlasher([], session=7)
        host, _ = flasher(fake, {})
        with self.assertRaisesRegex(SystemExit, 'no flasher answered'):
            host.wait_for_start(before=7, limit=1)

    def test_a_flasher_that_stopped_before_waiting_is_returned_done(self):
        fake = FakeFlasher([], records=['KFLASH 1 RESULT FAIL STAGE=BOARD REASON=LOCKED'])
        fake.done(FAIL)
        host, logged = flasher(fake, {})
        head = host.wait_for_start(None)
        self.assertEqual((head[STATE], head[RESULT]), (DONE, FAIL))
        self.assertEqual(logged, ['KFLASH 1 RESULT FAIL STAGE=BOARD REASON=LOCKED'])

    def test_records_are_read_in_order_across_the_ring(self):
        fake = FakeFlasher([], records=[f'KFLASH 1 STAGE S{n}' for n in range(RECORD_SLOTS)])
        host, logged = flasher(fake, {})
        host.wait_for_start(None)
        for n in range(RECORD_SLOTS, RECORD_SLOTS + 5):
            fake.record(f'KFLASH 1 STAGE S{n}')
        host.read_records(bytes(fake.mem[MB:MB + kawari.HEADER_BYTES]))
        self.assertEqual(logged, [f'KFLASH 1 STAGE S{n}' for n in range(RECORD_SLOTS + 5)])

    def test_records_overwritten_before_they_were_read_are_reported(self):
        fake = FakeFlasher([], records=[])
        host, logged = flasher(fake, {})
        for n in range(RECORD_SLOTS + 3):
            fake.record(f'KFLASH 1 STAGE S{n}')
        host.read_records(bytes(fake.mem[MB:MB + kawari.HEADER_BYTES]))
        self.assertIn('records lost', logged[0])
        self.assertEqual(logged[1:], [f'KFLASH 1 STAGE S{n}' for n in range(3, RECORD_SLOTS + 3)])

    def test_a_flasher_that_stops_moving_is_given_up_on(self):
        fake = FakeFlasher(['info'])
        host, _ = flasher(fake, {'info': INFO}, stall_limit=5)
        host.wait_for_start(None)
        fake.mem[MB + STATE] = BUSY
        fake.step = lambda: None
        with self.assertRaisesRegex(SystemExit, 'no progress'):
            host.run()


if __name__ == '__main__':
    unittest.main()
