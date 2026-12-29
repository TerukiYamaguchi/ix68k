# AIQ ブリッジ 設計

## 1. 目的と対象範囲

- この文書が定める対象: ホスト側ブリッジ `tools-host/aiq-bridge` の LLM バックエンド(特に CLI を実行するもの)、
  資料参照、シリアルポートの扱い
- 対象外・非目標: ゲスト側の `AIQ.X`
- 利用者から見える制約: `claude-code` / `codex-cli` は、ホストに Claude Code / Codex CLI を入れ、利用者本人の
  アカウントでログインして使う。利用量はそのアカウントの利用枠から消費される

通信プロトコル、起動方法、資料参照のオプションは `tools-host/aiq-bridge/README.md` を参照する。

## 2. 実装状態

| 項目 | 状態 | 補足 |
| --- | --- | --- |
| `lmstudio` バックエンド | ✅ | |
| `claude-code` バックエンド | ✅ | |
| Windows のホスト | 🔄 | 実装済み。Windows 上と実機では未確認 |
| `codex-cli` バックエンド | ✅ | #22。ix68k 上の `AIQ.X` との往復を確認済み(2026-12-29) |

## 3. 設計の要点

- バックエンドは「指示文を受け取り、LLM の出力テキストを返す関数」(`Llm`)にそろえる。出力の検証
  (`parse_llm_output`)と資料の付加(`with_reference_docs`)は全バックエンド共通で、バックエンドは関与しない。
- CLI バックエンドは、指示ごとに認証確認を行う。Claude Code は回答のため CLI を起動し、Codex も指示ごとに CLI を起動する。会話は引き継がない。
- 従量課金の API を直接呼ぶバックエンドは持たない。意図しない高額な課金を防ぐため。
- 認証は CLI 自身に任せる。ブリッジはログイン情報やトークンを読まず、保存も中継もしない。
- ホストでは何も実行させない。コマンドはゲストで利用者が確認して実行する。

## 4. 構成とデータモデル

```
ゲスト AIQ.X --ASK--> serve --> Llm(指示文) --> claude -p / codex exec
                                   ^                          |
                                   +-- extract_*_text <-- stdout(JSON)
```

どちらも `run_cli` で単発プロセスを実行し、作業ディレクトリ、環境、期限、起動失敗を扱う。

## 5. インターフェース

### オプション

`--backend` は `claude-code`(既定)、`codex-cli`、`lmstudio` から選ぶ。`--model` の既定は順に `sonnet`、
`gpt-6.1-terra`、`qwen/qwen3-coder-30b`。`--timeout` は共通(既定 60 秒)。
ゲストの受信タイムアウトは 90 秒なので、それより短くする。

### `claude` の起動引数

| 引数 | 目的 |
| --- | --- |
| `-p` | 非対話で 1 回実行する |
| `--safe-mode` | CLAUDE.md、フック、プラグイン、スキルなどのカスタマイズを無効にする |
| `--setting-sources ""` | 利用者・プロジェクトの設定ファイル(`env`、`apiKeyHelper` を含む)を読まない |
| `--strict-mcp-config` | MCP サーバーを読み込まない |
| `--tools ""` | 組み込みツールをすべて無効にする |
| `--no-session-persistence` | 会話をディスクに残さない |
| `--model` / `--effort low` | モデルと思考量 |
| `--system-prompt` | `prompts/system.md` で置き換える |
| `--json-schema` | `message` と `commands` のスキーマ |
| `--output-format json` | 結果を JSON 1 個で受け取る |

`--bare` は使わない(サブスクリプションのログインを使えなくなる)。

指示文は引数ではなく標準入力で渡す(`-` で始まる指示がオプションと解釈されるのを防ぐ)。

管理者が配布する設定(managed settings)と、管理者が強制するプラグインのフックは、上の引数では無効にできない。
管理者がそれらを設定した端末では、指示を契機にホストのコマンドが実行され得る。

### `claude` の環境と作業ディレクトリ

- 子プロセスに渡す環境変数は、次の許可リストにあるものだけにする。認証方式、課金先、接続先を変える変数は
  渡さない。
  - 基本: `HOME`、`PATH`、`USER`、`LOGNAME`、`SHELL`、`TMPDIR`、`LANG`、`LC_ALL`、`LC_CTYPE`
  - Windows: `SYSTEMROOT`、`USERPROFILE`、`APPDATA`、`LOCALAPPDATA`、`TEMP`、`TMP`、`PATHEXT`、`COMSPEC`
  - ネットワーク: `HTTP_PROXY`、`HTTPS_PROXY`、`NO_PROXY`(小文字も)、`NODE_EXTRA_CA_CERTS`
  - Claude Code の認証と設定の場所: `CLAUDE_CONFIG_DIR`、`CLAUDE_CODE_OAUTH_TOKEN`
