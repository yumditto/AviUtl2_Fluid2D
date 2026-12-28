# Fluid2D（仮名）

煙・炎・インク・絵の具などの2D流体を、AviUtl2（AviUtl ExEdit2）の画面の中だけで作るプラグインです。開発中です。

- 「流体」：煙や炎を出すメディアオブジェクト
- 「流体化」：掛けた絵を溶かす・流すフィルタ効果

**今は S0（土台）です。** 流体の計算はまだ入っていません。「流体」は単色の画面、「流体化」は素通しです。

## 入れ方

今は、PRごとに GitHub Actions が作る `.au2pkg.zip` で試します。入れ方と確かめる手順は [docs/06_実機確認.md](docs/06_実機確認.md) にあります。

## ビルド

- プラグイン（Windows）：Visual Studio 2022、Windows SDK（fxc）、CMake、[aviutl2-cli](https://github.com/sevenc-nanashi/aviutl2-cli) を入れて `au2 release`。`release/` に `.au2pkg.zip` ができます
- テスト：`cmake -S . -B build && cmake --build build && ctest --test-dir build`。Windows では、計算シェーダーのテストと、偽の本体でプラグインを動かすテストも動きます

設計と決定事項の記録は [docs/](docs/README.md) にあります。

## ライセンス

[MIT License](LICENSE)

使っている物：AviUtl ExEdit2 Plugin SDK（MIT、`third_party/aviutl2_sdk`）
