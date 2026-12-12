#!/usr/bin/env python3
"""Tests for tools/pdlog. They need no board.

A fake sysfs tree in a temporary folder and a pty pair take the place of
the board. No test opens a real serial or USB device.

Run: python3 tools/test_pdlog.py -v
"""

import io
import os
import pty
import subprocess
import sys
import tempfile
import termios
import threading
import time
import unittest
from importlib.machinery import SourceFileLoader
from importlib.util import module_from_spec, spec_from_loader

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))
PDLOG_PATH = os.path.join(HERE, "pdlog")


def load_pdlog():
    loader = SourceFileLoader("pdlog", PDLOG_PATH)
    spec = spec_from_loader("pdlog", loader)
    mod = module_from_spec(spec)
    loader.exec_module(mod)
    return mod


pdlog = load_pdlog()


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text + "\n")


class FakeSys:
    """A fake sysfs and /dev tree. The module constants point to it."""

    def __init__(self, root):
        self.root = root
        self.tty = os.path.join(root, "sys/class/tty")
        self.usb = os.path.join(root, "sys/bus/usb/devices")
        self.dev = os.path.join(root, "dev")
        for d in (self.tty, self.usb, self.dev):
            os.makedirs(d)
        self.saved = {}
        for name, value in (("SYSFS_TTY", self.tty), ("SYSFS_USB", self.usb),
                            ("DEV_DIR", self.dev)):
            self.saved[name] = getattr(pdlog, name)
            setattr(pdlog, name, value)

    def restore(self):
        for name, value in self.saved.items():
            setattr(pdlog, name, value)

    def add_usb(self, bus_name, vid, pid, product=None):
        """Add a USB device folder. Return its path."""
        d = os.path.join(self.root, "sys/devices/pci0/usb1", bus_name)
        write(os.path.join(d, "idVendor"), vid)
        write(os.path.join(d, "idProduct"), pid)
        if product is not None:
            write(os.path.join(d, "product"), product)
        os.symlink(d, os.path.join(self.usb, bus_name))
        return d

    def add_acm(self, tty_name, bus_name, vid, pid, product, target=None):
        """Add a CDC ACM tty with the real sysfs layout:
        <usbdev>/<usbdev>:1.0/tty/<tty>/device -> <usbdev>:1.0
        """
        usb_dir = self.add_usb(bus_name, vid, pid, product)
        intf = os.path.join(usb_dir, bus_name + ":1.0")
        write(os.path.join(intf, "bInterfaceClass"), "02")
        tty_dir = os.path.join(intf, "tty", tty_name)
        os.makedirs(tty_dir)
        os.symlink(intf, os.path.join(tty_dir, "device"))
        os.symlink(tty_dir, os.path.join(self.tty, tty_name))
        if target is not None:
            os.symlink(target, os.path.join(self.dev, tty_name))


