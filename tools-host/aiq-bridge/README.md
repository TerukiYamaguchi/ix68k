# aiq-bridge

AIQ のホスト側ブリッジ。シリアル(tty)で受け取った自然言語の指示を LLM で Human68k のコマンド列に変換して返す。
コマンドは実行せず、提案を返すだけ。依存は Python 3 標準ライブラリのみ(3.10 以上)。

バージョン 0.91（`python3 aiq_bridge.py --version` で表示）。

AIQ は 2 つのプログラムで動く。

```
X68000 側の AIQ.X  <-- RS-232C -->  ホスト側の aiq_bridge.py  -->  LLM
```

## 「AIQ を動かして」と頼まれたら(AI エージェント向け手順)

利用者が細かく指定しなければ、**ix68k(エミュレータ)と `claude-code` バックエンド**で動かす。
「実機」と言われたら「X68000 実機で動かす」の節に従う。

パスは、配布 ZIP の展開先またはリポジトリの最上位から書く。

### 1. 使う LLM を決める

`claude auth status` を実行し、`"loggedIn": true`、`"authMethod": "claude.ai"` で `"subscriptionType"` が
`pro` か `max` なら `claude-code` が候補になる(出力にはメールアドレスが含まれるので、そのまま貼らない)。
**起動する前に、上限超過分の追加利用が無効であることを利用者に確認する。** 有効だと、超えた分は課金される。
使えなければ、どれを使うかを利用者に聞く。

| `--backend` | 必要なもの |
|---|---|
| `claude-code` | Claude Code と、利用者本人の Claude Pro / Max でのログイン |
| `codex-cli` | Codex CLI と、利用者本人の ChatGPT でのログイン(「従量課金される可能性がある場合」を先に確認する) |
| `lmstudio` | LM Studio のローカルサーバー(「LM Studio で使う」の節) |

ログインは利用者にしてもらう。エージェントが認証情報を読んだり入力したりしない。

### 2. 起動ディスクの用意

利用者の Human68k の起動ディスクを**コピー**し、コピーに `AIQ.X` を入れる(元のディスクには書き込まない)。
起動ディスクが分からなければ利用者に聞く。`AIQ.X` は、配布 ZIP では `tools-x68k/aiq/AIQ.X`、
リポジトリでは `tools-x68k/aiq/aiq.x`。

```
cp <起動ディスク>.XDF /tmp/aiq_boot.XDF
# 配布 ZIP の例。リポジトリではコピー元を tools-x68k/aiq/aiq.x にする
tools-host/hu68disk/hu68disk copy /tmp/aiq_boot.XDF tools-x68k/aiq/AIQ.X /AIQ.X
```

リポジトリで `hu68disk` が無ければ、`make -C tools-host/hu68disk` でビルドする。

### 3. ix68k を起動する(バックグラウンドで動かし続ける)

`X68K_RS232_PTY=1` を付けて起動し、ログに出る `RS-232C PTY slave: /dev/...` のパスを控える。
ROM などの設定(`ix68k.cfg`)は、利用者の環境にあるものを使う。

```
# 配布 ZIP(macOS)
X68K_RS232_PTY=1 ix68k.app/Contents/MacOS/ix68k -fd0 /tmp/aiq_boot.XDF
# 配布 ZIP(Linux)
X68K_RS232_PTY=1 ./ix68k -fd0 /tmp/aiq_boot.XDF
# リポジトリ
X68K_RS232_PTY=1 tools-host/dev/run_x68000.sh -fd0 /tmp/aiq_boot.XDF
```

### 4. ブリッジを起動する(バックグラウンドで動かし続ける)

```
python3 tools-host/aiq-bridge/aiq_bridge.py --tty <3 で控えたパス> --backend claude-code
```

stderr に `aiq-bridge: <パス> backend=claude-code` が出れば準備できている。

### 5. 確認する

