import signal
import socket
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import helpers
from cz8pc4 import Printer
import x68print

IDLE = 5.0
STEPS = 200


class Clock:
    now = 0.0

    def __call__(self):
        return self.now


class Serve(unittest.TestCase):
    def setUp(self):
        self.jobs, self.warnings, self.clock = [], [], Clock()
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.addCleanup(self.listener.close)
        self.printer = Printer(warn=self.warnings.append)
        self.received = 0
        feed = self.printer.feed

        def counting_feed(data):
            self.received += len(data)
            feed(data)
        self.printer.feed = counting_feed
        self.server = x68print.Server(self.printer, self.jobs.append, IDLE, self.listener,
                                      self.clock)
        self.sent = 0
        self.client = None

    def step_until(self, predicate):
        for _ in range(STEPS):
            if predicate():
                return
            self.server.step(0.05)
        self.fail("state not reached")

    def connect(self):
        self.client = socket.create_connection(self.listener.getsockname())
        self.addCleanup(self.client.close)
        self.step_until(lambda: self.server.connection)

    def send(self, data):
        self.client.sendall(data)
        self.sent += len(data)
        self.step_until(lambda: self.received == self.sent)

    def idle(self):
        self.clock.now += IDLE
        self.server.step(0)

    def close(self):
        self.client.close()
        self.step_until(lambda: self.server.connection is None)

    def texts(self):
        return ["".join(item.char for page in job for item, _ in page) for job in self.jobs]

    def test_idle_ends_job_and_keeps_connection(self):
        self.connect()
        self.send(b"A")
        self.idle()
        self.send(b"B")
        self.idle()
        self.assertEqual(self.texts(), ["A", "B"])

    def test_data_after_idle_starts_new_job(self):
        self.connect()
        self.send(b"A")
        self.clock.now += IDLE
        self.send(b"B")
        self.close()
        self.assertEqual(self.texts(), ["A", "B"])

    def test_disconnect_ends_job_once(self):
        self.connect()
        self.send(b"A")
        self.close()
        self.idle()
        self.assertEqual(self.texts(), ["A"])

    def test_partial_command_survives_idle(self):
        self.connect()
        self.send(b"A\x1bJ\x00\x01\xff")
        self.idle()
        self.send(b"\xff\xffB")
        self.close()
        self.assertEqual(self.texts(), ["A", "B"])
        self.assertEqual(self.warnings, [])

    def test_partial_command_is_dropped_on_disconnect(self):
        self.connect()
        self.send(b"A\x1bM\x00\x01\xff")
        self.idle()
        self.close()
        self.connect()
        self.send(b"B")
        self.close()
        self.assertEqual(self.texts(), ["A", "B"])
        self.assertEqual(len(self.warnings), 1)

    def test_kanji_across_idle(self):
        self.connect()
        self.send(b"\x1bK$")
        self.idle()
        self.assertEqual(self.jobs, [])
        self.send(b"\"\x1bHA")
        self.close()
        self.assertEqual(self.texts(), ["あA"])

    def test_kanji_mode_survives_reconnect(self):
        self.connect()
        self.send(b"\x1bK$")
        self.idle()
        self.close()
        self.connect()
        self.send(b"$\"\x1bHA")
        self.close()
        self.assertEqual(self.texts(), ["あA"])
        self.assertEqual(len(self.warnings), 1)

    def test_empty_job(self):
        self.connect()
        self.send(b"\x1bc1")
        self.close()
        self.assertEqual(self.jobs, [])

    def test_ctrl_c_while_rendering_keeps_job(self):
        def step(server, timeout=0):
            server.printer.feed(b"A")
            server.finish_job()

        def render(pages):
            signal.raise_signal(signal.SIGINT)
            return b"%PDF"

        previous = signal.getsignal(signal.SIGINT)
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(x68print.Server, "step", step), \
                mock.patch.object(x68print, "_make_renderer", lambda args: render), \
                mock.patch("sys.stdout"), mock.patch("sys.stderr"):
            x68print.main(["serve", "--port", "0", "--dir", directory])
            written = [p.read_bytes() for p in Path(directory).iterdir()]
        self.assertEqual(written, [b"%PDF"])
        self.assertIs(signal.getsignal(signal.SIGINT), previous)

    def test_ctrl_c_writes_job_without_overwriting(self):
        def step(server, timeout=0):
            server.printer.feed(b"A\x1bJ")
            signal.raise_signal(signal.SIGINT)

        documents = lambda pages: b"%PDF"
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(x68print.Server, "step", step), \
                mock.patch.object(x68print, "_make_renderer", lambda args: documents), \
                mock.patch.object(x68print.time, "strftime", lambda fmt: "print-x"), \
                mock.patch("sys.stdout"), mock.patch("sys.stderr"):
            for _ in range(2):
                x68print.main(["serve", "--port", "0", "--dir", directory])
            names = sorted(p.name for p in Path(directory).iterdir())
        self.assertEqual(names, ["print-x-2.pdf", "print-x.pdf"])


class Fonts(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(x68print.parse_font("a.ttc:2"), ("a.ttc", 2))
        self.assertEqual(x68print.parse_font(r"C:\f\a.ttc"), (r"C:\f\a.ttc", 0))

    def test_one_font_is_used_for_both(self):
        with mock.patch("sys.stderr"):
            got = x68print.select_fonts(None, None, ([("/none", 0)], [(__file__, 0)]))
        self.assertEqual(got, ((__file__, 0), (__file__, 0)))

    def test_no_font(self):
        with self.assertRaises(FileNotFoundError):
            x68print.select_fonts(None, None, ([("/none", 0)], [("/none", 0)]))


if __name__ == "__main__":
    unittest.main()
