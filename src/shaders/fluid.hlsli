// 流れの計算で共通の定数と、流速の読み方
// - 位置は「升目の数」で表す。升目 (i, j) は [i, i+1]×[j, j+1] の範囲。下がプラス
// - 流速は px/秒。x は升目の左の辺、y は上の辺の値なので、画像は升目より縦横1つ多い
#ifndef FLUID_HLSLI
#define FLUID_HLSLI

cbuffer Step : register(b0) {
	int2 cells;			// 升目の数
	float cell;			// 升目1つの大きさ（px）
	float dt;			// 1回の時間（秒）
	float2 origin;		// 画面の左上が、升目のどこにあるか
	float buoyancy;		// 熱1のときに上へ加速する強さ（px/秒²）
	float heat_keep;	// 残す熱の割合（冷める）
	float2 source;		// 発生源の位置（画面の左上からの px）
	float source_radius;  // px
	float source_blur;	  // 縁のぼかしの幅（px）
	float source_heat;
	float source_smoke;
	float smoke_keep;	// 残す煙の割合（消える）
	float texel;		// 煙の画像の1画素の大きさ（px）
};

static const float kMaxSpeed = 20000.0;	 // 流速の上限（px/秒）
static const float kMaxAmount = 100.0;	 // 熱と煙の上限

// NaN と無限大を0にする（fxc の最適化で消えないように、ビットで見る）
float4 finite(float4 v) { return (asuint(v) & 0x7f800000u) == 0x7f800000u ? 0.0 : v; }
float2 finite(float2 v) { return finite(v.xyxy).xy; }

// まわりの4つ（左上・右上・左下・右下）を混ぜる
float2 blend(float2 a, float2 b, float2 c, float2 d, float2 f) { return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y); }
float blend(float4 v, float2 f) {
	const float2 h = lerp(v.xz, v.yw, f.x);
	return lerp(h.x, h.y, f.y);
}

// axis（0=x、1=y）の流速の、位置 p のまわりの4つ。計算の範囲の外は、縁の値が続く
float4 velocity_around(Texture2D<float2> image, uint axis, float2 p, out float2 f) {
	const int2 last = cells - int2(axis == 0 ? 0 : 1, axis == 0 ? 1 : 0);
	p = clamp(p - (axis == 0 ? float2(0.0, 0.5) : float2(0.5, 0.0)), 0.0, float2(last));
	const int2 i = min(int2(p), last - 1);
	f = p - float2(i);
	return float4(image[i][axis], image[i + int2(1, 0)][axis], image[i + int2(0, 1)][axis], image[i + int2(1, 1)][axis]);
}
float velocity_axis(Texture2D<float2> image, uint axis, float2 p) {
	float2 f;
	const float4 v = velocity_around(image, axis, p, f);
	return blend(v, f);
}
float2 velocity_at(Texture2D<float2> image, float2 p) { return float2(velocity_axis(image, 0, p), velocity_axis(image, 1, p)); }

// 流れてきた空気の流速に掛ける数。計算の範囲の外の空気は止まっているので、外から来たら0（1升目の間で0にする）
// 縁の値が続くとみなすと、入ってくる風が弱まらず、画面全体の流れがどこまでも速くなる
float still_outside(float2 p) {
	const float2 away = abs(p - clamp(p, 0.0, float2(cells)));
	return saturate(1.0 - max(away.x, away.y));
}

// 流れに乗って time 秒進んだ位置（マイナスなら戻った位置）。途中の流速を1回見る（2次）
float2 trace(Texture2D<float2> image, float2 p, float time) {
	const float k = time / cell;
	const float2 middle = p + velocity_at(image, p) * (0.5 * k);
	return p + velocity_at(image, middle) * k;
}

// 発生源の内側なら1、外なら0。spacing（px）は書き込む画像の画素の間隔で、それより細かくはしない
float source_mask(float2 p, float spacing) {
	const float blur = max(source_blur, spacing);
	const float radius = max(source_radius, spacing * 0.5);
	const float away = length((p - origin) * cell - source);
	return 1.0 - smoothstep(radius - blur * 0.5, radius + blur * 0.5, away);
}

#endif
