# Human68k / NetBSD テスト環境の起動

マウス等を GUI で試すときは、リポジトリルートから次を実行する。1 回の起動につき、
ディスクと SRAM を新しい一時ディレクトリへコピーする。原本には書き込まない。

```sh
tools-host/test-launch/run.sh xvi-fd       # Human68k 3.02、FD0 から起動
tools-host/test-launch/run.sh 060-hd       # Human68k、060turbo、SCSI ID 0 から起動
tools-host/test-launch/run.sh netbsd-060   # NetBSD/x68k 11.1、060turbo、SCSI ID 0 から起動
```

| モード | 機種・メモリ | IPLROM | 起動媒体のコピー元 | SRAM 起動設定 |
|---|---|---|---|---|
| `xvi-fd` | XVI、68000 / 16 MHz、主 12 MB | `rom/IPLROMXV.DAT` | `disk/HUMAN302.XDF` | `M=12288 B=2HD0` |
| `060-hd` | X68030 + 060turbo、68060 / 50 MHz、FPU、主 12 MB + ローカル 128 MB | `rom/IPLROM16.DAT` | `disk/SYSTEM_HD.HDS` | `M=12288 B=SCSI0` |
| `netbsd-060` | X68030 + 060turbo、68060 / 50 MHz、FPU、主 12 MB + ローカル 128 MB | `rom/IPLROM16.DAT` | `disk/netbsd-11.1/NetBSD-11.1-x68k.HDS` | `M=12288 B=SCSI0` |

全モードで `rom/CGROM_XEiJ.DAT` を使う。Human68k の HDS 構成では ID 1 に空の MO、ID 2 に空の CD を接続する。SRAM のコピー元は
`disk/netbsd-11.1/sram.dat` であり、作業用コピーに `sram_switch` で上の値を設定する。
NetBSD HDS は同ディレクトリの README に 060turbo での起動・正常停止が記録された
11.1 GENERIC。root、パスワードなしでログインする。

スクリプトは必要ファイルを検査し、SDL3 GUI 版と `sram_switch` を `/tmp/ix68k-test-gui` に
ビルドする（`IX68K_TEST_BUILD_DIR` で変更可）。設定と作業コピーの格納先を表示してから
起動する。各設定の確認だけなら末尾に `--prepare` を付ける。作業ディレクトリは自動削除
しないが、一時領域は OS により削除され得る。次回同じ初期状態から試す場合は再度上の
コマンドを実行する。作業結果を残す場合は、終了後に表示された作業ディレクトリから別の
保存先へコピーする。

`-config` で絶対パスの設定を明示するため、通常の `ix68k.cfg` や既存の SRAM に依存しない。
同一 MCP ソケットを使う ix68k が既に起動中の場合、新しいプロセスの MCP が使えない。
並行起動が必要なら、起動前に `IX68K_MCP_SOCK` を別のパスに設定する。

Human68k はプロンプトで作業を終えて電源を切る。NetBSD は `shutdown -h now` で正常停止
してから ix68k を閉じる。稼働中の NetBSD をゲストのシャットダウンなしに終了しない。
NetBSD の X の準備・操作は [インストールガイド](../../x68k-usage/guide/netbsd_install.md) を参照。

GUI の作成に失敗する環境では、対話テストはできない。ROM やディスクが読めない場合は
表示されるファイルパスを確認する。空き容量がない場合、特に 2 GB の NetBSD HDS を通常
コピーする環境では十分な空きを用意する。

## この環境での確認（2026-12-05）

- `--prepare` で 3 構成の設定、起動媒体のコピーと SRAM 設定を作成した。
- ヘッドレス版で `xvi-fd` の Human68k 3.02 起動メッセージ、`060-hd` の Human68k
  プロンプト、`netbsd-060` の NetBSD 11.1 root ログインを確認した。
- 当初 GUI 版は `pal_init failed` で起動できなかったが、別のセッションでは GUI 版で
  `netbsd-060`（X まで）と `060-hd`（SX-WINDOW まで）を起動でき、F12 によるマウス捕捉を
  確認した（macOS）。`pal_init failed` の原因は未確定。
- 書き込み可能な HDS をつなぐ構成では、MCP の `snapshot` は `SCSI0_WRITABLE_NO_OVERLAY` で拒否される。