- 作業ディレクトリは呼び出しごとに作る空の一時ディレクトリ。ブリッジを起動した場所の設定を拾わない。

### 起動時の認証確認

起動時に `claude auth status` を、指示を送るときと同じ環境変数と、同じ設定の除外
(`--safe-mode`、`--setting-sources ""`、`--strict-mcp-config`)で実行する。確認と送信で認証がずれないようにする。次のすべてを満たさなければ、
理由を出して終了する(`ASK` は受け付けない)。認証ファイルは読まない。

- 終了コードが 0 で、出力が JSON オブジェクト
- `loggedIn` が true
- `authMethod` が `claude.ai` か `oauth_token`
- `apiProvider` が `firstParty`
- `apiKeySource` がない
- `subscriptionType` が `pro` か `max`

Team と Enterprise は、従量課金になる契約があり、ブリッジからは区別できないので対象外にする。契約の種類が
分からない認証(取得できない `CLAUDE_CODE_OAUTH_TOKEN` など)も起動しない。上限超過分の追加利用が有効かどうかは
この確認では分からないので、利用者が確認する。

起動後にログインが切り替わっても課金されないよう、指示を送る直前にも毎回同じ確認をする。満たさなければ送らず、
ゲストへ `ERR not subscribed` を返して、理由をホストの stderr に出す。
`--timeout` は認証確認と回答を合わせた期限とする。認証確認に使った時間は、回答を待つ時間から差し引く。

### Codex CLI

起動時と指示を送る直前に `codex login status` を実行し、終了コードが 0 で `Logged in using ChatGPT` の行が
ある場合だけ進む。満たさなければ、起動時は終了し、待受中は `ERR not subscribed` を返す。確認と送信は
別プロセスなので、認証の一致は保証しない。`--timeout` は確認と回答を合わせた期限。

回答は `codex exec --json` で取る。引数は `--ignore-user-config --ignore-rules --ephemeral
--skip-git-repo-check -s read-only --no-subagents --output-schema`、機能ごとの `--disable`、`-c` の設定。
指示は標準入力で渡し、空の一時ディレクトリで実行する。環境変数は許可リストと `CODEX_HOME` だけを渡す。
専用の `CODEX_HOME` は設けず、利用者のログインを使う。

方針: 認証と隔離を厳密に保証しようとせず、残る危険と課金の可能性は README で知らせる。
app-server 方式は採らない(0.179.0 では、機能を無効にしてもファイル編集やサブエージェントのツールが
モデルに渡った)。

### 資料参照

起動時に次の資料を読み、見出しごとの断片にする。`lmstudio` を含む全バックエンドで共通。

| 資料 | 文字コード | 見出し | コマンド名(指示にあれば優先する) |
| --- | --- | --- | --- |
| `--docs` の `guide/`、`official/`、`freeware/`、`development/` の `*.md` | UTF-8 | `#`〜`###` | frontmatter の `exe` |
| `--docs` の 2 つ上の `tools-x68k/*/README.TXT` | CP932 | `●` | ディレクトリ名 |

- `tools-x68k` の場所は `--docs` から求める。リポジトリと配布 ZIP の展開先で配置が同じためである。
  ディレクトリがなければ読まない。
- `tools-host/` の文書はホスト用の操作が中心なので読まない。
- ゲスト用ツールの `README.TXT` にもホスト側の操作が書かれているので、`prompts/system.md` で、ホストで使う
  コマンドを `commands` に入れないよう指示する。これは LLM への指示であり、保証はしない。実行前にゲストで
  利用者が確認する。

### シリアルポート

`--tty` に指定したポートを、ホストの OS に合わせて開く。通信は 8 ビット、パリティなし、ストップビット 1。

| ホスト | 指定する名前 | 開き方 |
| --- | --- | --- |
| macOS / Linux | `/dev/...`(PTY、シリアルデバイス) | `termios` の raw モード |
| Windows | `COM3` など | Win32 API(`ctypes`)。外部ライブラリは使わない |

`--baud` は `75` `150` `300` `600` `1200` `2400` `4800` `9600` `19200` から選ぶ。

