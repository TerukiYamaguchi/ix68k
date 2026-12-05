# ブート動作（現在の状態）

- IPLROMのリセットベクタからMC68000を起動します。
- フロッピーディスクからHuman68k 3.02を冷起動できます。
- 内蔵SCSI BIOS ROMとSPC/DMAC ch1を経由し、SCSI HDDからHuman68kを起動できます。
- RTC（RP5C15）を検出するOSを含めて起動できます。NetBSD/x68k 10.1ではTOD警告なしで
  起動することを確認済み。
- MCPからキー入力、画面取得、FD/SCSIメディアの挿入・排出、ライトプロテクト変更、
  リセットを操作できます。

## ROMとSRAM

IPLROMとCGROMは起動時に外部ファイルから読み込みます。内蔵SCSI BIOSは
`src/peripheral/scsi_rom_data.h` の8KB ROMを `$FC0000-$FC1FFF` に配置し、
`$FC2000-$FDFFFF` は `0xFF` を返します。旧実装の6バイトRTSスタブは使用していません。

SRAMは `sram.dat` に永続化します。新規作成時は `src/bus/sram.c` が実機ROMの既定値に
相当する内容を設定し、SCSI BIOSエントリ `$FC0000` を含む起動設定を用意します。
既存のSRAM設定は保持されます。起動デバイスやメモリ容量をオフラインで変更する場合は
`tools-host/sram_switch/` を使います。

RTC はゲスト時計（`src/bus/guest_clock.c`、ホスト実時刻をデバッガ停止中は凍結する）とオフセットを時刻源として保持し、MMIO とIOCSの日付・時刻APIで共有します。
CPU RESET ではRTCの時計・MODE・BANKを初期化しません。詳細は
[rtc_design.md](design/rtc_design.md) と [rtc_support.md](support/rtc_support.md) を参照。

## フロッピーブート

`-fd0`または設定ファイルの`fd0`でブートディスクを接続します。FDCコマンドとDMAC ch0を
経由してIPLROMのディスク処理を実行し、IOCS `_B_READ`/`_B_WRITE`もROMへ委譲します。
標準2HDはヘッダなしイメージの `.xdf`、`.hdm`、`.2hd`。9SCSET系などの別媒体も拡張子で判別して扱えます（一覧は [fdc_support.md](support/fdc_support.md) を参照）。

`-boot fdd` は SRAM `$ED0018` を `$0000` に設定し、FDD優先を明示します。設定ファイルの
接続指定（`fd0` 等）とは独立しているため、起動するには媒体も接続する必要があります。

## SCSI HDDブート

`-scsi0`〜`-scsi6`または設定ファイルの`scsi_disk0`〜`scsi_disk6`でHDSイメージを接続します。
読み取り専用の固定HDDをゲストから書き換え可能にし、かつデバッガのメモリ内
スナップショットを使う場合は、同じIDに `scsi_overlayN` で差分ファイルを明示指定します。
書き込みはbase HDSへは行わず、差分ファイルへ記録されます。差分ファイルはHDSごとに新規作成し、
複数プロセスから共有しません。

```ini
scsi_disk0 = disk/netbsd.hds
scsi_overlay0 = disk/netbsd.cow
```

ブート経路は次の通りです。

```text
IPLROM → $FC0000 内蔵SCSI BIOS → SPC(MB89352) → DMAC ch1 → HDSイメージ
```

SPCは実レジスタ経路でコマンドを処理し、Read/Write(6/10)、Inquiry、Mode Sense、
Read Capacity、Format Unitなど、Human68kの起動・運用に必要なコマンドを実装しています。
`-boot scsi` は SRAM `$ED0018` を `$A000` に設定してSCSI優先を明示します。起動可能な
HDSイメージの作成手順は `docs/x68k-usage/mcp/provisioning/hdd_install.md`、レジスタ・メディア仕様は
[scsi_support.md](support/scsi_support.md) を参照。

設定値 `MO`/`MODRV` は空のリムーバブルドライブ、`CD` は空のCD-ROMドライブを接続します。
いずれも媒体未挿入の状態で起動し、後から媒体を挿入できます。

## リセットと一時的なFD0起動

通常のリセットはCPUベクタとリセット対象の周辺機器を初期化するが、`sram.dat` とRTCは保持します。
MCPの `RESET FD0` と対応するホットキーは、実機の「OPT.1を押しながらリセット」に相当します。
リセット直後だけ SRAM `$ED0018` を `$0000` としてROMに読ませ、実読出しを検出すると元の
起動優先値へ復元します。固定の待ち時間ではないため、CPU速度やホスト負荷に依存しません。

### メインRAMの初期化（試験用）

通常のリセットはメインRAMを初期化しません（実機のソフトリセットと同じ）。MCPで `reset` を繰り返して
多数の試験を実行するときに、前のケースが書いた値を今のケースの結果と取り違えないよう、ix68k独自の
試験支援機能として、メインRAMを埋めてからリセット・起動できます（Issue #12）。実機の電源投入時の
RAM内容を再現するものではありません。

