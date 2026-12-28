// 升目ごとの、出ていく量と入る量の差（圧力の式の右辺）
#include "fluid.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= cells)) return;
	const float2 v = velocity[c];
	result[c] = velocity[c + int2(1, 0)].x - v.x + velocity[c + int2(0, 1)].y - v.y;
}
