# ソフトをディスクイメージへ導入するときの共通の前提

`freeware/`・`mcp/provisioning/` などのインストール手順は、ホスト側でアーカイブを取得・展開し、
`hu68disk` で HDS（ハードディスクイメージ）へ書き込みます。この文書は、それらの手順に共通する
前提をまとめたものです。リリースZIPの利用者も、GitHub のリポジトリを取得した利用者も、同じ
コマンドで実行できます。

## 1. 作業ルート

コマンドは、次のディレクトリをカレントディレクトリにして実行します。本資料ではこれを
**作業ルート**と呼びます。

| 入手方法 | 作業ルート |
| --- | --- |
| リリースZIP | ZIP の展開先（`README.md` と `tools-host/` があるディレクトリ） |
| GitHub のリポジトリ | リポジトリの最上位ディレクトリ |

手順中の `tools-host/...`・`tools-x68k/...`・`disk/...`・`arc/...` は、作業ルートからの相対パスです。

## 2. `hu68disk`

| 入手方法 | 用意のしかた |
| --- | --- |
| リリースZIP | `tools-host/hu68disk/hu68disk`（Windows は `hu68disk.exe`）がビルド済みで入っています |
| GitHub のリポジトリ（macOS / Linux） | `make -C tools-host/hu68disk` を実行すると、同じ場所に `hu68disk` ができます |
| GitHub のリポジトリ（Windows） | 下記のとおり CMake でビルドし、できた `hu68disk.exe` を `tools-host/hu68disk/` へコピーします |

Windows でリポジトリから用意する場合は、Visual Studio Build Tools 2022 と CMake を入れ、作業ルートで
次を実行します。hu68disk は SDL3 を使いませんが、リポジトリ全体の構成では ix68k 本体のために SDL3 を
探します。`-DPLATFORM_NULL=1` を付けると、その検索を省いて SDL3 が無くても構成できます。

```sh
cmake -S . -B build-hu68disk -DPLATFORM_NULL=1
cmake --build build-hu68disk --target hu68disk --config Release
cp build-hu68disk/Release/hu68disk.exe tools-host/hu68disk/
```

使い方の詳細は `tools-host/hu68disk/README.md` を参照してください。

`hu68disk mkdir` は、既にあるディレクトリを指定するとエラーになります。Human68k をインストールした
直後の HDS には `\DOC`・`\INCLUDE`・`\LIB` などがないため、手順では次の形で「無いときだけ作る」
ようにしています。

```sh
tools-host/hu68disk/hu68disk list "$HDS" /DOC >/dev/null 2>&1 || tools-host/hu68disk/hu68disk mkdir "$HDS" /DOC
```

`hu68disk` で HDS へ書き込むときは、ix68k を終了しておきます。稼働中の HDS に書き込んでも、
Human68k のキャッシュには反映されません。

## 3. 書き込み先の HDS（変数 `HDS`）

手順は、書き込み先の HDS をシェル変数 `HDS` で指定します。最初に自分の HDS のパスを設定します。

```sh
HDS=disk/SYSTEM_HD.HDS
```

- HDS はリリースZIPにもリポジトリにも含まれていません。まだ無い場合は、
  [HDDインストール手順](../mcp/provisioning/hdd_install.md) で作成します。
- macOS で `ix68k.app` を Finder から起動している場合、ディスクイメージは
  `~/Library/Application Support/ix68k/disk/` にあります。
  例: `HDS="$HOME/Library/Application Support/ix68k/disk/SYSTEM_HD.HDS"`
- パスに空白を含むことがあるため、手順中では必ず `"$HDS"` とダブルクォートで囲みます。

## 4. アーカイブの取得と置き場（`arc/`）

ダウンロードしたアーカイブは作業ルートの `arc/` に置きます。手順は「`arc/` に既にあれば使い、
無ければ配布元から取得する」形で書かれています。再インストールのたびに配布元へアクセスしないための
決まりです。

```sh
mkdir -p arc
[ -f arc/GCC142.LZH ] || curl -L -o arc/GCC142.LZH \
  http://retropc.net/x68000/software/develop/c/gcc_mariko/GCC142.LZH
```

`arc/` はリポジトリでも Git の管理対象外です。取得したアーカイブはコミットしません。

## 5. 展開ツール

