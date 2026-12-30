// 熱・燃料の読み方（升目の真ん中の値。流れ出る端の外は0）
#include "fluid.hlsli"

struct Around {
	float2 a, b, c, d;	// 左上・右上・左下・右下
	float2 f;
};
Around heat_around(Texture2D<float2> image, float2 p) {
	Around r;
	p = clamp(p - 0.5, -2.0, float2(cells) + 1.0);
	const int2 at = int2(floor(p));
	r.f = p - float2(at);
	const int2 i = border(at, cells), j = border(at + 1, cells);
	r.a = image[i];
	r.b = image[int2(j.x, i.y)];
	r.c = image[int2(i.x, j.y)];
	r.d = image[j];
	return r;
}
float2 blend(Around r) { return blend(r.a, r.b, r.c, r.d, r.f); }
