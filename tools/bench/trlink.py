#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Serial link to a TeensyROM, for driving a cartridge from the bench.

The board answers a small set of binary commands over USB serial; protocol.py
holds every value that goes on the wire, and docs/ControlComms.md describes
them all.

The main image answers everything here. The minimal image answers reset,
launch, version and the firmware check, and fails other 0x64 commands with
"Busy!"; it is silent to anything else. The extension image runs with USB
disabled and answers nothing at all. `Link.fwcheck()` is how you tell the three
apart. Reading and writing C64 memory (peek/poke) additionally needs a Fab 0.4
board (Fab04_FullDMACapable).

The port is $TR_PORT, else the first /dev/cu.usbmodem* on macOS or /dev/ttyACM*
on Linux, or on Windows the first COM port of a TeensyROM's USB device
(winserial.py). Do not hardcode it. The main and minimal images present the same USB device,
with TeensyROM's own serial string (UsbNames_AppendUniqueID), and macOS names
that by USB location (usbmodem2101) rather than by serial number, so the node
follows the socket the board is in. Firmware before minimal became Serial + MIDI
put minimal under the Teensy's serial number instead. The extension image has
no USB.

macOS and Linux through termios, Windows through kernel32 (winserial.py); no
third-party packages.
"""
import glob
import json
import os
import sys
import time

import winserial

WINDOWS = os.name == 'nt'
if not WINDOWS:
    import select
    import termios

from c64 import (F8, KEYBUF, KEYCOUNT, PETSCII_U, PETSCII_Y, SCREEN_BYTES,
                 SCREEN_RAM, screen_rows)
from protocol import (ACK, C64_PAUSE_OFF, C64_PAUSE_ON, DELETE_FILE, DIR_END, DIR_START, DRIVE_NAMES,
                      DRIVE_SD, FAIL, FW_CHECK, GET_DIR_NDJSON,
                      IMAGES,
                      LAUNCH_FILE, POST_FILE, READ_C64_MEM, RESET_C64,
                      VERSION_INFO, WRITE_C64_MEM, board_reply, from_board,
                      to_board)

LISTING_PAGE_SIZE = 1000
PORT_DIR, PORT_GLOBS = '/dev', ('cu.usbmodem*', 'ttyACM*')
REPLY_BYTES = 2
READ_TICK = 0.2
ASK_AGAIN_AFTER = 2.0
# Two bounds per operation, because one of them moves. wr()'s stall is reset by every
# partial write and raw()'s idle by every chunk that arrives, so each bounds a *pause*
# and neither bounds the operation: a board taking one byte a second, or printing one
# line every 100 ms, never trips either. The _LIMIT_TOTAL pair is the deadline that does
# not move. Both are sized for the largest thing this tool does -- pushing a firmware hex
# of a few MB, and reading a 1000-entry directory listing -- at rates well below what USB
# serial gives, so a healthy transfer has no reason to reach them.
WRITE_STALL_LIMIT = 30.0
WRITE_LIMIT_TOTAL = 300.0
READ_LIMIT_TOTAL = 120.0


def ports(beside=None):
    """Every node that looks like a TeensyROM, in /dev or in the directory that
    `beside` names. A Teensy is cu.usbmodem* on macOS and ttyACM* on Linux. On
    Windows, the COM ports of a TeensyROM's USB device, and `beside` names nothing."""
    if WINDOWS:
        return winserial.ports()
    folder = os.path.dirname(beside) if beside else PORT_DIR
    return sorted(node for pattern in PORT_GLOBS
                  for node in glob.glob(os.path.join(folder, pattern)))


def present(port):
    """Whether `port` is there right now."""
    return winserial.present(port) if WINDOWS else os.path.exists(port)


def canonical(port):
    """`port` spelled as ports() spells it, so the two compare: Windows takes com5
    for COM5."""
    return winserial.canonical(port) if WINDOWS else port


def neighbours(port):
    """The nodes beside `port`. Sample this while the board is still on `port`:
    once it has gone, a node it came back under looks like one that was there
    all along."""
    return set(ports(port)) - {port}


def find_port():
    port = os.environ.get('TR_PORT') or next(iter(ports()), None)
    if not port:
        looked = (winserial.LOOKED if WINDOWS else
                  ' or '.join(f'{PORT_DIR}/{pattern}' for pattern in PORT_GLOBS))
        raise SystemExit(f'no TeensyROM serial port found ({looked}); '
                         'set TR_PORT, and note the extension image has no USB')
    return port


def configure(fd):
    """Put a serial fd in raw 115200 8N1 with non-blocking reads."""
    a = termios.tcgetattr(fd)
    a[0] = a[1] = a[3] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[4] = a[5] = termios.B115200
    a[6][termios.VMIN] = 0
    a[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)


