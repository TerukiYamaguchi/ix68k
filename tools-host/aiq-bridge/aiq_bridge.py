#!/usr/bin/env python3
"""AIQ ホスト側ブリッジ。

tty(エミュレータの PTY スレーブ、または実シリアルデバイス)から自然言語の指示を受け取り、
LLM に Human68k コマンド列へ変換させて返す。コマンドは実行せず、提案を返すだけ。

プロトコル(1 行 1 メッセージ、区切りは CR / LF、文字コードは Shift_JIS):
  ゲスト→ホスト: ASK <指示文>
  ホスト→ゲスト: MSG <回答の1行> を 0 行以上、CMD <コマンド> を 0 行以上、最後に END
  エラー時     : ERR <理由>(END は送らない)
"""

import argparse
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Callable

import docs_search
import serial_port

GUEST_ENCODING = "cp932"
LINE_TERMINATOR = b"\r\n"
MAX_LINE_BYTES = 255
MSG_WRAP_BYTES = 76
MAX_MESSAGE_LINES = 20
MESSAGE_TRUNCATED_LINE = "(以下省略)"
READ_TIMEOUT_SEC = 1.0
VERSION = "0.91"
DEFAULT_LMSTUDIO_MODEL = "qwen/qwen3-coder-30b"
DEFAULT_LMSTUDIO_URL = "http://localhost:1234/v1"
DEFAULT_CLAUDE_CODE_MODEL = "sonnet"
CLAUDE_CODE_COMMAND = "claude"
# 認証方式、課金先、接続先を変える変数が混ざらないよう、CLI にはここに挙げた変数だけを渡す
CLI_PASSED_ENV = (
    "HOME", "PATH", "USER", "LOGNAME", "SHELL", "TMPDIR", "LANG", "LC_ALL", "LC_CTYPE",
    "SYSTEMROOT", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "TEMP", "TMP", "PATHEXT", "COMSPEC",
    "HTTP_PROXY", "HTTPS_PROXY", "NO_PROXY", "http_proxy", "https_proxy", "no_proxy",
    "NODE_EXTRA_CA_CERTS", "SYSTEMDRIVE", "PROGRAMDATA", "PROGRAMFILES", "PROGRAMFILES(X86)",
    "HOMEDRIVE", "HOMEPATH",
)
CLAUDE_CODE_PASSED_ENV = CLI_PASSED_ENV + (
    "CLAUDE_CONFIG_DIR", "CLAUDE_CODE_OAUTH_TOKEN", "CLAUDE_CODE_GIT_BASH_PATH",
)
CODEX_CLI_PASSED_ENV = CLI_PASSED_ENV + ("CODEX_HOME",)
# Windows の .cmd / .bat は cmd.exe が引数を解釈し直すので使わない
BATCH_FILE_SUFFIXES = (".cmd", ".bat")
CLAUDE_SUBSCRIPTION_AUTH_METHODS = ("claude.ai", "oauth_token")
CLAUDE_SUBSCRIPTION_PROVIDER = "firstParty"
# Team と Enterprise は従量課金になる契約があり、区別できないので許可しない
CLAUDE_FLAT_RATE_PLANS = ("pro", "max")
# 利用者の設定を読まない指定。認証確認と送信で同じにして、使う認証がずれないようにする
CLAUDE_CODE_ISOLATION_ARGS = ("--safe-mode", "--setting-sources", "", "--strict-mcp-config")
CLI_LOG_CHARS = 500
DEFAULT_TIMEOUT_SEC = 60.0
MAX_OUTPUT_TOKENS = 1024
CLAUDE_EFFORT = "low"
CODEX_EFFORT = "low"
DEFAULT_CODEX_CLI_MODEL = "gpt-6.1-terra"
CODEX_CLI_COMMAND = "codex"
# `codex login status` がこの行を出すときだけ使う。API キーでのログインは従量課金になる
CODEX_CLI_CHATGPT_STATUS = "Logged in using ChatGPT"
# ツールをまとめて無効にする指定がないので、機能ごとに無効にする。
# code_mode_host が無効だと、コードを実行するツールは失敗する
CODEX_CLI_DISABLED_FEATURES = (
    "shell_tool", "unified_exec", "code_mode_host", "view_image", "apps", "plugins", "remote_plugin",
    "browser_use", "browser_use_external", "in_app_browser", "computer_use", "image_generation",
    "hooks", "multi_agent", "multi_agent_v2", "goals", "tool_suggest", "sleep_tool",
    "workspace_dependencies", "skill_mcp_dependency_install",
)
CODEX_CLI_SYSTEM_FILE = "system.md"
CODEX_CLI_SCHEMA_FILE = "schema.json"
CODEX_CLI_SETTINGS = (
    'web_search="disabled"',
    'approval_policy="never"',
    "project_doc_max_bytes=0",
    "include_environment_context=false",
    "include_permissions_instructions=false",
    "include_apps_instructions=false",
    "include_collaboration_mode_instructions=false",
    "skills.include_instructions=false",
    f'model_reasoning_effort="{CODEX_EFFORT}"',
    f'model_instructions_file="{CODEX_CLI_SYSTEM_FILE}"',
)
# これ以外の項目が出力にあれば、ツールが実行されたとみなす
CODEX_CLI_PASSIVE_ITEMS = ("agent_message", "reasoning", "error")
STOP_REASON_REFUSAL = "refusal"
STOP_REASON_MAX_TOKENS = "max_tokens"
FINISH_REASON_LENGTH = "length"
# 同じ文を延々と繰り返すモデルがあるため、繰り返しにペナルティを掛ける
LMSTUDIO_FREQUENCY_PENALTY = 0.3
# ゲストの SCC 受信リングは 256 バイトで、溢れると黙って捨てる。
# 応答は 1 行ずつ間隔を空けて書き、ゲストが画面出力している間に溢れないようにする
DEFAULT_LINE_INTERVAL_SEC = 0.1
# ゲストの RS-232C ドライバは受信バッファの残量に応じて XOFF / XON を送ってくる。
# 通信文には現れない(Shift_JIS の1・2バイト目にも使われない)ので、受信から取り除く
FLOW_CONTROL_BYTES = b"\x11\x13"
AIQ_REPLY_SCHEMA = {
    "type": "object",
    "properties": {
        "message": {"type": "string"},
        "commands": {"type": "array", "items": {"type": "string"}},
    },
    "required": ["message", "commands"],
    "additionalProperties": False,
}
SYSTEM_PROMPT_PATH = Path(__file__).parent / "prompts" / "system.md"
DEFAULT_DOCS_DIR = Path(__file__).resolve().parents[2] / "docs" / "x68k-usage"
DEFAULT_DOCS_BUDGET_CHARS = 6000
REFERENCE_HEADING = "## 参考資料"
HTTP_BAD_REQUEST = 400
CONTEXT_OVERFLOW_HINT = "context length"
QUESTION_HEADING = "## 質問"

