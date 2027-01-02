// 絵を縦と横に半分に縮める。書く画素が当たる範囲の、広さでの平均。大きさが奇数でも、端の画素を落とさない
// D3D11 の GenerateMips は、混ぜ方がGPUごとに違い、奇数の端を落として色が偏ることがあるので使わない（CIの WARP で、緑が0.64倍になった）
#include "fluid.hlsli"
cbuffer Halve : register(b2) {
	uint2 from;	 // 読む絵の大きさ
	uint2 to;	 // 書く絵の大きさ
};
Texture2D<float4> image : register(t0);
RWTexture2D<float4> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= to)) return;
	const float2 span = float2(from) / float2(to), begin = float2(id.xy) * span, end = begin + span;
	const int2 first = int2(floor(begin + 1e-3));
	float4 sum = 0.0;
	float all = 0.0;
	[unroll] for (int y = 0; y < 4; y++)
		[unroll] for (int x = 0; x < 4; x++) {
			const int2 i = first + int2(x, y);
			const float2 part = max(min(end, float2(i) + 1.0) - max(begin, float2(i)), 0.0);
			const float weight = part.x * part.y;
			[branch] if (weight > 1e-3) {
				sum += image[min(i, int2(from) - 1)] * weight;
				all += weight;
			}
		}
	result[id.xy] = sum / all;
}
