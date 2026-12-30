// 発生源が、1回の計算で、どこから何を出すか
#pragma once
#include <array>

#include "core/grid.h"
#include "core/params.h"

namespace f2d {

// 1回の計算での、1つの発生源。位置は画面の左上からの px。sources.hlsli の Source と同じ並び
struct Emitter {
	float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;	 // 出す物が届く範囲
	float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;			 // 位置。b は、Line の終点、Box の半分の大きさ
	float ax0 = 0.0f, ay0 = 0.0f, bx0 = 0.0f, by0 = 0.0f;		 // この回の始めの位置（動いた跡に出すため）
	float radius = 0.0f, blur = 0.0f, angle = 0.0f, angle0 = 0.0f;	// 角度はラジアン
	float move_ax = 0.0f, move_ay = 0.0f, move_bx = 0.0f, move_by = 0.0f;  // 発生源の動きが伝える速さ（px/秒）
	float smoke = 0.0f, heat = 0.0f;
	float expand = 0.0f;  // 放射：1秒にどれだけ膨らむか（1/秒）
	float spin = 0.0f;	  // 回る速さ（ラジアン/秒）
	float noise = 0.0f, noise_scale = 0.0f, noise_time = 0.0f, noise_seed = 0.0f;
	float push_x = 0.0f, push_y = 0.0f;	 // 勢い（px/秒）
	int kind = 0;		// SourceKind
	float active = 0.0f;  // 出しているなら1
};
static_assert(sizeof(Emitter) == 128);
using Emitters = std::array<Emitter, kMaxSources>;

// 発生源にする絵の、画面での大きさ（px）。sim/stamp.h が作る。half が0なら、絵がない
struct LayerSize {
	float width = 0.0f, height = 0.0f;	 // 絵の大きさ
	float half_x = 0.0f, half_y = 0.0f;	 // ぼかしで広がった分も入れた大きさの、半分
	bool color = false;					 // 色も持つか
};
using LayerSizes = std::array<LayerSize, kMaxSources>;

// frame（始まりが0）の計算の、step 回目（0から）
Emitters make_emitters(const SimSetup& setup, const Grid& grid, const FrameParams& params, int frame, int step, const LayerSizes& layers = {});

// 発生源が、from から to 秒までの間（from は入れず、to は入れる）に出しているか
bool emits(const SourceParams& source, double from, double to);
// frame の計算の間に、少しでも出すか
bool emits(const SimSetup& setup, const SourceParams& source, int frame);

} // namespace f2d
