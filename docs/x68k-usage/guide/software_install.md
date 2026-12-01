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
| Windows | MSYS2 に `unar` は無いため、MSYS2 に入っている `bsdtar` を使う互換の関数を定義します（[6節](#6-windows-でのシェル)） |

`.tgz` は各 OS 標準の `tar` で展開します。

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

### `unar` の代わり

MSYS2 には `unar` のパッケージがありません。同じシェルで次の関数を定義すると、手順中の `unar` の
コマンドをそのまま実行できます。中身は MSYS2 に入っている `bsdtar` です。

```sh
# unar の代わり（-f -q -o -e -D に対応）。ファイル名は Shift-JIS として読む。
# unar と同じく、最上位に複数の項目があるアーカイブは <展開先>/<アーカイブ名から拡張子を除いた名前>/ へ展開する。
unar() {
  local out=. nodir= arc= tmp dest rc
  while [ $# -gt 0 ]; do
    case $1 in
      -f | -q) ;;
      -o) out=$2; shift ;;
      -e | -encoding) shift ;;
      -D) nodir=1 ;;
      -*) echo "unar: 未対応のオプション $1" >&2; return 2 ;;
      *) arc=$1 ;;
    esac
    shift
  done
  tmp=$(mktemp -d) || return 1
  bsdtar --options hdrcharset=CP932 -xf "$arc" -C "$tmp"
  rc=$?
  dest=$out
  if [ -z "$nodir" ] && [ "$(ls -A "$tmp" | wc -l)" -gt 1 ]; then
    dest=$out/$(basename "${arc%.*}")
  fi
  mkdir -p "$dest" && cp -a "$tmp"/. "$dest"/ && rm -rf "$tmp" && return $rc
}
```

`bsdtar` は壊れた項目があると `Bad lzh data` を表示し、残りの項目を展開してから 0 以外で終わります。

手順の中には、ファイルの編集に `python3` を使うものがあります。MSYS2 の初期状態には入っていないので、
必要なら `pacman -S --needed python` で導入します。