`A>` が出たら、ゲストで `AIQ show files on drive A` を実行する(利用者に入力してもらうか、MCP で操作する)。
`次のコマンドを実行します:` と `DIR A:` が出れば成功。ブリッジの stderr には `RX`(受信)と `TX`(応答)が出る。
コマンドを実行するかどうか(`y` / `N`)は利用者が決める。

利用者には、起動したままのプロセス、使ったディスクのコピー、`AIQ <指示文>` の使い方を伝える。
ix68k を終了するとブリッジも終了する。

### うまくいかないとき

| 症状 | 確認すること |
|---|---|
| ディスクから起動できない | `-fd0` に起動ディスクを指定しているか |
| ブリッジがすぐ終了する | stderr のメッセージ(未ログイン、`claude` が無いなど) |
| `ホストからの応答がありません` | ブリッジが動いているか、`--tty` のパスが今回の起動ログと同じか |
| `ホストがエラーを返しました: ...` | ブリッジの stderr と「プロトコル」の節の `ERR` の理由 |

## X68000 実機で動かす

**この手順は、実機では一度も確認していない。**

ホストは macOS / Linux / Windows。Windows の手順は「Windows のホストで実機につなぐ」にある。

### 用意するもの

- Human68k が起動する X68000 と、ブリッジを動かすホスト(macOS / Linux / Windows)
- RS-232C の**クロス(ヌルモデム)ケーブル**と、ホスト側の USB シリアル変換器(本体側の端子の形に合わせる)
- `AIQ.X` を実機へ移す手段(フロッピー、SD カードを使う SCSI 代替機器など)

### 手順

1. `AIQ.X` を実機の `PATH` の通ったディレクトリへコピーする。
2. 実機の通信条件を設定する。`AIQ.X` は通信条件を変えないので、ここで決めた値で通信する。

   ```
   SPEED 9600 B8 PN S1 XON
   ```

3. ホストでシリアルデバイス名を調べる(macOS は `ls /dev/cu.*`、Linux は `ls /dev/ttyUSB*`)。
4. ブリッジを起動する。`--baud` は手順 2 と同じ値にする。macOS では `/dev/tty.*` でなく `/dev/cu.*` を指定する(`tty.*` は開くときに待たされる)。

   ```
   python3 tools-host/aiq-bridge/aiq_bridge.py --tty /dev/cu.usbserial-XXXX --baud 9600 --backend claude-code
   ```

5. 実機で `AIQ show files on drive A` を実行する。

応答が無い、または文字が化けるときは、両側の速度とデータ長・パリティ・ストップビット、ケーブルがクロスかを
確認する。文字が欠けるときは `--line-interval 0.3` のように送信間隔を広げる。

### Windows のホストで実機につなぐ

**Windows 上では一度も動かしていない。** Windows 版の ix68k には RS-232C の接続機能がないので、
Windows で使える相手は実機だけである。

1. Python 3.10 以上を入れる(`py -3 --version` で確認する)。`claude-code` を使うときは、ネイティブ版の Claude Code(`claude.exe`)を入れてログインする
   (npm で入れた `claude.cmd` は使えない)。
2. 上の手順 1・2 で、実機に `AIQ.X` を入れて通信条件を設定する。
3. デバイスマネージャーの「ポート (COM と LPT)」で、USB シリアル変換器の番号(`COM3` など)を調べる。
4. 配布 ZIP の展開先で、ブリッジを起動する。

   ```
   py -3 tools-host\aiq-bridge\aiq_bridge.py --tty COM3 --baud 9600 --backend claude-code
   ```

5. 実機で `AIQ show files on drive A` を実行する。

## 使い方