| モード | 動作 |
|--------|------|
| `off`（既定） | 埋めない（従来どおり） |
| `zero` | ゼロで埋める（前回のメモリ内容に依存しない条件で実行する） |
| `random` | 乱数で埋める（初期値がゼロであることへの偶然の依存や、書き込み前の読み出しを見つける） |

- 指定方法
  - 起動時の既定値: 起動オプション `-ram-init <off|zero|random>`・`-ram-seed <シード>`、設定ファイルの
    `ram_init`・`ram_seed`。優先順位は起動オプション ＞ 設定ファイル ＞ 既定値。最初の起動と、その後の
    すべてのリセット（引数なしの MCP `RESET`、リセットのホットキー）に効く。
  - リセットごとの指定: MCP の `RESET RAM=<OFF|ZERO|RANDOM> [SEED=<シード>]`。起動時の設定より優先する。
    `RAM=OFF` ならそのリセットだけ埋めない。
  - `ram_init` と `ram_seed` は組で上書きする。後から（起動オプションなどで）`ram_init` だけを指定すると、
    前に指定したシードは捨てる。これにより設定ファイルの `random`＋シードを `-ram-init off` で無効化できる。
  - 不正な値と、`random` 以外でのシード指定は設定エラー（MCP は `ERR BADARG`）。黙って無視しない。
- 対象範囲: ix68kが確保するメインメモリ（DRAM）全体（`$000000-$BFFFFF`、12MB）。メインメモリの搭載容量
  （SRAM `$ED0008` の設定値）によらず同じ範囲を埋める。ローカルメモリ、GVRAM、TVRAM、スプライトRAM、SRAM、ROM、デバイスレジスタは対象外。
- 埋めるタイミング
  - リセット時: `app_reset_machine_ram()` の先頭（`x68k_bus_reset_vectors()` の直前）。その後、
    `$000000-$000103`（リセットベクタ、ベクタ2〜63、RTEスタブ）をix68kが書き戻す。
  - 起動時: バスを生成した直後、ROMを読み込む前（`app_ram_init_startup()`）。ベクタとスタブはROMの
    読み込み（`x68k_bus_load_iocs_rom()`）が書く。1MBのフルイメージROMは `$000000-$000007` だけを書くので、
    起動時は `$000008-$000103` に埋めた値が残る（RTEスタブを置かない既存の挙動のまま）。
  - `$000000-$000FFF` はIPLROM（IPLROMXVで確認）が起動時に初期化するため、埋めた効果は `$001000` 以上に
    残る。他のROMの版での挙動は未確認。
  - リセット前に MCP の `write_memory` で書いた値も消える。リセット前にRAMへ書いて起動を制御する手順とは
    併用できない。
- 乱数: SplitMix64 の出力を上位バイトから順に8バイトずつ書く（68000と同じビッグエンディアン）。識別子は
  `splitmix64/1` で、方式や書き込み順を変えたら版を上げる。シードは64bitの符号なし整数（10進数か `0x` 付き
  16進数）。指定したシードは毎回同じ内容になり、ホスト環境によらず再現できる。省略するとリセットのたびに
  時刻・プロセスID・単調時計・呼び出し回数から新しく作る。
- ログ: 初期化したときに標準出力へ1行出す。起動時は `off` でもモードを出し、古いバイナリが指定を無視して
  いないか確かめられる。`limit` はその時点のメインメモリの搭載容量（SRAM `$ED0008` の設定値）で参考値。起動時はSRAMを読み込む前に
  埋めるため出さない。

  ```text
  RAM init: mode=off
  RAM init: mode=random seed=0x0123456789ABCDEF range=$000000-$BFFFFF algo=splitmix64/1
  RAM init: mode=random seed=0x0123456789ABCDEF range=$000000-$BFFFFF limit=$100000 algo=splitmix64/1
  RAM init: mode=zero range=$000000-$BFFFFF limit=$100000
  ```

- 確認上の注意: ix68k はメインメモリの搭載容量（SRAM `$ED0008` の設定値。既定 1MB）を超えるアドレスを
  未搭載として扱うため、MCP の `MEM PEEK` / `write_memory` ではその先の中身を読み書きできない。`$100000` 以上を
  確かめるときは、SRAM `$ED0008` を `$00C00000`（12MB）にしてから行う。
- 画面（TVRAM）に前回の表示が残る問題は、この機能の対象外。

## IOCSの扱い

ディスク、画面、音源、キーボードなど、実装済みハードウェアを使えるIOCSは原則として
IPLROMへ委譲します。C側で処理する互換ハンドラと、未対応機能の安全なダミー応答は
`src/iocs.c`に集約しています。関数単位の状態は [iocs_support.md](support/iocs_support.md) を参照。