THINK_PATTERN = re.compile(r"<think>.*?</think>", re.DOTALL)
CONTROL_PATTERN = re.compile(r"[\x00-\x1f\x7f]")

Llm = Callable[[str], str]


class BridgeError(Exception):
    """ゲストへ ERR として返す失敗。メッセージは短い英数字の理由。"""


def parse_request(raw_line: bytes) -> str:
    """受信した 1 行から指示文を取り出す。"""
    try:
        line = raw_line.decode(GUEST_ENCODING)
    except UnicodeDecodeError as exc:
        raise BridgeError("bad encoding") from exc
    command, _, argument = line.partition(" ")
    if command != "ASK" or not argument.strip():
        raise BridgeError("bad request")
    return argument.strip()


def parse_commands(commands: object) -> list[str]:
    """LLM が返した commands を検証済みのコマンド列にする。"""
    if not isinstance(commands, list):
        raise BridgeError("bad llm output")
    validated = []
    for command in commands:
        if not isinstance(command, str) or CONTROL_PATTERN.search(command):
            raise BridgeError("bad command")
        command = command.strip()
        if not command:
            continue
        try:
            encoded = command.encode(GUEST_ENCODING)
        except UnicodeEncodeError as exc:
            raise BridgeError("unencodable") from exc
        if len(encoded) > MAX_LINE_BYTES:
            raise BridgeError("command too long")
        validated.append(command)
    return validated


