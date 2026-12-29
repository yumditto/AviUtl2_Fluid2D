// 計算する範囲の升目を決める
#pragma once

namespace f2d {

// 画面のまわりに余分な升目を付け、半分にし続けられる大きさにする（マルチグリッドのため）
struct Grid {
	static constexpr int kCoarsest = 32;  // いちばん粗い段の、縦横の上限
	static constexpr int kMargin = 8;	  // 画面の外に、最低でもこれだけ付ける

	int nx = 0, ny = 0;		 // 升目の数
	int levels = 0;			 // マルチグリッドの段数（いちばん細かい段も入れる）
	int left = 0, top = 0;	 // 画面の左上が、左上から何番目の升目か
	double cell = 0.0;		 // 升目1つの大きさ（px）
	int smoke_x = 0, smoke_y = 0;  // 煙の画像の大きさ（升目と同じ範囲）
	double texel = 0.0;		 // 煙の画像の1画素の大きさ（px）

	bool operator==(const Grid&) const = default;
};
// cell と texel は 0.5〜4 の、2倍ずつの値
Grid make_grid(int width, int height, double cell, double texel);

} // namespace f2d
