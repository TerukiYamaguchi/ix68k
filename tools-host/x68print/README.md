# x68print — X68000 用仮想プリンタ

プリンタポートから出た生バイト列を CZ-8PC4 の制御コードとして解釈し、PDF にします。
プリンタの実機は要りません。仕様は [設計書](../../docs/ix68k-internals/design/x68print_design.md) にあります。

## 準備

Python 3 と `fpdf2` が必要です。

```bash
pip install -r tools-host/x68print/requirements.txt
```

## 使い方

待ち受けて、ix68k から直接つなぐ場合:

```bash
python tools-host/x68print/x68print.py serve --dir out
ix68k -printer tcp:127.0.0.1:9100
```

ゲスト側では `copy foo.txt prn` や `type foo.txt > prn` のように、いつも通りプリンタへ出力します。
何も届かない時間が 5 秒(`--idle`)続くと、`out/print-YYYYMMDD-HHMMSS.pdf` を書きます。
終了は Ctrl+C です。

ファイルを変換する場合:

```bash
ix68k -printer file:printer.prn
python tools-host/x68print/x68print.py convert printer.prn -o printer.pdf
```

`printer.prn` は追記されます。前の出力を含めたくない場合は、先に消してください。

| オプション | 内容 |
| --- | --- |
| `--paper a4-landscape` | A4 横(既定は縦) |
| `--mincho PATH[:N]`、`--gothic PATH[:N]` | フォント。`:N` は TTC 内の番号 |
| `--port`、`--listen` | `serve` の待ち受け先(既定は `127.0.0.1:9100`) |

`--listen` を `127.0.0.1` 以外にすると、接続できる相手は誰でも印字できます。

## フォント

指定がなければ、次を探します。字形はホストのフォントになり、CZ-8PC4 の字形とは一致しません。

| OS | 明朝 | ゴシック |
| --- | --- | --- |
| macOS | ヒラギノ明朝 ProN | ヒラギノ角ゴシック W3 |
| Windows | MS 明朝 | MS ゴシック |
| Linux | Noto Serif CJK JP | Noto Sans CJK JP |

## テスト

```bash
python -m unittest discover -s tools-host/x68print/tests -t tools-host/x68print/tests
```

`fpdf2`、日本語フォント、`pdftotext`、`pdftoppm` がない環境では、PDF の試験はスキップされます。