LZH・ZIP の展開には `unar` を使います。手順では `-f` を付けています。付けないと、同じ展開先へ
もう一度展開したときに別名のディレクトリ（`XXX-1` など）ができ、後続のパスが合わなくなります。

| OS | 導入方法 |
| --- | --- |
| macOS | `brew install unar` |
| Linux（Debian / Ubuntu） | `sudo apt install -y unar` |
| Windows | The Unarchiver の Windows 版を導入します（[6節](#6-windows-でのシェル)） |

`.tgz` は各 OS 標準の `tar` で展開します。

展開ツールは、手順に書かれたものを使い、別のツールで代用しないでください。X68000 用の LZH には、
ツールによって正しく展開できないものがあります。

| アーカイブの例 | `unar` | 7-Zip・`bsdtar`（libarchive） |
| --- | --- | --- |
| `ZMSC208X.LZH`（`ZMUSIC_POLYPHON.BFD`）・`ZMSC2MAN.LZH` | 展開できる | `Data Error`・`Bad lzh data` になり、中身の壊れたファイルができる |
| `SXWN316I.LZH`（`SXWIN316.XDF`） | `Unpacking failed!` で展開できない | 展開できる |

そのため、[SX-WINDOW](../official/SXWIN.X.md) の手順だけは `bsdtar` を使います。`bsdtar` は macOS では
標準で入っています。Linux（Debian / Ubuntu）では `sudo apt install -y libarchive-tools`、Windows では
MSYS2 に初めから入っています。

## 6. Windows でのシェル

手順は sh（bash）のコマンドで書いています。Windows では MSYS2 のシェルで実行します。
[クロスビルド](../development/cross_build.md) の環境と同じものを使えます。

MSYS2 のシェルは、Windows 用の実行ファイルへ渡す `/` で始まる引数をホストのパスとみなし、
`C:/msys64/DOC` のように書き換えます。`hu68disk` に渡す HDS 内のパス（`/DOC` など）も書き換えられ、
`error: ディレクトリ 'C:' が見つかりません` などで失敗します。手順を実行する前に、同じシェルで
次を実行して、この書き換えを止めます（Git Bash でも同じです）。

```sh
export MSYS2_ARG_CONV_EXCL='*'
```

書き換えを止めると、ホスト側のパスも書き換えられなくなります。手順のパスは作業ルートからの相対パスなので
そのまま使えます。`HDS` などに絶対パスを書くときは、`/c/Users/...` ではなく `C:/Users/...` の形で書きます。

### `unar` の導入

MSYS2 には `unar` のパッケージがないため、The Unarchiver の Windows 版を使います。
配布元の `unarWindows.zip`（`unar.exe`・`lsar.exe`・`Foundation.1.0.dll`）を、例えば `C:\x68k\unar` へ
展開し、`PATH` へ追加します。

```sh
mkdir -p /c/x68k/unar
curl -L -o /c/x68k/unar/unarWindows.zip https://cdn.theunarchiver.com/downloads/unarWindows.zip
bsdtar -xf /c/x68k/unar/unarWindows.zip -C /c/x68k/unar --exclude '__MACOSX'
export PATH="/c/x68k/unar:$PATH"
unar -v
```

Windows 版の `unar`（v1.8.1）は、展開した項目ごとに `Unknown codepage=932` を標準エラーへ大量に出します。
展開の結果には影響しません。ほかのエラーを見落とさないよう、次の関数でこの行だけを捨てます。

```sh
unar() { command unar "$@" 2> >(grep -v 'Unknown codepage=932' >&2); }
```

手順どおり Shift-JIS の名前を含むアーカイブに `-e SHIFT-JIS` を付ければ、名前は正しく展開されます。
付けないと、macOS・Linux と同じく名前が化けます。

日時が Windows で扱えない範囲の項目（`HUMN302I.LZH` の `HUMAN302.XDF`、`SXWIN315.LZH` の `X68K.DIC` など）は、
`Failed! (Unknown error)` と表示され、終了コードも 0 以外になります。ファイルの中身は正しく展開されて
います（macOS・Linux の `unar` で展開したものと一致することを確認済み）。失敗するのは日時の設定だけです。

`PATH` の追加・`MSYS2_ARG_CONV_EXCL`・`unar` の関数は、毎回の設定を避けるなら `~/.bashrc` へ追加します。

手順の中には、ファイルの編集に `python3` を使うものがあります。MSYS2 の初期状態には入っていないので、
必要なら `pacman -S --needed python` で導入します。