```
# エミュレータ側: X68K_RS232_PTY=1 で起動し、ログの "RS-232C PTY slave: /dev/ttysNNN" を控える
# Claude Code(Claude のサブスク。API キー不要)
python3 aiq_bridge.py --tty /dev/ttysNNN --backend claude-code
# Codex CLI(ChatGPT のログイン。API キー不要)
python3 aiq_bridge.py --tty /dev/ttysNNN --backend codex-cli
# LM Studio (OpenAI 互換 API, 既定 http://localhost:1234/v1)
python3 aiq_bridge.py --tty /dev/ttysNNN --backend lmstudio --model qwen/qwen3-coder-30b
```

実機との接続は「X68000 実機で動かす」の節を参照する。

`--backend` を省略すると `claude-code` になる。従量課金の API を直接呼ぶバックエンドは、意図しない高額な課金を
防ぐため用意していない。

既定モデル: claude-code は `sonnet`、codex-cli は `gpt-6.1-terra`、lmstudio は `qwen/qwen3-coder-30b`。

## 従量課金される可能性がある場合

`claude-code` と `codex-cli` はサブスクリプションの利用枠を使うが、次のような場合は従量課金される可能性があります。
ブリッジからは止められないので、利用者が確認してください。

- Claude で上限超過分の追加利用を有効にしていて、利用枠を超えた場合
- ChatGPT の利用枠を超えて、保有クレジットが自動的に消費される場合。自動補充が有効なら追加購入も発生する
  (自動補充を無効にしても、保有クレジットの消費は止まらない)
- 従量制の契約がある ChatGPT の Business や Enterprise などで `codex-cli` を使う場合(ログインの確認では
  プランが分からないので、起動は拒否しない)
- ログインの確認と指示の送信の間に、CLI のログインを API キーに切り替えた場合
- Codex の認証情報の保存先を設定ファイルで変えていて、古い API キーの認証情報がファイルに残っている場合
  (ログインの確認と回答で、別の認証を使うことがある)

## Claude Code(サブスク)

`--backend claude-code` は、指示ごとに公式の `claude -p` を実行する。使えるのは Claude の Pro と Max だけで、
Team と Enterprise は従量課金になる契約があるため起動しない。Claude Code を入れ、自分のアカウントで
ログインしておく(`claude` を起動して `/login`)。利用量はそのアカウントの利用枠から消費され、普段の
Claude Code の利用と共通になる。ブリッジはログイン情報やトークンを読まない。

**アカウントで上限超過分の追加利用を有効にしていると、超えた分は課金される。** ブリッジからは止められないので、
課金を避けるときは無効にしておく。

- ツールを無効にする(`--tools ""`)。利用者とプロジェクトの CLAUDE.md、フック、MCP、設定ファイルは
  読み込まない(`--safe-mode`、`--setting-sources ""`、`--strict-mcp-config`)
- **管理者が配布する設定や強制プラグインのフックは無効にできない。** それらがある端末では、指示を契機に
  ホストのコマンドが実行され得る
- 起動時と、指示を送る直前に毎回、`claude auth status` を確認する。Pro / Max のサブスクリプション以外の認証
  (API キーなど)なら起動せず、待受中に変わった場合や確認に失敗した場合は、送らずに `ERR not subscribed` を返す
- `--timeout` は、この確認と回答を合わせた期限
- 子プロセスには決めた環境変数だけを渡す(`ANTHROPIC_API_KEY` などは渡さない)
- その他の失敗(利用枠切れなど)は、ゲストには `ERR cli failed` か `ERR api http <code>` とだけ返し、
  ホストの stderr に出す
