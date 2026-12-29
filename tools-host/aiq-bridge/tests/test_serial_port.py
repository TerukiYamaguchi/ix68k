import ctypes
import os
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import serial_port

POSIX = os.name == "posix"
if POSIX:
    import termios


@unittest.skipUnless(POSIX, "termios が必要")
class PosixPortTest(unittest.TestCase):
    def setUp(self):
        self.master, slave = os.openpty()
        self.path = os.ttyname(slave)
        self.addCleanup(os.close, slave)
        self.addCleanup(os.close, self.master)

    def open(self, baud=None):
        port = serial_port.PosixPort(self.path, baud)
        self.addCleanup(port.close)
        return port

    def test_read_and_write(self):
        port = self.open()
        self.assertEqual(port.read(0.01), b"")
        os.write(self.master, b"ASK x\r")
        self.assertEqual(port.read(1.0), b"ASK x\r")
        port.write(b"END\r\n")
        self.assertEqual(os.read(self.master, 64), b"END\r\n")

    def test_write_continues_after_partial_write(self):
        port = self.open()
        with mock.patch("os.write", side_effect=[2, 3]) as write:
            port.write(b"abcde")
        self.assertEqual([call.args[1] for call in write.call_args_list], [b"abcde", b"cde"])

    def test_write_gives_up_when_port_stays_blocked(self):
        port = self.open()
        with mock.patch("select.select", return_value=([], [], [])), mock.patch("os.write") as write, \
                self.assertRaises(OSError):
            port.write(b"abc")
        write.assert_not_called()

    def test_write_deadline_covers_the_whole_data(self):
        port = self.open()
        clock = iter(range(0, 100, 4))  # 呼ぶたびに 4 秒進む
        with mock.patch("time.monotonic", lambda: next(clock)), \
                mock.patch("select.select", return_value=([], [port.fd], [])), \
                mock.patch("os.write", side_effect=BlockingIOError) as write, self.assertRaises(OSError):
            port.write(b"abc")
        self.assertEqual(write.call_count, 2)  # 期限内は再試行し、期限を過ぎたら諦める
        self.assertTrue(os.get_blocking(port.fd))

    def test_without_baud_keeps_speed(self):
        before = termios.tcgetattr(os.open(self.path, os.O_RDWR | os.O_NOCTTY))[4:6]
        port = self.open()
        self.assertEqual(termios.tcgetattr(port.fd)[4:6], before)

    def test_baud_sets_line_conditions(self):
        port = self.open(19200)
        iflag, _, cflag, _, ispeed, ospeed, _ = termios.tcgetattr(port.fd)
        self.assertEqual((ispeed, ospeed), (termios.B19200, termios.B19200))
        self.assertTrue(iflag & termios.IXON)
        self.assertTrue(cflag & termios.CLOCAL)
        self.assertEqual(cflag & termios.CSIZE, termios.CS8)
        self.assertFalse(cflag & (termios.PARENB | termios.CSTOPB))

    def test_missing_device_stops_at_startup(self):
        with self.assertRaises(SystemExit):
            serial_port.PosixPort("/nonexistent", None)


class FakeKernel32:
    def __init__(self, incoming=b"", fail=None):
        self.incoming, self.fail = incoming, fail
        self.written, self.opened, self.dcb, self.timeouts, self.closed = b"", None, None, None, False

    def CreateFileW(self, name, *_):
        self.opened = name
        return serial_port.INVALID_HANDLE_VALUE if self.fail == "open" else 7

    def GetCommState(self, _handle, _dcb):
        return 1

    def SetCommState(self, _handle, pointer):
        self.dcb = pointer._obj
        return 0 if self.fail == "state" else 1

    def SetCommTimeouts(self, _handle, pointer):
        self.timeouts = pointer._obj
        return 1

    def ReadFile(self, _handle, buffer, size, count, _overlapped):
        data, self.incoming = self.incoming[:size], self.incoming[size:]
        ctypes.memmove(buffer, data, len(data))
        count._obj.value = len(data)
        return 0 if self.fail == "read" else 1

    def WriteFile(self, _handle, data, size, count, _overlapped):
        chunk = bytes(data[:size])[:3]  # 一部だけ書ける場合
        self.written += chunk
        count._obj.value = len(chunk)
        if self.fail == "stall":  # 期限切れ: 成功で戻るが 1 バイトも送れない
            count._obj.value = 0
        return 0 if self.fail == "write" else 1

    def CloseHandle(self, _handle):
        self.closed = True
        return 1


class WindowsPortTest(unittest.TestCase):
    def open(self, kernel32, baud=None, name="COM3"):
        return serial_port.WindowsPort(name, baud, kernel32)

    def test_structure_sizes_match_win32(self):
        self.assertEqual(ctypes.sizeof(serial_port.DCB), 28)
        self.assertEqual(ctypes.sizeof(serial_port.COMMTIMEOUTS), 20)

    def test_open_configures_line(self):
        kernel32 = FakeKernel32()
        self.open(kernel32, name="COM12")
        self.assertEqual(kernel32.opened, "\\\\.\\COM12")
        dcb = kernel32.dcb
        self.assertEqual((dcb.BaudRate, dcb.ByteSize, dcb.Parity, dcb.StopBits), (9600, 8, 0, 0))
        # fBinary, fDtrControl=ENABLE, fOutX, fRtsControl=ENABLE
        self.assertEqual(dcb.flags, 0x1111)
        self.assertEqual((dcb.XonChar, dcb.XoffChar), (0x11, 0x13))
        self.assertEqual(kernel32.timeouts.ReadIntervalTimeout, 0xFFFFFFFF)
        self.assertEqual(kernel32.timeouts.ReadTotalTimeoutMultiplier, 0xFFFFFFFF)

    def test_baud_option(self):
        kernel32 = FakeKernel32()
        self.open(kernel32, 19200)
        self.assertEqual(kernel32.dcb.BaudRate, 19200)

    def test_read_and_write(self):
        kernel32 = FakeKernel32(b"ASK x\r")
        port = self.open(kernel32)
        self.assertEqual(port.read(1.0), b"ASK x\r")
        self.assertEqual(port.read(1.0), b"")
        port.write(b"END\r\n")
        self.assertEqual(kernel32.written, b"END\r\n")
        port.close()
        self.assertTrue(kernel32.closed)

    def test_failures(self):
        for fail in ("open", "state"):
            with self.subTest(fail=fail), self.assertRaises(SystemExit):
                self.open(FakeKernel32(fail=fail))
        with self.assertRaises(OSError):
            self.open(FakeKernel32(fail="read")).read(1.0)
        for fail in ("write", "stall"):
            with self.subTest(fail=fail), self.assertRaises(OSError):
                self.open(FakeKernel32(fail=fail)).write(b"abc")

    def test_write_has_deadline(self):
        kernel32 = FakeKernel32()
        self.open(kernel32, 75)
        timeouts = kernel32.timeouts
        self.assertEqual(timeouts.WriteTotalTimeoutConstant, 10000)
        self.assertEqual(timeouts.WriteTotalTimeoutMultiplier, 134)  # 75 bps で 1 バイト 133.4 ms


class OpenPortTest(unittest.TestCase):
    def test_selects_by_platform(self):
        for platform, name in (("win32", "WindowsPort"), ("darwin", "PosixPort"), ("linux", "PosixPort")):
            with self.subTest(platform=platform), mock.patch("sys.platform", platform), \
                    mock.patch.object(serial_port, name) as port:
                serial_port.open_port("p", 9600)
                port.assert_called_once_with("p", 9600)


if __name__ == "__main__":
    unittest.main()
