#!/usr/bin/env python3
"""diag_log(kind="fline") が送る DIAG FLINE コマンドと、exclude の送信前検証の契約テスト。"""

import unittest
from unittest.mock import patch

from test_mcp_text_events import _server


class DiagFlineTest(unittest.TestCase):
    def setUp(self):
        self.sent = []

    def _send(self, cmd, timeout=10.0, body=b""):
        self.sent.append(cmd)
        return "OK", b""

    def call(self, **kwargs):
        with patch.object(_server, "_send_command", self._send):
            return _server.diag_log(**kwargs)

    def test_on_off(self):
        self.call(kind="fline")
        self.call(kind="FLINE", enable=False)
        self.assertEqual(self.sent, ["DIAG FLINE ON", "DIAG FLINE OFF"])

    def test_exclude(self):
        self.call(kind="fline", exclude="FFFF,ff09")
        self.assertEqual(self.sent, ["DIAG FLINE ON EXCLUDE=FFFF,ff09"])

    def test_exclude_max(self):
        items = ",".join(f"{i:04X}" for i in range(8))
        self.call(kind="fline", exclude=items)
        self.assertEqual(self.sent, [f"DIAG FLINE ON EXCLUDE={items}"])

    def test_invalid_exclude_is_not_sent(self):
        bad = [
            "FFFF,",
            ",FFFF",
            "FFF",
            "FFFFF",
            "FFFG",
            "FFFF FF09",
            "FFFF\nDBG CONT",
            ",".join(f"{i:04X}" for i in range(9)),
        ]
        for exclude in bad:
            with self.subTest(exclude=exclude):
                with self.assertRaises(ValueError):
                    self.call(kind="fline", exclude=exclude)
        self.assertEqual(self.sent, [])

    def test_exclude_only_for_fline_on(self):
        with self.assertRaises(ValueError):
            self.call(kind="fline", enable=False, exclude="FFFF")
        with self.assertRaises(ValueError):
            self.call(kind="pcring", exclude="FFFF")
        self.assertEqual(self.sent, [])

    def test_error_reply_raises(self):
        with patch.object(_server, "_send_command", lambda cmd, timeout=10.0, body=b"": ("ERR BADARG x", b"")):
            with self.assertRaises(RuntimeError):
                _server.diag_log(kind="fline")


if __name__ == "__main__":
    unittest.main()
