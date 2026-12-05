# NetBSD/x68k をインストールする

NetBSD/x68k 11.1 の公式 ISO イメージから、インストーラ（sysinst）を使って HDS（ハードディスク
イメージ）へインストールする手順です。ISO は ix68k の SCSI CD-ROM にそのまま接続できるので、
変換は要りません。

確認した構成:

- インストール: 060turbo（68060 / 50MHz / FPU あり / ローカルメモリ 128MB、`IPLROM16.DAT`）
- インストール後の起動: 上の 060turbo 構成と、68030（50MHz / メモリ 12MB、`IPLROM30.DAT`）の両方で、
  ログインから `shutdown -h now` による停止まで動作しました。

## 0. 前提

- コマンドは作業ルート（[共通の前提](software_install.md) の「1. 作業ルート」）で実行します。
  設定ファイルの `rom/...`・`disk/...` も作業ルートからの相対パスです。
- `rom/` に `IPLROM16.DAT`（060turbo で使う）・`IPLROM30.DAT`（68030 で使う）・`CGROM.DAT` が必要です。
- `hu68disk`（[共通の前提](software_install.md) の「2. `hu68disk`」）と `sram_switch` を使います。
  リポジトリから使う場合、`sram_switch` は `make -C tools-host/sram_switch` で作ります。
- ISO からフロッピーイメージを取り出すのに `tar`（bsdtar）を使います。macOS と Windows 10 以降の
  `tar` は bsdtar です。Linux の GNU tar は ISO を読めないので、`bsdtar`（libarchive-tools など）を入れます。
- 空き容量は約 2.5GB 必要です（HDS 2GB と ISO 約 300MB）。

以下ではファイルを `disk/netbsd/` に置きます。

```sh
mkdir -p disk/netbsd
```

## 1. ISO とインストール用フロッピーを用意する

公式の ISO を取得し、配布元の SHA512 と照合します。

```sh
curl -L -o disk/netbsd/NetBSD-11.1-x68k.iso \
  https://cdn.netbsd.org/pub/NetBSD/NetBSD-11.1/images/NetBSD-11.1-x68k.iso
curl -L -s https://cdn.netbsd.org/pub/NetBSD/NetBSD-11.1/images/SHA512 | grep 'x68k.iso'
shasum -a 512 disk/netbsd/NetBSD-11.1-x68k.iso   # 上の行の値と一致することを確認する
```

Linux では `shasum -a 512` の代わりに `sha512sum` も使えます。

インストーラの起動フロッピー 2 枚（`sysinst1.fs`・`sysinst2.fs`）は ISO の中にあります。
取り出して、拡張子を `.2hc` にします。

```sh
tar -xf disk/netbsd/NetBSD-11.1-x68k.iso -C disk/netbsd x68k/installation/floppy
cp disk/netbsd/x68k/installation/floppy/sysinst1.fs disk/netbsd/sysinst1.2hc
cp disk/netbsd/x68k/installation/floppy/sysinst2.fs disk/netbsd/sysinst2.2hc
```

- このフロッピーは 2HC 形式（512 バイト × 15 セクタ × 80 シリンダ × 2 面 = 1,228,800 バイト）です。
  ix68k はフロッピーの形式を拡張子で判断するため、`.2hc` にする必要があります。
- 2HD（1024 バイト/セクタ）として読ませると、起動途中で `can't load the secondary bootstrap.` と
  表示されて止まります。

## 2. 空の HDS を作る

```sh
tools-host/hu68disk/hu68disk mkfs disk/netbsd/netbsd.hds --type scsi --size 2000
```

hu68disk は Human68k 用の領域を作りますが、sysinst がパーティションを作り直すので問題ありません。

## 3. インストール用の設定ファイル

`disk/netbsd/install.cfg` を次の内容で作ります。

```ini
# NetBSD/x68k を sysinst でインストールする（060turbo）
series       = x68030
accelerator  = 060turbo
cpu_model    = 68060
cpu_clock    = 50
fpu          = on
local_memory = 128
rom        = rom/IPLROM16.DAT
cgrom      = rom/CGROM.DAT
sram       = disk/netbsd/sram.dat
fd0        = disk/netbsd/sysinst1.2hc
scsi_disk0 = disk/netbsd/netbsd.hds
scsi_disk2 = disk/netbsd/NetBSD-11.1-x68k.iso
keyboard_layout = jis
```

