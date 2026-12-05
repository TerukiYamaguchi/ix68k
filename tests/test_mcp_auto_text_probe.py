#!/usr/bin/env python3
"""HIOCS.X / IOCS.X の出力採取点の自動有効化の契約テスト。

エミュレータの代わりに、メモリと TEXT PROBE の状態を持つ偽の _send_command を使う。"""

import importlib.util
import sys
import tempfile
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
    loader = SourceFileLoader("ix68k_mcp_auto_text_probe_test", str(path))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


_server = _load_server()

DOS_PUTCHAR_ENTRY = 0x1808
ORIGINAL_HANDLER = 0x8888
HIOCS_HOOK = bytes.fromhex("207a24e40c100001")
HIOCS_BODY = bytes.fromhex("1038099066260cb8")
HIOCS_BODY_BRA = bytes.fromhex("6000ff5466260cb8")
IOCSX_HOOK = bytes.fromhex("207a05280c100001")
IOCSX_BODY = bytes.fromhex("41ed09901010662e")

# NetBSD（auto = true の pc 形式 profile）。make_text_profile.py が出力する形に合わせる。
NETBSD_PROFILE = """\
[target]
sha256 = "{sha}"
auto = true

[[probe]]
pc = 0x8b42
action = "char"
value = "s+4"
size = 1
source = "console.netbsd"
name = "iteputchar"
encoding = "raw"
space = "supervisor"
signature = "2f0e2c4f48e7303c"

[[probe]]
pc = 0x1b5834
action = "string"
value = "s+0"
size = 256
source = "pty.netbsd"
name = "ttwrite_b_to_q"
encoding = "raw"
space = "supervisor"
signature = "22029280d36d017c"
length = "s+4-d0"
when_ptr = "s+8"
when_off = 0x104
when_eq = 0x1b8b2a
when_eq_signature = "2f0e2c4f2f0a2f02"
""".format(sha="0" * 64)
NETBSD_MEMORY = {
    0x8B42: bytes.fromhex("2f0e2c4f48e7303c"),
    0x1B5834: bytes.fromhex("22029280d36d017c"),
    0x1B8B2A: bytes.fromhex("2f0e2c4f2f0a2f02"),
}


class FakeEmulator:
    """MEM PEEK・CONFIG GET・TEXT PROBE だけを返す。"""

    def __init__(self, auto_option="OK TEXT_AUTO_PROBE=1"):
        self.auto_option = auto_option
        self.memory = {}
        self.probe_defs = []
        self.enabled = False
        self.commands = []
        self.set_vector(ORIGINAL_HANDLER)

    def set_vector(self, address):
        self.memory[DOS_PUTCHAR_ENTRY] = address.to_bytes(4, "big")

    def install(self, hook_address, hook, body_address, body):
        self.set_vector(hook_address)
        self.memory[hook_address] = hook
        self.memory[body_address] = body

    def reset(self):
        """エミュレータのリセット: プローブ定義と有効状態は残る（実機の app_reset_machine は
        TEXT PROBE に触れない）。ドライバは未常駐に戻る。"""
        self.memory = {}
        self.set_vector(ORIGINAL_HANDLER)

    def send(self, command, timeout=10.0, body=b""):
        self.commands.append(command)
        if command == "CONFIG GET TEXT_AUTO_PROBE":
            return self.auto_option, b""
        if command in ("RESET", "RESET FD0"):
            self.reset()
            return "OK", b""
        if command == "TEXT PROBE STATUS":
            return f"OK COUNT={len(self.probe_defs)} ENABLED={int(self.enabled)}", b""
        if command == "TEXT PROBE CLEAR":
            self.probe_defs, self.enabled = [], False
            return "OK", b""
        if command == "TEXT PROBE ENABLE":
            self.enabled = True
            return "OK", b""
        if command.startswith("TEXT PROBE ADD "):
            self.probe_defs.append(command[len("TEXT PROBE ADD "):])
            return "OK", b""
        if command.startswith("MEM PEEK "):
            parts = command.split()
            address, length = int(parts[2], 16), int(parts[3], 16)
            data = self.memory.get(address)
            if data is None or len(data) < length:
                return "ERR BADADDR", b""
            return "OK", data[:length]
        raise AssertionError(f"想定外のコマンド: {command}")

    def commands_starting(self, prefix):
        return [command for command in self.commands if command.startswith(prefix)]