class PosixPort:
    """A tty on macOS or Linux. The other half is winserial.WindowsPort: both read,
    write and close the same way, and Link uses whichever this platform has."""

    def __init__(self, name):
        """Raises OSError when `name` is not a serial port this can talk to."""
        self.name = name
        self.fd = os.open(name, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            configure(self.fd)
        except termios.error as problem:
            self.close()
            raise OSError(f'{name} is not a serial port: {problem}') from problem

    def read(self, n, timeout):
        """Up to `n` bytes as soon as any are waiting, or b'' when none arrive within
        `timeout` seconds. Raises OSError once the port has gone, which a tty whose
        device went away reads as either an error or the end of the file."""
        if not select.select([self.fd], [], [], timeout)[0]:
            return b''
        try:
            data = os.read(self.fd, n)
        except BlockingIOError:
            return b''
        if not data:
            raise OSError(f'{self.name} went away')
        return data

    def write(self, chunk, timeout):
        """How many of `chunk`'s bytes the port took: 0 when it has no room. Returns at
        once, so `timeout` goes unused; wr() does the waiting here."""
        try:
            return os.write(self.fd, chunk)
        except BlockingIOError:
            return 0

    def close(self):
        try:
            os.close(self.fd)
        except OSError:
            pass


def backslash_unencodable(stream):
    """Board output is decoded as latin1, and a redirected stdout on Windows is cp1252,
    which has no characters for 0x80-0x9F: one such byte from the board would end the
    script with a UnicodeEncodeError. Writes those as escapes instead."""
    if hasattr(stream, 'reconfigure'):
        stream.reconfigure(errors='backslashreplace')


if WINDOWS:
    backslash_unencodable(sys.stdout)


def echo(data, out):
    """Write what the board printed, and say how many bytes that was."""
    if data:
        out.write(data.decode('latin1', 'replace'))
        out.flush()
    return len(data)


def drive_number(text):
    """The drive a command-line argument names."""
    if text.isdigit() and int(text) in DRIVE_NAMES:
        return int(text)
    named = ', '.join(f'{n} the {name}' for n, name in DRIVE_NAMES.items())
    raise SystemExit(f'drive {text!r}: use {named}')


def image_in(seen):
    """The image named by a firmware-check reply at the end of `seen`."""
    for token, name in IMAGES.items():
        if seen.endswith(board_reply(token)):
            return name
    return None


class Link:
    def __init__(self, port=None, settle=0.4):
        """Raises OSError when `port` is not a serial port this can talk to."""
        self.port = canonical(port or find_port())
        self.serial = (winserial.WindowsPort if WINDOWS else PosixPort)(self.port)
        time.sleep(settle)

    def close(self):
        self.serial.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def rd(self, n, timeout=10):
        buf, end = b'', time.time() + timeout
        while len(buf) < n and time.time() < end:
            buf += self.serial.read(n - len(buf), 0.2)
        return buf

    def wr(self, data, stall=WRITE_STALL_LIMIT, total=WRITE_LIMIT_TOTAL):
        """Raises SystemExit when the board has taken nothing for `stall` seconds, or
        when the whole write has run `total` seconds. Both are needed: every partial
        write pushes `stall` out again, so it bounds a pause and not the transfer, and
        a board accepting a byte at a time never trips it."""
        view, off = memoryview(data), 0
        stall_by, done_by = time.time() + stall, time.time() + total
        while off < len(view):
            try:
                took = self.serial.write(view[off:off + 2048], stall)
            except TimeoutError:
                # The Windows port waits out `stall` inside the write, and one that timed
                # out cannot be sent again, so give up now. That wait also means `total`
                # can run over by up to `stall` there.
                took, stall_by = 0, 0
            if took:
                off += took
                stall_by = time.time() + stall
            elif time.time() >= stall_by:
                raise SystemExit(f'{self.port}: board stopped reading after '
                                 f'{off} of {len(view)} bytes')
            else:
                time.sleep(0.002)
            # `off < len(view)` matters: a transfer that lands on the last byte exactly
            # at the deadline delivered everything, and must return rather than raise.
            if off < len(view) and time.time() >= done_by:
                raise SystemExit(f'{self.port}: write did not finish within {total:g} s '
                                 f'({off} of {len(view)} bytes went)')

    def drain(self, secs=0.4):
        end = time.time() + secs
        while time.time() < end:
            self.serial.read(4096, 0.1)

    def stream(self, secs, out=sys.stdout):
        """Echo whatever the board prints. Returns True if the port dropped,
        which is what a reboot, or the jump into the extension image, looks like."""
        end = time.time() + secs
        while time.time() < end:
            try:
                chunk = self.serial.read(4096, 0.4)
            except OSError:
                return True
            echo(chunk, out)
        return False

    def raw(self, idle=0.3, timeout=5, total=READ_LIMIT_TOTAL):
        """Whatever the board sends next: waits `timeout` for the first byte,
        then until the port has been quiet for `idle` seconds, and never longer
        than `total` seconds in all. Stops early if the port drops, which is
        what a reset looks like from here.

        `total` is the only bound that holds. Every chunk that arrives pushes
        the idle deadline out again, so a board printing steadily with gaps
        under `idle` extends it for as long as it keeps printing -- and `out`
        grows for exactly as long. A caller with its own deadline should pass
        what is left of it rather than trust `timeout`."""
        out, deadline = b'', time.time() + timeout
        limit = time.time() + total
        while time.time() < min(deadline, limit):
            try:
                chunk = self.serial.read(4096, 0.05)
            except OSError:
                break
            if chunk:
                out, deadline = out + chunk, time.time() + idle
        return out

    def text(self, idle=0.3, timeout=5, total=READ_LIMIT_TOTAL):
        return self.raw(idle, timeout, total).decode('latin1', 'replace')

    def status(self, timeout=10):
        """Reads a 16-bit reply: (value, text). A failure carries its message."""
        reply = self.rd(REPLY_BYTES, timeout)
        if len(reply) < REPLY_BYTES:
            return None, ''
        value = from_board(reply)
        return value, (self.rd(200, 1.0).decode('latin1', 'replace').strip()
                       if value == FAIL else '')

    def ack(self, what, timeout=10):
        value, text = self.status(timeout)
        if value is None:
            raise SystemExit(f'{what}: no reply')
        if value == FAIL:
            raise SystemExit(f'{what}: FAIL - {text}')
        if value != ACK:
            raise SystemExit(f'{what}: unexpected 0x{value:04X}')

    def fwcheck(self, timeout=3):
        """'main', 'minimal', or None when nothing answered -- which is what the
        extension image looks like, since it runs with USB disabled. Reads past
        anything the board says unprompted, such as the line the main image
        prints as it loads an IO handler."""
        self.drain(0.3)
        self.wr(to_board(FW_CHECK))
        seen, image, end = b'', None, time.time() + timeout
        while time.time() < end and not image:
            seen += self.rd(1, READ_TICK)
            image = image_in(seen)
        if seen and not image:
            raise SystemExit(f'firmware check answered {seen!r}: not a TeensyROM')
        return image

    def await_image(self, deadline, out=sys.stdout):
        """The image name once the board answers a firmware check, echoing the
        boot output it prints meanwhile, or None if nothing answers by
        `deadline`. fwcheck() gives up on the first thing it does not
        recognise; a board still coming up has to be asked again."""
        seen, shown, asked = b'', 0, 0.0
        while time.time() < deadline:
            if time.time() - asked >= ASK_AGAIN_AFTER:
                self.wr(to_board(FW_CHECK))
                asked = time.time()
            seen += self.rd(1, READ_TICK)
            shown += echo(seen[shown:len(seen) - REPLY_BYTES], out)
            image = image_in(seen)
            if image:
                return image
        echo(seen[shown:], out)
        return None

    def version(self, timeout=5, total=READ_LIMIT_TOTAL):
        """The build banner. Both the main and the minimal image answer this.
        `total` caps the whole read of the banner: `timeout` alone does not,
        because a board that keeps printing keeps pushing it out."""
        self.drain(0.3)
        self.wr(to_board(VERSION_INFO))
        self.ack('version', timeout)
        return self.text(timeout=timeout, total=total).strip()

    def peek(self, addr, length):
        self.drain(0.3)
        self.wr(to_board(READ_C64_MEM) + to_board(addr) + to_board(length))
        value, text = self.status(6)
        if value is None:
            raise SystemExit('no reply -- DMA read is not compiled into this image, '
                             'or this is not the main image')
        if value != ACK:
            raise SystemExit(f'read of ${addr:04X} refused: 0x{value:04X} {text}')
        data = self.rd(length, 10)
        if len(data) != length:
            raise SystemExit(f'read of ${addr:04X}: got {len(data)} of {length} bytes')
        return data

    def poke(self, addr, data, drain=0.3):
        """`drain` is the quiet waited out first, as for pause()."""
        self.drain(drain)
        data = bytes(data)
        self.wr(to_board(WRITE_C64_MEM) + to_board(addr) + to_board(len(data)) + data)
        value, _ = self.status(6)
        return value == ACK

    def pause(self, on, drain=0.3):
        """Holds the C64 by /DMA, or lets it go. `drain` is the quiet waited out first:
        0 ends a hold as soon as it is asked for, dropping only what the board has
        already said."""
        self.drain(drain)
        self.serial.read(4096, 0)
        self.wr(to_board(C64_PAUSE_ON if on else C64_PAUSE_OFF))
        self.ack('pause' if on else 'resume', 5)

    def pause_for(self, seconds):
        """Holds the C64 for `seconds` and lets it go. The pause's reply is read once the hold
        is over, when it has long arrived, so a short hold costs one round trip, not two;
        whatever the board said after it is dropped before the resume, as pause() does."""
        self.serial.read(4096, 0)
        self.wr(to_board(C64_PAUSE_ON))
        try:
            time.sleep(seconds)
            self.ack('pause', 5)
            self.serial.read(4096, 0)
        finally:
            self.wr(to_board(C64_PAUSE_OFF))
        self.ack('resume', 5)

    def screen(self):
        return self.peek(SCREEN_RAM, SCREEN_BYTES)

    def key(self, code):
        """Puts one key in the C64 keyboard buffer, so the next GETIN returns it."""
        return self.poke(KEYBUF, [code]) and self.poke(KEYCOUNT, [1])

    def delete(self, remote):
        # GetFileStream refuses to overwrite, so a post starts with a delete.
        self.drain(0.6)
        self.wr(to_board(DELETE_FILE))
        # A refused board reads each byte of the path as a one-letter command: 'e'
        # resets its EEPROM.
        self.ack(f'delete {remote}')
        self.wr(bytes([DRIVE_SD]) + remote.encode() + b'\0')
        # A file that is not there yet fails here, and that is what a post wants.
        self.rd(2, 5)
        self.drain(0.6)

    def post(self, local, remote, log=print):
        """Writes `local` to `remote` on the SD card, over any file there. Returns the seconds
        the board took from the post command to its last acknowledge."""
        try:
            with open(local, 'rb') as source:
                data = source.read()
        except OSError as problem:
            raise SystemExit(f'cannot read {local}: {problem.strerror}')
        self.delete(remote)
        started = time.time()
        self.wr(to_board(POST_FILE))
        self.ack('post token')
        self.wr(to_board(len(data), 4) + to_board(sum(data) & 0xffff)
                + bytes([DRIVE_SD]) + remote.encode() + b'\0')
        self.ack('post header')
        self.wr(data)
        self.ack('post data', 180)
        took = time.time() - started
        log(f'pushed {remote} ({len(data)} bytes, {took:.1f}s)')
        return took

    def listdir(self, path='/', drive=DRIVE_SD, skip=0, take=LISTING_PAGE_SIZE):
        """One dict per entry, as the board's NDJSON listing gives them:
        {'type': 'dir', 'name': ...} or {'type': 'file', 'name': ..., 'size': ...}."""
        self.drain(0.6)
        self.wr(to_board(GET_DIR_NDJSON))
        self.ack('dir token', 5)
        self.wr(bytes([drive]) + to_board(skip) + to_board(take) + path.encode() + b'\0')
        self.ack(f'dir {path}', 10)
        start = self.rd(2, 10)
        if len(start) < 2 or from_board(start) != DIR_START:
            raise SystemExit(f'listing of {path} did not start: {start!r}')
        started = time.time()
        # total= is passed rather than left to raw()'s default so that the bound the read
        # ran under and the bound named below are the same value, not two copies of it.
        listing, marker, _ = self.raw(idle=0.5, timeout=30,
                                      total=READ_LIMIT_TOTAL).partition(board_reply(DIR_END))
        if not marker:
            # raw() returns what it has when either bound expires, so the two ends look
            # alike from here and only the clock tells them apart. Saying "the board went
            # quiet" about a board that was still printing sends the next reader after
            # the wrong fault.
            raise SystemExit(f'listing of {path} stopped before its end marker; '
                             + (f'the read hit its {READ_LIMIT_TOTAL:g} s cap with the '
                                'board still printing'
                                if time.time() - started >= READ_LIMIT_TOTAL
                                else 'the board went quiet part way through'))
        return [json.loads(line) for line in listing.split(b'\r\n') if line.strip()]

    def reset(self):
        """Reset the C64 back to the menu. From the minimal image this also
        returns the board to the main one, so the port drops and comes back
        under a different name. Answers with a line, not an Ack."""
        self.drain(0.4)
        self.wr(to_board(RESET_C64))
        return self.text().strip()

    def wait_for(self, phrase, timeout):
        """Waits until `phrase` is on the C64 screen, case-folded because which case a
        glyph carries is a property of the screen, and raises SystemExit with the screen
        if it never is. A read the board refuses -- the C64 is still coming out of reset
        -- counts as not yet."""
        deadline = time.time() + timeout
        rows = []
        while True:
            try:
                rows = screen_rows(self.screen())
            except SystemExit:
                rows = []
            if phrase.lower() in '\n'.join(rows).lower():
                return
            if time.time() >= deadline:
                shown = '\n'.join(f'{n:2d} |{r}|' for n, r in enumerate(rows) if r.strip())
                raise SystemExit(f'{phrase!r} never appeared on the C64 screen within '
                                 f'{timeout} s. What it showed:\n{shown or "(unreadable)"}')
            time.sleep(1)

    def remove_host(self):
        """Removes the installed extension host the way a user does, from the C64: reset
        to the menu, then F8 for Settings, 0 for Installed Extension, u, and y at the
        confirmation. There is no command for this over the wire, so the removal only
        ever runs when the C64 asked for it, and its messages are ones the C64 is
        waiting to read. Returns once the y is queued; what follows is the board's. A
        slot holding anything reboots it, with the outcome in the record the main image
        prints on the way back up. A blank slot does not, and the C64 says so."""
        # Every key waits for the screen that reads it, and goes in once: a key queued
        # before the menu is up is lost to the KERNAL clearing its buffer at startup, and
        # a second 'u' would answer the confirmation.
        self.reset()
        self.wait_for('F1 Teensy Mem', 20)
        self.key(F8)
        # No screen reads while Settings loads. Polling through it left the C64 at
        # BASIC's READY every time on the bench TR+, where 2 s without a read let it
        # come up.
        time.sleep(3)
        self.wait_for('Config/Info Page Index', 20)
        self.key(ord('0'))
        self.wait_for('Uninstall Extension Host', 10)
        self.key(PETSCII_U)
        self.wait_for('Uninstall?', 10)
        self.key(PETSCII_Y)

    def launch(self, path, drive=DRIVE_SD):
        self.drain(0.6)
        self.wr(to_board(LAUNCH_FILE))
        self.ack('launch token', 5)
        self.wr(bytes([drive]) + path.encode() + b'\0')
        self.ack('launch name', 5)


def candidates(wanted, known):
    """The ports to try after a reboot, best first: the one asked for while it
    is still there, then any node that has appeared beside it. With none asked
    for, whatever is there."""
    if not wanted:
        return ports()
    if present(wanted):
        return [wanted]
    return [p for p in ports(wanted) if p not in known]


def reconnect(timeout=60, interval=0.05, port=None, known=None):
    """Waits for a board to enumerate and returns a Link, or None. Use it after
    a reboot: the port vanishes and comes back, sometimes under a new name,
    because the USB serial number changes across some firmware changes. The port
    asked for -- `port`, else $TR_PORT -- is a preference here and not a pin:
    when it does not come back, a node that has appeared beside it is taken
    instead. `known` is neighbours() from before the reboot; the default samples
    it here, which is only right while the board is still away."""
    wanted = port or os.environ.get('TR_PORT')
    wanted = wanted and canonical(wanted)
    known = neighbours(wanted) if known is None else known
    end = time.time() + timeout
    while time.time() < end:
        for candidate in candidates(wanted, known):
            try:
                return Link(candidate)
            except OSError:
                pass
        time.sleep(interval)
    return None


# One TR+ in an original C64, one sample: the port was down 1.34s, and the main
# image gave its first clean firmware-check answer 5.37s after it came back.
BOOT_WINDOW = 20


def answering_board(deadline, port, known, boot_window=BOOT_WINDOW, out=sys.stdout):
    """A (Link, image) for a rebooted board, with image None when nothing
    answered within `boot_window`, or (None, None) when the port never came
    back. `port` is the node the board was last talking on, which reconnect()
    prefers, and `known` the nodes that were beside it before the reboot -- both
    sampled BEFORE whatever caused the reboot.

    The port can drop a second time as the main image renames its USB device, so
    a drop inside the boot window means going back for the name it came up
    under. Anything that reboots the board wants this rather than a bare
    reconnect(), which hands back a Link to the node about to disappear."""
    while time.time() < deadline:
        tr = reconnect(timeout=deadline - time.time(), port=port, known=known)
        if tr is None:
            return None, None
        print('--- boot output ---', file=out)
        try:
            return tr, tr.await_image(min(time.time() + boot_window, deadline), out)
        except OSError:
            port = tr.port
            tr.close()
    return None, None