- 利用者本人が自分のアカウントで使うことを想定している。利用条件は
  [Anthropic の説明](https://code.claude.com/docs/en/legal-and-compliance)を確認する

## Codex CLI

`--backend codex-cli` は、指示ごとに `codex exec` を実行する。Codex CLI を入れ、`codex login` で ChatGPT に
ログインしておく。起動時と指示を送る直前に毎回 `codex login status` を確認し、ChatGPT のログインでなければ
(API キーなど)、起動せず、待受中なら送らずに `ERR not subscribed` を返す。課金については
「従量課金される可能性がある場合」を参照する。

- 子プロセスには決めた環境変数だけを渡す(`OPENAI_API_KEY` などは渡さない)
- 利用者の設定ファイルとルールは読まず(`--ignore-user-config`、`--ignore-rules`)、シェルなどの機能を無効にする
- **ツールを完全には無効にできない。** 0.179.0 では、コード実行のツール(`exec`)がモデルに渡る。実行用の
  プロセスは無効にしているので失敗する想定だが、実行されないことは確認していない。指示を契機にホストで
  何かが実行され得ると考えて使う。出力にツールの実行があれば、結果を捨てて `ERR cli failed` を返す
  (実行を防ぐものではない)
- `CODEX_HOME`(既定 `~/.codex`)の `AGENTS.md` は、指示と一緒にモデルに送られる

## 動作確認の状況

| バックエンド | 状況 |
|---|---|
| LM Studio | エミュレータ上のゲストとの往復を確認済み(`test_aiq.sh`) |
| Claude Code | エミュレータ上のゲスト(`AIQ.X`)との往復を確認済み |
| Codex CLI | 0.179.0 と `gpt-6.2-sol` で、ix68k 上の `AIQ.X` から `show files on drive A` を送信し、`DIR A:` の提案を受信した（2026-12-29）。`gpt-6.1-terra` では同じ指示に「資料に記載がないため確認が必要です」と回答した |

2026-12-29、macOS の ix68k と SYSTEM_HD.HDS のコピーを使い、`gpt-6.2-sol` で日本語の指示も確認した。
「Cドライブのファイル一覧を表示して」には `DIR C:` を提案した。「現在の日時を表示して」には、以後の
プロンプトも日時付きに変わるという説明とともに `PROMPT` コマンドを提案した。後者のコマンドの実行結果は未確認。

## LM Studio で使う

1. LM Studio でモデルをダウンロードして読み込む。動作確認済みは `qwen/qwen3-coder-30b`。
   読み込み時のコンテキスト長は **8192 以上**にする(資料付きの質問は 4096 では入らず `ERR context too small` になる。
   `openai/gpt-oss-20b` は 4096 で確認したため、8192 以上に上げて使う)。
2. LM Studio のローカルサーバー(OpenAI 互換 API)を起動する。既定の待ち受けは `http://localhost:1234/v1`。
   別ポートにしたときは `--lmstudio-url` で指定する。
3. `--model` に渡すモデル名を確認する。`curl http://localhost:1234/v1/models` の `id` がそのまま使える。
4. ブリッジを起動する。

   ```
   python3 aiq_bridge.py --tty /dev/ttysNNN --backend lmstudio --model qwen/qwen3-coder-30b
   ```

エミュレータとゲストを含めた通しの確認は、`tools-host/aiq-bridge/test_aiq.sh` が一括で行う(通常のターミナルから実行する)。
AIQ.X のビルド、PTY 有効でのエミュレータ起動、ブリッジ起動までを行い、ゲストが `A>` になったら
HOSTDRV のドライブで `AIQ_ASK_TEST`(固定の ASK)または `AIQ <指示文>` を実行する。

```
tools-host/aiq-bridge/test_aiq.sh                                   # LM Studio、既定モデル
AIQ_MODEL=openai/gpt-oss-20b tools-host/aiq-bridge/test_aiq.sh      # モデルを指定
AIQ_BACKEND=claude-code tools-host/aiq-bridge/test_aiq.sh            # Claude のサブスク
AIQ_BACKEND=codex-cli tools-host/aiq-bridge/test_aiq.sh              # ChatGPT のサブスク
```

`-fd1` で FD を挿すと現行ビルドは IPL エラーで止まるため、`test_aiq.sh` は FD を使わず HOSTDRV で `.X` を渡す。

## プロトコル

1 行 1 メッセージ、区切りは CR / LF、文字コードは Shift_JIS。

| 方向 | 形式 |
|---|---|
| ゲスト→ホスト | `ASK <指示文>` |
| ホスト→ゲスト | `MSG <回答の1行>` と `CMD <コマンド>` を各 0 行以上、最後に `END` |
| エラー | `ERR <理由>`(`END` は付かない) |

`MSG` は質問への回答文で、1 行 76 バイトで折り返し、20 行を超えると「(以下省略)」で打ち切る。
Shift_JIS に無い文字は `?` に置換する(`ERR` にはしない)。`CMD` は、LLM が返した後にホスト側で
制御文字・255 バイト超・cp932 変換不可を検証する。

`ERR` の理由: `bad request` / `bad encoding` / `bad llm output` / `bad command` / `command too long` /
`unencodable` / `refused` / `truncated` / `cli failed` / `not subscribed` / `context too small` / `timeout` / `api unreachable` / `api http <code>` / `bad api response` / `line too long`。

## 操作資料の参照

質問ごとに `docs/x68k-usage`(`guide/`、`official/`、`freeware/`、`development/`)から関連する断片を
検索し、「参考資料」として LLM に渡す。同梱ツールの `tools-x68k/*/README.TXT`(`--docs` の 2 つ上。
Shift_JIS)も対象にする。資料の内容は LLM の一般知識より優先され、使った資料は回答の
最後に「参照: ファイル名」で示される。検証状態(📖 マニュアル参照のみ など)も断片の見出しに付き、
未検証の内容には「未検証」と添えさせる。

| オプション | 内容 |
|---|---|
| `--docs DIR` | 資料のディレクトリ(既定: リポジトリ内の `docs/x68k-usage`) |
| `--no-docs` | 資料を参照しない |
| `--docs-budget N` | 1 回の質問に付ける資料の最大文字数(既定 6000) |

資料は起動時に一度だけ読み込むので、資料を直したらブリッジを再起動する。
`ERR context too small` が出るときは、LM Studio のモデルのコンテキスト長が足りない。
コンテキスト長を増やすか(目安 8192 以上)、`--docs-budget` を小さくするか、`--no-docs` を使う。

## 安定動作のための挙動

- **応答の送信間隔**: エミュレータ(ix68k)の SCC ch A 受信リングは 256 バイトで、溢れたバイトは黙って捨てられる。
  応答(資料付きの回答は 1KB を超える)を一度に書くと、ゲストが画面出力している間に溢れ、文字化けや `END` の欠落
  (ゲスト側のタイムアウト)になる。そのためブリッジは応答を 1 行ずつ間隔を空けて書く。
  既定 0.1 秒で、`--line-interval 秒` で変えられる(実機接続で取りこぼすなら大きくする)。
- **LM Studio の暴走**: モデルが同じ文を延々と繰り返して `max_tokens`(1024)で打ち切られることがある。
  `frequency_penalty` で繰り返しを抑え、それでも `finish_reason: length` になったときは `ERR truncated` を返す。
- **XON / XOFF の除去**: ゲストの RS-232C ドライバは受信バッファの残量に応じて XOFF(0x13) / XON(0x11) を
  送ってくる。これが次の ASK の行頭に混ざると `ERR bad request` になるため、受信から取り除く
  (Shift_JIS の1・2バイト目には現れないので、通信文は壊れない)。PTY では、ブリッジは XOFF を受けても送信を止めない。
  実機との接続(Windows、または `--baud` を指定した macOS / Linux)では、OS が XOFF で送信を止め、XON で再開する。
  XON が来ないまま期限(10 秒と送信にかかる時間)を過ぎると、ブリッジは理由を出して終了する。
- **診断ログ**: 受信した生の 1 行(`RX`)と応答のバイト数(`TX`)を stderr に出す。`bad request` などの切り分けに使う。

## テスト

```
python3 -I -m unittest discover -s tests
```