class AutoTextProbeTest(unittest.TestCase):
    def setUp(self):
        _server._auto_text_reset_state()
        self.emulator = FakeEmulator()
        patcher = patch.object(_server, "_send_command", self.emulator.send)
        patcher.start()
        self.addCleanup(patcher.stop)
        # 開発機の本物の profile（netbsd-local.toml など）に左右されないよう、空の一時 dir を使う
        profile_dir = tempfile.TemporaryDirectory()
        self.addCleanup(profile_dir.cleanup)
        self.profile_dir = Path(profile_dir.name)
        dir_patcher = patch.object(_server, "_TEXT_PROFILE_DIR", self.profile_dir)
        dir_patcher.start()
        self.addCleanup(dir_patcher.stop)
        _server._auto_profile_cache.clear()

    def tick(self):
        _server._auto_text_probe_tick()

    def assertArmed(self, source, pc):
        self.assertTrue(self.emulator.enabled)
        self.assertEqual(len(self.emulator.probe_defs), 1)
        self.assertEqual(
            self.emulator.probe_defs[0],
            f"0x{pc:X} CHAR D1 1 {source} B_PUTC_body shift-jis SUPER")
        self.assertEqual(_server._auto_text["source"], source)
        self.assertEqual(_server._auto_text["pc"], pc)

    def test_hiocs_is_armed_at_body_entry_derived_from_dos_vector(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x62142 - 0x30AC, HIOCS_BODY)
        self.tick()
        self.assertArmed("hiocs", 0x5F096)

    def test_hiocs_body_patched_with_bra_by_condrv_is_accepted(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY_BRA)
        self.tick()
        self.assertArmed("hiocs", 0x5F096)

    def test_iocsx_is_armed(self):
        self.emulator.install(0x5CBD2, IOCSX_HOOK, 0x5CBD2 - 0x2A9E, IOCSX_BODY)
        self.tick()
        self.assertArmed("iocsx", 0x5A134)

    def test_iocsx_body_with_bra_is_rejected(self):
        self.emulator.install(0x5CBD2, IOCSX_HOOK, 0x5A134, bytes.fromhex("6000ff541010662e"))
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertFalse(_server._auto_text["owned"])

    def test_not_armed_without_driver(self):
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE ADD"), [])

    def test_body_signature_mismatch_is_not_armed(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, bytes(8))
        self.tick()
        self.assertFalse(self.emulator.enabled)

    def test_option_off_does_nothing(self):
        self.emulator.auto_option = "OK TEXT_AUTO_PROBE=0"
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE"), [])

    def test_old_emulator_without_config_command_does_nothing(self):
        self.emulator.auto_option = "ERR UNKNOWN"
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE"), [])

    def test_second_tick_does_not_rearm(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.emulator.commands.clear()
        self.tick()
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE ADD"), [])
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE CLEAR"), [])

    def test_release_disables_the_probe_it_armed(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.emulator.set_vector(ORIGINAL_HANDLER)
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertFalse(_server._auto_text["owned"])

    def test_reinstall_at_another_address_rearms(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.emulator.install(0x16417C, HIOCS_HOOK, 0x16417C - 0x30AC, HIOCS_BODY)
        self.tick()
        self.assertArmed("hiocs", 0x16417C - 0x30AC)

    def test_user_clear_suppresses_until_reset(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        _server.text_probe(action="clear")
        self.assertFalse(self.emulator.enabled)
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertTrue(_server._auto_text["suppressed"])
        # リセットすると、次の常駐から再び自動で有効になる
        _server.reset()
        self.assertFalse(_server._auto_text["suppressed"])
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertArmed("hiocs", 0x5F096)

    def test_external_reset_clears_ownership_and_suppression(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.emulator.reset()  # GUI などツール外のリセット
        self.tick()
        self.assertFalse(_server._auto_text["owned"])
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertArmed("hiocs", 0x5F096)

    def test_manual_probe_is_not_touched(self):
        self.emulator.probe_defs = ["0x1000 CHAR D1 1 other manual shift-jis"]
        self.emulator.enabled = True
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertEqual(self.emulator.probe_defs, ["0x1000 CHAR D1 1 other manual shift-jis"])
        self.assertFalse(_server._auto_text["owned"])
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE CLEAR"), [])

    def test_enable_failure_is_reported_in_status_and_retried(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        original_send = self.emulator.send

        def failing_enable(command, timeout=10.0, body=b""):
            if command == "TEXT PROBE ENABLE":
                return "ERR NOTREADY entry probe is owned by PERF", b""
            return original_send(command, timeout, body)

        with patch.object(_server, "_send_command", failing_enable):
            self.tick()
            status = _server.text_probe(action="status")
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.probe_defs, [])
        self.assertIn("AUTO=ERROR", status)
        self.tick()  # 失敗が解消すれば次のツール呼び出しで有効になる
        self.assertArmed("hiocs", 0x5F096)

    def test_status_reports_auto_state(self):
        self.assertTrue(_server.text_probe(action="status").endswith("AUTO=IDLE"))
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertTrue(_server.text_probe(action="status").endswith("AUTO=hiocs@5F096"))

    def test_throttled_tick_skips_within_interval(self):
        _server._auto_text_last_tick = _server.time.monotonic()
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        _server._auto_text_probe_tick(60.0)
        self.assertEqual(self.emulator.commands, [])


class AutoProfileTest(AutoTextProbeTest.__bases__[0]):
    """auto = true の pc 形式 profile（NetBSD のカーネルなど）の自動有効化。"""

    NETBSD_ADDS = [
        "0x8B42 CHAR S+4 1 console.netbsd iteputchar raw SUPER",
        "0x1B5834 STRING S+0 256 pty.netbsd ttwrite_b_to_q raw SUPER LEN=S+4-D0 IF=[S+8+104]==1B8B2A",
    ]

    def setUp(self):
        _server._auto_text_reset_state()
        self.emulator = FakeEmulator()
        for patcher in (
            patch.object(_server, "_send_command", self.emulator.send),
            patch.object(_server, "_auto_text_last_tick", 0.0),
        ):
            patcher.start()
            self.addCleanup(patcher.stop)
        profile_dir = tempfile.TemporaryDirectory()
        self.addCleanup(profile_dir.cleanup)
        self.profile_dir = Path(profile_dir.name)
        dir_patcher = patch.object(_server, "_TEXT_PROFILE_DIR", self.profile_dir)
        dir_patcher.start()
        self.addCleanup(dir_patcher.stop)
        _server._auto_profile_cache.clear()
        self.write_profile("netbsd-test", NETBSD_PROFILE)

    def write_profile(self, name, text):
        (self.profile_dir / f"{name}.toml").write_text(text, encoding="utf-8")

    def load_kernel(self):
        self.emulator.memory.update(NETBSD_MEMORY)

    def tick(self):
        _server._auto_text_probe_tick()

    def status(self):
        return _server.text_probe(action="status")

    def assertArmed(self):
        self.assertTrue(self.emulator.enabled)
        self.assertEqual(self.emulator.probe_defs, self.NETBSD_ADDS)
        self.assertTrue(_server._auto_text["owned"])
        self.assertEqual(_server._auto_text["kind"], "profile")

    def test_armed_when_all_signatures_match(self):
        self.load_kernel()
        self.tick()
        self.assertArmed()
        self.assertTrue(self.status().endswith("AUTO=netbsd-test@8B42"))

    def test_waiting_before_the_kernel_is_loaded(self):
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE ADD"), [])
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE CLEAR"), [])
        self.assertTrue(self.status().endswith("AUTO=WAITING(netbsd-test)"))

    def test_armed_on_a_later_tick_once_the_kernel_is_loaded(self):
        self.tick()
        self.load_kernel()
        self.tick()
        self.assertArmed()

    def test_one_mismatching_entry_signature_arms_nothing(self):
        self.load_kernel()
        self.emulator.memory[0x1B5834] = bytes(8)
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE ADD"), [])
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE CLEAR"), [])

    def test_mismatching_when_eq_signature_arms_nothing(self):
        self.load_kernel()
        self.emulator.memory[0x1B8B2A] = bytes(8)
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE ADD"), [])

    def test_status_triggers_the_tick(self):
        self.load_kernel()
        self.assertIn("ENABLED=1", self.status())
        self.assertArmed()

    def test_second_tick_does_not_rearm_nor_clear_it_as_a_missing_dos_driver(self):
        self.load_kernel()
        self.tick()
        self.emulator.commands.clear()
        self.tick()  # $1808 は元のハンドラのまま（HIOCS なし）。NetBSD のプローブを外してはいけない
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE ADD"), [])
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE CLEAR"), [])
        self.assertArmed()

    def test_signature_gone_after_reboot_clears_the_probe(self):
        self.load_kernel()
        self.tick()
        self.emulator.reset()  # ツール外のリセットでプローブは残る。別の OS が RAM を上書きする
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertFalse(_server._auto_text["owned"])
        self.assertTrue(self.status().endswith("AUTO=WAITING(netbsd-test)"))

    def test_rearmed_after_reboot_into_the_kernel_again(self):
        self.load_kernel()
        self.tick()
        self.emulator.reset()
        self.tick()
        self.load_kernel()
        self.tick()
        self.assertArmed()

    def test_reset_tool_clears_the_probe_it_armed(self):
        self.load_kernel()
        self.tick()
        _server.reset()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.probe_defs, [])
        self.assertFalse(_server._auto_text["owned"])

    def test_reset_tool_does_not_clear_a_manual_probe(self):
        self.emulator.probe_defs = ["0x1000 CHAR D1 1 other manual shift-jis"]
        self.emulator.enabled = True
        _server.reset()
        self.assertTrue(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE CLEAR"), [])

    def test_hiocs_probe_is_cleared_by_the_reset_tool_too(self):
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertTrue(self.emulator.enabled)
        _server.reset()
        self.assertFalse(self.emulator.enabled)

    def test_manual_probe_is_not_touched(self):
        self.load_kernel()
        self.emulator.probe_defs = ["0x1000 CHAR D1 1 other manual shift-jis"]
        self.emulator.enabled = True
        self.tick()
        self.assertEqual(self.emulator.probe_defs, ["0x1000 CHAR D1 1 other manual shift-jis"])
        self.assertFalse(_server._auto_text["owned"])
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE CLEAR"), [])

    def test_user_clear_suppresses_the_profile_until_reset(self):
        self.load_kernel()
        self.tick()
        _server.text_probe(action="clear")
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertTrue(self.status().endswith("AUTO=SUPPRESSED"))
        _server.reset()
        self.load_kernel()
        self.tick()
        self.assertArmed()

    def test_perf_conflict_is_rolled_back_and_retried(self):
        self.load_kernel()
        original_send = self.emulator.send
        perf_owns_entry_probe = [True]

        def send(command, timeout=10.0, body=b""):
            if command == "TEXT PROBE ENABLE" and perf_owns_entry_probe[0]:
                return "ERR NOTREADY entry probe is owned by PERF", b""
            return original_send(command, timeout, body)

        with patch.object(_server, "_send_command", send):
            self.tick()
            self.assertFalse(self.emulator.enabled)
            self.assertEqual(self.emulator.probe_defs, [])
            self.assertFalse(_server._auto_text["owned"])
            self.assertTrue(_server.text_probe(action="status").endswith("AUTO=BLOCKED(PERF)"))
            perf_owns_entry_probe[0] = False
            self.tick()
        self.assertArmed()

    def test_option_off_does_nothing(self):
        self.load_kernel()
        self.emulator.auto_option = "OK TEXT_AUTO_PROBE=0"
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertEqual(self.emulator.commands_starting("TEXT PROBE"), [])

    def test_profile_without_auto_true_is_not_tried(self):
        self.write_profile("netbsd-test", NETBSD_PROFILE.replace("auto = true\n", ""))
        self.load_kernel()
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertTrue(self.status().endswith("AUTO=IDLE"))

    def test_profile_with_auto_false_is_not_tried(self):
        self.write_profile("netbsd-test", NETBSD_PROFILE.replace("auto = true", "auto = false"))
        self.load_kernel()
        self.tick()
        self.assertFalse(self.emulator.enabled)

    def test_non_pc_profile_is_not_tried(self):
        text = NETBSD_PROFILE.replace("pc = 0x8b42", "file_offset = 0x100")
        self.write_profile("netbsd-test", text)
        self.load_kernel()
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertTrue(self.status().endswith("AUTO=IDLE"))

    def test_invalid_profile_is_reported_as_an_error(self):
        self.write_profile("netbsd-test", NETBSD_PROFILE.replace('signature = "2f0e2c4f48e7303c"',
                                                                 'signature = "zz"'))
        self.load_kernel()
        self.tick()
        self.assertFalse(self.emulator.enabled)
        self.assertIn("AUTO=ERROR(netbsd-test:", self.status())

    def test_profile_is_parsed_once_until_the_file_changes(self):
        # カーネルが載るまで（署名が合わない間）毎回 profile を見に行くが、解析は 1 回だけ
        with patch.object(_server, "_auto_profile_parse",
                          wraps=_server._auto_profile_parse) as parse:
            self.tick()
            self.tick()
            self.assertEqual(parse.call_count, 1)
            self.write_profile("netbsd-test", NETBSD_PROFILE + "\n# changed\n")
            self.tick()
            self.assertEqual(parse.call_count, 2)

    def test_dos_driver_takes_priority_over_a_profile(self):
        self.load_kernel()
        self.emulator.install(0x62142, HIOCS_HOOK, 0x5F096, HIOCS_BODY)
        self.tick()
        self.assertEqual(_server._auto_text["kind"], "dos")
        self.assertEqual(len(self.emulator.probe_defs), 1)


if __name__ == "__main__":
    unittest.main()