| ホスト | `--baud` なし | `--baud` あり |
| --- | --- | --- |
| macOS / Linux | 速度などの設定を変えない(PTY 向け) | 速度を設定し、モデム制御線を無視、RTS/CTS なし、XON/XOFF で送信を止める |
| Windows | 9600 として扱う | 指定の速度 |

Windows では DTR と RTS を有効にし、CTS による制御はしない。ホストからの送信は、相手の XOFF で止め、XON で再開する。

Windows 版の ix68k には RS-232C の接続機能がないので、Windows のホストで使える相手は実機だけである。

### Windows の `claude`

`claude` が `.cmd` / `.bat`(npm で入れた場合)のときは起動しない。`cmd.exe` を経由すると引数が正しく渡らず、
指示以外の引数でもコマンドとして解釈される恐れがあるため、ネイティブ版(`claude.exe`)を必要とする。

子プロセスに渡す環境変数の許可リストには、Windows 用に `SYSTEMDRIVE`、`PROGRAMDATA`、`PROGRAMFILES`、
`PROGRAMFILES(X86)`、`HOMEDRIVE`、`HOMEPATH`、`CLAUDE_CODE_GIT_BASH_PATH` も含める。

## 6. 動作仕様

### Claude Code

起動時に `claude` が見つからないか、認証確認(5 節)に失敗すれば、メッセージを出して終了する。

呼び出し結果は、上の行を優先して判定する。

| 条件 | ゲストへの応答 |
| --- | --- |
| 送信直前の認証確認に失敗 | `ERR not subscribed`(送らない) |
| タイムアウト | `ERR timeout` |
| CLI を起動できない | `ERR cli failed` |
| 出力が JSON オブジェクトでない(読めない数値を含む) | `ERR cli failed` |
| `stop_reason` が `refusal` | `ERR refused` |
| `stop_reason` が `max_tokens` | `ERR truncated` |
| 終了コードが 0 以外または `is_error`、`api_error_status` あり | `ERR api http <code>` |
| 終了コードが 0 以外または `is_error`、それ以外 | `ERR cli failed` |
| `structured_output` がオブジェクトでない | `ERR bad llm output` |
| 上記以外 | `structured_output` を共通の検証に渡す |

`ERR cli failed` と `ERR api http <code>` のときは、原因(未ログイン、利用枠切れなど)をホストの stderr に出す。
stderr が空なら stdout の先頭を出す。

### Codex CLI

| 条件 | ゲストへの応答 |
| --- | --- |
| 送信直前のログインの確認に失敗 | `ERR not subscribed`(送らない) |
| タイムアウト | `ERR timeout` |
| CLI を起動できない、終了コードが 0 以外、`turn.failed`、`turn.completed` がない | `ERR cli failed` |
| 出力にツールの実行がある | `ERR cli failed` |
| 最終回答がない | `ERR bad llm output` |
| 上記以外 | 最後の `agent_message` を共通の検証に渡す |

### シリアルポート

ポートを開けない、速度を設定できないときは、理由を出して終了する。

送信には期限を設ける(10 秒に、設定した速度で 1 バイトずつ送る時間を加える)。相手が XOFF を送ったまま
XON が来ない場合などに、期限を過ぎたら理由を出して非 0 で終了する。Windows の受信と送信の API が失敗した
場合も同じで、エラー番号を出す。PTY の相手が閉じた場合は、正常終了する。ポートは終了時に閉じる。

ブリッジの実行には Python 3.10 以上が要る。

## 7. 実装上の対応

| 役割 | 主な実装箇所 | 責務 |
| --- | --- | --- |
| シリアルポート | `tools-host/aiq-bridge/serial_port.py` の `PosixPort` / `WindowsPort` / `open_port` | 開く、設定、読み書き |
| CLI の実行 | `tools-host/aiq-bridge/aiq_bridge.py` の `run_cli` | 作業ディレクトリ、環境変数、タイムアウト |
| Claude Code | 同 `make_claude_code_llm` / `extract_claude_code_text` | 引数の組み立て、結果の解釈 |
| Codex CLI | 同 `make_codex_cli_llm` / `codex_login_problem` / `extract_codex_cli_text` | ログインの確認、引数の組み立て、結果の解釈 |
| バックエンドの選択 | 同 `DEFAULT_MODELS` / `build_llm` | 名前と既定モデル |
| 資料参照 | `tools-host/aiq-bridge/docs_search.py` の `DocsIndex` | 収集、断片化、検索 |

