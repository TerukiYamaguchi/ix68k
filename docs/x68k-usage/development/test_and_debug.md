# 転送・実行・確認

[クロスビルド](cross_build.md) や [ネイティブビルド](native_build.md) で作った `.X` を、X68000 上で
実行して確認する手順です。

## 1. 成果物をゲストへ渡す

開発中は HOSTDRV で共有するのが基本です。ホスト側の `hostdrv_dir` に `.X` を置けば、ゲストの
共有ドライブからすぐ実行できます。設定は [HOSTDRV ユーザーズマニュアル](../guide/hostdrv.md) を
参照してください。

1ファイルだけを実ドライブへ書き込みたい場合は HOSTFILE を使います。ゲスト側の `HOSTFILE.X` と
ホスト側の `ix68k-hostfile` を組み合わせて使います。使い方は配布物の
`tools-host/ix68k-hostfile/README.md` と `tools-x68k/hostfile/README.TXT`（Shift-JIS）にあります。
方式ごとの選び方は [ホストとゲストのファイル転送](../guide/file_transfer.md) を参照してください。

## 2. 手で実行して確認する

ゲスト側で共有ドライブへ移り、実行ファイル名を入力します。共有ドライブが `A:` の例です。

```text
A:
HELLO
```

画面出力、終了後のプロンプトへの戻り、ファイル入出力を確認します。

## 3. MCP で実行して確認する

AIエージェントから確認する場合は、先に [MCPによるX68000操作](../mcp/README.md) の手順で
ix68k と接続します。主に使うツールは次のとおりです。

| 目的 | ツール |
| --- | --- |
| コマンドを実行し、出力を受け取る | `run_command` |
| 画面を画像で確認する | `screenshot` |
| 異常時に停止・再開・ステップ実行する | `debug_control` |
| 停止中のレジスタを読む | `get_registers` |

```
run_command("A:")
run_command("HELLO")
```

`run_command` の結果で出力を確かめ、表示が崩れる・止まるなど出力だけで判断できない場合は
`screenshot` で画面を確認します。ブレークポイントや逆アセンブルなど、各ツールの引数と応答形式は
配布物の `tools-host/mcp/MCP_TOOLS.md` を参照してください。
