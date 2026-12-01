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
| GitHub のリポジトリ（Windows） | `cmake -S . -B build && cmake --build build --target hu68disk` でビルドし、できた `hu68disk.exe` を `tools-host/hu68disk/` へコピーします |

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
| Windows | 7-Zip（MSYS2 では `pacman -S --needed p7zip`）。`unar -f -o <展開先> <アーカイブ>` を `7z x -y -o<展開先> <アーカイブ>` に読み替えます |

`.tgz` は各 OS 標準の `tar` で展開します。Windows の 7-Zip による展開は確認していません。
ファイル名が化ける場合は、展開後のファイル名を手順中の名前に合わせてください。

## 6. Windows でのシェル

手順は sh（bash）のコマンドで書いています。Windows では MSYS2 のシェルで実行します。
[クロスビルド](../development/cross_build.md) の環境と同じものを使えます。