- `sram.dat` は無ければ初回の起動時に ROM の既定値で作られ、ix68k の終了時に保存されます。
  `IPLROM16.DAT` の既定値では、メモリは 12MB、起動はフロッピー優先です。インストーラは 5MB 以上の
  メモリを必要とします。
- 既に別の `sram.dat` を使う場合は、ix68k を起動する前に
  `tools-host/sram_switch/sram_switch -f disk/netbsd/sram.dat M=12288 B=2HD0` でメモリ 12MB と
  フロッピーからの起動に設定します。
- `scsi_disk2` に ISO を接続します。NetBSD からは `cd0` に見えます。

## 4. sysinst でインストールする

```sh
./build/ix68k -config disk/netbsd/install.cfg
```

リリースZIPでは `./build/ix68k` の部分を、使っている ix68k の実行ファイルに読み替えます。

1. フロッピーから起動し、`Please remove disk 1, insert disk 2, and press return...` と表示されたら、
   FD0 を `disk/netbsd/sysinst2.2hc` に差し替えて Return キーを押します。
2. `NetBSD-11.1 Install System` のメニューで `a: Install NetBSD to hard disk` を選び、続く確認で
   `b: Yes` を選びます。
3. インストール先に `sd0` を選びます。
4. パーティションは `b: Use default partition sizes` を選びます。`/`（`a`）が 4,030,464 セクタ、
   swap（`b`）が 65,536 セクタ（32MB）になります。`x: Partition sizes ok` で確定し、最後の確認で
   `b: Yes` を選ぶと、newfs とブートローダの書き込みが行われます。
5. `Hit enter to continue` で Return キーを押し、`a: Full installation`（X Window System を含む 18 セット）を選びます。
6. 取得元に `a: CD-ROM / DVD` を選びます。sysinst が ISO（`cd0`）を自動でマウントし、セットを順に
   展開します。060turbo で 300〜450KiB/s 程度です。
7. 展開が終わると、root のパスワードを尋ねられます（空のまま Return キーを押すと、パスワードなしになります）。
   続く `Configure the additional items as needed.` の画面で必要な項目を設定し、`x: Finished configuring` を選びます。
8. 最初のメニューに戻ったら `x: Exit Install System` でシェルに出て、`sync` を実行してから
   ix68k のウィンドウを閉じます。インストーラの動作中は、前面電源スイッチ（`Machine > Power Switch (OFF)`）では
   ix68k は終了しません。

## 5. HDS から起動する

インストール直後の HDS を残しておくと、やり直すときに手順 4 を繰り返さずに済みます。

```sh
cp disk/netbsd/netbsd.hds disk/netbsd/netbsd-fresh-install.hds
tools-host/sram_switch/sram_switch -f disk/netbsd/sram.dat B=SCSI0
```

060turbo で起動する場合は、`install.cfg` から `fd0`・`scsi_disk2` の行を除いた
`disk/netbsd/netbsd-060.cfg` を作ります。

```ini
# NetBSD/x68k を HDS から起動する（060turbo）
series       = x68030
accelerator  = 060turbo
cpu_model    = 68060
cpu_clock    = 50
fpu          = on
local_memory = 128
rom        = rom/IPLROM16.DAT
cgrom      = rom/CGROM.DAT
sram       = disk/netbsd/sram.dat
scsi_disk0 = disk/netbsd/netbsd.hds
keyboard_layout = jis
```

68030 で起動する場合は `disk/netbsd/netbsd-68030.cfg` を作ります。動作を確認したときは
`bus_timing = off` で起動しました。

```ini
# NetBSD/x68k を HDS から起動する（68030）
series     = x68030
cpu_model  = 68030
cpu_clock  = 50
bus_timing = off
rom        = rom/IPLROM30.DAT
cgrom      = rom/CGROM.DAT
sram       = disk/netbsd/sram.dat
scsi_disk0 = disk/netbsd/netbsd.hds
```

