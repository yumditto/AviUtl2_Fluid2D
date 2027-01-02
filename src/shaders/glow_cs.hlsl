// 光のにじみ。明るい所を抜き出した絵を半分ずつ縮めておき（bright）、粗い方から順に、広げながら足していく
// F2D_BRIGHT：明るい所を、半分の大きさで抜き出す。F2D_LAST：足し終わった光を、絵に重ねる
#include "fluid.hlsli"
cbuffer Glow : register(b2) {
	uint2 to;		 // 書く絵の大きさ
	uint2 from;		 // 粗い方の絵の大きさ（F2D_BRIGHT では、元の絵の大きさ）
	float own;		 // この段の光の割合。F2D_LAST では、光のにじみ（1 = 100%）
	float3 unused_glow;
};
Texture2D<float4> image : register(t0);	 // この段の bright か、元の絵
Texture2D<float4> wide : register(t1);	 // 粗い方の、足した光
RWTexture2D<float4> result : register(u0);

int2 held(int2 i, int2 count) { return low == kLoop ? i - count * int2(floor(float2(i) / float2(count))) : clamp(i, 0, count - 1); }
float bright(float3 color) { return dot(color, float3(0.2126, 0.7152, 0.0722)); }

// 粗い方の光を、なめらかに広げて読む
float3 spread_at(float2 c) {
	const float2 at = (c + 0.5) * float2(from) / float2(to) - 0.5, f = at - floor(at);
	const int2 i = int2(floor(at));
	const float2 g = 1.0 - f;
	const float4 wx = float4(g.x * g.x * g.x, 3.0 * f.x * f.x * (f.x - 2.0) + 4.0, 3.0 * g.x * g.x * (g.x - 2.0) + 4.0, f.x * f.x * f.x) / 6.0;
	const float4 wy = float4(g.y * g.y * g.y, 3.0 * f.y * f.y * (f.y - 2.0) + 4.0, 3.0 * g.y * g.y * (g.y - 2.0) + 4.0, f.y * f.y * f.y) / 6.0;
	float3 sum = 0.0;
	[loop] for (int n = 0; n < 16; n++) sum += wide[held(i + int2(n & 3, n >> 2) - 1, int2(from))].rgb * (wx[n & 3] * wy[n >> 2]);
	return sum;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= to)) return;
#ifdef F2D_BRIGHT
	const int2 first = int2(id.xy) * 2, last = int2(from) - 1;
	float3 sum = 0.0;
	[unroll] for (int k = 0; k < 4; k++) {
		const float3 v = max(image[min(first + int2(k & 1, k >> 1), last)].rgb, 0.0);
		sum += v * (0.25 * min(bright(v), 1.0));  // 明るい所ほど、よくにじむ
	}
	result[id.xy] = float4(sum, 0.0);
#elif defined(F2D_LAST)
	const float4 v = image[id.xy];
	const float3 light = spread_at(float2(id.xy)) * own;
	// 煙のない所では、光の色を半透明で重ねる（後ろの絵に、スクリーンで重ねたのと同じになる）
	result[id.xy] = finite(float4(v.rgb + light, v.a + (1.0 - v.a) * saturate(max(max(light.r, light.g), light.b))));
#else
	result[id.xy] = float4(image[id.xy].rgb * own + spread_at(float2(id.xy)), 0.0);
#endif
}
