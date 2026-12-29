import argparse
import io
import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import threading
import unittest
import urllib.error
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import aiq_bridge as bridge
import serial_port

POSIX = os.name == "posix"
if POSIX:
    import pty
    import tty


def fake_llm(text):
    return lambda _instruction: text


class ParseRequestTest(unittest.TestCase):
    def test_ok(self):
        self.assertEqual(bridge.parse_request("ASK DIR を見せて".encode("cp932")), "DIR を見せて")

    def test_rejects_non_ask(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_request(b"HELLO world")

    def test_rejects_empty_argument(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_request(b"ASK  ")

    def test_rejects_bad_encoding(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_request(b"ASK abc\x81")


class ParseLlmOutputTest(unittest.TestCase):
    def test_plain_json(self):
        self.assertEqual(
            bridge.parse_llm_output('{"commands": ["DIR A:\\\\"]}'), ([], ["DIR A:\\"])
        )

    def test_strips_fence_and_think(self):
        text = '<think>考え中 {x}</think>\n```json\n{"commands": ["CLS", " "]}\n```'
        self.assertEqual(bridge.parse_llm_output(text), ([], ["CLS"]))

    def test_ignores_trailing_garbage(self):
        text = '{"commands": ["CLS"]}\n\n{"commands": ["CLS"]\n```'
        self.assertEqual(bridge.parse_llm_output(text), ([], ["CLS"]))

    def test_empty(self):
        self.assertEqual(bridge.parse_llm_output('{"commands": []}'), ([], []))

    def test_message_only(self):
        self.assertEqual(
            bridge.parse_llm_output('{"message": "COPY を使います。\\n例です"}'),
            (["COPY を使います。", "例です"], []),
        )

    def test_message_and_commands(self):
        lines, commands = bridge.parse_llm_output('{"message": "実行します", "commands": ["CLS"]}')
        self.assertEqual((lines, commands), (["実行します"], ["CLS"]))

    def test_rejects_non_json(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_llm_output("すみません")

    def test_rejects_unrelated_object(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_llm_output("{}")

    def test_rejects_non_string_message(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_llm_output('{"message": 1}')

    def test_rejects_control_char(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_llm_output('{"commands": ["DIR\\nDEL *.*"]}')

    def test_rejects_too_long(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_llm_output('{"commands": ["' + "A" * 256 + '"]}')

    def test_rejects_unencodable_command(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_llm_output('{"commands": ["ECHO 😀"]}')

    def test_rejects_non_list(self):
        with self.assertRaises(bridge.BridgeError):
            bridge.parse_llm_output('{"commands": "DIR"}')


class WrapMessageTest(unittest.TestCase):
    def test_wraps_at_byte_limit_on_char_boundary(self):
        lines = bridge.wrap_message("あ" * 40)  # 全角 1 文字 = 2 バイト
        self.assertEqual([len(line.encode("cp932")) for line in lines], [76, 4])

    def test_unencodable_becomes_question_mark_width(self):
        # 😀 は cp932 で ? 1 バイトに置換されるので、折り返し幅の計算は 1 バイト
        self.assertEqual(bridge.wrap_message("A😀B"), ["A😀B"])

    def test_truncates_long_message(self):
        lines = bridge.wrap_message("\n".join(f"行{i}" for i in range(30)))
        self.assertEqual(len(lines), bridge.MAX_MESSAGE_LINES + 1)
        self.assertEqual(lines[-1], bridge.MESSAGE_TRUNCATED_LINE)

    def test_strips_trailing_blank_lines(self):
        self.assertEqual(bridge.wrap_message("a\n\n"), ["a"])


class HandleLineTest(unittest.TestCase):
    def test_reply(self):
        reply = bridge.handle_line(b"ASK x", fake_llm('{"commands": ["CLS", "VER"]}'))
        self.assertEqual(reply, b"CMD CLS\r\nCMD VER\r\nEND\r\n")

    def test_reply_with_message(self):
        reply = bridge.handle_line(b"ASK x", fake_llm('{"message": "hi", "commands": ["CLS"]}'))
        self.assertEqual(reply, b"MSG hi\r\nCMD CLS\r\nEND\r\n")

    def test_message_with_unencodable_char_is_not_an_error(self):
        reply = bridge.handle_line(b"ASK x", fake_llm('{"message": "ok 😀"}'))
        self.assertEqual(reply, b"MSG ok ?\r\nEND\r\n")

    def test_error_has_no_end(self):
        reply = bridge.handle_line(b"junk", fake_llm("{}"))
        self.assertEqual(reply, b"ERR bad request\r\n")

    def test_llm_error_becomes_err(self):
        def failing(_):
            raise bridge.BridgeError("timeout")

        self.assertEqual(bridge.handle_line(b"ASK x", failing), b"ERR timeout\r\n")


class PostJsonTest(unittest.TestCase):
    def raise_http(self, code, body):
        error = urllib.error.HTTPError("http://x", code, "err", {}, io.BytesIO(body.encode()))
        return mock.patch("urllib.request.urlopen", side_effect=error)

    def test_context_overflow_is_distinguished(self):
        body = '{"error":"tokens to keep is greater than the context length"}'
        with self.raise_http(400, body), self.assertRaises(bridge.BridgeError) as caught:
            bridge.post_json("http://x", {}, {}, 1.0)
        self.assertEqual(str(caught.exception), "context too small")

    def test_other_http_error_keeps_code(self):
        with self.raise_http(401, "unauthorized"), self.assertRaises(bridge.BridgeError) as caught:
            bridge.post_json("http://x", {}, {}, 1.0)
        self.assertEqual(str(caught.exception), "api http 401")


def cli_result(reply, returncode=0, stderr=""):
    stdout = reply if isinstance(reply, str) else json.dumps(reply)
    return subprocess.CompletedProcess([], returncode, stdout, stderr)


class RunCliTest(unittest.TestCase):
    def test_runs_in_empty_directory_with_given_env(self):
        seen = {}

        def fake_run(command, **kwargs):
            seen.update(kwargs, files=os.listdir(kwargs["cwd"]))
            return cli_result({})

        with mock.patch("subprocess.run", fake_run):
            bridge.run_cli(["cli"], "q", {"KEPT": "y"}, 5.0)
        self.assertEqual(seen["files"], [])
        self.assertNotEqual(seen["cwd"], os.getcwd())
        self.assertFalse(os.path.exists(seen["cwd"]))
        self.assertEqual(seen["env"], {"KEPT": "y"})
        self.assertEqual((seen["input"], seen["timeout"], seen["encoding"]), ("q", 5.0, "utf-8"))

    def test_failures_become_err(self):
        cases = ((subprocess.TimeoutExpired("cli", 5.0), "timeout"), (OSError("no exec"), "cli failed"))
        for error, reason in cases:
            with self.subTest(reason=reason), mock.patch("subprocess.run", side_effect=error), \
                    mock.patch("sys.stderr", io.StringIO()), \
                    self.assertRaises(bridge.BridgeError) as caught:
                bridge.run_cli(["cli"], "q", {}, 5.0)
            self.assertEqual(str(caught.exception), reason)


class ClaudeCodeLlmTest(unittest.TestCase):
    def test_structured_output_is_parsed(self):
        answer = {"message": "実行します", "commands": ["DIR A:"]}
        text = bridge.extract_claude_code_text(cli_result({"structured_output": answer}))
        self.assertEqual(bridge.parse_llm_output(text), (["実行します"], ["DIR A:"]))

    def test_failures_become_err(self):
        cases = (
            (cli_result("not json"), "cli failed"),
            (cli_result('{"n": ' + "1" * 5000 + "}"), "cli failed"),
            (cli_result([]), "cli failed"),
            (cli_result({"stop_reason": "refusal", "is_error": True}, 1), "refused"),
            (cli_result({"stop_reason": "max_tokens", "is_error": True}, 1), "truncated"),
            (cli_result({"is_error": True, "api_error_status": 429}, 1), "api http 429"),
            (cli_result({"is_error": True, "result": "Not logged in"}, 1), "cli failed"),
            (cli_result({"structured_output": {"commands": []}}, 1), "cli failed"),
            (cli_result({"result": "text"}), "bad llm output"),
        )
        for result, reason in cases:
            with self.subTest(reason=reason, stdout=result.stdout), \
                    mock.patch("sys.stderr", io.StringIO()), \
                    self.assertRaises(bridge.BridgeError) as caught:
                bridge.extract_claude_code_text(result)
            self.assertEqual(str(caught.exception), reason)

    def test_failure_detail_goes_to_host_stderr(self):
        cases = (
            (cli_result("", 1, "unknown option"), "unknown option"),
            (cli_result({"is_error": True, "result": "Not logged in"}, 1), "Not logged in"),
        )
        for result, detail in cases:
            with mock.patch("sys.stderr", io.StringIO()) as stderr, \
                    self.assertRaises(bridge.BridgeError):
                bridge.extract_claude_code_text(result)
            self.assertIn(detail, stderr.getvalue())

    def test_command_line(self):
        ran = {}

        def fake_run_cli(command, stdin_text, env, timeout):
            ran.update(command=command, stdin=stdin_text, env=env, timeout=timeout)
            return cli_result({"structured_output": {"message": "", "commands": []}})

        env = {"HOME": "/h", "PATH": "/bin", "CLAUDE_CODE_OAUTH_TOKEN": "t", "ANTHROPIC_API_KEY": "k",
               "ANTHROPIC_PROFILE": "p", "CLAUDE_CODE_USE_ANTHROPIC_AWS": "1", "UNKNOWN": "u"}
        with mock.patch.dict(os.environ, env, clear=True), \
                mock.patch("shutil.which", return_value="/bin/claude"), \
                mock.patch.object(bridge, "check_claude_subscription") as check, \
                mock.patch.object(bridge, "claude_subscription_problem", return_value=None) as recheck, \
                mock.patch.object(bridge, "run_cli", fake_run_cli):
            bridge.make_claude_code_llm("sonnet", "sys", 5.0)("-DIR")
        command = ran["command"]
        self.assertEqual(command[:2], ["/bin/claude", "-p"])
        # 認証確認と同じ設定の除外で送る
        isolation = list(bridge.CLAUDE_CODE_ISOLATION_ARGS)
        self.assertEqual(isolation, ["--safe-mode", "--setting-sources", "", "--strict-mcp-config"])
        self.assertEqual(command[2:2 + len(isolation)], isolation)
        for flag in ("--safe-mode", "--strict-mcp-config", "--no-session-persistence"):
            self.assertIn(flag, command)
        for flag, value in (("--tools", ""), ("--setting-sources", ""), ("--model", "sonnet"),
                            ("--effort", "low"), ("--system-prompt", "sys"), ("--output-format", "json")):
            self.assertEqual(command[command.index(flag) + 1], value, flag)
        self.assertEqual(json.loads(command[command.index("--json-schema") + 1]), bridge.AIQ_REPLY_SCHEMA)
        self.assertNotIn("--bare", command)
        self.assertNotIn("-DIR", command)
        self.assertEqual(ran["stdin"], "-DIR")
        self.assertTrue(0 < ran["timeout"] <= 5.0)  # 認証確認を除いた残り時間
        self.assertEqual(ran["env"], {"HOME": "/h", "PATH": "/bin", "CLAUDE_CODE_OAUTH_TOKEN": "t"})
        check.assert_called_once_with("/bin/claude", ran["env"])
        recheck.assert_called_once_with("/bin/claude", ran["env"], 5.0)

    def test_missing_command_stops_at_startup(self):
        with mock.patch("shutil.which", return_value=None), self.assertRaises(SystemExit):
            bridge.make_claude_code_llm("sonnet", "sys", 5.0)

    def test_batch_file_is_rejected(self):
        for path in ("C:\\npm\\claude.cmd", "C:\\npm\\claude.BAT"):
            with self.subTest(path=path), mock.patch("shutil.which", return_value=path), \
                    mock.patch.object(bridge, "check_claude_subscription") as check, \
                    self.assertRaises(SystemExit):
                bridge.make_claude_code_llm("sonnet", "sys", 5.0)
            check.assert_not_called()

    def test_windows_variables_are_passed(self):
        names = {"SYSTEMDRIVE", "PROGRAMDATA", "PROGRAMFILES", "PROGRAMFILES(X86)", "HOMEDRIVE",
                 "HOMEPATH", "CLAUDE_CODE_GIT_BASH_PATH"}
        self.assertLessEqual(names, set(bridge.CLAUDE_CODE_PASSED_ENV))

    def test_backend_selection_uses_default_model(self):
        args = argparse.Namespace(backend="claude-code", model=None, timeout=5.0, no_docs=True)
        with mock.patch.object(bridge, "make_claude_code_llm") as make:
            bridge.build_llm(args)
        self.assertEqual(make.call_args.args[0], "sonnet")


def codex_result(*events, returncode=0, stderr=""):
    return cli_result("".join(json.dumps(event) + "\n" for event in events), returncode, stderr)


def codex_item(item_type, **fields):
    return {"type": "item.completed", "item": {"type": item_type, **fields}}


CODEX_DONE = {"type": "turn.completed"}


def codex_status(text="Logged in using ChatGPT", returncode=0):
    return cli_result("", returncode, text + "\n")


class CodexCliLlmTest(unittest.TestCase):
    def test_last_agent_message_is_used(self):
        result = codex_result(
            codex_item("error", message="Code Mode is unavailable"),
            codex_item("reasoning", text="..."),
            codex_item("agent_message", text="途中"),
            codex_item("agent_message", text='{"commands": ["DIR"]}'),
            CODEX_DONE,
        )
        self.assertEqual(bridge.extract_codex_cli_text(result), '{"commands": ["DIR"]}')

    def test_failures_become_err(self):
        answer = codex_item("agent_message", text="{}")
        cases = (
            (codex_result(codex_item("command_execution"), answer, CODEX_DONE), "cli failed"),
            (codex_result({"type": "item.started", "item": {"type": "file_change"}}, answer, CODEX_DONE),
             "cli failed"),
            (codex_result(answer, CODEX_DONE, returncode=1), "cli failed"),
            (codex_result({"type": "turn.failed", "error": {"message": "usage limit"}}), "cli failed"),
            (codex_result(answer), "cli failed"),
            (cli_result("not json"), "cli failed"),
            (codex_result(CODEX_DONE), "bad llm output"),
        )
        for result, reason in cases:
            with self.subTest(reason=reason, stdout=result.stdout), \
                    mock.patch("sys.stderr", io.StringIO()), \
                    self.assertRaises(bridge.BridgeError) as caught:
                bridge.extract_codex_cli_text(result)
            self.assertEqual(str(caught.exception), reason)

    def test_failure_detail_goes_to_host_stderr(self):
        result = codex_result({"type": "turn.failed", "error": {"message": "usage limit"}}, returncode=1)
        with mock.patch("sys.stderr", io.StringIO()) as stderr, self.assertRaises(bridge.BridgeError):
            bridge.extract_codex_cli_text(result)
        self.assertIn("usage limit", stderr.getvalue())

    def test_command_line_and_work_files(self):
        ran = {}

        def fake_run(command, **kwargs):
            if command[1:] == ["login", "status"]:
                return codex_status()
            files = {name: Path(kwargs["cwd"], name).read_text(encoding="utf-8")
                     for name in os.listdir(kwargs["cwd"])}
            ran.update(command=command, files=files, **kwargs)
            return codex_result(codex_item("agent_message", text="ok"), CODEX_DONE)

        env = {"OPENAI_API_KEY": "a", "CODEX_API_KEY": "b", "OPENAI_BASE_URL": "c", "CODEX_HOME": "h",
               "OPENAI_IDENTITY_TOKEN_FILE": "d"}
        with mock.patch.dict(os.environ, env), \
                mock.patch("shutil.which", return_value="/bin/codex"), \
                mock.patch("subprocess.run", fake_run):
            self.assertEqual(bridge.make_codex_cli_llm("m", "sys", 5.0)("-DIR"), "ok")
        command = ran["command"]
        self.assertEqual(command[:2], ["/bin/codex", "exec"])
        self.assertEqual(command[-1], "-")
        self.assertNotIn("-DIR", command)
        self.assertEqual(ran["input"], "-DIR")
        for flag in ("--ignore-user-config", "--ignore-rules", "--ephemeral", "--skip-git-repo-check",
                     "--json", "--no-subagents"):
            self.assertIn(flag, command)
        for flag, value in (("-s", "read-only"), ("-m", "m"), ("--output-schema", "schema.json")):
            self.assertEqual(command[command.index(flag) + 1], value, flag)
        disabled = {command[i + 1] for i, arg in enumerate(command) if arg == "--disable"}
        self.assertLessEqual({"shell_tool", "unified_exec", "code_mode_host", "view_image", "apps",
                              "plugins", "hooks", "computer_use", "browser_use", "image_generation",
                              "multi_agent"}, disabled)
        settings = {command[i + 1] for i, arg in enumerate(command) if arg == "-c"}
        self.assertLessEqual({'web_search="disabled"', 'approval_policy="never"',
                              'model_instructions_file="system.md"'}, settings)
        self.assertEqual(ran["files"]["system.md"], "sys")
        self.assertEqual(json.loads(ran["files"]["schema.json"]), bridge.AIQ_REPLY_SCHEMA)
        for name in ("OPENAI_API_KEY", "CODEX_API_KEY", "OPENAI_BASE_URL", "OPENAI_IDENTITY_TOKEN_FILE"):
            self.assertNotIn(name, ran["env"])
        self.assertEqual(ran["env"]["CODEX_HOME"], "h")

    def test_missing_command_stops_at_startup(self):
        with mock.patch("shutil.which", return_value=None), self.assertRaises(SystemExit):
            bridge.make_codex_cli_llm("m", "sys", 5.0)

    def test_startup_rejects_other_than_chatgpt_login(self):
        cases = (
            codex_status("Logged in using an API key - sk-***"),
            codex_status("Not logged in", returncode=1),
            codex_status(returncode=1),
            codex_status(""),
        )
        for status in cases:
            with self.subTest(status=status.stderr), \
                    mock.patch("shutil.which", return_value="/bin/codex"), \
                    mock.patch("subprocess.run", return_value=status), \
                    self.assertRaises(SystemExit) as caught:
                bridge.make_codex_cli_llm("m", "sys", 5.0)
            self.assertNotIn("sk-", str(caught.exception))

    def test_login_change_stops_before_sending(self):
        statuses = [codex_status(), codex_status("Logged in using an API key - sk-***")]
        with mock.patch("shutil.which", return_value="/bin/codex"), \
                mock.patch("subprocess.run", side_effect=statuses) as run, \
                mock.patch("sys.stderr", io.StringIO()):
            ask = bridge.make_codex_cli_llm("m", "sys", 5.0)
            with self.assertRaises(bridge.BridgeError) as caught:
                ask("DIR")
        self.assertEqual(str(caught.exception), "not subscribed")
        self.assertEqual(run.call_count, 2)

    def test_backend_selection(self):
        args = argparse.Namespace(backend="codex-cli", model=None, timeout=5.0, no_docs=True)
        with mock.patch.object(bridge, "make_codex_cli_llm") as make:
            bridge.build_llm(args)
        self.assertEqual(make.call_args.args[0], bridge.DEFAULT_CODEX_CLI_MODEL)


class ClaudeSubscriptionCheckTest(unittest.TestCase):
    SUBSCRIPTION = {"loggedIn": True, "authMethod": "claude.ai", "apiProvider": "firstParty",
                    "subscriptionType": "pro"}

    def check(self, result):
        with mock.patch.object(bridge, "run_cli", return_value=result) as run:
            bridge.check_claude_subscription("/bin/claude", {"HOME": "/h"})
        command, stdin_text, env = run.call_args.args[:3]
        self.assertEqual(command, ["/bin/claude", *bridge.CLAUDE_CODE_ISOLATION_ARGS, "auth", "status"])
        self.assertEqual((stdin_text, env), ("", {"HOME": "/h"}))

    def test_accepts_subscription_login(self):
        for method in ("claude.ai", "oauth_token"):
            with self.subTest(method=method):
                self.check(cli_result({**self.SUBSCRIPTION, "authMethod": method}))

    def test_accepts_only_personal_flat_rate_plans(self):
        for plan in ("pro", "max"):
            with self.subTest(plan=plan):
                self.check(cli_result({**self.SUBSCRIPTION, "subscriptionType": plan}))
        for plan in ("team", "enterprise", "free", "", None):
            with self.subTest(plan=plan), self.assertRaises(SystemExit):
                self.check(cli_result({**self.SUBSCRIPTION, "subscriptionType": plan}))

    def test_rejects_everything_else(self):
        cases = (
            cli_result({**self.SUBSCRIPTION, "loggedIn": False}),
            cli_result({**self.SUBSCRIPTION, "authMethod": "api_key"}),
            cli_result({**self.SUBSCRIPTION, "apiProvider": "bedrock"}),
            cli_result({**self.SUBSCRIPTION, "apiKeySource": "apiKeyHelper"}),
            cli_result(self.SUBSCRIPTION, 1),
            cli_result([]),
            cli_result("unknown command"),
        )
        for result in cases:
            with self.subTest(stdout=result.stdout), self.assertRaises(SystemExit):
                self.check(result)

    def test_login_is_checked_before_every_request(self):
        answer = cli_result({"structured_output": {"message": "", "commands": []}})
        logged_in = cli_result(self.SUBSCRIPTION)
        api_key = cli_result({**self.SUBSCRIPTION, "authMethod": "api_key"})
        results = [logged_in, logged_in, answer, api_key]  # 起動時、1 件目の確認と送信、2 件目の確認
        with mock.patch("shutil.which", return_value="/bin/claude"), \
                mock.patch.object(bridge, "run_cli", side_effect=results) as run, \
                mock.patch("sys.stderr", io.StringIO()):
            ask = bridge.make_claude_code_llm("sonnet", "sys", 5.0)
            ask("one")
            self.assertEqual(bridge.handle_line(b"ASK two", ask), b"ERR not subscribed\r\n")
        self.assertEqual(run.call_count, 4)  # 2 件目は送らない

    def test_login_check_and_answer_share_one_deadline(self):
        now = [0.0]
        seen = []
        auth_sec = [2.0]

        def fake_run_cli(command, stdin_text, env, timeout, work_files=None):
            seen.append(timeout)
            if "auth" in command:
                now[0] += auth_sec[0]
                return cli_result(self.SUBSCRIPTION)
            return cli_result({"structured_output": {"message": "", "commands": []}})

        with mock.patch("shutil.which", return_value="/bin/claude"), \
                mock.patch.object(bridge, "run_cli", fake_run_cli), \
                mock.patch("time.monotonic", lambda: now[0]):
            ask = bridge.make_claude_code_llm("sonnet", "sys", 5.0)
            seen.clear()
            ask("one")
            self.assertEqual(seen, [5.0, 3.0])  # 認証確認、残り時間で送信
            seen.clear()
            auth_sec[0] = 5.0
            self.assertEqual(bridge.handle_line(b"ASK two", ask), b"ERR timeout\r\n")
            self.assertEqual(seen, [5.0])  # 期限を使い切ったら送らない

    def test_cli_failure_stops_startup(self):
        with mock.patch.object(bridge, "run_cli", side_effect=bridge.BridgeError("timeout")), \
                self.assertRaises(SystemExit):
            bridge.check_claude_subscription("/bin/claude", {})


@unittest.skipUnless(POSIX, "SIGTERM の配送が必要")
class ShutdownTest(unittest.TestCase):
    def test_sigterm_stops_running_cli(self):
        with tempfile.TemporaryDirectory() as directory:
            pid_file = Path(directory, "pid")
            child = ("import os,sys,time; from pathlib import Path; "
                     "Path(sys.argv[1]).write_text(str(os.getpid())); time.sleep(30)")
            parent = (
                "import sys; sys.path.insert(0, sys.argv[1]); import aiq_bridge as b; "
                "b.install_signal_handlers(); "
                "b.run_cli([sys.executable, '-c', sys.argv[2], sys.argv[3]], '', {}, 60)"
            )
            process = subprocess.Popen([sys.executable, "-c", parent, str(Path(bridge.__file__).parent),
                                        child, str(pid_file)])
            self.addCleanup(process.kill)
            deadline = time.monotonic() + 10
            while not (pid_file.exists() and pid_file.read_text()) and time.monotonic() < deadline:
                time.sleep(0.05)
            child_pid = int(pid_file.read_text())
            process.send_signal(signal.SIGTERM)
            process.wait(10)
        with self.assertRaises(ProcessLookupError):
            os.kill(child_pid, 0)


class LmstudioLlmTest(unittest.TestCase):
    def test_length_finish_reason_becomes_truncated(self):
        reply = {"choices": [{"finish_reason": "length", "message": {"content": '{"message": "x'}}]}
        with self.assertRaises(bridge.BridgeError) as caught:
            bridge.extract_lmstudio_text(reply)
        self.assertEqual(str(caught.exception), "truncated")

    def test_normal_reply_and_malformed_reply(self):
        ok = {"choices": [{"finish_reason": "stop", "message": {"content": "hi"}}]}
        self.assertEqual(bridge.extract_lmstudio_text(ok), "hi")
        with self.assertRaises(bridge.BridgeError):
            bridge.extract_lmstudio_text({})

    def test_default_destination_is_local_without_credentials(self):
        opened = []

        def fake_urlopen(request, timeout):
            opened.append(request)
            raise urllib.error.URLError("stop")

        keys = {"ANTHROPIC_API_KEY": "a", "OPENAI_API_KEY": "o"}
        with mock.patch.dict(os.environ, keys), mock.patch("urllib.request.urlopen", fake_urlopen), \
                self.assertRaises(bridge.BridgeError):
            bridge.make_lmstudio_llm("m", bridge.DEFAULT_LMSTUDIO_URL, "sys", 5.0)("q")
        self.assertTrue(opened[0].full_url.startswith("http://localhost:"))
        self.assertEqual(sorted(name.lower() for name, _ in opened[0].header_items()), ["content-type"])

    def test_request_has_frequency_penalty(self):
        sent = {}

        def fake_post(url, headers, payload, timeout):
            sent.update(payload)
            return {"choices": [{"finish_reason": "stop", "message": {"content": "ok"}}]}

        with mock.patch.object(bridge, "post_json", fake_post):
            bridge.make_lmstudio_llm("m", "http://x/v1", "sys", 5.0)("q")
        self.assertEqual(sent["frequency_penalty"], bridge.LMSTUDIO_FREQUENCY_PENALTY)


class WritePacedTest(unittest.TestCase):
    def test_writes_one_line_at_a_time_with_interval(self):
        reply = b"MSG a\r\nCMD b\r\nEND\r\n"
        port = mock.Mock()
        with mock.patch("time.sleep") as sleep:
            bridge.write_paced(port, reply, 0.1)
        self.assertEqual([c.args for c in port.write.call_args_list],
                         [(b"MSG a\r\n",), (b"CMD b\r\n",), (b"END\r\n",)])
        self.assertEqual(sleep.call_count, 2)


@unittest.skipUnless(POSIX, "PTY が必要")
class ServeTest(unittest.TestCase):
    def test_roundtrip_over_pty(self):
        master, slave = pty.openpty()
        tty.setraw(master)
        thread = threading.Thread(
            target=bridge.serve,
            args=(serial_port.PosixPort(os.ttyname(slave), None), fake_llm('{"commands": ["DIR"]}')),
            daemon=True,
        )
        thread.start()
        os.write(master, b"ASK list\r\n")
        received = b""
        while not received.endswith(b"END\r\n"):
            received += os.read(master, 256)
        self.assertEqual(received, b"CMD DIR\r\nEND\r\n")

    def test_xon_xoff_prefix_is_ignored(self):
        master, slave = pty.openpty()
        tty.setraw(master)
        thread = threading.Thread(
            target=bridge.serve,
            args=(serial_port.PosixPort(os.ttyname(slave), None), fake_llm('{"commands": ["DIR"]}')),
            daemon=True,
        )
        thread.start()
        os.write(master, b"\x13\x11\x13\x11ASK li\x13st\r\n")
        received = b""
        while not received.endswith(b"END\r\n"):
            received += os.read(master, 256)
        self.assertEqual(received, b"CMD DIR\r\nEND\r\n")


class BackendOptionTest(unittest.TestCase):
    def run_main(self, *extra):
        port = mock.Mock()
        port.read.return_value = None
        with mock.patch("sys.argv", ["aiq_bridge.py", "--tty", "p", *extra]), \
                mock.patch.object(bridge, "build_llm", return_value=fake_llm("{}")) as build, \
                mock.patch.object(serial_port, "open_port", return_value=port), \
                mock.patch.object(bridge, "install_signal_handlers"), mock.patch("sys.stderr"):
            bridge.main()
        return build.call_args.args[0]

    def test_default_is_subscription_backend(self):
        self.assertEqual(self.run_main().backend, "claude-code")

    def test_metered_api_backends_are_gone(self):
        self.assertEqual(set(bridge.DEFAULT_MODELS), {"claude-code", "codex-cli", "lmstudio"})
        for backend in ("claude", "codex"):
            with self.subTest(backend=backend), self.assertRaises(SystemExit) as caught:
                self.run_main("--backend", backend)
            self.assertEqual(caught.exception.code, 2)


class MainPortErrorTest(unittest.TestCase):
    def test_port_error_exits_nonzero_and_closes(self):
        port = mock.Mock()
        port.read.side_effect = OSError("受信に失敗しました")
        with mock.patch("sys.argv", ["aiq_bridge.py", "--tty", "COM3"]), \
                mock.patch.object(bridge, "build_llm", return_value=fake_llm("{}")), \
                mock.patch.object(serial_port, "open_port", return_value=port), \
                mock.patch.object(bridge, "install_signal_handlers"), \
                mock.patch("sys.stderr"), self.assertRaises(SystemExit) as caught:
            bridge.main()
        self.assertIn("受信に失敗しました", str(caught.exception))
        port.close.assert_called_once_with()


if __name__ == "__main__":
    unittest.main()
