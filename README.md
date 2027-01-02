# Fluid2D（仮名）

煙・炎・インク・絵の具などの2D流体を、AviUtl2（AviUtl ExEdit2）の画面の中だけで作るプラグインです。開発中です。

- 「流体」：煙や炎を出すメディアオブジェクト
- 「流体化」：掛けた絵を溶かす・流すフィルタ効果

**今は S6（見た目）の途中です。** 「流体」は、4つまでの発生源（点・線・円・四角・画面の辺・別のレイヤーの絵）から煙を出し、アンカーと中間点で動かせます。画面の端は、流れ出る・壁・反対側へつながる から選べます。障害物（円・四角・別のレイヤーの絵）も4つまで置け、動かすと煙を押します。渦・乱れ・風・重さ・粘りなどで煙の動きを変え、「速さ」でスローや停止もできます。力の場（引き寄せ・押し出し・渦巻き・風の帯）も4つまで置けます。煙には、ライトの向きに合わせた影と膨らみが付き、濃さ・温度・速さのグラデーションで塗ることや、光をにじませることもできます。「流体化」は、文字・図形・動画や画面全体を、溶かす・流すことができます。「復元度」で元の絵に戻せます。絵の色を煙のように出し続けることや、1文字ずつ別々に溶かすこともできます。

## 入れ方

今は、PRごとに GitHub Actions が作る `.au2pkg.zip` で試します。入れ方と確かめる手順は [docs/06_実機確認.md](docs/06_実機確認.md) にあります。

## ビルド

- プラグイン（Windows）：Visual Studio 2022、Windows SDK（fxc）、CMake、[aviutl2-cli](https://github.com/sevenc-nanashi/aviutl2-cli) を入れて `au2 release`。`release/` に `.au2pkg.zip` ができます
- テスト：`cmake -S . -B build && cmake --build build && ctest --test-dir build`。Windows では、計算シェーダーのテストと、偽の本体でプラグインを動かすテストも動きます
- 絵を見る：`fluidcli 出力先のフォルダー view=result,velocity last=119`（Windows）。AviUtl2 なしで連番のPNGを作ります

設計と決定事項の記録は [docs/](docs/README.md) にあります。

## ライセンス

[MIT License](LICENSE)

使っている物：AviUtl ExEdit2 Plugin SDK（MIT、`third_party/aviutl2_sdk`）
