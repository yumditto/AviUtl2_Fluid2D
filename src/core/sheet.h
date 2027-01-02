// 「流体化」：絵の曲がり方（流れマップ）を進めるときに使う、絵の置き方と、溶ける強さ（docs/01 の4.3）
#pragma once
#include <array>

#include "core/params.h"

namespace f2d {

// 画面の上の、平面の動き（x' = xx x + xy y + dx、y' = yx x + yy y + dy）。px
struct Affine {
	double xx = 1.0, xy = 0.0, dx = 0.0;
	double yx = 0.0, yy = 1.0, dy = 0.0;

	// inner のあとに、これを行う
	Affine operator*(const Affine& inner) const;
	Affine inverse() const;
};
// 絵の真ん中を原点とした位置（絵の px）を、画面の左上からの px にする。つぶれて戻せない大きさは、わずかに残す
Affine placed(const Pose& pose, double width, double height);

// sheet.hlsli の Sheet と同じ並び。位置は画面の左上からの px
struct Sheet {
	using Rows = std::array<std::array<float, 4>, 2>;  // Affine の2行（xx, xy, dx, 0）
	Rows carry{};	 // この回に、絵がどれだけ動くか（元の位置との差）
	Rows carry_back{};	// その逆の動き
	float way_x = 0.0f, way_y = 0.0f;  // 溶けて落ちる向き
	float melt = 0.0f;				   // 溶けて落ちる速さ（px/秒）
	float time = 0.0f;				   // この回の時間（秒）。「速さ」が0なら0
	float center_x = 0.0f, center_y = 0.0f;	 // 絵の真ん中（px）
	float cos = 1.0f, sin = 0.0f;			 // 絵の向き
	float half_x = 0.0f, half_y = 0.0f;		 // 絵の、画面での大きさの半分（px。裏返しならマイナス）。0なら、画面全体に絵があるとみなす
	float drip_time = 0.0f;					 // 落ち方のムラの時計（秒）
	int flags = 0;
	static constexpr int kMoving = 1, kLeap = 2;  // 絵が動いている、飛び移った
	float spread = 0.0f;  // 「広がり」で、この回に増える散らばりの2乗（px²）
	float unused[3] = {};
};
static_assert(sizeof(Sheet) == 128);

// frame（オブジェクトの始まりが0）の計算の、step 回目（0から）。half は、絵の画面での大きさの半分（px。なければ0）
Sheet make_sheet(const SimSetup& setup, const FrameParams& params, int frame, int step, const std::array<float, 2>& half);

// 「絵を出し続ける」とき、pose に置いた絵の色を出す発生源。絵の番号は、別に入れる
SourceParams sheet_source(const Pose& pose);

// 「絵のまわり」だけを計算するとき、計算する範囲の大きさ（px）。size は絵の大きさ、margin はまわりの余白
// 絵の大きさが少し変わるたびに計算し直さないように、きりのよい大きさにする
int area_around(int size, int margin);
// その範囲の大きさで出す絵。元の絵と、偶数か奇数かをそろえる（真ん中をそろえて置いたとき、画素が半分ずれないように）
inline int output_around(int size, int area) { return area - ((area - size) & 1); }

} // namespace f2d
