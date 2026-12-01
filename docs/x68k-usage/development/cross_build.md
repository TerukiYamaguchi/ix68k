# ホスト側クロスビルド

クロスビルドとは、実行先とは異なるコンピュータでプログラムをビルドする方法です。この場合は、
macOS などのホストで X68000（Human68k）用の `.X` 実行ファイルを作成します。ホスト上の高速な
エディタ、Git、コンパイラを使いながら、完成した `.X` だけを X68000 で動作確認できます。

新規アプリは、まず `m68k-xelf-gcc` と `elf2x68k` を使うクロスビルドを標準とします。ネイティブ
GCC.X との切り替え、ヘッダ、文字コードの差は
[ネイティブビルドとクロスビルドを切り替える](switching_build_environments.md) を参照してください。

## 1. 必要なもの

- ホスト上の C ソースと Makefile
- `m68k-xelf-gcc`: Motorola 68000 向けの C コンパイラ
- `elf2x68k.py`: ELF 実行ファイルを Human68k の `.X` 形式へ変換するツール。ツールチェインに
  同梱され、`m68k-xelf-gcc` がリンクの最後に自動で呼びます
- Python 3: `elf2x68k.py` の実行に使います。どの OS でも必要です
- `make`: Makefile でビルドする場合に使います
- 動作確認用の ix68k と Human68k 環境

