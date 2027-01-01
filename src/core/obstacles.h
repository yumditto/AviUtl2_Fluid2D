// 障害物が、1回の計算の終わりに、どこにあって、どう動いているか
#pragma once
#include <array>

#include "core/grid.h"
#include "core/params.h"

namespace f2d {

// 1つの障害物。位置は画面の左上からの px。solids.hlsli の Solid と同じ並び
struct Solid {
	float x = 0.0f, y = 0.0f;			  // 真ん中
	float half_x = 0.0f, half_y = 0.0f;	  // 半分の大きさ。円は半径、絵はまわりの余白も入れた大きさ（マイナスは裏返し）
	float cos = 1.0f, sin = 0.0f;		  // 向き
	float move_x = 0.0f, move_y = 0.0f;	  // 動く速さ（px/秒）
	float grow_x = 0.0f, grow_y = 0.0f;	  // 大きくなる速さ（今の大きさに対する、1秒の割合）。障害物の向きで測る
	float spin = 0.0f;					  // 回る速さ（ラジアン/秒）
	float grip = 0.0f;					  // すべらない割合（1 - すべり）
	int kind = 0;						  // ObstacleKind。0なら、ない
	float side = 1.0f;					  // 絵の内側が障害物なら1、外側なら-1
	int columns = 0, rows = 0;			  // 絵の縁までの距離の画像の、画素の数

	bool operator==(const Solid&) const = default;
};
static_assert(sizeof(Solid) == 64);
using Solids = std::array<Solid, kMaxObstacles>;

// 障害物にする絵の、画面での大きさの半分（px）と、縁までの距離の画像の画素の数。sim/shape.h が作る。0なら、絵がない
struct ShapeSize {
	float half_x = 0.0f, half_y = 0.0f;
	int columns = 0, rows = 0;
};
using ShapeSizes = std::array<ShapeSize, kMaxObstacles>;

// frame（始まりが0）の計算の、step 回目（0から）の終わり
Solids make_solids(const SimSetup& setup, const Grid& grid, const FrameParams& params, int step, const ShapeSizes& shapes = {});
// 使っている最後の障害物の番号 + 1。これより後ろは見なくてよい
int count_of(const Solids& solids);

} // namespace f2d
