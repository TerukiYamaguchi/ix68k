#!/usr/bin/env python3
"""hostdrv() が HOSTDRV STATUS の応答をドライブ名とホストディレクトリに分ける契約テスト。"""

import unittest
from unittest.mock import patch

from test_mcp_text_events import _server


def _reply(status):
    """HOSTDRV STATUS に status を返す _send_command の代わり。"""

    def send(cmd, timeout=10.0, body=b""):
        assert cmd == "HOSTDRV STATUS"
        return status, b""

    return send


class HostdrvTest(unittest.TestCase):
    def run_hostdrv(self, status):
        with patch.object(_server, "_send_command", _reply(status)):
            return _server.hostdrv()

    def test_drive_and_dir_with_space(self):
        self.assertEqual(self.run_hostdrv("OK G: /tmp/host dir"), "drive=G:, host_dir=/tmp/host dir")

    def test_not_notified(self):
        result = self.run_hostdrv("OK NONE /tmp/work")
        self.assertIn("drive=未通知", result)
        self.assertIn("host_dir=/tmp/work", result)

    def test_not_configured(self):
        self.assertIn("host_dir=未設定", self.run_hostdrv("OK NONE"))

    def test_error_reply_raises(self):
        with self.assertRaises(RuntimeError):
            self.run_hostdrv("ERR BADARG unknown command")


if __name__ == "__main__":
    unittest.main()
