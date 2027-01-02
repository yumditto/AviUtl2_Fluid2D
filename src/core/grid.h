// 計算する範囲の升目を決める
#pragma once
#include "core/params.h"

namespace f2d {

// 縦横それぞれ、流れ出る端の外には余分な升目を付け、半分にし続けられる数にする（マルチグリッドのため）
// 両側とも閉じている（壁か、反対側へつながる）ときは、範囲を画面にぴったり合わせ、升目の大きさをわずかに縮める
struct Grid {
	static constexpr int kCoarsest = 32;  // いちばん粗い段の、縦横の上限
	static constexpr int kMargin = 8;	  // 流れ出る端の外に、最低でもこれだけ付ける

	int nx = 0, ny = 0;		 // 升目の数
	int levels = 0;			 // マルチグリッドの段数（いちばん細かい段も入れる）
	double cell = 0.0;		 // 升目の大きさの、頼まれた値（px）
	double cell_x = 0.0, cell_y = 0.0;	// 本当の大きさ（px）
	double left = 0.0, top = 0.0;		// 画面の左上が、左上から何番目の升目か
	int smoke_x = 0, smoke_y = 0;		// 煙（「流体化」では、絵の曲がり方）の画像の大きさ（升目と同じ範囲）
	double texel_x = 0.0, texel_y = 0.0;  // 煙の画像の1画素の大きさ（px）
	Borders borders;
	bool tint = false;	// 煙の色の画像も持つか
	bool solid = false;	 // 障害物があるか
	bool fine = false;	 // 「高品質」で計算するか
	bool map = false;	 // 煙の代わりに、絵の曲がり方を持つか（「流体化」）
	bool dye = false;	 // 煙として絵の色を流すか（「絵を出し続ける」）。熱は持たない

	bool operator==(const Grid&) const = default;
};
// cell と texel は 0.5〜4 の、2倍ずつの値
Grid make_grid(int width, int height, double cell, double texel, const Borders& borders = {});
inline Grid make_grid(const SimSetup& s) {
	// 絵そのものは、描くときに細かいまま読むので、曲がり方は「色の解像度」の半分の細かさで足りる（docs/01 の4.3）
	Grid g = make_grid(s.width, s.height, s.cell, s.map ? s.texel * 2.0 : s.texel, s.borders);
	g.tint = s.tint;
	g.solid = s.solid;
	g.fine = s.fine;
	g.map = s.map;
	g.dye = s.dye;
	return g;
}

} // namespace f2d