def wrap_message(message: object) -> list[str]:
    """回答文を画面幅で折り返した行にする。Shift_JIS に無い文字は ? にする。"""
    if not isinstance(message, str):
        raise BridgeError("bad llm output")
    lines: list[str] = []
    for paragraph in message.replace("\t", " ").splitlines():
        paragraph = CONTROL_PATTERN.sub("", paragraph).rstrip()
        current, current_bytes = "", 0
        for char in paragraph:
            char_bytes = len(char.encode(GUEST_ENCODING, "replace"))
            if current_bytes + char_bytes > MSG_WRAP_BYTES:
                lines.append(current)
                current, current_bytes = "", 0
            current += char
            current_bytes += char_bytes
        if current:
            lines.append(current)
    while lines and not lines[-1].strip():
        lines.pop()
    if len(lines) > MAX_MESSAGE_LINES:
        lines = lines[:MAX_MESSAGE_LINES] + [MESSAGE_TRUNCATED_LINE]
    return lines


def parse_llm_output(llm_text: str) -> tuple[list[str], list[str]]:
    """LLM 出力から (回答の行, 検証済みコマンド列) を取り出す。"""
    text = THINK_PATTERN.sub("", llm_text)
    start = text.find("{")
    if start < 0:
        raise BridgeError("bad llm output")
    try:
        # 先頭の JSON 1個だけを読む(モデルが後ろに重複や残骸を付けることがある)
        parsed, _ = json.JSONDecoder().raw_decode(text, start)
        if not isinstance(parsed, dict) or not ({"message", "commands"} & parsed.keys()):
            raise BridgeError("bad llm output")
    except json.JSONDecodeError as exc:
        raise BridgeError("bad llm output") from exc
    message_lines = wrap_message(parsed["message"]) if "message" in parsed else []
    commands = parse_commands(parsed.get("commands", []))
    return message_lines, commands


def format_reply(message_lines: list[str], commands: list[str]) -> bytes:
    lines = [f"MSG {line}" for line in message_lines]
    lines += [f"CMD {command}" for command in commands] + ["END"]
    return b"".join(line.encode(GUEST_ENCODING, "replace") + LINE_TERMINATOR for line in lines)


def format_error(reason: str) -> bytes:
    return f"ERR {reason}".encode(GUEST_ENCODING, "replace") + LINE_TERMINATOR


def handle_line(raw_line: bytes, llm: Llm) -> bytes:
    """1 行の受信データに対する応答バイト列を返す。例外は ERR 応答に変換する。"""
    try:
        instruction = parse_request(raw_line)
        return format_reply(*parse_llm_output(llm(instruction)))
    except BridgeError as exc:
        return format_error(str(exc))


def post_json(url: str, headers: dict, payload: dict, timeout: float) -> dict:
    request = urllib.request.Request(
        url,
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json", **headers},
    )
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            return json.loads(response.read())
    except urllib.error.HTTPError as exc:
        response_body = exc.read().decode("utf-8", "replace")
        exc.close()
        if exc.code == HTTP_BAD_REQUEST and CONTEXT_OVERFLOW_HINT in response_body:
            raise BridgeError("context too small") from exc
        raise BridgeError(f"api http {exc.code}") from exc
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        if isinstance(exc, TimeoutError) or isinstance(getattr(exc, "reason", None), TimeoutError):
            raise BridgeError("timeout") from exc
        raise BridgeError("api unreachable") from exc
    except json.JSONDecodeError as exc:
        raise BridgeError("bad api response") from exc


