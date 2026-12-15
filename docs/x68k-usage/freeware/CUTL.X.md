---
exe: CUTL.X
種別: freeware
作者: CHAOLA
版: v1.02（CUTL102.LZH）
出典: 同梱 CUTL.DOC
判別: CUTL.X、6558 bytes
検証状態: HDS配置・実行ファイルのバイト一致を確認。起動・画像表示は未検証
---
# CUTL.X

> 電脳倶楽部のCUT形式ビットイメージを表示するローダ。

## リファレンス（一次資料要約）

```text
CUTL [-lx[,y]] [-t[n]] [-g[n]] [-f] [-k] ファイル名[.CUT]
```

| スイッチ | 説明 |
|---|---|
| `-lx[,y]` | 表示位置を指定する。省略時は画面中央。テキスト画面では16ドット単位に切り下げる |
| `-t[n]` | テキスト画面へ色nで表示する。既定で、色の省略時は3 |
| `-g[n]` | グラフィック画面へ色nで表示する。色の省略時は15 |
| `-f` | `-g`使用時、グラフィック画面の使用状況を無視して表示する |
| `-k` | 表示後にキー入力を待つ |

ファイル名の `.CUT` は省略可能です。資料の見出しはv1.02ですが、掲載されたヘルプ例はv1.01と表記されています。

## ix68kでの利用

### 入手先

手元の `arc/x68tools/VISUAL/LOADER/CUT/CUTL102.LZH` を使用します。公開配布元は未確認です。

### インストール

[共通の前提](../guide/software_install.md)に従い、ix68kを終了してから作業ルートで実行します。

```sh
HDS=disk/SYSTEM_HD.HDS
unar -f -e SHIFT-JIS -o ./cutl_extracted arc/x68tools/VISUAL/LOADER/CUT/CUTL102.LZH
tools-host/hu68disk/hu68disk copy "$HDS" ./cutl_extracted/CUTL102/CUTL.X /BIN
tools-host/hu68disk/hu68disk list "$HDS" /DOC >/dev/null 2>&1 || tools-host/hu68disk/hu68disk mkdir "$HDS" /DOC
tools-host/hu68disk/hu68disk list "$HDS" /DOC/CUTL >/dev/null 2>&1 || tools-host/hu68disk/hu68disk mkdir "$HDS" /DOC/CUTL
tools-host/hu68disk/hu68disk copy "$HDS" ./cutl_extracted/CUTL102/CUTL.DOC /DOC/CUTL
```

### 検証メモ

- `disk/SYSTEM_HD.HDS` の `/BIN/CUTL.X` と `/DOC/CUTL/CUTL.DOC` に配置。実行ファイルを取り出し、元ファイルとのバイト一致を確認。
- ix68kでの起動・画像表示は未検証。