```sh
./build/ix68k -config disk/netbsd/netbsd-060.cfg
```

初回の起動では `Updating fontconfig cache:` でフォントのキャッシュを作るため、`login:` が表示されるまで
時間がかかります（060turbo で約 10 分）。2 回目以降はこの処理はありません。

`login:` が表示されたら `root` でログインします。X Window System は `startx` で起動します
（ウィンドウマネージャ ctwm と uxterm が表示されます）。

X ではマウスも使えます。ただし、ホストのカーソルとゲストのカーソルの位置は一致しません。F12 を押すとマウスを
ix68k のウィンドウに捕まえ、移動量をそのままゲストへ送るので、ずれずに操作できます。もう一度 F12 を押すと解放します
（キーは `keyboard.cfg` の `mouse_capture_hotkey` で変えられます）。

### 起動後に設定しておくとよいこと

インストール直後はホスト名が未設定なので、起動時に `$hostname not set.` の警告が出て、postfix の起動が
`unable to use my own hostname` で失敗します。`startx` でも xauth が `bad display name` を出します。
動作確認に使った HDS では、`/etc/rc.conf` に次の 2 行を加え、`/etc/hosts` に `127.0.0.1 x68k` を
加えました。

```sh
hostname=x68k
postfix=NO      # メールを使わないなら無効にする
```

### 終了

NetBSD を `shutdown -h now` で止めてから ix68k を終了します（[ix68k マニュアル](../manual.md) の「終了」）。

## MCP 対応の AI エージェントで操作するときの注意

- sysinst のメニューの決定は、`paste_text` の `"\n"` では効きません。`key` ツールで `RETURN` を送ります。
  項目は `key` ツールで記号の英字（`B` など）を送って選べます。
- NetBSD は IOCS を使わないので、`paste_text` は `wait="none"` で送ります。
- NetBSD のコンソール出力は、下記の TEXT_PROBE の profile を作っておけば、MCP サーバが自動で有効にして
  `wait_for("login:")` や `read_text_events` で読めます。profile がない間は読めないので、`screenshot` で
  画面を確認します。
- FD0 の差し替えは `disk` ツールで `eject` してから `insert` します。
- X の端末（uxterm など）の中の文字も、下記の TEXT_PROBE で `read_text_events(source="pty.netbsd")` として読めます。
- X でキー入力を送る前に、下記の「X でキー入力が届かなくなるのを防ぐ」の設定をしておきます。

### X でキー入力が届かなくなるのを防ぐ

ctwm は既定では、マウスカーソルのある窓にキー入力を渡します。カーソルが uxterm の外へ出ると、`paste_text` や
`key` で送った文字はどの窓にも届かずに捨てられます。このとき `paste_text` は送信できたと返すので、画面を見るまで
気づけません。人がホストのマウスを動かして、カーソルが ix68k のウィンドウの上を通っただけでも、ゲストのカーソルが
動いて起きます。

クリックした窓にだけキー入力を渡す設定（`ClickToFocus`）にすると、カーソルがどこにあっても、最後にクリックした
窓に入力が届きます。root でログインして、システムの設定の先頭に `ClickToFocus` を足した `/root/.ctwmrc` を作ります。

```sh
{ echo ClickToFocus; cat /etc/X11/ctwm/system.ctwmrc; } > /root/.ctwmrc
```

次の `startx` から有効になります。X の起動中に作った場合は、デスクトップの背景をクリックして出るメニューの
「Restart CTWM」で読み直します（`kill -HUP` では読み直されません）。別の窓に入力したいときは、その窓をクリックします。

### コンソール出力を文字で読む（TEXT_PROBE）

NetBSD のカーネルの出力関数に MCP の `text_probe` を仕掛けると、カーネルのメッセージ、rc の出力、`login:`、
シェルの出力を `read_text_events` で文字として読めます。仕掛ける位置はカーネルごとに違うので、インストールした
HDS から設定（プロファイル）を作ります。カーネルを入れ替えたときも作り直します。

```sh
python3 tools-host/netbsd/make_text_profile.py disk/netbsd/netbsd.hds
```