def extract_lmstudio_text(reply: dict) -> str:
    """OpenAI 互換の応答から回答テキストを取り出す。打ち切りは BridgeError にする。"""
    try:
        choice = reply["choices"][0]
        if choice.get("finish_reason") == FINISH_REASON_LENGTH:
            raise BridgeError("truncated")
        return choice["message"]["content"] or ""
    except (KeyError, IndexError, TypeError, AttributeError) as exc:
        raise BridgeError("bad api response") from exc


def make_lmstudio_llm(model: str, base_url: str, system_prompt: str, timeout: float) -> Llm:
    def ask(instruction: str) -> str:
        reply = post_json(
            f"{base_url.rstrip('/')}/chat/completions",
            {},
            {
                "model": model,
                "max_tokens": MAX_OUTPUT_TOKENS,
                "temperature": 0,
                "frequency_penalty": LMSTUDIO_FREQUENCY_PENALTY,
                "messages": [
                    {"role": "system", "content": system_prompt},
                    {"role": "user", "content": instruction},
                ],
            },
            timeout,
        )
        return extract_lmstudio_text(reply)

    return ask


def run_cli(command: list[str], stdin_text: str, env: dict[str, str], timeout: float,
            work_files: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    """LLM の CLI を 1 回実行する。利用者の作業ディレクトリの設定を拾わないよう、空の場所で起動する。"""
    try:
        with tempfile.TemporaryDirectory() as work_dir:
            for name, content in (work_files or {}).items():
                Path(work_dir, name).write_text(content, encoding="utf-8")
            return subprocess.run(
                command, input=stdin_text, capture_output=True, encoding="utf-8",
                errors="replace", cwd=work_dir, env=env, timeout=timeout,
            )
    except subprocess.TimeoutExpired as exc:
        raise BridgeError("timeout") from exc
    except OSError as exc:
        print(f"aiq-bridge: CLI を起動できません: {exc}", file=sys.stderr, flush=True)
        raise BridgeError("cli failed") from exc


def extract_claude_code_text(result: subprocess.CompletedProcess) -> str:
    """`claude -p --output-format json` の結果から、スキーマに沿った回答を JSON 文字列で返す。"""
    try:
        reply = json.loads(result.stdout)
        failed = result.returncode != 0 or reply.get("is_error")
        stop_reason = reply.get("stop_reason")
        api_status = reply.get("api_error_status")
        answer = reply.get("structured_output")
    except (ValueError, AttributeError) as exc:  # ValueError は桁数の多すぎる整数なども含む
        log_cli_failure(result)
        raise BridgeError("cli failed") from exc
    if stop_reason == STOP_REASON_REFUSAL:
        raise BridgeError("refused")
    if stop_reason == STOP_REASON_MAX_TOKENS:
        raise BridgeError("truncated")
    if failed:
        log_cli_failure(result)
        raise BridgeError(f"api http {api_status}" if api_status else "cli failed")
    if not isinstance(answer, dict):
        raise BridgeError("bad llm output")
    return json.dumps(answer, ensure_ascii=False)


def log_cli_failure(result: subprocess.CompletedProcess) -> None:
    """失敗の理由(未ログイン、利用枠切れなど)はゲストに送りきれないので、ホスト側に出す。"""
    detail = (result.stderr.strip() or result.stdout.strip())[:CLI_LOG_CHARS]
    print(f"aiq-bridge: CLI 失敗 (exit {result.returncode}): {detail}", file=sys.stderr, flush=True)


def claude_subscription_problem(executable: str, env: dict[str, str],
                                timeout: float = DEFAULT_TIMEOUT_SEC) -> str | None:
    """サブスクリプション以外の認証(API 課金など)なら、その理由を返す。認証ファイルは読まない。"""
    try:
        result = run_cli([executable, *CLAUDE_CODE_ISOLATION_ARGS, "auth", "status"], "", env,
                         timeout)
        status = json.loads(result.stdout)
        subscribed = (
            result.returncode == 0
            and status.get("loggedIn") is True
            and status.get("authMethod") in CLAUDE_SUBSCRIPTION_AUTH_METHODS
            and status.get("apiProvider") == CLAUDE_SUBSCRIPTION_PROVIDER
            and not status.get("apiKeySource")
            and status.get("subscriptionType") in CLAUDE_FLAT_RATE_PLANS
        )
    except (BridgeError, ValueError, AttributeError):
        return "claude の認証状態を確認できません(`claude auth status`)"
    if not subscribed:
        # 出力にはメールアドレスなどが含まれるので、表示しない
        return "claude が Pro / Max のサブスクリプションでログインしていません。`claude auth status` を確認してください"
    return None


def check_claude_subscription(executable: str, env: dict[str, str]) -> None:
    """起動時の確認。満たさなければ起動しない。"""
    problem = claude_subscription_problem(executable, env)
    if problem:
        raise SystemExit(problem)


def make_claude_code_llm(model: str, system_prompt: str, timeout: float) -> Llm:
    """Claude Code CLI を使う。認証は CLI 自身のログインに任せ、ブリッジは資格情報を扱わない。"""
    executable = shutil.which(CLAUDE_CODE_COMMAND)
    if not executable:
        raise SystemExit(f"{CLAUDE_CODE_COMMAND} コマンドが見つかりません")
    if executable.lower().endswith(BATCH_FILE_SUFFIXES):
        raise SystemExit(f"{executable} は使えません。ネイティブ版の Claude Code(claude.exe)を入れてください")
    env = {name: os.environ[name] for name in CLAUDE_CODE_PASSED_ENV if name in os.environ}
    check_claude_subscription(executable, env)
    command = [
        executable, "-p",
        # 利用者のカスタマイズ(CLAUDE.md、フック、MCP、設定ファイル)とツールをすべて無効にする
        *CLAUDE_CODE_ISOLATION_ARGS, "--tools", "",
        "--no-session-persistence",
        "--model", model,
        "--effort", CLAUDE_EFFORT,
        "--system-prompt", system_prompt,
        "--json-schema", json.dumps(AIQ_REPLY_SCHEMA),
        "--output-format", "json",
    ]

    def ask(instruction: str) -> str:
        # 起動後にログインが切り替わっても課金されないよう、毎回確認してから送る
        deadline = time.monotonic() + timeout  # 認証確認と回答を合わせた期限
        problem = claude_subscription_problem(executable, env, timeout)
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise BridgeError("timeout")
        if problem:
            print(f"aiq-bridge: {problem}", file=sys.stderr, flush=True)
            raise BridgeError("not subscribed")
        return extract_claude_code_text(run_cli(command, instruction, env, remaining))

    return ask


def extract_codex_cli_text(result: subprocess.CompletedProcess) -> str:
    """`codex exec --json` の出力(1 行 1 JSON)から、最後の回答を返す。"""
    answer, completed, failure = None, False, ""
    for line in result.stdout.splitlines():
        try:
            event = json.loads(line)
            event_type = event.get("type")
            item = event.get("item")
            item_type = item.get("type") if item is not None else None
        except (json.JSONDecodeError, AttributeError):
            continue
        if item_type is not None and item_type not in CODEX_CLI_PASSIVE_ITEMS:
            failure = f"ツールが実行されたため、結果を捨てます: {item_type}"
        elif item_type == "agent_message":
            answer = item.get("text")
        elif event_type == "turn.completed":
            completed = True
        elif event_type == "turn.failed":
            failure = failure or line
    if failure or result.returncode != 0 or not completed:
        if failure:
            print(f"aiq-bridge: {failure[:CLI_LOG_CHARS]}", file=sys.stderr, flush=True)
        else:
            log_cli_failure(result)
        raise BridgeError("cli failed")
    if not isinstance(answer, str):
        raise BridgeError("bad llm output")
    return answer


def codex_login_problem(executable: str, env: dict[str, str],
                        timeout: float = DEFAULT_TIMEOUT_SEC) -> str | None:
    """ChatGPT 以外のログイン(API キーなど)なら、その理由を返す。認証ファイルは読まない。"""
    try:
        result = run_cli([executable, "login", "status"], "", env, timeout)
    except BridgeError:
        return "codex のログイン状態を確認できません(`codex login status`)"
    lines = (result.stdout + "\n" + result.stderr).splitlines()
    if result.returncode != 0 or CODEX_CLI_CHATGPT_STATUS not in (line.strip() for line in lines):
        # 出力には API キーの一部が含まれることがあるので、表示しない
        return "codex が ChatGPT でログインしていません。`codex login status` を確認してください"
    return None


def make_codex_cli_llm(model: str, system_prompt: str, timeout: float) -> Llm:
    """Codex CLI を使う。認証は CLI 自身のログインに任せ、ブリッジは資格情報を扱わない。"""
    executable = shutil.which(CODEX_CLI_COMMAND)
    if not executable:
        raise SystemExit(f"{CODEX_CLI_COMMAND} コマンドが見つかりません")
    if executable.lower().endswith(BATCH_FILE_SUFFIXES):
        raise SystemExit(f"{executable} は使えません。ネイティブ版の Codex CLI(codex.exe)を入れてください")
    env = {name: os.environ[name] for name in CODEX_CLI_PASSED_ENV if name in os.environ}
    problem = codex_login_problem(executable, env)
    if problem:
        raise SystemExit(problem)
    command = [
        executable, "exec",
        "--ignore-user-config", "--ignore-rules", "--ephemeral", "--skip-git-repo-check",
        "-s", "read-only", "--color", "never", "--json", "--no-subagents",
        "-m", model,
        "--output-schema", CODEX_CLI_SCHEMA_FILE,
    ]
    for feature in CODEX_CLI_DISABLED_FEATURES:
        command += ["--disable", feature]
    for setting in CODEX_CLI_SETTINGS:
        command += ["-c", setting]
    command.append("-")  # 指示は標準入力から読む
    work_files = {
        CODEX_CLI_SYSTEM_FILE: system_prompt,
        CODEX_CLI_SCHEMA_FILE: json.dumps(AIQ_REPLY_SCHEMA),
    }

    def ask(instruction: str) -> str:
        deadline = time.monotonic() + timeout  # ログインの確認と回答を合わせた期限
        problem = codex_login_problem(executable, env, timeout)
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise BridgeError("timeout")
        if problem:
            print(f"aiq-bridge: {problem}", file=sys.stderr, flush=True)
            raise BridgeError("not subscribed")
        return extract_codex_cli_text(run_cli(command, instruction, env, remaining, work_files))

    return ask


def write_paced(port, reply: bytes, line_interval: float) -> None:
    """応答を 1 行ずつ、間隔を空けて書く。"""
    lines = reply.split(LINE_TERMINATOR)[:-1]
    for index, line in enumerate(lines):
        if index:
            time.sleep(line_interval)
        port.write(line + LINE_TERMINATOR)


def serve(port, llm: Llm, line_interval: float = DEFAULT_LINE_INTERVAL_SEC) -> None:
    """ポートを読み続け、1 行ごとに応答する。相手の切断(PTY の EOF など)で戻る。"""
    buffer = b""
    while True:
        chunk = port.read(READ_TIMEOUT_SEC)
        if chunk is None:
            return
        buffer += chunk.translate(None, FLOW_CONTROL_BYTES)
        # CR / LF のどちらでも区切る。CRLF は空行が挟まるだけなので無視する
        *lines, buffer = re.split(rb"[\r\n]", buffer)
        if len(buffer) > MAX_LINE_BYTES * 4:
            buffer = b""
            port.write(format_error("line too long"))
        for line in lines:
            if line:
                reply = handle_line(line, llm)
                # 切り分け用: 受信した生の 1 行と応答のバイト数を残す
                print(f"aiq-bridge: RX {line!r}", file=sys.stderr, flush=True)
                print(f"aiq-bridge: TX {len(reply)} bytes {reply[:60]!r}", file=sys.stderr, flush=True)
                write_paced(port, reply, line_interval)


def with_reference_docs(llm: Llm, index: docs_search.DocsIndex, budget_chars: int) -> Llm:
    """質問に関連する資料の断片を「参考資料」として付けて LLM に渡す。"""

    def ask(instruction: str) -> str:
        chunks = index.search(instruction, budget_chars)
        if not chunks:
            return llm(instruction)
        reference = docs_search.format_reference(chunks)
        return llm(f"{REFERENCE_HEADING}\n\n{reference}\n\n{QUESTION_HEADING}\n\n{instruction}")

    return ask


DEFAULT_MODELS = {
    "claude-code": DEFAULT_CLAUDE_CODE_MODEL,
    "codex-cli": DEFAULT_CODEX_CLI_MODEL,
    "lmstudio": DEFAULT_LMSTUDIO_MODEL,
}


def build_llm(args: argparse.Namespace) -> Llm:
    system_prompt = SYSTEM_PROMPT_PATH.read_text(encoding="utf-8")
    model = args.model or DEFAULT_MODELS[args.backend]
    if args.backend == "claude-code":
        llm = make_claude_code_llm(model, system_prompt, args.timeout)
    elif args.backend == "codex-cli":
        llm = make_codex_cli_llm(model, system_prompt, args.timeout)
    else:
        llm = make_lmstudio_llm(model, args.lmstudio_url, system_prompt, args.timeout)
    if args.no_docs:
        return llm
    docs_dir = Path(args.docs)
    if not docs_dir.is_dir():
        print(f"aiq-bridge: 資料ディレクトリがありません。資料なしで動作します: {docs_dir}", file=sys.stderr)
        return llm
    index = docs_search.DocsIndex(docs_dir)
    print(f"aiq-bridge: 資料 {len(index.chunks)} 断片を読み込みました: {docs_dir}", file=sys.stderr)
    return with_reference_docs(llm, index, args.docs_budget)


def exit_on_signal(signum: int, _frame: object) -> None:
    # 例外で抜けることで、subprocess.run が実行中の CLI を停止する
    raise SystemExit(128 + signum)


def install_signal_handlers() -> None:
    for name in ("SIGTERM", "SIGHUP"):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), exit_on_signal)