class FakeBoard(threading.Thread):
    """Read one command line on the pty master and send a reply."""

    def __init__(self, master, reply, after=None, close=False, linger=0.5):
        super().__init__(daemon=True)
        self.master = master
        self.reply = reply
        self.after = after
        self.close = close
        self.linger = linger
        self.got = b""
        self.extra = b""
        self.stop = threading.Event()

    def _read(self, timeout):
        import select
        r, _, _ = select.select([self.master], [], [], timeout)
        if not r:
            return b""
        try:
            return os.read(self.master, 4096)
        except OSError:
            return b""

    def run(self):
        end = time.monotonic() + 10
        while (b"\n" not in self.got and time.monotonic() < end
               and not self.stop.is_set()):
            self.got += self._read(0.1)
        if b"\n" not in self.got:
            return
        for chunk in self.reply:
            os.write(self.master, chunk)
            time.sleep(0.02)
        if self.after:
            self.after()
        if self.close:
            os.close(self.master)
            return
        # Any byte that comes back now is an echo of the reply.
        end = time.monotonic() + self.linger
        while time.monotonic() < end and not self.stop.is_set():
            self.extra += self._read(0.05)


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.fs = FakeSys(self.tmp.name)
        self.master, self.slave = pty.openpty()
        self.slave_name = os.ttyname(self.slave)
        self.saved_times = (pdlog.IDLE_TIMEOUT, pdlog.BOOTLOADER_WAIT)
        self.saved_stdin = sys.stdin
        self.boards = []

    def tearDown(self):
        for b in self.boards:
            b.stop.set()
            if b.is_alive():
                b.join(5)
        pdlog.IDLE_TIMEOUT, pdlog.BOOTLOADER_WAIT = self.saved_times
        sys.stdin = self.saved_stdin
        self.fs.restore()
        for fd in (self.master, self.slave):
            try:
                os.close(fd)
            except OSError:
                pass
        self.tmp.cleanup()

    def add_board(self, product="PD-Detect"):
        self.fs.add_acm("ttyACM0", "1-2", "1209", "d035", product, target=self.slave_name)

    def run_main(self, argv, board=None):
        out = io.StringIO()
        if board:
            self.boards.append(board)
            board.start()
        code = pdlog.main(argv, out=out)
        if board:
            board.join(5)
        return code, out.getvalue()


class TestFindPort(Base):
    def test_no_board(self):
        err = io.StringIO()
        saved = sys.stderr
        sys.stderr = err
        try:
            code = pdlog.main([], out=io.StringIO())
        finally:
            sys.stderr = saved
        self.assertEqual(code, 1)
        self.assertIn("no board found", err.getvalue())

    def test_board_found(self):
        self.add_board()
        path, product = pdlog.find_port()
        self.assertEqual(path, os.path.join(self.fs.dev, "ttyACM0"))
        self.assertEqual(product, "PD-Detect")

    def test_bringup_product_found(self):
        self.add_board("PD-Detect bringup")
        self.assertEqual(pdlog.find_port()[1], "PD-Detect bringup")

    def test_other_devices_ignored(self):
        self.fs.add_acm("ttyACM0", "1-2", "1209", "d035", "Other ch32fun device")
        self.fs.add_acm("ttyACM1", "1-3", "1209", "d036", "PD-Detect")
        self.fs.add_acm("ttyACM2", "1-4", "1a86", "d035", "PD-Detect")
        self.fs.add_acm("ttyACM3", "1-5", "1209", "d035", None)
        self.assertEqual(pdlog.find_boards(), [])
        with self.assertRaises(pdlog.PdlogError):
            pdlog.find_port()

    def test_ttyusb_in_sysfs_ignored(self):
        # A ttyUSB entry with the board IDs is never a match.
        self.fs.add_acm("ttyUSB0", "1-6", "1209", "d035", "PD-Detect")
        self.assertEqual(pdlog.find_boards(), [])

    def test_two_boards_refused(self):
        self.add_board()
        self.fs.add_acm("ttyACM1", "1-3", "1209", "d035", "PD-Detect")
        with self.assertRaisesRegex(pdlog.PdlogError, "more than one board"):
            pdlog.find_port()

    def test_ttyusb_path_refused(self):
        fake_usb = os.path.join(self.tmp.name, "ttyUSB0")
        write(fake_usb, "")
        with self.assertRaisesRegex(pdlog.PdlogError, "ttyUSB"):
            pdlog.check_port_path(fake_usb)
        link = os.path.join(self.fs.dev, "ttyACM9")
        os.symlink(fake_usb, link)
        with self.assertRaisesRegex(pdlog.PdlogError, "ttyUSB"):
            pdlog.check_port_path(link)
        with self.assertRaisesRegex(pdlog.PdlogError, "ttyUSB"):
            pdlog.open_port(link)

    def test_non_acm_path_refused(self):
        with self.assertRaisesRegex(pdlog.PdlogError, "not a ttyACM"):
            pdlog.check_port_path(self.slave_name)


