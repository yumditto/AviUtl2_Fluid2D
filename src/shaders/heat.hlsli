// 熱・燃料の読み方（升目の真ん中の値。計算の範囲の外は0）
#include "fluid.hlsli"

struct Around {
	float2 a, b, c, d;	// 左上・右上・左下・右下
	float2 f;
};
Around heat_around(Texture2D<float2> image, float2 p) {
	Around r;
	p = clamp(p - 0.5, -2.0, float2(cells) + 1.0);
	const int2 i = int2(floor(p));
	r.a = image[i];
	r.b = image[i + int2(1, 0)];
	r.c = image[i + int2(0, 1)];
	r.d = image[i + int2(1, 1)];
	r.f = p - float2(i);
	return r;
}
float2 blend(Around r) { return blend(r.a, r.b, r.c, r.d, r.f); }
