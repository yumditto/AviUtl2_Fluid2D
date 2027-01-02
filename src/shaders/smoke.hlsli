// 煙の量の画像と、それを縮めた絵の読み方（見た目だけ）。位置は画面の px（左上から）
#ifndef SMOKE_HLSLI
#define SMOKE_HLSLI
#include "fluid.hlsli"

static const float kThickness = 3.0;  // 煙の量1・濃さ100%で、後ろを95%隠す

// 煙の量 total の、光をさえぎる厚さ。contrast（1 = 100%）を上げると、濃い所はより濃く、薄い所はより薄くなる
float thickness(float total, float density, float contrast) {
	const float t = kThickness * density * max(total, 0.0);
	// 0に近いコントラストで、ごく薄い煙まで見えてしまわないように、下は止める
	return contrast == 1.0 ? t : t * pow(max(2.0 * t / (t + 1.0), 1e-6), max(contrast, 0.25 + 0.75 * contrast) - 1.0);
}

// 画素の数が count の画像の上の位置
float2 on_smoke(float2 p, float2 count) { return (p / cell + origin) * (count / float2(cells)) - 0.5; }

// 段 level の縮めた絵を、位置 p で読む（まわりの4つを混ぜる）
float4 small_at(Texture2D<float4> image, float2 p, int level) {
	uint2 count;
	uint levels;
	image.GetDimensions(level, count.x, count.y, levels);
	const float2 at = on_smoke(p, float2(count)), f = at - floor(at);
	const int2 i = border(int2(floor(at)), int2(count)), j = border(int2(floor(at)) + 1, int2(count));
	return lerp(lerp(image.Load(int3(i, level)), image.Load(int3(j.x, i.y, level)), f.x), lerp(image.Load(int3(i.x, j.y, level)), image.Load(int3(j, level)), f.x), f.y);
}

// なめらかに混ぜる重み（3次のBスプライン）
float4 spline(float f) {
	const float g = 1.0 - f;
	return float4(g * g * g, 3.0 * f * f * (f - 2.0) + 4.0, 3.0 * g * g * (g - 2.0) + 4.0, f * f * f) / 6.0;
}
// 同じことを、まわりの16個で、升目が見えないようになめらかにする
float4 soft_at(Texture2D<float4> image, float2 p, int level) {
	uint2 count;
	uint levels;
	image.GetDimensions(level, count.x, count.y, levels);
	const float2 at = on_smoke(p, float2(count)), f = at - floor(at);
	const int2 i = int2(floor(at));
	const float4 wx = spline(f.x), wy = spline(f.y);
	float4 sum = 0.0;
	[loop] for (int n = 0; n < 16; n++) sum += image.Load(int3(border(i + int2(n & 3, n >> 2) - 1, int2(count)), level)) * (wx[n & 3] * wy[n >> 2]);
	return sum;
}

#endif