class TestCommands(Base):
    def test_dump(self):
        self.add_board()
        board = FakeBoard(self.master, [b"REC 1\r\n", b"PDO 1 FIXED 5.00V 3.00A raw=0x0001912C\r\nEN",
                                        b"D 1 1 118\r\n", b"after end\r\n"])
        code, out = self.run_main([], board)
        self.assertEqual(code, 0)
        self.assertEqual(board.got, b"dump\n")
        self.assertEqual(out.splitlines(),
                         ["REC 1", "PDO 1 FIXED 5.00V 3.00A raw=0x0001912C", "END 1 1 118"])
        self.assertEqual(board.extra, b"", "the host echoed data back to the board")

    def test_raw_mode(self):
        self.add_board()
        board = FakeBoard(self.master, [b"END\n"])
        self.run_main([], board)
        iflag, oflag, cflag, lflag = termios.tcgetattr(self.slave)[:4]
        for flag in (termios.ECHO, termios.ICANON, termios.ISIG, termios.IEXTEN):
            self.assertFalse(lflag & flag)
        self.assertFalse(oflag & termios.OPOST)
        self.assertFalse(iflag & (termios.ICRNL | termios.IXON))
        self.assertEqual(cflag & termios.CSIZE, termios.CS8)

    def test_info(self):
        self.add_board()
        board = FakeBoard(self.master, [b"INFO version 1\r\nEND\r\n"])
        code, out = self.run_main(["info"], board)
        self.assertEqual((code, board.got), (0, b"info\n"))

    def test_no_end_times_out(self):
        pdlog.IDLE_TIMEOUT = 0.5
        self.add_board("PD-Detect bringup")
        board = FakeBoard(self.master, [b"BRINGUP 0.1 Dec 11 2026\r\n"])
        t = time.monotonic()
        code, out = self.run_main(["--cmd", "v"], board)
        self.assertEqual(code, 1)
        self.assertEqual(board.got, b"v\n")
        self.assertEqual(out.splitlines(), ["BRINGUP 0.1 Dec 11 2026"])
        self.assertLess(time.monotonic() - t, 3)

    def test_cmd_with_end(self):
        self.add_board("PD-Detect bringup")
        board = FakeBoard(self.master, [b"BRINGUP 0.1 Dec 11 2026\r\nEND\r\n"])
        code, out = self.run_main(["--cmd", "v"], board)
        self.assertEqual(code, 0)

    def test_end_word_only(self):
        # "ENDING" and "XEND" are not the END line.
        reader = pdlog.LineReader(io.StringIO())
        self.assertFalse(reader.feed(b"ENDING 1\nXEND\n"))
        self.assertTrue(reader.feed(b"END\n"))

    def test_erase_no(self):
        self.add_board()
        sys.stdin = io.StringIO("no\n")
        opened = []
        saved = pdlog.open_port
        pdlog.open_port = lambda p: opened.append(p)
        try:
            code = pdlog.main(["erase"], out=io.StringIO())
        finally:
            pdlog.open_port = saved
        self.assertEqual(code, 1)
        self.assertEqual(opened, [])

    def test_erase_eof(self):
        self.add_board()
        sys.stdin = io.StringIO("")
        board = FakeBoard(self.master, [b"END\n"])
        self.boards.append(board)
        board.start()
        code = pdlog.main(["erase"], out=io.StringIO())
        self.assertEqual(code, 1)
        time.sleep(0.3)
        self.assertEqual(board.got, b"")

    def test_erase_yes(self):
        self.add_board()
        sys.stdin = io.StringIO("yes\n")
        board = FakeBoard(self.master, [b"ERASED 120\r\nEND 0 0 120\r\n"])
        code, out = self.run_main(["erase"], board)
        self.assertEqual((code, board.got), (0, b"erase all records\n"))

    def test_cmd_protected(self):
        for text in ("erase all records", "bootloader"):
            with self.assertRaises(SystemExit):
                pdlog.main(["--cmd", text], out=io.StringIO())

    def test_yes_only_for_bootloader(self):
        with self.assertRaises(SystemExit):
            pdlog.main(["erase", "--yes"], out=io.StringIO())

    def test_board_leaves_before_end(self):
        self.add_board()
        board = FakeBoard(self.master, [b"REC 1\n"], close=True)
        code, out = self.run_main([], board)
        self.assertEqual(code, 1)
        self.master = -1