HDS 内のカーネルを `disk/netbsd/netbsd.kernel` に取り出し、`tools-host/mcp/text_profiles/netbsd-local.toml` を
作ります。この profile には `auto = true` が書かれ、MCP サーバがカーネルのロードを入口署名で見つけて、
**自動で有効にします**（`paste_text`・`run_command` の送信前、`wait_for` の待機中、`text_probe(action="status")`
のたび）。起動したら `wait_for("login:")` を呼ぶだけで、`login:` が取れます。`text_probe(action="status")` の
`AUTO=` が `WAITING(netbsd-local)` なら、カーネルが載るのを待っています（`netbsd-local@8B42` のようになれば有効）。
カーネルが載る前の最初のメッセージは採れません。MCP の `reset` で起動し直すと外れ、次の起動で張り直します。
`text_probe(action="clear")` で外した場合は、次の `reset` まで自動では有効にしません。

自動で有効にならないとき（`text_auto_probe = false` にした、起動の最初のメッセージから採りたいなど）は、
次の手動の手順を使います。スクリプトは、その手順で使う `breakpoint` と `text_probe` の呼び方も表示します
（アドレスはカーネルごとに違う）。

手動で有効にするのは、CPU がカーネルの出力関数で止まっている間にします。カーネルが読み込まれる前
（ブートローダの間）に有効にすると、`入口署名が一致しません` で失敗します。

1. ix68k で NetBSD を起動したらすぐ、出力関数（`iteputchar`）にブレークポイントを置いて、止まるまで待ちます。
   カーネルが最初のメッセージを出したところで止まります。
2. 止まっている間に有効にし、ブレークポイントを消して実行を再開します。

```
breakpoint(action="wait", address=<スクリプトが表示したアドレス>, timeout_ms=25000)
text_probe(action="enable", profile="netbsd-local", binary_path="<リポジトリ>/disk/netbsd/netbsd.kernel")
breakpoint(action="clear")
debug_control(action="continue", wait=False)
read_text_events(probe="iteputchar")
```

`timeout_ms` の上限は 25 秒です。ブートローダの待ち時間などで間に合わないときは、`breakpoint(action="wait", ...)` を
もう一度呼びます。ログインした後に有効にするときは、先に `breakpoint(action="add", address=...)` で置いてから
`paste_text` で何か入力すると、そのエコーで止まります。この場合、止めている間に `paste_text` がタイムアウトし、
入力の残りがゲストに届かないことがあります。再開後に画面を見て、足りない分を送り直します。

`iteputchar` にはコンソールへのすべての出力が、`itecnputc` にはカーネルのメッセージだけが入ります。

X の端末（uxterm など、pty）の出力は `source="pty.netbsd"` に入ります。

- `probe="ttwrite_b_to_q"`: 通常の文字（積めた分だけを 1 イベントにまとめる）。
- `probe="ttyoutput"`: 改行・ESC・タブなど、出力の変換が要る文字（1 文字ずつ）。

```
read_text_events(source="pty.netbsd", detail="text")
```

`detail="text"` は probe ごとにまとめるので、順番どおりに読みたいときは `detail="events"` を使います。
コンソール（`console.netbsd`）の出力は混ざりません。

制限:

- すべての pty（uxterm が複数ある、`sshd` など）の出力が混ざります。
- タブは `\t` のまま取れます（展開後の空白は取りません）。UTF-8 は生のバイト列です。
- 出力キューが満杯で積めなかった改行などは、カーネルが再試行するため重複することがあります
  （11.1 で `ls -l /usr/bin` の 30404 バイトのうち改行 1 回）。
- 採取点は `ttwrite`・`ttyoutput` の中の位置と、`struct tty` のオフセット（`t_outq` = `$68`、`t_oproc` = `$16C`）で
  決めています。オフセットはメモリで確かめた値で、NetBSD 11.1 の `sys/sys/tty.h` の `struct tty` とも照合済みです
  （10.1 も構造体定義は同じ）。カーネルを変えたときは
  プロファイルを作り直してください（11.1 以外では未確認です）。`COND_MISS` が増えるのに pty の出力が取れないときは、
  `text_probe(action="status")` で確認し、`--tty-oproc-offset` を試します。
