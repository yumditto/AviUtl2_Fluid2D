// 絵の具の混ざり方（クベルカ・ムンクの式）。光の三原色のままでは青と黄が灰色になるので、8つの波長ごとの反射に分けて混ぜる
// 赤・緑・青の反射の形は、境目がなめらかに重なる3つの山を自分で作った。足すとどの波長でも1になり、1色だけなら、もとの色にぴったり戻る
// 青と黄、赤と青などが、絵の具らしい緑・紫になるように、山の境目と幅を探して決めた（docs/01 の5.2）
#ifndef PIGMENT_HLSLI
#define PIGMENT_HLSLI

// 紫（左）から赤（右）までの、8つの波長での反射
static const float4 kRed[2] = { { 0.201, 0.064, 0.007, 0.0 }, { 0.001, 0.056, 0.657, 0.984 } };
static const float4 kGreen[2] = { { 0.0, 0.0, 0.0, 0.005 }, { 0.705, 0.943, 0.343, 0.016 } };
static const float4 kBlue[2] = { { 0.799, 0.936, 0.993, 0.995 }, { 0.294, 0.001, 0.0, 0.0 } };
// 反射から、赤・緑・青に戻す重み（上の3つの、擬似逆行列）
static const float4 kToRed[2] = { { 0.1153, 0.0108, -0.0327, -0.0385 }, { -0.1067, -0.0882, 0.4292, 0.7108 } };
static const float4 kToGreen[2] = { { -0.0536, -0.0394, -0.0335, -0.0292 }, { 0.481, 0.6488, 0.1491, -0.1232 } };
static const float4 kToBlue[2] = { { 0.2192, 0.2633, 0.2817, 0.2824 }, { 0.0603, -0.0328, -0.0362, -0.0379 } };
static const float kDarkest = 0.014;  // いちばん暗い反射。0だと、少しの黒で真っ黒になる

float3 to_linear(float3 c) { return c <= 0.04045 ? c / 12.92 : pow(max((c + 0.055) / 1.055, 0.0), 2.4); }
float3 to_screen(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055; }

// 混ぜている途中の絵の具。吸収と散乱の、量を掛けた合計
struct Pigment {
	float4 absorbed[2];
	float scattered;
};
// color（0〜1、画面の色）の絵の具を、amount だけ足す
void add_pigment(inout Pigment sum, float3 color, float amount) {
	const float3 c = to_linear(saturate(color));
	// 白や明るい絵の具ほど、よく散乱して、ほかの色を隠す
	const float gray = dot(c, 1.0 / 3.0), scatter = amount * lerp(0.054, 1.0, gray * gray);
	[unroll] for (int i = 0; i < 2; i++) {
		const float4 r = lerp(kDarkest, 1.0 - kDarkest, kRed[i] * c.r + kGreen[i] * c.g + kBlue[i] * c.b);
		sum.absorbed[i] += scatter * (1.0 - r) * (1.0 - r) / (2.0 * r);
	}
	sum.scattered += scatter;
}
// 混ざった色（画面の色）。deep は、吸収の強さ（1で、選んだ色のまま）
float3 color_of(Pigment sum, float deep) {
	float4 r[2];
	[unroll] for (int i = 0; i < 2; i++) {
		const float4 k = sum.absorbed[i] * (deep / max(sum.scattered, 1e-9));
		r[i] = (1.0 / (1.0 + k + sqrt(k * (k + 2.0))) - kDarkest) / (1.0 - 2.0 * kDarkest);
	}
	return to_screen(saturate(float3(dot(r[0], kToRed[0]) + dot(r[1], kToRed[1]), dot(r[0], kToGreen[0]) + dot(r[1], kToGreen[1]), dot(r[0], kToBlue[0]) + dot(r[1], kToBlue[1]))));
}

#endif
