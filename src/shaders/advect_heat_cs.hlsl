// 熱を流す（1回目）：流れをさかのぼった位置の値を読む
#include "heat.hlsli"
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float2> heat : register(t1);
RWTexture2D<float2> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= cells)) return;
	const float2 p = float2(c) + 0.5;
	result[c] = blend(heat_around(heat, travel(velocity, p, -dt, near_solid(p))));
}