確認済みの導入手順は macOS + Homebrew です。Linux と Windows では、elf2x68k 公式が配布する
ビルド済みバイナリを使えます。WSL2 上の Ubuntu は Windows のネイティブ環境ではないため、
[Linux](#linux) の手順を使います。

### macOS（Homebrew）

```sh
brew install yunkya2/tap/elf2x68k
command -v m68k-xelf-gcc
command -v elf2x68k.py
```

最後の二つが成功すれば、コンパイラと変換ツールを利用できます。

### Linux

Linux（WSL2 上の Ubuntu を含む）では、[elf2x68k の公式 Releases](https://github.com/yunkya2/elf2x68k/releases)
から Linux 用アーカイブ（`elf2x68k-Linux-<版>.tar.bz2`）を取得します。配布バイナリは x86_64 用です。
版 20261024 のバイナリは glibc 2.38 以降を必要とします（`ldd --version` で確認できます）。Ubuntu 22.04
（glibc 2.35）では `version 'GLIBC_2.38' not found` で起動しないため、Ubuntu 24.04 以降を使います。

1. `make` と Python 3 を導入します。Debian / Ubuntu では次のとおりです。

   ```sh
   sudo apt install -y make python3
   ```

2. アーカイブを、例えば `~/x68k/elf2x68k` へ展開します。

   ```sh
   mkdir -p ~/x68k/elf2x68k
   tar xjf elf2x68k-Linux-<版>.tar.bz2 -C ~/x68k/elf2x68k
   ```

3. 展開した `m68k-xelf/bin` を `PATH` へ追加します。

   ```sh
   export PATH="$HOME/x68k/elf2x68k/m68k-xelf/bin:$PATH"
   command -v m68k-xelf-gcc
   m68k-xelf-gcc --version
   ```

4. 毎回の設定を避けるには、この `export` 行を `~/.bashrc` などのシェル起動設定へ追加します。

### Windows（MSYS2 MinGW 64bit）

Windows では、[elf2x68k の公式 Releases](https://github.com/yunkya2/elf2x68k/releases) から
MSYS2 MinGW 64bit 用アーカイブを取得します。MSYS2 を導入し、**MSYS2 MinGW x64** シェルを開いてから
次の手順を実行してください。通常の `cmd.exe`、PowerShell、MSYS シェルではなく、MinGW x64 シェルを
使います。

1. `make` と Python 3 を導入します。MSYS2 の初期状態には含まれていません。

   ```sh
   pacman -S --needed make python
   ```

2. アーカイブを、例えば `C:\x68k\elf2x68k` へ展開します。
3. 展開した `m68k-xelf\bin` を、MSYS2 シェルの `PATH` へ追加します。

   ```sh
   export PATH="/c/x68k/elf2x68k/m68k-xelf/bin:$PATH"
   command -v m68k-xelf-gcc
   m68k-xelf-gcc --version
   ```

4. 毎回の設定を避けるには、この `export` 行を使用中の MinGW x64 シェルの起動設定へ追加します。

## 2. ソースコードを書くときの注意

### CPU と ABI

通常は X68000 の標準 CPU に合わせて `-m68000` を指定します。68020 以降の命令や、その CPU 固有の
機能を使う場合だけ、対象機種と動作確認環境を明示したうえで変更してください。

標準ライブラリ、コマンドライン引数、`printf` を使う通常の C プログラムは、標準スタートアップを
使います。`-nostdlib` や `-nostartfiles` を付けるのは、独自の `_start` を持つ小さなアセンブリ
プログラムなど、起動処理を自分で用意する場合だけです。

### ヘッダと文字コード

DOSCALL を使う場合、クロスビルドでは次のヘッダを使います。

```c
#include <x68k/dos.h>
```

ホスト側のソースは UTF-8 を正本にします。ネイティブ GCC.X でもビルドする場合は、CP932 へ変換した
ファイルを別に作成し、`doslib.h` へ切り替えます。詳しい往復手順は
[ネイティブビルドとクロスビルドを切り替える](switching_build_environments.md) を参照してください。

出力ファイル名は、Human68k で扱いやすい 8.3 形式の大文字（例: `HELLO.X`）を推奨します。ホスト側の
パスやファイル名には、ゲストで扱えない文字を使わないでください。

### 警告を有効にする

最初から `-Wall -Wextra` を付け、警告を残したまま成果物を配布しないでください。ポインタ幅、
整数型のサイズ、構造体のレイアウトはホスト向けプログラムと同じとは限りません。ホスト上だけで
実行するテストに依存せず、必ず X68000 上でも動作確認します。

## 3. ビルドする

### まずはコマンドで実行する

`hello.c` から `HELLO.X` を作る最小例です。macOS・Linux・Windows で共通です。

```sh
m68k-xelf-gcc -m68000 -O2 -Wall -Wextra -o HELLO.X hello.c
```

`m68k-xelf-gcc` は X68000 向けの ELF（`HELLO.X.elf`）をリンクした後、`elf2x68k.py` で Human68k の
`.X` 形式へ変換します。`HELLO.X.elf` は中間生成物なので、通常は Git に追加しません。リンク時は
`m68k-xelf-ld` を直接呼ばず、必ず `m68k-xelf-gcc` を使ってください。

### Makefile を使う

繰り返しビルドするプログラムは Makefile にします。次は標準スタートアップを使う単一 C ファイル用の
最小例です。

```make
CROSS = m68k-xelf-
CC = $(CROSS)gcc
CFLAGS = -m68000 -O2 -Wall -Wextra

all: HELLO.X

HELLO.X: hello.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f HELLO.X HELLO.X.elf

.PHONY: all clean
```

```sh
make
```

複数のソースファイルでは、各 `.c` を `.o` にコンパイルしてから、`m68k-xelf-gcc` でリンクする規則を
追加します。実例は [GhostED の Makefile](https://github.com/TerukiYamaguchi/ix68k/blob/main/tools-x68k/ged/Makefile)
を参照してください。GhostED の Makefile は ELF を作ってから `elf2x68k.py` を別に呼ぶ書き方ですが、
できる `.X` は同じです。

## 4. X68000 へ導入して実行する

開発中は HOSTDRV による共有を推奨します。ホスト側の作業ディレクトリを `hostdrv_dir` に設定し、
`HOSTDRV.SYS` を導入すると、生成した `HELLO.X` を共有ドライブからすぐ実行できます。設定と導入の
詳細は [HOSTDRV ユーザーズマニュアル](../guide/hostdrv.md) を参照してください。

共有ドライブが `A:` に割り当てられた例では、ゲスト側で次のように実行します。

```text
A:
HELLO
```

ドライブ文字は環境によって異なります。起動時に表示された HOSTDRV の割当先を使ってください。

配布物のように固定 HDS へ配置する場合は、ix68k を停止してから `hu68disk` を使います。

```sh
HDS=disk/SYSTEM_HD.HDS   # 書き込み先のHDSに合わせる
tools-host/hu68disk/hu68disk copy "$HDS" HELLO.X BIN/HELLO.X
```

`HDS` には、自分で用意した HDS イメージのパスを設定します（配布物には含まれていません）。
コマンドを実行する場所や、macOS の `ix68k.app` 利用時のディスクの場所は
[ソフトを導入するときの共通の前提](../guide/software_install.md) を参照してください。

稼働中の HDS にホスト側から直接書き込んでも、Human68k の FAT キャッシュにはすぐ反映されません。
HDS を更新した後は ix68k を再起動してください。単一ファイルだけを転送する場合は HOSTFILE も使えます。
用途ごとの選び方は [ホストとゲストのファイル転送](../guide/file_transfer.md) を参照してください。

## 5. 確認と困ったとき

1. `make` が警告なく完了し、`.X` が生成されることを確認します。
2. X68000 で `.X` を実行し、終了コード、画面出力、ファイル入出力を確認します。
3. ファイルが見えない場合は、HOSTDRV の割当ドライブ、`hostdrv_dir`、現在のディレクトリを確認します。
4. `m68k-xelf-gcc: command not found` の場合は、macOS では Homebrew の導入結果、Linux と Windows では
   `m68k-xelf/bin` を追加した `PATH` を確認します。
5. リンク時に `python3` が見つからないというエラーが出る場合は、Python 3 を導入します。
6. リンク時に `elf2x68k.py` が見つからない場合は、`command -v elf2x68k.py` で `PATH` 上にあるかを
   確認します。`elf2x68k.py` は `m68k-xelf-gcc` と同じディレクトリにあります。

転送・実行・MCP による確認方法は [test_and_debug.md](test_and_debug.md) を参照してください。