class TestBootloader(Base):
    def test_bootloader_appears(self):
        self.add_board()
        board = FakeBoard(self.master, [b"BOOTLOADER\r\n"],
                          after=lambda: self.fs.add_usb("1-7", "4348", "55e0"),
                          close=True)
        code, out = self.run_main(["bootloader", "--yes"], board)
        self.master = -1
        self.assertEqual(code, 0)
        self.assertEqual(board.got, b"bootloader\n")
        self.assertIn("BOOTLOADER", out.splitlines())
        self.assertIn("BOOTLOADER FOUND 1-7 4348:55e0", out)

    def test_bootloader_1a86(self):
        self.add_board()
        sys.stdin = io.StringIO("yes\n")
        board = FakeBoard(self.master, [b"BOOTLOADER\n"],
                          after=lambda: self.fs.add_usb("1-8", "1a86", "55e0"))
        code, out = self.run_main(["bootloader"], board)
        self.assertEqual(code, 0)

    def test_bootloader_does_not_appear(self):
        pdlog.BOOTLOADER_WAIT = 1.0
        self.add_board()
        board = FakeBoard(self.master, [b"BOOTLOADER\n"], close=True)
        code, out = self.run_main(["bootloader", "--yes"], board)
        self.master = -1
        self.assertEqual(code, 1)

    def test_bootloader_no(self):
        self.add_board()
        sys.stdin = io.StringIO("n\n")
        board = FakeBoard(self.master, [b"BOOTLOADER\n"])
        self.boards.append(board)
        board.start()
        code = pdlog.main(["bootloader"], out=io.StringIO())
        time.sleep(0.3)
        self.assertEqual((code, board.got), (1, b""))

    def test_bootloader_already_present(self):
        self.add_board()
        self.fs.add_usb("1-9", "1a86", "55e0")
        code = pdlog.main(["bootloader", "--yes"], out=io.StringIO())
        self.assertEqual(code, 1)


AUDIT_RUNNER = r"""
import os, runpy, sys
opened = []
def hook(event, args):
    if event == "open" and args and isinstance(args[0], (str, bytes)):
        opened.append(os.fsdecode(args[0]))
sys.addaudithook(hook)
sys.argv = ["pdlog"]
code = 0
try:
    runpy.run_path(sys.argv_path, run_name="__main__")
except SystemExit as e:
    code = e.code
sys.stderr.write("EXIT %s\n" % code)
for p in opened:
    sys.stderr.write("OPEN %s\n" % p)
"""


class TestRealSystemNoBoard(unittest.TestCase):
    """S2 verify 1 on this computer: no board, exit code 1, no tty opened.

    The test reads only sysfs. It is skipped if a board is connected.
    """

    def test_no_board_opens_no_tty(self):
        if pdlog.find_boards():
            self.skipTest("a board is connected")
        code = "import sys; sys.argv_path = %r\n" % PDLOG_PATH + AUDIT_RUNNER
        r = subprocess.run([sys.executable, "-B", "-c", code],
                           capture_output=True, text=True, timeout=20)
        lines = r.stderr.splitlines()
        self.assertIn("EXIT 1", lines)
        self.assertTrue(any("no board found" in l for l in lines))
        opened = [l[5:] for l in lines if l.startswith("OPEN ")]
        self.assertFalse([p for p in opened if p.startswith("/dev/")], opened)
        self.assertFalse([p for p in opened if "ttyUSB" in p], opened)


if __name__ == "__main__":
    unittest.main()
