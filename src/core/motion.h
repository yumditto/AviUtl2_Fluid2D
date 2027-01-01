// 流れを動かす力（上がる力・重さ・風・渦・乱流・力の場）が、1回の計算でどれだけか
#pragma once
#include <array>
#include <cstdint>

#include "core/grid.h"
#include "core/params.h"

namespace f2d {

// 1つの力の場。motion.hlsli の Field と同じ並び
struct Field {
	float x = 0.0f, y = 0.0f;		  // 真ん中（画面の左上からの px）
	float way_x = 0.0f, way_y = 0.0f;  // Wind の吹く向き
	float reach = 0.0f;				  // 半径（px）。Wind は帯の太さの半分
	float edge = 0.0f;				  // 縁から内側へ、薄くなる幅（px）
	float power = 0.0f;				  // Swirl は、薄くならなければ縁で出る速さ、Wind は帯の中の速さ（px/秒）。Push は真ん中で膨らむ割合（1/秒）
	int kind = 0;					  // ForceKind。Pull は、マイナスの Push にする
};

// motion.hlsli の Motion と同じ並び。位置は画面の左上からの px
struct Motion {
	float lift_x = 0.0f, lift_y = 0.0f;	 // 熱1のときの加速（px/秒²）
	float sink_x = 0.0f, sink_y = 0.0f;	 // 煙の量1のときの加速
	float gust_x = 0.0f, gust_y = 0.0f;	 // この回に、風が変わった分（px/秒）
	float swirl = 0.0f;					 // 渦を強める力（回る速さに掛ける。px/秒）
	float stir = 0.0f;					 // 乱流の加速（px/秒²）
	float scale_x = 0.0f, scale_y = 0.0f;	// 乱流のいちばん大きい模様が、1px にいくつ並ぶか
	float center_x = 0.0f, center_y = 0.0f;	 // 模様の大きさを変えるときの中心
	int around_x = 0, around_y = 0;		 // つながる端で、いくつ並ぶとつながるか。0なら、つながらない
	float time = 0.0f;					 // 模様の時計
	float detail = 0.0f;				 // 半分ずつの大きさの模様を、いくつ重ねるか
	uint32_t seed = 0;
	float inside = 0.0f;				 // 煙の中だけを乱すなら1
	int pushing = 0;					 // 煙と熱を押しのける場（強さがプラスの Push）があるなら1
	float unused = 0.0f;
	std::array<Field, kMaxForces> fields{};
};
static_assert(sizeof(Motion) == 80 + 32 * kMaxForces);

// frame（始まりが0）の計算の、step 回目（0から）
Motion make_motion(const SimSetup& setup, const Grid& grid, const FrameParams& params, int frame, int step);
// 風（px/秒）
std::array<float, 2> wind_of(const FrameParams& params);
// 粘りの強さ（動粘性率）と、煙と熱の広がりの強さ（拡散係数）。どちらも px²/秒
double viscosity_of(const FrameParams& params);
double diffusion_of(const FrameParams& params);

// 縦か横の1つの向きに広げるときの、まわりの値を混ぜる割合。blur_cs.hlsl の Blur と同じ並び
struct Blur {
	static constexpr int kMost = 64;

	int way_x = 0, way_y = 0;  // 広げる向き
	int radius = 0;			   // 何個先まで混ぜるか
	int unused = 0;
	std::array<float, kMost + 4> weights{};	 // n 個先の割合（両側で同じ）
};
static_assert(sizeof(Blur) == 288);
// strength（px²/秒）で time 秒広げる。cell は、並んだ値の間隔（px）
// 升目の上の広がりの式の、正しい答えになる割合（どんなに強くても、値が跳ねない）
Blur make_blur(double strength, double time, double cell, bool vertical);

} // namespace f2d