## 8. 互換性・既知の制約

- CLI や認証確認を使うため、応答まで待ち時間が長くなり得る。
- `claude` の引数と出力形式は CLI の版に依存する。確認した版は Claude Code 2.1.358。
  引数が使えない版では `ERR cli failed` になり、原因はホストの stderr に出る。
- 確認した `codex` は 0.179.0。コード実行のツール(`exec`)はモデルに渡る。実行用のプロセスを無効にしている
  ため失敗する想定だが、実行されないことは未確認。`CODEX_HOME` の `AGENTS.md` はモデルに送られる。
- Codex の利用条件は [OpenAI の認証の説明](https://learn.chatgpt.com/docs/auth) に従う。
- タイムアウトと、ブリッジの終了(`SIGINT` / `SIGTERM`)では、実行中の CLI を停止する。停止するのは
  ブリッジが直接起動したプロセスである。`SIGKILL` でブリッジを止めた場合は残る。
- Windows の処理は、Win32 API をモックにした単体テストだけで確認している。Windows 上では未確認。
- 利用者本人が自分のアカウントで使うことを想定する。利用条件は
  [Anthropic の説明](https://code.claude.com/docs/en/legal-and-compliance)に従う。

## 9. テストと受入条件

| 観点 | テスト | 期待結果 |
| --- | --- | --- |
| 引数、標準入力、環境変数、作業ディレクトリ、作業ファイル | `tests/test_aiq_bridge.py`(`subprocess.run` をモック) | 5 節のとおり |
| 結果の判定 | 同上 | 6 節の表のとおり |
| 認証確認 | `tests/test_aiq_bridge.py`（CLI をモック） | API キー、未ログイン、判定不能、許可対象外の契約では起動・送信しない。送信直前にも確認し共通期限を守る |
| Codex のログイン確認 | `tests/test_aiq_bridge.py`（CLI をモック） | ChatGPT 以外では起動しない。送信直前に変わっていれば送らない |
| Codex の引数と結果の判定 | 同上 | 5 節と 6 節のとおり |
| `lmstudio` の送信先 | 同上 | 既定は `localhost`。認証ヘッダーを付けない |
| 終了時の後始末 | `tests/test_aiq_bridge.py`（実プロセスに `SIGTERM` を送る） | 子プロセスが残らない |
| 資料の収集と読み込み | `tests/test_docs_search.py` | 5 節の資料を CP932 を含めて読み、コマンド名で優先する |
| バックエンドの選択 | `tests/test_aiq_bridge.py` | 既定は `claude-code`。`claude` / `codex` は指定できない |
| ツールが実行されないこと | 手動。実 CLI にファイルの読み書きを指示する | 読み書きされない |
| シリアルポート | `tests/test_serial_port.py`(POSIX は PTY、Windows は API をモック) | 5 節のとおり |
| Windows 上の動作 | 手動。実機と接続し、配布 ZIP を作る | `CMD` / `MSG` と `END` が返り、ZIP の検証が通る |
| 実 CLI との往復 | 手動。PTY 経由で `ASK` を送る | `CMD` / `MSG` と `END` が返る |

## 10. 根拠資料

- 一次資料: `claude --help`(2.1.358)、
  [Claude Code の非対話実行](https://code.claude.com/docs/en/headless)
- `codex exec --help`、`codex debug prompt-input`(0.179.0)、
  [Codex の非対話実行](https://learn.chatgpt.com/docs/non-interactive-mode)、
  [Codex App Server](https://learn.chatgpt.com/docs/app-server)
- [Codex のプラン別利用条件](https://help.openai.com/en/articles/11369540-using-codex-with-your-chatgpt-plan)、
  [Plus / Pro のクレジット](https://help.openai.com/en/articles/12642688-chatgpt-rate-card-for-plus-pro-and-business)
- 参照実装: なし

## 11. 更新履歴

| 日付 | 変更内容 |
| --- | --- |
| 2026-12-29 | 初版。CLI バックエンドを追加 |
| 2026-12-29 | Codex の未解決指摘、認証と追加課金の制約、実装保留条件を追記 |
| 2026-12-29 | 追加費用の注意書きを前提に、app-server による認証・利用再開の設計案を追記 |
| 2026-12-29 | app-server 方式をやめ、`codex exec` で実装。従量課金の可能性と残る危険は README で知らせる |
| 2026-12-29 | 資料参照に `tools-x68k/*/README.TXT` を追加(#23) |
