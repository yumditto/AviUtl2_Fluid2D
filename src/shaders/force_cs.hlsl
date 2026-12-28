// 熱い所を上へ押す
#include "fluid.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float2> heat : register(t1);
RWTexture2D<float2> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c > cells)) return;
	float2 v = velocity[c];
	const float warm = 0.5 * (heat[c].x + heat[c - int2(0, 1)].x);	// 計算の範囲の外は0
	if (c.x < cells.x) v.y -= buoyancy * dt * warm;
	result[c] = v;
}
