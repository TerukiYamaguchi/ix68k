# X68000アプリ開発

X68000上で動くアプリを作るための資料。ix68k本体のビルドは
[docs/ix68k-internals/build.md](https://github.com/TerukiYamaguchi/ix68k/blob/main/docs/ix68k-internals/build.md) を参照します。

- [cross_build.md](cross_build.md): ホスト上のelf2x68kによる通常の開発
- [native_build.md](native_build.md): X68000上のGCC.Xでのビルド
- [switching_build_environments.md](switching_build_environments.md): ネイティブビルドとクロスビルドの切り替え
- [test_and_debug.md](test_and_debug.md): 転送・実行・MCP確認

## 外部の開発資料

- [Sharp X68000 Software Development Guide](https://github.com/JC-000/x68000-dev-guide):
  Human68kのDOSコール、グラフィックス、音、割り込みなどの参考資料（英語）。重要な仕様は
  他の資料や動作結果と照合してください。