def main() -> int:
    parser = argparse.ArgumentParser(description="AIQ ホスト側ブリッジ")
    parser.add_argument("--version", action="version", version=f"aiq-bridge {VERSION}")
    parser.add_argument("--tty", required=True, help="PTY、シリアルデバイス、または COM ポート名")
    parser.add_argument("--baud", type=int, choices=serial_port.BAUD_RATES,
                        help="通信速度。省略時は macOS / Linux では変更せず、Windows では 9600")
    parser.add_argument("--backend", choices=list(DEFAULT_MODELS), default="claude-code")
    parser.add_argument("--model", help="モデル名(省略時はバックエンドごとの既定値)")
    parser.add_argument("--lmstudio-url", default=DEFAULT_LMSTUDIO_URL)
    parser.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT_SEC)
    parser.add_argument("--line-interval", type=float, default=DEFAULT_LINE_INTERVAL_SEC,
                        help="応答の 1 行ごとの送信間隔(秒)。ゲストの受信バッファ溢れを防ぐ")
    parser.add_argument("--docs", default=str(DEFAULT_DOCS_DIR), help="操作資料のディレクトリ")
    parser.add_argument("--no-docs", action="store_true", help="操作資料を参照しない")
    parser.add_argument("--docs-budget", type=int, default=DEFAULT_DOCS_BUDGET_CHARS,
                        help="1 回の質問に付ける資料の最大文字数")
    args = parser.parse_args()

    # Windows のコンソールで表せない文字があっても、ログの出力で止まらないようにする
    sys.stderr.reconfigure(errors="backslashreplace")
    install_signal_handlers()
    llm = build_llm(args)
    port = serial_port.open_port(args.tty, args.baud)
    print(f"aiq-bridge: {args.tty} backend={args.backend}", file=sys.stderr)
    try:
        serve(port, llm, args.line_interval)
    except OSError as exc:
        raise SystemExit(f"aiq-bridge: {exc}") from exc
    finally:
        port.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
