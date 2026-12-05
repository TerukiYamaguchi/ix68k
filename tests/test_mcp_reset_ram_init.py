#!/usr/bin/env python3
"""MCP reset ツールの RAM 初期化指定（Issue #12）の契約テスト。

エミュレータの代わりに、送られた RESET を記録して応答を返す偽の _send_command を使う。"""

import importlib.util
import sys
import types
import unittest
from importlib.machinery import SourceFileLoader
from pathlib import Path
from unittest.mock import patch


_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(_ROOT / "tools-host" / "mcp"))


def _install_fastmcp_stub():
    if "mcp.server.fastmcp" in sys.modules:
        return
    mcp = types.ModuleType("mcp")
    server = types.ModuleType("mcp.server")
    fastmcp = types.ModuleType("mcp.server.fastmcp")

    class FastMCP:
        def __init__(self, _name):
            pass

        @staticmethod
        def tool():
            return lambda function: function

    fastmcp.FastMCP = FastMCP
    fastmcp.Image = object
    sys.modules.update({"mcp": mcp, "mcp.server": server, "mcp.server.fastmcp": fastmcp})


def _load_server():
    _install_fastmcp_stub()
    path = _ROOT / "tools-host" / "mcp" / "ix68k_mcp_server.py"
    loader = SourceFileLoader("ix68k_mcp_reset_ram_init_test", str(path))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


_server = _load_server()

RANDOM_REPLY = ("OK RAM_INIT=random SEED=0x0123456789ABCDEF RANGE=000000-BFFFFF "
                "ALGO=splitmix64/1")


class ResetRamInitTest(unittest.TestCase):
    def setUp(self):
        self.commands = []
        self.reply = "OK"
        _server._auto_text_reset_state()
        patcher = patch.object(_server, "_send_command", self.send)
        patcher.start()
        self.addCleanup(patcher.stop)

    def send(self, command, timeout=10.0, body=b""):
        self.commands.append(command)
        return self.reply, b""

    def test_default_sends_plain_reset(self):
        self.assertEqual(_server.reset(), "リセットしました")
        self.assertEqual(self.commands, ["RESET"])

    def test_wire_format(self):
        cases = [
            ({"ram_init": "zero"}, "RESET RAM=ZERO"),
            ({"ram_init": "OFF"}, "RESET RAM=OFF"),
            ({"force_fd0": True, "ram_init": "random"}, "RESET FD0 RAM=RANDOM"),
            ({"ram_init": "random", "ram_seed": 0x10}, "RESET RAM=RANDOM SEED=0x0000000000000010"),
            ({"ram_init": "random", "ram_seed": (1 << 64) - 1},
             "RESET RAM=RANDOM SEED=0xFFFFFFFFFFFFFFFF"),
        ]
        for kwargs, expected in cases:
            with self.subTest(kwargs=kwargs):
                self.commands.clear()
                _server.reset(**kwargs)
                self.assertEqual(self.commands, [expected])

    def test_reply_reports_seed(self):
        self.reply = RANDOM_REPLY
        message = _server.reset(ram_init="random")
        self.assertIn("SEED=0x0123456789ABCDEF", message)
        self.assertIn("ALGO=splitmix64/1", message)
        self.reply = "OK RAM_INIT=zero RANGE=000000-BFFFFF"
        self.assertIn("zero", _server.reset(ram_init="zero"))

    def test_invalid_arguments_are_rejected_before_sending(self):
        bad = [
            {"ram_init": "ones"},
            {"ram_seed": 1},
            {"ram_init": "zero", "ram_seed": 1},
            {"ram_init": "random", "ram_seed": -1},
            {"ram_init": "random", "ram_seed": 1 << 64},
            {"ram_init": "random", "ram_seed": True},
        ]
        for kwargs in bad:
            with self.subTest(kwargs=kwargs):
                with self.assertRaises(ValueError):
                    _server.reset(**kwargs)
        self.assertEqual(self.commands, [])

    def test_error_reply_raises(self):
        self.reply = "ERR BADARG SEED= requires RAM=RANDOM"
        with self.assertRaises(RuntimeError):
            _server.reset(ram_init="zero")


if __name__ == "__main__":
    unittest.main()
