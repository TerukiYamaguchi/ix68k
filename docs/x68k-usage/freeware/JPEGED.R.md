---
exe: JPEGED.R
種別: freeware
作者: 藤原尚伸（原作 JPEG.X: 砺波盛里）
版: v1.26（JPEGED26.LZH）
出典: アーカイブ同梱 JPEGED.DOC / JPEGED.HIS
判別: jpeged.r、32060 bytes
検証状態: ✅ HDSへの配置と実行ファイルのバイト一致を確認。起動・画像表示は未検証
---
# JPEGED.R

> JPEG画像の表示・圧縮・展開を行うツール。JPEG.Xを基に高速化され、スクロールや仮想画面を利用できます。

## リファレンス（一次資料要約）

書式:

```text
JPEGED [オプション] ファイル名[.JPG]
```

| オプション | 説明 |
|---|---|
| `-?` | 使用方法を表示する |
| `-L` | JPEGを読み込んで展開する。座標の指定も可能 |
| `-S` | JPEGとして圧縮・保存する。座標の指定も可能 |
| `-2` | 2パスで圧縮する |
| `-VSx,y,$address` | メモリ上の仮想画面を圧縮・展開の対象とする |
| `-VSx,y,fname` | ファイル上の仮想画面を圧縮・展開の対象とする |

表示中はカーソルキー、テンキー、マウスでスクロールできます。詳細なオプションや操作は同梱の `JPEGED.DOC` を参照してください。高速化のため展開の計算精度を下げており、画像に誤差が生じる場合があります。

## ix68kでの利用

### 入手先

手元の `arc/x68tools/VISUAL/LOADER/JPEG/JPEGED26.LZH` を使用します。公開配布元は未確認です。

### インストール（HDSへの導入手順）

[共通の前提](../guide/software_install.md)に従い、ix68kを終了してから作業ルートで実行します。`/DOC/JPEGED` が存在する場合は作成を省略します。

```sh
HDS=disk/SYSTEM_HD.HDS
unar -f -e SHIFT-JIS -o ./jpeged_extracted arc/x68tools/VISUAL/LOADER/JPEG/JPEGED26.LZH
tools-host/hu68disk/hu68disk copy "$HDS" ./jpeged_extracted/JPEGED26/jpeged.r /BIN
tools-host/hu68disk/hu68disk list "$HDS" /DOC >/dev/null 2>&1 || tools-host/hu68disk/hu68disk mkdir "$HDS" /DOC
tools-host/hu68disk/hu68disk list "$HDS" /DOC/JPEGED >/dev/null 2>&1 || tools-host/hu68disk/hu68disk mkdir "$HDS" /DOC/JPEGED
tools-host/hu68disk/hu68disk copy "$HDS" ./jpeged_extracted/JPEGED26/JPEGED.DOC /DOC/JPEGED
tools-host/hu68disk/hu68disk copy "$HDS" ./jpeged_extracted/JPEGED26/JPEGED.HIS /DOC/JPEGED
```

### 検証メモ

- `disk/SYSTEM_HD.HDS` の `/BIN/jpeged.r` と `/DOC/JPEGED/` に配置。実行ファイルを取り出して元ファイルとのバイト一致を確認。
- 起動、JPEGの表示・圧縮・展開は未検証。
