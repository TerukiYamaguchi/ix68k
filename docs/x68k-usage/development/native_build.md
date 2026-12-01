# X68000アプリをネイティブGCC.Xでビルドするノウハウ

X68000上で動くネイティブGCC（真里子版GCC 1.42、[GCC.X](../freeware/GCC.X.md)）を使うと、
Cソースを X68000 上で直接ビルドできます。クロスビルドとの切り替え手順は
[ネイティブビルドとクロスビルドを切り替える](switching_build_environments.md) を参照してください。

以下は、ネイティブGCC.Xでビルドする際の固有要件であり、ix68k本体のビルド手順ではありません。

## 1. 開発環境を導入する

開発ツールは、Human68k をインストールしたハードディスクイメージ（HDS）へ導入します。HDS が
まだ無い場合は、先に [HDDインストール手順](../mcp/provisioning/hdd_install.md) で作成してください。
導入はホスト側で `hu68disk` を使って行います。コマンドを実行する場所や必要なツールは
[ソフトを導入するときの共通の前提](../guide/software_install.md) を参照してください。

GCC.X などの開発ツールは、リリースZIPにもリポジトリにも含まれていません。
[ソフトウェア索引の「開発環境一式」](../README.md#開発環境一式c言語ネイティブ開発環境) に従い、
HAS.X、HLK.R、LIBC、GCC.X、MAKE.X をこの順に導入し、`AUTOEXEC.BAT` へ環境変数を追記します。

導入後は、[GCC.X の「動作確認の再現手順」](../freeware/GCC.X.md#動作確認の再現手順gccフルパイプラインテスト)
で Hello World をコンパイル・実行し、環境が動くことを確認します。

ソースの受け渡しには HOSTDRV を使います。[HOSTDRV ユーザーズマニュアル](../guide/hostdrv.md) に従って
`hostdrv_dir` と `HOSTDRV.SYS` を設定してください。MCP からビルドする場合は、
[MCPによるX68000操作](../mcp/README.md) の手順で接続しておきます。

## 2. DOSCALLヘッダ

ネイティブビルドでは `#include <doslib.h>` を使います。`doslib.h` は内部で
`sys/dos.h`をインクルードし、一部の関数名を差し替えるマクロを持ちます（例:
`_dos_open`→`TSOpen`）。
IOCSコール（`_iocs_*`）用のヘッダは、導入した LIBC のヘッダ（`C:\INCLUDE`）で確認してください。

ヘッダ以外は、クロスビルド用のCソースを修正せずにビルドできることを、GhostED（658行、`printf`/
`sprintf`/`malloc`/`strtol`等の標準ライブラリ関数を含む）で確認しています。

## 3. 文字コード変換（UTF-8 → CP932）

真里子版GCC 1.42は1990年代のツールで、UTF-8のマルチバイトシーケンスを正しく
扱えません。日本語コメント・文字列リテラルを含むソースは、ホスト側で事前にCP932
（Shift-JIS）へ変換する必要があります。

```sh
iconv -f UTF-8 -t CP932 source_utf8.c > SOURCE.C
```

**落とし穴: 波ダッシュ「〜」(U+301C) がCP932の標準マッピングに存在せず変換エラー
になる**（`iconv: iconv(): Illegal byte sequence`）。これはUnicode⇔Shift-JISの
よくある表記ゆれ問題で、Microsoft社のCP932マッピングでは同じ見た目の
全角チルダ「～」(U+FF5E) だけが変換対象になっています。`iconv`の`//TRANSLIT`オプションでは
解決しないため、事前に置換してから変換します。

```sh
sed 's/〜/～/g' source_utf8.c | iconv -f UTF-8 -t CP932 > SOURCE.C
```

## 4. ビルドコマンド

```
GCC -O <ファイル名>.C -lgcc -ldos -o <出力名>.X
```

- ソースファイル名は8.3形式・大文字（例: `GHOSTED.C`）。
- `-lgcc`: `printf`を使う場合は（floatを使わない書式でも）必須
  （[GCC.X の「動作確認の再現手順」](../freeware/GCC.X.md#動作確認の再現手順gccフルパイプラインテスト)
  参照。`puts`のみなら不要）。
- `-ldos`: `_dos_*`関数（`libdos.a`）を使う場合は必須。忘れると
  `Undefined symbol(s) in ...`で`__dos_open`等（Cシンボルの前にコンパイラが
  付与する先頭アンダースコアが二重になった形）が列挙されてリンクエラーになります。

## 5. ビルド・配置場所

ホスト側の `hostdrv_dir` に作業ディレクトリ（例: `WORK`）を作り、変換したソースを置きます。
HOSTDRV の割当ドライブが `F:` なら、ゲスト側では `F:\WORK\` として見えます。割当ドライブは
起動時の表示で確認してください。

ゲスト側で作業ディレクトリへ移動して `GCC` を実行します。MCP を使う場合は `run_command` で
同じコマンドを送ります。

```
run_command("F:")
run_command("CD \WORK")
run_command("GCC -O SOURCE.C -lgcc -ldos -o SOURCE.X")
run_command("SOURCE")
```

成果物の `.X` も HOSTDRV 経由でホスト側から取り出せます。固定HDSへ `hu68disk` で直接書き込む
方式は、稼働中の Human68k に ix68k の再起動なしでは反映されないため勧めません。

## 実例

GhostED 本体（`ghosted.c`）をネイティブビルド用に変換した
[`tools-x68k/ged/native/GHOSTED.C`](https://github.com/TerukiYamaguchi/ix68k/blob/main/tools-x68k/ged/native/GHOSTED.C)
を参照してください（配布物には含まれていません）。
